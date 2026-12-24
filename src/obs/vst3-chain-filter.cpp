// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// vst3-chain-filter.cpp
// OBS の音声フィルタとしての登録とコールバック。libobs のヘッダだけを使う。
#include <obs-module.h>
#include <util/platform.h>

#include "../host/HostApi.h"
#include "OutputSync.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

constexpr const char* kFilterId = "vst3_chain_host_filter";
constexpr const char* kStateKey = "chain_state";
constexpr const char* kSideKey = "sidechain_source";
constexpr const char* kSideNone = "none";

// 出力タイミング(2 ラインの同期)
constexpr const char* kDelayKey = "output_delay_ms";     // 手動の出力ディレイ(ms)
constexpr const char* kGroupKey = "sync_group";          // 同期グループ名(空ならなし)
constexpr const char* kMeasureRefKey = "measure_ref";    // 測定で突き合わせる相手のソース
constexpr const char* kMeasureAutoKey = "measure_auto_apply"; // 測定結果を自動で適用する
constexpr double kMaxManualDelayMs = 2000.0;
constexpr double kMaxGroupExtraMs = 1000.0;
constexpr double kMeasureSeconds = 8.0;     // 録音する長さ
constexpr double kMeasureTimeout = 12.0;    // これを過ぎたら、たまった分で解析する
constexpr int kMeasureMaxLagMs = 1000;      // 探すズレの範囲(±)
constexpr double kMinConfidence = 0.3;      // これ未満の結果は自動では適用しない

// サイドチェーンの音をためておくリングバッファ(1 チャンネル分)
struct SideRing
{
    std::vector<float> buf;
    size_t read = 0, count = 0;

    void push(const float* src, size_t n) // src == nullptr なら無音
    {
        const size_t cap = buf.size();
        for (size_t i = 0; i < n; ++i)
        {
            if (count == cap) // あふれたら古い方を捨てる
            {
                read = (read + 1) % cap;
                --count;
            }
            buf[(read + count) % cap] = src ? src[i] : 0.0f;
            ++count;
        }
    }
    void pop(float* dst, size_t n) // 足りない分は無音
    {
        const size_t take = std::min(n, count);
        for (size_t i = 0; i < take; ++i)
            dst[i] = buf[(read + i) % buf.size()];
        std::fill(dst + take, dst + n, 0.0f);
        read = (read + take) % buf.size();
        count -= take;
    }
    void dropTo(size_t keep) // 遅れがたまらないように、古い方を捨てて keep 個にする
    {
        if (count > keep)
        {
            read = (read + (count - keep)) % buf.size();
            count = keep;
        }
    }
};

struct FilterData
{
    obs_source_t* context = nullptr;
    int channels = 2;
    std::shared_ptr<vst3host::ChainHost> chain;

    // サイドチェーン(別のソースの音をキーにする)
    //  ソースの音は obs_source_add_audio_capture_callback で受け取り、リングにためて filter_audio で取り出す。
    //  接続・切断は video_tick(描画スレッド)で行う(OBS 標準のコンプレッサーと同じやり方)
    std::mutex sideMutex;
    std::string sideName;                 // 選ばれているソース名(空ならなし)
    bool sideReconnect = false;           // 名前が変わったので繋ぎ直す
    obs_weak_source_t* sideWeak = nullptr; // 接続中のソース
    float sideRetry = 0.0f;               // 見つからないときの再試行までの秒数
    SideRing sideRing[MAX_AV_PLANES];
    std::vector<float> sideOut[MAX_AV_PLANES]; // filter_audio で使う取り出し先

    // ---- 出力タイミング ----
    double sampleRate = 48000.0;
    outsync::DelayLine delay;                 // 音声スレッドのみ
    std::atomic<double> manualDelayMs { 0.0 };
    std::atomic<int> groupExtraSamples { 0 }; // 同期グループで足す分(video_tick で計算)
    std::atomic<int> targetDelaySamples { 0 };
    std::string syncGroup;                    // g_groupMutex で保護
    std::atomic<int> pluginLatency { 0 };     // チェーンのレイテンシ(video_tick で更新)

    // ---- ズレの測定 ----
    struct Track
    {
        std::vector<float> data; // モノラル(チャンネルの平均)
        size_t filled = 0;
        uint64_t ts0 = 0;        // 最初のサンプルのタイムスタンプ(ns。同期オフセット込み)
        uint64_t arrival0 = 0;   // 最初のサンプルが届いた時刻の見積もり(ns。到着時刻 - ブロックの長さ)
        bool started = false;
    };
    enum class Measure { Idle, Recording, Analyzing, Done };
    std::mutex measureMutex;
    Measure measureState = Measure::Idle;
    Track ownTrack, refTrack;
    obs_weak_source_t* measureOwnWeak = nullptr;
    obs_weak_source_t* measureRefWeak = nullptr;
    float measureElapsed = 0.0f;
    std::string measureRefName;
    std::thread measureWorker;
    outsync::OffsetResult lastResult;          // measureMutex で保護
    std::string lastResultRef;                 // 結果を出したときの相手
    bool lastResultApplied = false;
    bool measureAutoApply = false;
    std::string measureMessage;                // 測定できなかったときの理由
};

