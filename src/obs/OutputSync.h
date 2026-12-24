// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// OutputSync.h
// 出力タイミングの調整(カラオケ配信などで 2 ラインのズレを揃える)に使う部品。
// libobs にも JUCE にも依存しない(単体でテストできるように)。
//
//   DelayLine      … チェーンの最後で音を遅らせる。遅延時間を変えたときは短くクロスフェードする
//   OffsetAnalyzer … 2 本の録音を突き合わせて、どちらが何 ms 遅れているかを求める
#pragma once

#include <algorithm>
#include <cmath>
#include <vector>

namespace outsync {

//------------------------------------------------------------------------------
// 遅延(チャンネルごとのリングバッファ)。音声スレッドだけで使う
class DelayLine
{
public:
    // maxDelaySamples までの遅延を扱える。音声スレッドでの確保を避けるため、作成時に確保する
    void prepare(int numChannels, int maxDelaySamples, int crossfadeSamples)
    {
        cap = (size_t)std::max(1, maxDelaySamples) + 1;
        buf.assign((size_t)std::max(1, numChannels), std::vector<float>(cap, 0.0f));
        write = 0;
        cur = prev = 0;
        fadeLen = std::max(1, crossfadeSamples);
        fadePos = 0;
        maxDelay = maxDelaySamples;
        primed = false;
    }

    int getMaxDelay() const noexcept { return maxDelay; }
    int getCurrentDelay() const noexcept { return cur; }

    // planes をその場で書き換える。targetDelay は 0..maxDelay に丸める
    void process(float* const* planes, int numChannels, int numFrames, int targetDelay) noexcept
    {
        if (buf.empty())
            return;
        targetDelay = std::clamp(targetDelay, 0, maxDelay);
        const int ch = std::min(numChannels, (int)buf.size());
        if (!primed) // 最初のブロックは、いきなり目標の遅延から始める
        {
            cur = prev = targetDelay;
            primed = true;
        }

        // 遅延が 0 のまま変わらないときは、バッファに書くだけ(後で遅延を入れたときに途切れないように)
        for (int i = 0; i < numFrames; ++i)
        {
            if (fadePos == 0 && targetDelay != cur)
            {
                prev = cur;
                cur = targetDelay;
                fadePos = fadeLen;
            }
            const float g = (fadePos > 0) ? 1.0f - (float)fadePos / (float)fadeLen : 1.0f;
            const size_t rCur = (write + cap - (size_t)cur) % cap;
            const size_t rPrev = (write + cap - (size_t)prev) % cap;
            for (int c = 0; c < ch; ++c)
            {
                auto& b = buf[(size_t)c];
                b[write] = planes[c][i];
                const float yCur = b[rCur];
                planes[c][i] = (fadePos > 0) ? yCur * g + b[rPrev] * (1.0f - g) : yCur;
            }
            if (fadePos > 0)
                --fadePos;
            write = (write + 1) % cap;
        }
    }

private:
    std::vector<std::vector<float>> buf;
    size_t cap = 1, write = 0;
    int cur = 0, prev = 0, maxDelay = 0;
    int fadeLen = 1, fadePos = 0;
    bool primed = false;
};

//------------------------------------------------------------------------------
// ズレの解析。
//   a, b: 同じ時刻から始まるように揃えたモノラルの録音(サンプルレート sr)
//   bStartOffsetSamples: b の先頭が a の先頭より何サンプル後の時刻か(タイムスタンプの差。負もあり)
// 結果の delayMs は「b の中身が a の中身より何 ms 遅れて出ているか」。
//   正 → a が早い(a に delayMs のディレイを足せば揃う)
//   負 → b が早い(b に -delayMs のディレイを足せば揃う)
struct OffsetResult
{
    bool ok = false;
    double delayMs = 0.0;
    double confidence = 0.0; // 0..1(相関の強さ。0.3 未満は当てにならない)
    double levelA = 0.0, levelB = 0.0; // 平均の振幅(無音の検出用)
};

class OffsetAnalyzer
{
public:
    static OffsetResult analyze(const std::vector<float>& a, const std::vector<float>& b, double sr,
                                long long bStartOffsetSamples, int maxLagMs)
    {
        OffsetResult r;
        if (a.empty() || b.empty() || sr <= 0.0)
            return r;

        // 1. 1ms ごとの包絡線(平均の絶対値)にする
        const int hop = std::max(1, (int)std::lround(sr / 1000.0));
        const auto ea = envelope(a, hop, r.levelA);
        const auto eb = envelope(b, hop, r.levelB);
        if (r.levelA < 1e-5 || r.levelB < 1e-5)
            return r; // どちらかが無音

        // 2. 立ち上がりを強調する(包絡線の増加分だけ残す)。音量差や EQ の違いの影響を減らす
        const auto oa = onset(ea);
        const auto ob = onset(eb);

        // 3. 相互相関。b のインデックス = a のインデックス + lag - base
        const long long base = (long long)std::llround((double)bStartOffsetSamples / hop);
        const int L = std::max(1, maxLagMs);
        std::vector<double> corr((size_t)(2 * L + 1), 0.0);
        double best = -1.0;
        int bestK = 0;
        for (int k = -L; k <= L; ++k)
        {
            double sum = 0.0, ea2 = 0.0, eb2 = 0.0;
            for (size_t i = 0; i < oa.size(); ++i)
            {
                const long long j = (long long)i + k - base;
                if (j < 0 || j >= (long long)ob.size())
                    continue;
                const double x = oa[i], y = ob[(size_t)j];
                sum += x * y;
                ea2 += x * x;
                eb2 += y * y;
            }
            const double c = (ea2 > 0.0 && eb2 > 0.0) ? sum / std::sqrt(ea2 * eb2) : 0.0;
            corr[(size_t)(k + L)] = c;
            if (c > best)
            {
                best = c;
                bestK = k;
            }
        }
        if (best <= 0.0)
            return r;

        // 4. 放物線で 1ms 未満を補間
        double frac = 0.0;
        if (bestK > -L && bestK < L)
        {
            const double y0 = corr[(size_t)(bestK - 1 + L)], y1 = corr[(size_t)(bestK + L)],
                         y2 = corr[(size_t)(bestK + 1 + L)];
            const double den = y0 - 2.0 * y1 + y2;
            if (std::abs(den) > 1e-12)
                frac = std::clamp(0.5 * (y0 - y2) / den, -0.5, 0.5);
        }

        r.ok = true;
        r.delayMs = ((double)bestK + frac) * hop * 1000.0 / sr;
        r.confidence = std::clamp(best, 0.0, 1.0);
        return r;
    }

private:
    static std::vector<double> envelope(const std::vector<float>& x, int hop, double& level)
    {
        std::vector<double> e(x.size() / (size_t)hop, 0.0);
        double total = 0.0;
        for (size_t i = 0; i < e.size(); ++i)
        {
            double s = 0.0;
            for (int k = 0; k < hop; ++k)
                s += std::abs(x[i * (size_t)hop + (size_t)k]);
            e[i] = s / hop;
            total += e[i];
        }
        level = e.empty() ? 0.0 : total / (double)e.size();
        return e;
    }

    static std::vector<double> onset(const std::vector<double>& e)
    {
        std::vector<double> o(e.size(), 0.0);
        for (size_t i = 1; i < e.size(); ++i)
            o[i] = std::max(0.0, e[i] - e[i - 1]);
        return o;
    }
};

} // namespace outsync
