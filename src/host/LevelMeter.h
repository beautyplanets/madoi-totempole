// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// LevelMeter.h
// 音量のメーターと、加工前後の音量差の測定。JUCE にも libobs にも依存しない。
// 音声スレッドが計算まで済ませて atomic に置き、画面は読むだけ(何か所から読んでも結果は変わらない)。
#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace vst3host {

//------------------------------------------------------------------------------
// 1 か所分のピークメーター(全チャンネルの最大値)
class LevelMeter
{
public:
    struct Reading
    {
        float level = 0.0f; // 今の振れ(ピーク。下がるときは 1 秒に 24dB)
        float hold = 0.0f;  // 直近 2 秒の最大のピーク
    };

    // 音声スレッド。nowMs は単調に増えるミリ秒(一周してもよい)
    void push(const float* const* ch, int numCh, int n, double sampleRate, uint32_t nowMs) noexcept
    {
        if (n <= 0 || sampleRate <= 0.0)
            return;
        float peak = 0.0f;
        for (int c = 0; c < numCh; ++c)
            for (int i = 0; i < n; ++i)
                peak = std::max(peak, std::abs(ch[c][i])); // NaN は無視される

        const double seconds = n / sampleRate;
        cur = std::max(peak, cur * (float)std::pow(10.0, -kFallDbPerSecond * seconds / 20.0));
        if (cur < 1e-6f)
            cur = 0.0f;
        heldFor += seconds;
        if (peak >= held || heldFor > kHoldSeconds)
        {
            held = cur;
            heldFor = 0.0;
        }
        level.store(cur, std::memory_order_relaxed);
        hold.store(held, std::memory_order_relaxed);
        updated.store(nowMs, std::memory_order_relaxed);
    }

    // 任意のスレッド。音が届かなくなったら(ソースが止まったときなど)0 を返す
    Reading read(uint32_t nowMs) const noexcept
    {
        // 読む側の時刻が先に取られていると差が負になるので、符号付きで比べる
        if ((int32_t)(nowMs - updated.load(std::memory_order_relaxed)) > kStaleMs)
            return {};
        return { level.load(std::memory_order_relaxed), hold.load(std::memory_order_relaxed) };
    }

private:
    static constexpr double kFallDbPerSecond = 24.0;
    static constexpr double kHoldSeconds = 2.0;
    static constexpr int kStaleMs = 300;

    float cur = 0.0f, held = 0.0f; // 音声スレッドのみ
    double heldFor = 0.0;
    std::atomic<float> level { 0.0f }, hold { 0.0f };
    std::atomic<uint32_t> updated { 0 };
};

//------------------------------------------------------------------------------
// 処理にかかった時間の割合。1.0 なら、音の長さと同じだけ時間がかかっている(音が途切れる目安)
class LoadMeter
{
public:
    // 音声スレッド。spent: かかった秒数、length: 処理した音の長さ(秒)
    void push(double spent, double length, uint32_t nowMs) noexcept
    {
        if (length <= 0.0)
            return;
        if ((int32_t)(nowMs - updated.load(std::memory_order_relaxed)) > kStaleMs)
            cur = spent / length; // 止まっていた後は、古い値を引きずらない
        else
            cur += (spent / length - cur) * (1.0 - std::exp(-length / kAverageSeconds));
        load.store((float)cur, std::memory_order_relaxed);
        updated.store(nowMs, std::memory_order_relaxed);
    }

    // 任意のスレッド。約 1 秒の平均
    float read(uint32_t nowMs) const noexcept
    {
        return (int32_t)(nowMs - updated.load(std::memory_order_relaxed)) > kStaleMs
                   ? 0.0f
                   : load.load(std::memory_order_relaxed);
    }

private:
    static constexpr double kAverageSeconds = 1.0;
    static constexpr int kStaleMs = 300;

    double cur = 0.0; // 音声スレッドのみ
    std::atomic<float> load { 0.0f };
    std::atomic<uint32_t> updated { 0 };
};