// 同期グループ: 同じグループ名のフィルタ同士で、チェーンのレイテンシを揃える
std::mutex g_groupMutex;
std::vector<FilterData*> g_members;

void side_capture(void* param, obs_source_t*, const audio_data* audio, bool muted)
{
    auto* f = static_cast<FilterData*>(param);
    std::lock_guard<std::mutex> lock(f->sideMutex);
    for (int c = 0; c < f->channels; ++c)
    {
        const uint8_t* plane = audio->data[c] ? audio->data[c] : audio->data[0];
        const float* src = (muted || !plane) ? nullptr : reinterpret_cast<const float*>(plane);
        f->sideRing[c].push(src, audio->frames);
    }
}

// 接続中のソースから外す(sideMutex は持たずに呼ぶ)
void side_disconnect(FilterData* f)
{
    obs_weak_source_t* weak = nullptr;
    {
        std::lock_guard<std::mutex> lock(f->sideMutex);
        weak = f->sideWeak;
        f->sideWeak = nullptr;
        for (int c = 0; c < f->channels; ++c)
            f->sideRing[c].dropTo(0);
    }
    if (!weak)
        return;
    if (obs_source_t* src = obs_weak_source_get_source(weak))
    {
        obs_source_remove_audio_capture_callback(src, side_capture, f);
        obs_source_release(src);
    }
    obs_weak_source_release(weak);
}

void side_connect(FilterData* f, const std::string& name)
{
    obs_source_t* src = obs_get_source_by_name(name.c_str());
    if (!src)
        return;
    if (src == obs_filter_get_parent(f->context)) // 自分自身は不可(ループになる)
    {
        obs_source_release(src);
        return;
    }
    obs_weak_source_t* weak = obs_source_get_weak_source(src);
    {
        std::lock_guard<std::mutex> lock(f->sideMutex);
        f->sideWeak = weak;
    }
    obs_source_add_audio_capture_callback(src, side_capture, f);
    obs_source_release(src);
}

//------------------------------------------------------------------------------
// ズレの測定
void track_push(FilterData::Track& t, const audio_data* audio, int channels, bool muted, double sampleRate,
                obs_source_t* source)
{
    if (!t.started)
    {
        // OBS は「タイムスタンプ + 同期オフセット」の時刻でミックスする。コールバックに来るのは
        // 同期オフセットを足す前の値なので、ここで足しておく
        t.started = true;
        t.ts0 = audio->timestamp + (uint64_t)obs_source_get_sync_offset(source);
        t.arrival0 = os_gettime_ns() - (uint64_t)((double)audio->frames * 1e9 / sampleRate);
    }
    const size_t room = t.data.size() - t.filled;
    const size_t n = std::min<size_t>(room, audio->frames);
    for (size_t i = 0; i < n; ++i)
    {
        float sum = 0.0f;
        if (!muted)
        {
            int used = 0;
            for (int c = 0; c < channels; ++c)
            {
                if (!audio->data[c])
                    continue;
                sum += reinterpret_cast<const float*>(audio->data[c])[i];
                ++used;
            }
            if (used > 0)
                sum /= (float)used;
        }
        t.data[t.filled + i] = sum;
    }
    t.filled += n;
}

void own_capture(void* param, obs_source_t* source, const audio_data* audio, bool muted)
{
    auto* f = static_cast<FilterData*>(param);
    std::lock_guard<std::mutex> lock(f->measureMutex);
    if (f->measureState == FilterData::Measure::Recording)
        track_push(f->ownTrack, audio, f->channels, muted, f->sampleRate, source);
}

void ref_capture(void* param, obs_source_t* source, const audio_data* audio, bool muted)
{
    auto* f = static_cast<FilterData*>(param);
    std::lock_guard<std::mutex> lock(f->measureMutex);
    if (f->measureState == FilterData::Measure::Recording)
        track_push(f->refTrack, audio, f->channels, muted, f->sampleRate, source);
}

void remove_capture(obs_weak_source_t*& weak, obs_source_audio_capture_t cb, FilterData* f)
{
    if (!weak)
        return;
    if (obs_source_t* src = obs_weak_source_get_source(weak))
    {
        obs_source_remove_audio_capture_callback(src, cb, f);
        obs_source_release(src);
    }
    obs_weak_source_release(weak);
    weak = nullptr;
}

// 録音を止めて、取り付けたコールバックを外す(measureMutex は持たずに呼ぶ)
void measure_detach(FilterData* f)
{
    obs_weak_source_t *own = nullptr, *ref = nullptr;
    {
        std::lock_guard<std::mutex> lock(f->measureMutex);
        own = f->measureOwnWeak;
        ref = f->measureRefWeak;
        f->measureOwnWeak = f->measureRefWeak = nullptr;
    }
    remove_capture(own, own_capture, f);
    remove_capture(ref, ref_capture, f);
}

// obs_weak_source_t を shared_ptr で包む(コールバックのラムダに持たせるため)
std::shared_ptr<obs_weak_source_t> makeWeak(obs_source_t* source)
{
    return std::shared_ptr<obs_weak_source_t>(obs_source_get_weak_source(source),
                                              [](obs_weak_source_t* w) { obs_weak_source_release(w); });
}

std::string makeWindowTitle(FilterData* f)
{
    std::string title = "VST3 Chain";
    if (obs_source_t* parent = obs_filter_get_parent(f->context))
    {
        title += " - ";
        title += obs_source_get_name(parent);
    }
    title += " / ";
    title += obs_source_get_name(f->context);
    return title;
}

//------------------------------------------------------------------------------
// 出力タイミング: 設定の書き換えと測定

// source のフィルタの中から、このフィルタ(MadoiTotemPole)を探す。見つかれば参照を増やして返す
struct FindChainFilter
{
    obs_source_t* found = nullptr;
};

void find_chain_filter_cb(obs_source_t*, obs_source_t* filter, void* param)
{
    auto* ctx = static_cast<FindChainFilter*>(param);
    if (ctx->found)
        return;
    const char* id = obs_source_get_unversioned_id(filter);
    if (id && std::strcmp(id, kFilterId) == 0 && obs_source_enabled(filter))
        ctx->found = obs_source_get_ref(filter);
}

obs_source_t* find_chain_filter(obs_source_t* source)
{
    FindChainFilter ctx;
    obs_source_enum_filters(source, find_chain_filter_cb, &ctx);
    return ctx.found;
}

double get_delay_setting(obs_source_t* filter)
{
    obs_data_t* s = obs_source_get_settings(filter);
    const double v = obs_data_get_double(s, kDelayKey);
    obs_data_release(s);
    return v;
}

void set_delay_setting(obs_source_t* filter, double ms)
{
    ms = std::clamp(std::round(ms * 2.0) / 2.0, 0.0, kMaxManualDelayMs); // 0.5ms 刻み
    obs_data_t* s = obs_data_create();
    obs_data_set_double(s, kDelayKey, ms);
    obs_source_update(filter, s); // 設定に書き込み、update を呼ぶ
    obs_data_release(s);
}

// プロパティ画面を作り直してもらう(表示の更新)。UI スレッドで行う
void refresh_properties_later(obs_source_t* context)
{
    auto weak = std::shared_ptr<obs_weak_source_t>(obs_source_get_weak_source(context),
                                                   [](obs_weak_source_t* w) { obs_weak_source_release(w); });
    vst3host::runOnMessageThread([weak] {
        if (obs_source_t* src = obs_weak_source_get_source(weak.get()))
        {
            obs_source_update_properties(src);
            obs_source_release(src);
        }
    });
}

// 最後の測定結果を適用する。UI スレッドで呼ぶ。
// 足すディレイが最小になるように、相手に入っているディレイを先に減らす。
// 戻り値: 適用できたか(相手にこのフィルタが無く、相手を遅らせる必要があるときは false)
bool apply_last_result(FilterData* f)
{
    outsync::OffsetResult r;
    std::string refName;
    {
        std::lock_guard<std::mutex> lock(f->measureMutex);
        if (f->measureState != FilterData::Measure::Done || !f->lastResult.ok)
            return false;
        r = f->lastResult;
        refName = f->lastResultRef;
    }

    obs_source_t* refSrc = obs_get_source_by_name(refName.c_str());
    obs_source_t* refFilter = refSrc ? find_chain_filter(refSrc) : nullptr;

    double own = get_delay_setting(f->context);
    double ref = refFilter ? get_delay_setting(refFilter) : 0.0;
    bool ok = true;
    if (r.delayMs >= 0.0) // 自分が早い → 自分を遅らせる(先に相手のディレイを減らす)
    {
        const double cut = std::min(ref, r.delayMs);
        ref -= cut;
        own += r.delayMs - cut;
    }
    else // 自分が遅い → 相手を遅らせる(先に自分のディレイを減らす)
    {
        const double need = -r.delayMs;
        const double cut = std::min(own, need);
        own -= cut;
        if (need - cut > 0.25)
        {
            if (refFilter)
                ref += need - cut;
            else
                ok = false;
        }
    }

    if (ok)
    {
        set_delay_setting(f->context, own);
        if (refFilter)
            set_delay_setting(refFilter, ref);
        std::lock_guard<std::mutex> lock(f->measureMutex);
        f->lastResultApplied = true;
    }
    if (refFilter)
        obs_source_release(refFilter);
    if (refSrc)
        obs_source_release(refSrc);
    return ok;
}