//------------------------------------------------------------------------------
// チェーンの加工前と加工後の音量差を測り、オフのときの素の音を加工後の音量にそろえる。
// 音量は ITU-R BS.1770 の K 特性(耳の感じ方に近い重み付け)で測る。声の切れ目は数えない。
class LoudnessMatch
{
public:
    static constexpr int kMaxChannels = 8;
    static constexpr float kMaxGainDb = 20.0f;

    void prepare(double newSampleRate) noexcept
    {
        sampleRate = newSampleRate;
        const double pi = 3.14159265358979323846;
        { // 高域を持ち上げるシェルフ
            const double k = std::tan(pi * 1681.974450955533 / sampleRate), q = 0.7071752369554196;
            const double vh = std::pow(10.0, 3.999843853973347 / 20.0), vb = std::pow(vh, 0.4996667741545416);
            const double a0 = 1.0 + k / q + k * k;
            shelf = { (vh + vb * k / q + k * k) / a0, 2.0 * (k * k - vh) / a0, (vh - vb * k / q + k * k) / a0,
                      2.0 * (k * k - 1.0) / a0, (1.0 - k / q + k * k) / a0 };
        }
        { // 低域を切るハイパス
            const double k = std::tan(pi * 38.13547087602444 / sampleRate), q = 0.5003270373238773;
            const double a0 = 1.0 + k / q + k * k;
            highpass = { 1.0, -2.0, 1.0, 2.0 * (k * k - 1.0) / a0, (1.0 - k / q + k * k) / a0 };
        }
        clear();
    }

    // ---- 音声スレッド。同じ長さの加工前と加工後を続けて渡す ----
    void pushBefore(const float* const* ch, int numCh, int n) noexcept
    {
        if (resetRequested.exchange(false, std::memory_order_relaxed))
            clear();
        sumBefore += energy(before, ch, numCh, n);
    }

    void pushAfter(const float* const* ch, int numCh, int n) noexcept
    {
        sumAfter += energy(after, ch, numCh, n);
        count += n;
        if (count >= sampleRate * kWindowSeconds)
            finishWindow();
    }

    // ---- 音声スレッド。素の音に掛ける(チェーンがオンの間も呼び続けて、いつオフにしてもそろった音量から始まる) ----
    void apply(float* const* ch, int numCh, int n, bool match) noexcept
    {
        float target = 1.0f;
        if (match && valid.load(std::memory_order_relaxed))
            target = std::pow(10.0f, differenceDb.load(std::memory_order_relaxed) / 20.0f);
        if (target > 1.0f) // 持ち上げた音が 0dB を超えて歪まないようにする
        {
            float peak = 0.0f;
            for (int c = 0; c < numCh; ++c)
                for (int i = 0; i < n; ++i)
                    peak = std::max(peak, std::abs(ch[c][i]));
            if (peak * target > kCeiling)
                target = std::max(1.0f, kCeiling / peak);
            if (peak * gain > kCeiling)
                gain = std::min(gain, target);
        }
        if (gain == 1.0f && target == 1.0f)
            return;

        const float coef = 1.0f - (float)std::exp(-1.0 / (0.05 * sampleRate));
        for (int i = 0; i < n; ++i)
        {
            gain += (target - gain) * coef;
            for (int c = 0; c < numCh; ++c)
                ch[c][i] *= gain;
        }
        if (std::abs(gain - target) < 1e-5f)
            gain = target;
    }

    // ---- 任意のスレッド ----
    void reset() noexcept // チェーンを入れ替えたとき。次に音が来たら測り直す
    {
        valid.store(false, std::memory_order_relaxed);
        resetRequested.store(true, std::memory_order_relaxed);
    }
    // 加工後 - 加工前(dB)。まだ測れていなければ false
    bool read(float& db) const noexcept
    {
        db = differenceDb.load(std::memory_order_relaxed);
        return valid.load(std::memory_order_relaxed);
    }

private:
    struct Biquad { double b0 = 1.0, b1 = 0.0, b2 = 0.0, a1 = 0.0, a2 = 0.0; };
    struct State { double s1 = 0.0, s2 = 0.0, h1 = 0.0, h2 = 0.0; };