// 測定を始める。UI スレッドで呼ぶ
void start_measure(FilterData* f)
{
    std::string refName;
    {
        std::lock_guard<std::mutex> lock(f->measureMutex);
        if (f->measureState == FilterData::Measure::Recording || f->measureState == FilterData::Measure::Analyzing)
            return;
        refName = f->measureRefName;
    }
    if (f->measureWorker.joinable())
        f->measureWorker.join();

    obs_source_t* parent = obs_filter_get_parent(f->context);
    obs_source_t* ref = refName.empty() ? nullptr : obs_get_source_by_name(refName.c_str());
    if (!parent || !ref || ref == parent)
    {
        std::lock_guard<std::mutex> lock(f->measureMutex);
        f->measureState = FilterData::Measure::Done;
        f->lastResult = {};
        f->measureMessage = obs_module_text("SyncMeasureNoRef");
        if (ref)
            obs_source_release(ref);
        return;
    }

    {
        std::lock_guard<std::mutex> lock(f->measureMutex);
        const size_t cap = (size_t)(f->sampleRate * kMeasureSeconds);
        f->ownTrack = {};
        f->refTrack = {};
        f->ownTrack.data.assign(cap, 0.0f);
        f->refTrack.data.assign(cap, 0.0f);
        f->measureElapsed = 0.0f;
        f->lastResult = {};
        f->lastResultApplied = false;
        f->measureMessage.clear();
        f->measureOwnWeak = obs_source_get_weak_source(parent);
        f->measureRefWeak = obs_source_get_weak_source(ref);
        f->measureState = FilterData::Measure::Recording;
    }
    obs_source_add_audio_capture_callback(parent, own_capture, f);
    obs_source_add_audio_capture_callback(ref, ref_capture, f);
    obs_source_release(ref);
    refresh_properties_later(f->context);
}

// 録音が終わったら解析を別スレッドで回す(video_tick から呼ぶ)
void finish_recording(FilterData* f)
{
    measure_detach(f);

    FilterData::Track own, ref;
    {
        std::lock_guard<std::mutex> lock(f->measureMutex);
        own = std::move(f->ownTrack);
        ref = std::move(f->refTrack);
        f->ownTrack = {};
        f->refTrack = {};
        f->measureState = FilterData::Measure::Analyzing;
    }
    if (f->measureWorker.joinable())
        f->measureWorker.join();

    f->measureWorker = std::thread([f, own = std::move(own), ref = std::move(ref)]() mutable {
        own.data.resize(own.filled);
        ref.data.resize(ref.filled);
        outsync::OffsetResult r;
        std::string message;
        const size_t minFrames = (size_t)(f->sampleRate * 2.0);
        bool usedArrival = false;
        if (own.filled < minFrames || ref.filled < minFrames)
        {
            message = obs_module_text("SyncMeasureNoAudio");
        }
        else
        {
            // ref の先頭が own の先頭より何ns後か。タイムスタンプの基準がソースごとに違う場合
            // (メディアソースなど)は、届いた時刻の差で代用する
            const double tsDiff = (double)(int64_t)(ref.ts0 - own.ts0);
            const double arrDiff = (double)(int64_t)(ref.arrival0 - own.arrival0);
            double diffNs = tsDiff;
            if (std::abs(tsDiff - arrDiff) > 100e6)
            {
                diffNs = arrDiff;
                usedArrival = true;
            }
            const long long offset = std::llround(diffNs * f->sampleRate / 1e9);
            r = outsync::OffsetAnalyzer::analyze(own.data, ref.data, f->sampleRate, offset, kMeasureMaxLagMs);
            if (!r.ok)
                message = obs_module_text((r.levelA < 1e-5 || r.levelB < 1e-5) ? "SyncMeasureSilent"
                                                                                 : "SyncMeasureFailed");
            else if (usedArrival)
                message = obs_module_text("SyncMeasureArrival");
        }
        bool autoApply = false;
        {
            std::lock_guard<std::mutex> lock(f->measureMutex);
            f->lastResult = r;
            f->lastResultRef = f->measureRefName;
            f->measureMessage = message;
            f->measureState = FilterData::Measure::Done;
            autoApply = f->measureAutoApply && r.ok && r.confidence >= kMinConfidence;
        }
        // 適用と表示の更新は UI スレッドで。フィルタが消えていたら何もしない
        auto weak = std::shared_ptr<obs_weak_source_t>(obs_source_get_weak_source(f->context),
                                                       [](obs_weak_source_t* w) { obs_weak_source_release(w); });
        vst3host::runOnMessageThread([weak, f, autoApply] {
            obs_source_t* src = obs_weak_source_get_source(weak.get());
            if (!src)
                return;
            if (autoApply)
                apply_last_result(f);
            obs_source_update_properties(src);
            obs_source_release(src);
        });
    });
}

std::string format_ms(double ms)
{
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.1f ms", ms);
    return buf;
}

// プロパティ画面に出す、出力タイミングの状態
std::string sync_status_text(FilterData* f)
{
    const double sr = f->sampleRate;
    const double latencyMs = f->pluginLatency.load() * 1000.0 / sr;
    const double extraMs = f->groupExtraSamples.load() * 1000.0 / sr;
    const double manualMs = f->manualDelayMs.load();
    std::string group;
    {
        std::lock_guard<std::mutex> lock(g_groupMutex);
        group = f->syncGroup;
    }

    std::string t;
    t += obs_module_text("SyncStatusLatency");
    t += " " + format_ms(latencyMs) + "\n";
    if (!group.empty())
    {
        t += obs_module_text("SyncStatusGroup");
        t += " " + format_ms(extraMs) + "\n";
    }
    t += obs_module_text("SyncStatusTotal");
    t += " " + format_ms(manualMs + extraMs) + "\n";

    std::lock_guard<std::mutex> lock(f->measureMutex);
    switch (f->measureState)
    {
    case FilterData::Measure::Idle:
        break;
    case FilterData::Measure::Recording:
        t += obs_module_text("SyncMeasureRecording");
        break;
    case FilterData::Measure::Analyzing:
        t += obs_module_text("SyncMeasureAnalyzing");
        break;
    case FilterData::Measure::Done:
        if (f->lastResult.ok)
        {
            const auto& r = f->lastResult;
            char buf[512];
            std::snprintf(buf, sizeof(buf),
                          r.delayMs >= 0.0 ? obs_module_text("SyncResultOwnEarly")
                                           : obs_module_text("SyncResultOwnLate"),
                          f->lastResultRef.c_str(), std::abs(r.delayMs));
            t += buf;
            std::snprintf(buf, sizeof(buf), obs_module_text("SyncResultConfidence"), r.confidence * 100.0);
            t += "\n";
            t += buf;
            if (r.confidence < kMinConfidence)
                t += std::string("\n") + obs_module_text("SyncResultUnreliable");
            if (f->lastResultApplied)
                t += std::string("\n") + obs_module_text("SyncResultApplied");
        }
        if (!f->measureMessage.empty())
        {
            if (f->lastResult.ok)
                t += "\n";
            t += f->measureMessage;
        }
        break;
    }
    return t;
}

//------------------------------------------------------------------------------
const char* filter_get_name(void*)
{
    return obs_module_text("FilterName");
}

void filter_update(void* data, obs_data_t* settings)
{
    auto* f = static_cast<FilterData*>(data);

    // 出力タイミング
    f->manualDelayMs = std::clamp(obs_data_get_double(settings, kDelayKey), 0.0, kMaxManualDelayMs);
    {
        const char* g = obs_data_get_string(settings, kGroupKey);
        std::string group = g ? g : "";
        // 前後の空白は無視する(打ち間違いで別グループにならないように)
        const auto b = group.find_first_not_of(" \t");
        const auto e = group.find_last_not_of(" \t");
        group = (b == std::string::npos) ? std::string() : group.substr(b, e - b + 1);
        std::lock_guard<std::mutex> lock(g_groupMutex);
        f->syncGroup = group;
    }
    {
        const char* r = obs_data_get_string(settings, kMeasureRefKey);
        std::lock_guard<std::mutex> lock(f->measureMutex);
        f->measureRefName = (r && std::strcmp(r, kSideNone) != 0) ? r : "";
        f->measureAutoApply = obs_data_get_bool(settings, kMeasureAutoKey);
    }

    const char* v = obs_data_get_string(settings, kSideKey);
    std::string name = (v && std::strcmp(v, kSideNone) != 0) ? v : "";
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(f->sideMutex);
        if (name != f->sideName)
        {
            f->sideName = name;
            f->sideReconnect = true;
            changed = true;
        }
    }
    if (changed && f->chain)
    {
        // サイドチェーン入力の有効 / 無効は、プラグインの組み直しになるのでメッセージスレッドで
        std::weak_ptr<vst3host::ChainHost> weakChain = f->chain;
        const bool enabled = !name.empty();
        vst3host::runOnMessageThread([weakChain, enabled] {
            if (auto chain = weakChain.lock())
                vst3host::setChainSidechain(*chain, enabled);
        });
    }
}