    static constexpr double kWindowSeconds = 0.1;
    static constexpr int kMaxWindows = 50;            // 平均を取る長さ(声のある窓だけで 5 秒分)
    static constexpr int kMinWindows = 10;            // 声のある窓がこれだけたまるまでは出さない
    static constexpr double kAbsoluteGateDb = -50.0;  // これより小さい音は数えない
    static constexpr double kRelativeGateDb = 15.0;   // 直近の大きい所よりこれだけ小さい音は数えない
    static constexpr double kReferenceFallDb = 0.05;  // 「直近の大きい所」が 1 窓ごとに下がる量
    static constexpr float kCeiling = 0.98f;

    double energy(State (&states)[kMaxChannels], const float* const* ch, int numCh, int n) noexcept
    {
        double sum = 0.0;
        for (int c = 0; c < std::min(numCh, kMaxChannels); ++c)
        {
            State s = states[c];
            for (int i = 0; i < n; ++i)
            {
                const double x = ch[c][i];
                const double y = shelf.b0 * x + s.s1;
                s.s1 = shelf.b1 * x - shelf.a1 * y + s.s2;
                s.s2 = shelf.b2 * x - shelf.a2 * y;
                const double z = highpass.b0 * y + s.h1;
                s.h1 = highpass.b1 * y - highpass.a1 * z + s.h2;
                s.h2 = highpass.b2 * y - highpass.a2 * z;
                sum += z * z;
            }
            states[c] = s;
        }
        return sum;
    }

    void finishWindow() noexcept
    {
        const double b = sumBefore / (double)count, a = sumAfter / (double)count;
        sumBefore = sumAfter = 0.0;
        count = 0;
        if (!std::isfinite(a) || !std::isfinite(b)) // プラグインが異常な値を出した。フィルターごとやり直す
        {
            clear();
            return;
        }
        const double db = -0.691 + 10.0 * std::log10(b + 1e-12);
        reference = std::max(db, reference - kReferenceFallDb);
        if (db < kAbsoluteGateDb || db < reference - kRelativeGateDb)
            return;
        historyBefore[next] = b;
        historyAfter[next] = a;
        next = (next + 1) % kMaxWindows;
        windows = std::min(windows + 1, kMaxWindows);
        if (windows < kMinWindows)
            return;
        double totalBefore = 1e-12, totalAfter = 1e-12;
        for (int i = 0; i < windows; ++i)
        {
            totalBefore += historyBefore[i];
            totalAfter += historyAfter[i];
        }
        const double diff = 10.0 * std::log10(totalAfter / totalBefore);
        differenceDb.store((float)std::clamp(diff, (double)-kMaxGainDb, (double)kMaxGainDb), std::memory_order_relaxed);
        if (!resetRequested.load(std::memory_order_relaxed))
            valid.store(true, std::memory_order_relaxed);
    }

    void clear() noexcept
    {
        for (int c = 0; c < kMaxChannels; ++c)
            before[c] = after[c] = {};
        sumBefore = sumAfter = 0.0;
        count = 0;
        windows = next = 0;
        reference = -100.0;
    }

    double sampleRate = 48000.0;
    Biquad shelf, highpass;
    State before[kMaxChannels], after[kMaxChannels];
    double historyBefore[kMaxWindows] = {}, historyAfter[kMaxWindows] = {};
    double sumBefore = 0.0, sumAfter = 0.0, reference = -100.0;
    int64_t count = 0;
    int windows = 0, next = 0;
    float gain = 1.0f;

    std::atomic<float> differenceDb { 0.0f };
    std::atomic<bool> valid { false }, resetRequested { false };
};

} // namespace vst3host