// 同期グループと出力ディレイの計算(video_tick から呼ぶ)
void update_output_delay(FilterData* f)
{
    if (f->chain)
        f->pluginLatency = vst3host::chainLatencySamples(*f->chain);

    int extra = 0;
    {
        std::lock_guard<std::mutex> lock(g_groupMutex);
        if (!f->syncGroup.empty())
        {
            // グループの中で一番遅い(レイテンシが大きい)チェーンに合わせる
            int maxLatency = 0;
            for (FilterData* m : g_members)
                if (m->syncGroup == f->syncGroup)
                    maxLatency = std::max(maxLatency, m->pluginLatency.load());
            extra = std::max(0, maxLatency - f->pluginLatency.load());
        }
    }
    extra = std::min(extra, (int)(kMaxGroupExtraMs * f->sampleRate / 1000.0));
    f->groupExtraSamples = extra;
    f->targetDelaySamples = (int)std::lround(f->manualDelayMs.load() * f->sampleRate / 1000.0) + extra;
}

void update_measure(FilterData* f, float seconds)
{
    bool finish = false;
    {
        std::lock_guard<std::mutex> lock(f->measureMutex);
        if (f->measureState != FilterData::Measure::Recording)
            return;
        f->measureElapsed += seconds;
        const bool full = f->ownTrack.filled >= f->ownTrack.data.size() &&
                          f->refTrack.filled >= f->refTrack.data.size();
        finish = full || f->measureElapsed >= (float)kMeasureTimeout;
    }
    if (finish)
        finish_recording(f);
}

void filter_tick(void* data, float seconds)
{
    auto* f = static_cast<FilterData*>(data);
    update_output_delay(f);
    update_measure(f, seconds);

    std::string name;
    bool reconnect = false, connected = false;
    {
        std::lock_guard<std::mutex> lock(f->sideMutex);
        name = f->sideName;
        reconnect = f->sideReconnect;
        f->sideReconnect = false;
        connected = f->sideWeak != nullptr;
    }
    if (reconnect)
    {
        side_disconnect(f);
        connected = false;
        f->sideRetry = 0.0f;
    }
    else if (connected)
    {
        // ソースが消されていたら外して、探し直す
        obs_weak_source_t* weak = nullptr;
        {
            std::lock_guard<std::mutex> lock(f->sideMutex);
            weak = f->sideWeak;
        }
        obs_source_t* src = weak ? obs_weak_source_get_source(weak) : nullptr;
        if (src)
            obs_source_release(src);
        else
        {
            side_disconnect(f);
            connected = false;
        }
    }
    if (!connected && !name.empty())
    {
        f->sideRetry -= seconds;
        if (f->sideRetry <= 0.0f)
        {
            side_connect(f, name);
            f->sideRetry = 2.0f; // 見つからなければ 2 秒後にもう一度
        }
    }
}

void* filter_create(obs_data_t* settings, obs_source_t* source)
{
    auto* f = new FilterData();
    f->context = source;

    audio_t* audio = obs_get_audio();
    const double sampleRate = (double)audio_output_get_sample_rate(audio);
    f->channels = (int)audio_output_get_channels(audio);
    if (f->channels < 1)
        f->channels = 1;
    if (f->channels > MAX_AV_PLANES)
        f->channels = MAX_AV_PLANES;

    f->chain = vst3host::createChain(sampleRate, f->channels);

    // 出力ディレイ: 手動の最大 + グループ補正の最大まで。遅延を変えたときは 20ms でクロスフェード
    f->sampleRate = sampleRate;
    f->delay.prepare(f->channels, (int)std::ceil((kMaxManualDelayMs + kMaxGroupExtraMs) * sampleRate / 1000.0),
                     (int)(0.02 * sampleRate));
    {
        std::lock_guard<std::mutex> lock(g_groupMutex);
        g_members.push_back(f);
    }
    for (int c = 0; c < f->channels; ++c)
    {
        f->sideRing[c].buf.assign(16384, 0.0f);
        f->sideOut[c].assign(4096, 0.0f);
    }

    // UI でチェーンを変更したら、すぐ OBS 側の設定にも書き込む
    // (シーンコレクション保存時には filter_save でも最新状態を書く)
    std::weak_ptr<vst3host::ChainHost> weakChain = f->chain;
    auto weakSource = makeWeak(source);
    vst3host::setChainChangedCallback(*f->chain, [weakChain, weakSource] {
        auto chain = weakChain.lock();
        if (!chain)
            return;
        obs_source_t* src = obs_weak_source_get_source(weakSource.get());
        if (!src)
            return; // フィルタは破棄済み
        obs_data_t* s = obs_source_get_settings(src);
        obs_data_set_string(s, kStateKey, vst3host::saveChain(*chain).c_str());
        obs_data_release(s);
        obs_source_release(src);
    });

    // 保存されていたチェーンを復元(VST3 の読み込みはメッセージスレッドで行う)
    const char* saved = obs_data_get_string(settings, kStateKey);
    std::string state = saved ? saved : "";
    if (!state.empty())
    {
        vst3host::runOnMessageThread([weakChain, state] {
            if (auto chain = weakChain.lock())
                vst3host::restoreChain(*chain, state);
        });
    }

    filter_update(f, settings);
    return f;
}

void filter_destroy(void* data)
{
    auto* f = static_cast<FilterData*>(data);
    side_disconnect(f);
    measure_detach(f);
    if (f->measureWorker.joinable())
        f->measureWorker.join();
    {
        std::lock_guard<std::mutex> lock(g_groupMutex);
        g_members.erase(std::remove(g_members.begin(), g_members.end(), f), g_members.end());
    }
    vst3host::releaseChain(std::move(f->chain)); // 実際の破棄はメッセージスレッドで
    delete f;
}

obs_audio_data* filter_audio(void* data, obs_audio_data* audio)
{
    auto* f = static_cast<FilterData*>(data);
    if (!f->chain || audio == nullptr || audio->frames == 0)
        return audio;

    float* planes[MAX_AV_PLANES] = {};
    for (int c = 0; c < f->channels; ++c)
    {
        planes[c] = reinterpret_cast<float*>(audio->data[c]);
        if (planes[c] == nullptr)
            return audio;
    }

    const float* side[MAX_AV_PLANES] = {};
    int sideChannels = 0;
    {
        std::lock_guard<std::mutex> lock(f->sideMutex);
        if (f->sideWeak != nullptr)
        {
            const size_t n = audio->frames;
            for (int c = 0; c < f->channels; ++c)
            {
                if (f->sideOut[c].size() < n)
                    f->sideOut[c].resize(n); // 通常は起きない(1024 前後で届く)
                f->sideRing[c].pop(f->sideOut[c].data(), n);
                // 処理の順番によっては 1 回分たまることがある。それ以上の遅れは捨てる
                f->sideRing[c].dropTo(n);
                side[c] = f->sideOut[c].data();
            }
            sideChannels = f->channels;
        }
    }

    vst3host::processChain(*f->chain, planes, f->channels, (int)audio->frames, sideChannels ? side : nullptr,
                           sideChannels);

    // 出力タイミング: チェーンの最後で遅らせる(0 のときもバッファには書き続ける)
    f->delay.process(planes, f->channels, (int)audio->frames, f->targetDelaySamples.load(std::memory_order_relaxed));
    return audio;
}

void filter_save(void* data, obs_data_t* settings)
{
    auto* f = static_cast<FilterData*>(data);
    if (!f->chain)
        return;

    // プラグイン内部のパラメータはエディタで随時変わるので、保存のたびに取り直す
    const std::string state = vst3host::isMessageThread() ? vst3host::saveChain(*f->chain)
                                                          : vst3host::cachedChainState(*f->chain);
    obs_data_set_string(settings, kStateKey, state.c_str());
}

void filter_defaults(obs_data_t* settings)
{
    obs_data_set_default_string(settings, kStateKey, "");
    obs_data_set_default_string(settings, kSideKey, kSideNone);
    obs_data_set_default_double(settings, kDelayKey, 0.0);
    obs_data_set_default_string(settings, kGroupKey, "");
    obs_data_set_default_string(settings, kMeasureRefKey, kSideNone);
    obs_data_set_default_bool(settings, kMeasureAutoKey, false);
}

// サイドチェーンの選択肢: 音声を持つソース(自分の親は除く)
struct SideEnum
{
    obs_property_t* list;
    obs_source_t* parent;
};

bool add_side_source(void* param, obs_source_t* source)
{
    auto* e = static_cast<SideEnum*>(param);
    if (source == e->parent)
        return true;
    if ((obs_source_get_output_flags(source) & OBS_SOURCE_AUDIO) == 0)
        return true;
    const char* name = obs_source_get_name(source);
    if (name && *name)
        obs_property_list_add_string(e->list, name, name);
    return true;
}

bool open_chain_clicked(obs_properties_t*, obs_property_t*, void* data)
{
    auto* f = static_cast<FilterData*>(data);
    if (f && f->chain)
        vst3host::showChainWindow(*f->chain, makeWindowTitle(f));
    return false;
}

bool measure_clicked(obs_properties_t*, obs_property_t*, void* data)
{
    auto* f = static_cast<FilterData*>(data);
    if (f)
        start_measure(f);
    return false; // 表示は start_measure が更新を頼む
}

bool apply_clicked(obs_properties_t* props, obs_property_t*, void* data)
{
    auto* f = static_cast<FilterData*>(data);
    if (!f)
        return false;
    if (!apply_last_result(f))
    {
        std::lock_guard<std::mutex> lock(f->measureMutex);
        if (f->measureState == FilterData::Measure::Done && f->lastResult.ok)
            f->measureMessage = obs_module_text("SyncApplyNeedRef");
    }
    if (obs_property_t* st = obs_properties_get(props, "sync_status"))
        obs_property_set_description(st, sync_status_text(f).c_str());
    return true;
}

bool scan_clicked(obs_properties_t*, obs_property_t*, void*)
{
    vst3host::showPluginScanner();
    return false;
}

bool refresh_clicked(obs_properties_t* props, obs_property_t*, void* data)
{
    auto* f = static_cast<FilterData*>(data);
    if (obs_property_t* info = obs_properties_get(props, "chain_info"))
    {
        std::string text = obs_module_text("CurrentChain");
        text += "\n";
        text += f && f->chain ? vst3host::describeChain(*f->chain) : std::string();
        obs_property_set_description(info, text.c_str());
    }
    if (obs_property_t* st = obs_properties_get(props, "sync_status"))
        if (f)
            obs_property_set_description(st, sync_status_text(f).c_str());
    return true; // プロパティ画面を再描画
}

obs_properties_t* filter_properties(void* data)
{
    auto* f = static_cast<FilterData*>(data);
    obs_properties_t* props = obs_properties_create();

    obs_properties_add_button2(props, "open_chain", obs_module_text("OpenChainWindow"),
                               open_chain_clicked, f);
    obs_properties_add_button2(props, "scan", obs_module_text("ScanPlugins"), scan_clicked, f);

    obs_property_t* side = obs_properties_add_list(props, kSideKey, obs_module_text("SidechainSource"),
                                                   OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
    obs_property_list_add_string(side, obs_module_text("SidechainNone"), kSideNone);
    SideEnum e { side, f ? obs_filter_get_parent(f->context) : nullptr };
    obs_enum_sources(add_side_source, &e);
    obs_property_set_long_description(side, obs_module_text("SidechainHint"));

    std::string text = obs_module_text("CurrentChain");
    text += "\n";
    text += f && f->chain ? vst3host::describeChain(*f->chain) : std::string();
    obs_properties_add_text(props, "chain_info", text.c_str(), OBS_TEXT_INFO);

    // ---- 出力タイミング(2 ラインの同期) ----
    obs_properties_t* sync = obs_properties_create();

    obs_property_t* d = obs_properties_add_float_slider(sync, kDelayKey, obs_module_text("SyncDelay"), 0.0,
                                                        kMaxManualDelayMs, 0.5);
    obs_property_float_set_suffix(d, " ms");
    obs_property_set_long_description(d, obs_module_text("SyncDelayHint"));

    obs_property_t* g = obs_properties_add_text(sync, kGroupKey, obs_module_text("SyncGroup"), OBS_TEXT_DEFAULT);
    obs_property_set_long_description(g, obs_module_text("SyncGroupHint"));

    obs_property_t* ref = obs_properties_add_list(sync, kMeasureRefKey, obs_module_text("SyncMeasureRef"),
                                                  OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
    obs_property_list_add_string(ref, obs_module_text("SidechainNone"), kSideNone);
    SideEnum re { ref, f ? obs_filter_get_parent(f->context) : nullptr };
    obs_enum_sources(add_side_source, &re);
    obs_property_set_long_description(ref, obs_module_text("SyncMeasureRefHint"));

    obs_property_t* au = obs_properties_add_bool(sync, kMeasureAutoKey, obs_module_text("SyncMeasureAuto"));
    obs_property_set_long_description(au, obs_module_text("SyncMeasureAutoHint"));

    obs_properties_add_button2(sync, "measure_start", obs_module_text("SyncMeasureStart"), measure_clicked, f);
    obs_properties_add_button2(sync, "measure_apply", obs_module_text("SyncMeasureApply"), apply_clicked, f);
    obs_properties_add_text(sync, "sync_status", f ? sync_status_text(f).c_str() : "", OBS_TEXT_INFO);

    obs_properties_add_group(props, "sync_group_box", obs_module_text("SyncSection"), OBS_GROUP_NORMAL, sync);

    obs_properties_add_button2(props, "refresh", obs_module_text("Refresh"), refresh_clicked, f);
    return props;
}

} // namespace

void register_vst3_chain_filter()
{
    obs_source_info info = {};
    info.id = kFilterId;
    info.type = OBS_SOURCE_TYPE_FILTER;
    info.output_flags = OBS_SOURCE_AUDIO;
    info.get_name = filter_get_name;
    info.create = filter_create;
    info.destroy = filter_destroy;
    info.filter_audio = filter_audio;
    info.save = filter_save;
    info.get_defaults = filter_defaults;
    info.get_properties = filter_properties;
    info.update = filter_update;
    info.video_tick = filter_tick;

    obs_register_source(&info);
}
