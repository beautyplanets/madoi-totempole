// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// vst3-chain-filter.cpp
// OBS の音声フィルタとしての登録とコールバック。libobs のヘッダだけを使う。
#include <obs-module.h>
#include <util/platform.h>

#include "../host/HostApi.h"
#include "OutputSync.h"
#include "PresetDialogs.h"
#include "PropertiesLayout.h"
#include "RemoteControl.h"
#include "UpdateCheck.h"
#include "UpdateFlow.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <functional>
#include <iterator>
#include <map>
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

// 設定の切り替え(サイドチェーン・チェーン・出力タイミングを番号ごとに覚える)
constexpr const char* kPresetsKey = "presets";           // 全部の番号の中身(配列)
constexpr const char* kPresetIndexKey = "preset_index";  // 使っている番号(0 から)
constexpr const char* kPresetNameKey = "preset_name";    // 名前の入力欄
constexpr const char* kPresetButtonPrefix = "preset_button_";
constexpr int kNumPresets = 8;

// ホットキーと外部制御
constexpr const char* kEnabledKey = "chain_enabled";     // チェーン全体のオン / オフ(プリセットとは別)
constexpr const char* kHotkeysKey = "hotkeys";           // ホットキーの割り当ての控え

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

// 1 つの番号に覚える内容。使っている番号の中身は実際の設定の方が正で、ほかへ切り替えるときにここへ写す
struct Preset
{
    bool used = false;
    std::string name;
    std::string chain; // saveChain の文字列
    std::string side = kSideNone;
    double delayMs = 0.0;
    std::string group;
    std::string measureRef = kSideNone;
    bool measureAuto = false;
};

struct FilterData
{
    obs_source_t* context = nullptr;
    int channels = 2;
    std::shared_ptr<vst3host::ChainHost> chain;
    // 保存されていたチェーンの復元が済んだか。済む前に、空のチェーンを保存しないため
    std::shared_ptr<std::atomic<bool>> chainReady = std::make_shared<std::atomic<bool>>(false);

    // ---- 設定の切り替え ----
    std::mutex presetMutex;      // presets と presetIndex
    Preset presets[kNumPresets];
    int presetIndex = 0;
    bool switching = false;      // UI スレッドのみ。読み込み中にもう一度押されたとき用

    // ---- ホットキーと外部制御 ----
    struct PresetHotkey
    {
        FilterData* f = nullptr;
        int index = 0;
        obs_hotkey_id id = OBS_INVALID_HOTKEY_ID;
    };
    PresetHotkey presetHotkeys[kNumPresets];
    obs_hotkey_pair_id enabledHotkeys = OBS_INVALID_HOTKEY_PAIR_ID;
    std::atomic<bool> hotkeysReady { false }; // 登録が済んだか(登録は video_tick で行う)
    obs_data_t* savedHotkeys = nullptr;       // 登録するときに読む、前回の割り当て
    obs_weak_source_t* parentWeak = nullptr;  // フィルタの付いているソース。g_groupMutex で保護
    std::atomic<bool> stateDirty { true };    // 番号・名前・オン / オフのどれかが変わったかもしれない
    bool reported = false;                    // 以下、video_tick のみ。最後に外へ知らせた状態
    int reportedPreset = 0;
    std::string reportedName;
    bool reportedEnabled = true;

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
    int measureGeneration = 0;                 // 取り消した測定の結果を捨てるための番号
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

std::string makeWindowTitle(FilterData* f, const char* kind)
{
    std::string title = kind;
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
    int generation = 0;
    {
        std::lock_guard<std::mutex> lock(f->measureMutex);
        if (f->measureState != FilterData::Measure::Recording) // 直前に取り消された
            return;
        generation = f->measureGeneration;
        own = std::move(f->ownTrack);
        ref = std::move(f->refTrack);
        f->ownTrack = {};
        f->refTrack = {};
        f->measureState = FilterData::Measure::Analyzing;
    }
    if (f->measureWorker.joinable())
        f->measureWorker.join();

    f->measureWorker = std::thread([f, generation, own = std::move(own), ref = std::move(ref)]() mutable {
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
            if (f->measureGeneration != generation) // 解析中に設定が切り替わった
                return;
            f->lastResult = r;
            f->lastResultRef = f->measureRefName;
            f->measureMessage = message;
            f->measureState = FilterData::Measure::Done;
            autoApply = f->measureAutoApply && r.ok && r.confidence >= kMinConfidence;
        }
        // 適用と表示の更新は UI スレッドで。フィルタが消えていたら何もしない
        auto weak = std::shared_ptr<obs_weak_source_t>(obs_source_get_weak_source(f->context),
                                                       [](obs_weak_source_t* w) { obs_weak_source_release(w); });
        vst3host::runOnMessageThread([weak, f, autoApply, generation] {
            obs_source_t* src = obs_weak_source_get_source(weak.get());
            if (!src)
                return;
            bool current = false;
            {
                std::lock_guard<std::mutex> lock(f->measureMutex);
                current = f->measureGeneration == generation;
            }
            if (autoApply && current)
                apply_last_result(f);
            obs_source_update_properties(src);
            obs_source_release(src);
        });
    });
}

// 測定を取り消し、前の結果も消す(設定を切り替えると、結果は今の設定に当てはまらなくなる)
void cancel_measure(FilterData* f)
{
    {
        std::lock_guard<std::mutex> lock(f->measureMutex);
        ++f->measureGeneration;
        f->measureState = FilterData::Measure::Idle;
        f->lastResult = {};
        f->lastResultApplied = false;
        f->measureMessage.clear();
    }
    measure_detach(f);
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
// 調整ウィンドウ(JUCE 側)からの操作

// 音声を持つソースの名前(parent は除く)
std::vector<std::string> list_audio_sources(obs_source_t* parent)
{
    struct Enum
    {
        obs_source_t* parent;
        std::vector<std::string> names;
    } e { parent, {} };
    obs_enum_sources(
        [](void* param, obs_source_t* source) {
            auto* ctx = static_cast<Enum*>(param);
            const char* name = obs_source_get_name(source);
            if (source != ctx->parent && (obs_source_get_output_flags(source) & OBS_SOURCE_AUDIO) != 0 && name && *name)
                ctx->names.emplace_back(name);
            return true;
        },
        &e);
    return std::move(e.names);
}

void read_tune_state(FilterData* f, vst3host::TuneState& s)
{
    obs_data_t* settings = obs_source_get_settings(f->context);
    s.delayMs = obs_data_get_double(settings, kDelayKey);
    s.maxDelayMs = kMaxManualDelayMs;
    s.group = obs_data_get_string(settings, kGroupKey);
    s.measureRef = obs_data_get_string(settings, kMeasureRefKey);
    if (s.measureRef == kSideNone)
        s.measureRef.clear();
    s.measureAuto = obs_data_get_bool(settings, kMeasureAutoKey);
    obs_data_release(settings);

    s.status = sync_status_text(f);
    std::lock_guard<std::mutex> lock(f->measureMutex);
    s.measuring = f->measureState == FilterData::Measure::Recording ||
                  f->measureState == FilterData::Measure::Analyzing;
    s.canApply = f->measureState == FilterData::Measure::Done && f->lastResult.ok && !f->lastResultApplied;
}

void apply_or_explain(FilterData* f)
{
    if (apply_last_result(f))
        return;
    std::lock_guard<std::mutex> lock(f->measureMutex);
    if (f->measureState == FilterData::Measure::Done && f->lastResult.ok)
        f->measureMessage = obs_module_text("SyncApplyNeedRef");
}

vst3host::TuneControls make_tune_controls(FilterData* f)
{
    // フィルタがまだあるときだけ fn を実行する(実行中は消えない)
    auto alive = [f, weak = makeWeak(f->context)](auto&& fn) {
        obs_source_t* src = obs_weak_source_get_source(weak.get());
        if (!src)
            return false;
        fn(f);
        obs_source_release(src);
        return true;
    };
    // 設定を 1 つ書き換える。refresh なら、開いているプロパティ画面の表示も合わせる
    auto change = [alive](auto&& write, bool refresh) {
        alive([&](FilterData* filter) {
            obs_data_t* s = obs_data_create();
            write(s);
            obs_source_update(filter->context, s);
            obs_data_release(s);
            if (refresh)
                obs_source_update_properties(filter->context);
        });
    };

    vst3host::TuneControls c;
    c.read = [alive](vst3host::TuneState& s) { return alive([&](FilterData* filter) { read_tune_state(filter, s); }); };
    c.listSources = [alive] {
        std::vector<std::string> names;
        alive([&](FilterData* filter) { names = list_audio_sources(obs_filter_get_parent(filter->context)); });
        return names;
    };
    c.setDelay = [change](double ms, bool finished) {
        change([&](obs_data_t* s) { obs_data_set_double(s, kDelayKey, ms); }, finished);
    };
    c.setGroup = [change](const std::string& name) {
        change([&](obs_data_t* s) { obs_data_set_string(s, kGroupKey, name.c_str()); }, true);
    };
    c.setMeasureRef = [change](const std::string& name) {
        change([&](obs_data_t* s) { obs_data_set_string(s, kMeasureRefKey, name.empty() ? kSideNone : name.c_str()); },
               true);
    };
    c.setMeasureAuto = [change](bool on) {
        change([&](obs_data_t* s) { obs_data_set_bool(s, kMeasureAutoKey, on); }, true);
    };
    c.startMeasure = [alive] {
        alive([](FilterData* filter) { start_measure(filter); });
    };
    c.applyMeasure = [alive] {
        alive([](FilterData* filter) {
            apply_or_explain(filter);
            obs_source_update_properties(filter->context);
        });
    };
    return c;
}

//------------------------------------------------------------------------------
// 設定の切り替え
std::string get_string(obs_data_t* d, const char* key)
{
    const char* v = obs_data_get_string(d, key);
    return v ? v : "";
}

// contents が false なら、使っているかどうかと名前だけを書く
void push_preset(obs_data_array_t* array, const Preset& p, bool contents)
{
    obs_data_t* d = obs_data_create();
    obs_data_set_bool(d, "used", p.used);
    obs_data_set_string(d, "name", p.name.c_str());
    if (contents)
    {
        obs_data_set_string(d, kStateKey, p.chain.c_str());
        obs_data_set_string(d, kSideKey, p.side.c_str());
        obs_data_set_double(d, kDelayKey, p.delayMs);
        obs_data_set_string(d, kGroupKey, p.group.c_str());
        obs_data_set_string(d, kMeasureRefKey, p.measureRef.c_str());
        obs_data_set_bool(d, kMeasureAutoKey, p.measureAuto);
    }
    obs_data_array_push_back(array, d);
    obs_data_release(d);
}

// data の配列を presets に読む。配列が無ければ false
bool read_presets(obs_data_t* data, Preset (&presets)[kNumPresets])
{
    obs_data_array_t* array = obs_data_get_array(data, kPresetsKey);
    if (!array)
        return false;
    const int n = std::min(kNumPresets, (int)obs_data_array_count(array));
    for (int i = 0; i < n; ++i)
    {
        obs_data_t* d = obs_data_array_item(array, (size_t)i);
        Preset& p = presets[i];
        p.used = obs_data_get_bool(d, "used");
        p.name = get_string(d, "name");
        p.chain = get_string(d, kStateKey);
        p.side = get_string(d, kSideKey);
        p.delayMs = obs_data_get_double(d, kDelayKey);
        p.group = get_string(d, kGroupKey);
        p.measureRef = get_string(d, kMeasureRefKey);
        p.measureAuto = obs_data_get_bool(d, kMeasureAutoKey);
        obs_data_release(d);
    }
    obs_data_array_release(array);
    return true;
}

int read_preset_index(obs_data_t* data)
{
    return std::clamp((int)obs_data_get_int(data, kPresetIndexKey), 0, kNumPresets - 1);
}

// 覚えている内容を settings に書く
void store_presets(FilterData* f, obs_data_t* settings)
{
    std::lock_guard<std::mutex> lock(f->presetMutex);
    obs_data_array_t* array = obs_data_array_create();
    for (int i = 0; i < kNumPresets; ++i) // 使っている番号の中身は settings の本体の方にあるので、書かない
        push_preset(array, f->presets[i], f->presets[i].used && i != f->presetIndex);
    obs_data_set_array(settings, kPresetsKey, array);
    obs_data_array_release(array);
    obs_data_set_int(settings, kPresetIndexKey, f->presetIndex);
    f->stateDirty = true;
}

void load_presets(FilterData* f, obs_data_t* settings)
{
    std::lock_guard<std::mutex> lock(f->presetMutex);
    read_presets(settings, f->presets);
    f->presetIndex = read_preset_index(settings);
    f->presets[f->presetIndex].used = true;
    obs_data_set_string(settings, kPresetNameKey, f->presets[f->presetIndex].name.c_str());
}

// 今の実際の設定を取り出す(名前は入らない)。UI スレッドで呼ぶ
Preset capture_live(FilterData* f)
{
    obs_data_t* settings = obs_source_get_settings(f->context);
    Preset live;
    live.used = true;
    live.chain = vst3host::saveChain(*f->chain);
    live.side = get_string(settings, kSideKey);
    live.delayMs = obs_data_get_double(settings, kDelayKey);
    live.group = get_string(settings, kGroupKey);
    live.measureRef = get_string(settings, kMeasureRefKey);
    live.measureAuto = obs_data_get_bool(settings, kMeasureAutoKey);
    obs_data_release(settings);
    return live;
}

// p を実際の設定にする。UI スレッドで呼ぶ。reloadChain が false なら、チェーンは今のものをそのまま使う
void apply_preset(FilterData* f, const Preset& p, bool reloadChain)
{
    f->switching = true;
    cancel_measure(f);
    if (reloadChain)
        vst3host::restoreChain(*f->chain, p.chain, !p.side.empty() && p.side != kSideNone);

    obs_data_t* s = obs_data_create();
    obs_data_set_string(s, kStateKey, p.chain.c_str());
    obs_data_set_string(s, kSideKey, p.side.c_str());
    obs_data_set_double(s, kDelayKey, p.delayMs);
    obs_data_set_string(s, kGroupKey, p.group.c_str());
    obs_data_set_string(s, kMeasureRefKey, p.measureRef.c_str());
    obs_data_set_bool(s, kMeasureAutoKey, p.measureAuto);
    obs_data_set_string(s, kPresetNameKey, p.name.c_str());
    obs_source_update(f->context, s); // 設定に書き込み、update を呼ぶ
    obs_data_release(s);

    obs_data_t* settings = obs_source_get_settings(f->context);
    store_presets(f, settings);
    obs_data_release(settings);
    f->switching = false;
}

bool can_switch(FilterData* f)
{
    return !f->switching && f->chain && f->chainReady->load();
}

// index 番に切り替える。UI スレッドで呼ぶ。
// 今の内容は、今の番号に覚えてから離れる。まだ使っていない番号なら、今の内容を写して始める
void switch_preset(FilterData* f, int index)
{
    if (!can_switch(f) || index < 0 || index >= kNumPresets)
        return;

    Preset live = capture_live(f);
    Preset target;
    bool wasUsed = false;
    {
        std::lock_guard<std::mutex> lock(f->presetMutex);
        if (index == f->presetIndex)
            return;
        Preset& from = f->presets[f->presetIndex];
        live.name = from.name;
        from = live;

        Preset& to = f->presets[index];
        wasUsed = to.used;
        if (!wasUsed)
        {
            to = live;
            to.name.clear();
        }
        target = to;
        f->presetIndex = index;
    }
    apply_preset(f, target, wasUsed);
}

//------------------------------------------------------------------------------
// 設定の書き出しと読み込み(JSON ファイル)。2 種類ある:
//  - 全部の番号をまとめたもの(kExportFormat)。自分の控え用。ソース名と出力タイミングも入る
//  - 1 つだけのもの(kSingleFormat)。人に渡す用。チェーンと名前だけで、その人の環境に合わせたもの
//    (サイドチェーンのソース名、出力タイミング)は入れない。読み込んだ側では、今の設定のものを使う
constexpr const char* kExportFormatKey = "format";
constexpr const char* kExportFormat = "MadoiTotemPole settings";
constexpr const char* kSingleFormat = "MadoiTotemPole preset"; // v0.1.2 までは、これを読まずに断る
constexpr const char* kVersionKey = "version";
constexpr const char* kUsesSidechainKey = "uses_sidechain";

bool has_side(const Preset& p)
{
    return !p.side.empty() && p.side != kSideNone;
}

// 選ぶ画面に出す、番号と名前
std::string preset_label(int index, const Preset& p)
{
    const std::string number = std::to_string(index + 1);
    if (!p.used)
        return number + " " + obs_module_text("PresetEmpty");
    return p.name.empty() ? number : number + " " + p.name;
}

// 今の内容。使っている番号の中身も、実際の設定から取って入れる。UI スレッドで呼ぶ
std::vector<Preset> snapshot_presets(FilterData* f, int& current)
{
    Preset live = capture_live(f);
    std::lock_guard<std::mutex> lock(f->presetMutex);
    std::vector<Preset> all(std::begin(f->presets), std::end(f->presets));
    current = f->presetIndex;
    live.name = all[current].name;
    all[current] = live;
    return all;
}

// 名前をファイル名に使えるようにする
std::string file_name_part(const std::string& name)
{
    std::string out;
    for (char c : name)
        out += ((unsigned char)c < 0x20 || std::strchr("\\/:*?\"<>|", c)) ? '_' : c;
    while (!out.empty() && (out.back() == '.' || out.back() == ' '))
        out.pop_back();
    return out;
}

void export_presets(FilterData* f)
{
    if (!can_switch(f))
        return;
    const char* title = obs_module_text("PresetExport");

    int current = 0;
    std::vector<Preset> all = snapshot_presets(f, current);
    std::vector<std::string> items;
    std::vector<int> numbers; // items の並びに対応する番号。-1 は全部
    int initial = 0;
    for (int i = 0; i < kNumPresets; ++i)
    {
        if (!all[i].used)
            continue;
        if (i == current)
            initial = (int)items.size();
        items.push_back(preset_label(i, all[i]));
        numbers.push_back(i);
    }
    items.push_back(obs_module_text("PresetExportAll"));
    numbers.push_back(-1);

    const int choice = presetdlg::askChoice(title, obs_module_text("PresetExportWhich"), items, initial,
                                            obs_module_text("PresetNext"), obs_module_text("PresetCancel"));
    if (choice < 0)
        return;
    const int number = numbers[choice];
    std::string fileName = "MadoiTotemPole-settings.json";
    if (number >= 0)
    {
        const std::string name = file_name_part(all[number].name);
        fileName = "MadoiTotemPole-preset-" + (name.empty() ? std::to_string(number + 1) : name) + ".json";
    }
    const std::string path = proplayout::askSavePath(title, obs_module_text("PresetFileKind"), fileName);
    if (path.empty() || !can_switch(f))
        return;

    all = snapshot_presets(f, current); // 選んでいる間に変わった分も入れる
    for (Preset& p : all)
        if (p.used)
            p.chain = vst3host::chainStateWithoutPaths(p.chain);

    obs_data_t* data = obs_data_create();
    obs_data_set_string(data, kExportFormatKey, number < 0 ? kExportFormat : kSingleFormat);
    obs_data_set_int(data, kVersionKey, 1);
    if (number < 0)
    {
        obs_data_array_t* array = obs_data_array_create();
        for (const Preset& p : all)
            push_preset(array, p, p.used);
        obs_data_set_array(data, kPresetsKey, array);
        obs_data_array_release(array);
        obs_data_set_int(data, kPresetIndexKey, current);
    }
    else
    {
        const Preset& p = all[number];
        obs_data_set_string(data, "name", p.name.c_str());
        obs_data_set_string(data, kStateKey, p.chain.c_str());
        obs_data_set_bool(data, kUsesSidechainKey, has_side(p));
    }
    const bool ok = obs_data_save_json(data, path.c_str());
    obs_data_release(data);
    if (!ok)
        proplayout::showWarning(title, obs_module_text("PresetExportFailed"));
}

// 読み込んだファイルの中身
struct PresetFile
{
    bool single = false;
    bool usesSidechain = false; // single のときだけ
    Preset presets[kNumPresets]; // single なら先頭だけ
    int index = 0;
};

bool read_preset_file(const std::string& path, PresetFile& file)
{
    obs_data_t* data = obs_data_create_from_json_file(path.c_str());
    if (!data)
        return false;
    const std::string format = get_string(data, kExportFormatKey);
    bool ok = false;
    if (format == kSingleFormat && obs_data_get_int(data, kVersionKey) == 1)
    {
        file.single = true;
        file.usesSidechain = obs_data_get_bool(data, kUsesSidechainKey);
        Preset& p = file.presets[0];
        p.used = true;
        p.name = get_string(data, "name");
        p.chain = get_string(data, kStateKey);
        ok = vst3host::isChainState(p.chain);
    }
    else if (format == kExportFormat)
    {
        ok = read_presets(data, file.presets);
        file.index = read_preset_index(data);
        ok = ok && file.presets[file.index].used;
    }
    obs_data_release(data);

    for (Preset& p : file.presets)
    {
        // 人からもらったファイルに書かれた場所のプラグインは読み込まない。必ずスキャン済みの一覧から探す
        p.chain = vst3host::chainStateWithoutPaths(p.chain);
        for (char& c : p.name) // 名前は 1 行
            if ((unsigned char)c < 0x20)
                c = ' ';
    }
    return ok;
}

void import_presets(FilterData* f)
{
    if (!can_switch(f))
        return;
    const char* title = obs_module_text("PresetImport");
    const std::string path = proplayout::askOpenPath(title, obs_module_text("PresetFileKind"));
    if (path.empty() || !can_switch(f))
        return;

    PresetFile file;
    if (!read_preset_file(path, file))
    {
        proplayout::showWarning(title, obs_module_text("PresetImportFailed"));
        return;
    }

    presetdlg::ImportRequest request;
    request.texts = { title,
                      obs_module_text("PresetImportSource"),
                      obs_module_text("PresetImportTarget"),
                      obs_module_text("PresetImportChooseTarget"),
                      obs_module_text("PresetMissing"),
                      obs_module_text("PresetMissingKeep"),
                      obs_module_text("PresetMissingNoAlternative"),
                      obs_module_text("PresetImportOk"),
                      obs_module_text("PresetCancel") };
    std::vector<int> numbers; // sources の並びに対応する、ファイルの中の番号。-1 は全部
    if (file.single)
    {
        const std::string& name = file.presets[0].name;
        request.sources.push_back(name.empty() ? obs_module_text("PresetNoName") : name);
        numbers.push_back(0);
    }
    else
    {
        request.firstIsAll = true;
        request.sources.push_back(obs_module_text("PresetImportAll"));
        numbers.push_back(-1);
        for (int i = 0; i < kNumPresets; ++i)
            if (file.presets[i].used)
            {
                request.sources.push_back(preset_label(i, file.presets[i]));
                numbers.push_back(i);
            }
    }

    bool sideChosen = false;
    {
        obs_data_t* settings = obs_source_get_settings(f->context);
        const std::string side = get_string(settings, kSideKey);
        sideChosen = !side.empty() && side != kSideNone;
        obs_data_release(settings);
    }
    {
        std::lock_guard<std::mutex> lock(f->presetMutex);
        for (int i = 0; i < kNumPresets; ++i)
        {
            std::string label = preset_label(i, f->presets[i]);
            if (i == f->presetIndex)
                label += std::string(" ") + obs_module_text("PresetInUse");
            request.targets.push_back(label);
            if (request.target < 0 && !f->presets[i].used && i != f->presetIndex)
                request.target = i; // 最初の空き番号
        }
    }

    std::vector<vst3host::MissingPlugin> missing; // 画面で選ばれているものの分
    request.describe = [&](int source) {
        const int number = numbers[source];
        std::vector<std::string> chains;
        for (int i = 0; i < kNumPresets; ++i)
            if (file.presets[i].used && (number < 0 || number == i))
                chains.push_back(file.presets[i].chain);
        missing = vst3host::findMissingPlugins(chains);

        presetdlg::SourceInfo info;
        if (number >= 0)
            info.note = obs_module_text("PresetImportNote");
        if (file.single && file.usesSidechain && !sideChosen)
            info.note += std::string("\n") + obs_module_text("PresetImportSideNote");
        for (const auto& m : missing)
        {
            presetdlg::MissingRow row { m.label, {} };
            for (const auto& a : m.alternatives)
                row.alternatives.push_back(a.label);
            info.missing.push_back(std::move(row));
        }
        return info;
    };

    const presetdlg::ImportAnswer answer = presetdlg::askImport(request);
    if (!answer.ok || !can_switch(f))
        return;
    const int number = numbers[answer.source];

    // 今ある設定が消えるときは確かめる
    bool overwrites = number < 0;
    std::string question = obs_module_text("PresetImportConfirm");
    if (number >= 0)
    {
        std::lock_guard<std::mutex> lock(f->presetMutex);
        const Preset& to = f->presets[answer.target];
        overwrites = to.used || answer.target == f->presetIndex;
        question = preset_label(answer.target, to) + "\n" + obs_module_text("PresetImportOverwrite");
    }
    if (overwrites
        && (!proplayout::askYesNo(title, question, obs_module_text("PresetImportYes"),
                                  obs_module_text("PresetImportNo"))
            || !can_switch(f)))
        return;

    std::vector<vst3host::PluginReplacement> replacements;
    for (size_t i = 0; i < missing.size() && i < answer.alternatives.size(); ++i)
        if (answer.alternatives[i] >= 0)
            replacements.push_back({ missing[i].key, missing[i].alternatives[answer.alternatives[i]].id });
    for (Preset& p : file.presets)
        if (p.used)
            p.chain = vst3host::replaceMissingPlugins(p.chain, replacements);

    if (number < 0)
    {
        {
            std::lock_guard<std::mutex> lock(f->presetMutex);
            std::copy(std::begin(file.presets), std::end(file.presets), std::begin(f->presets));
            f->presetIndex = file.index;
        }
        apply_preset(f, file.presets[file.index], true);
        return;
    }

    Preset p = file.presets[number];
    if (file.single) // ファイルに無いものは、今の設定から写す
    {
        const Preset live = capture_live(f);
        p.side = live.side;
        p.delayMs = live.delayMs;
        p.group = live.group;
        p.measureRef = live.measureRef;
        p.measureAuto = live.measureAuto;
    }
    bool active = false;
    {
        std::lock_guard<std::mutex> lock(f->presetMutex);
        f->presets[answer.target] = p;
        active = answer.target == f->presetIndex;
    }
    if (active)
    {
        apply_preset(f, p, true);
        return;
    }
    obs_data_t* settings = obs_source_get_settings(f->context);
    store_presets(f, settings);
    obs_data_release(settings);
}

//------------------------------------------------------------------------------
// 診断情報の書き出し(版・チェーンの構成・スキャンのログを、AI などに渡せる 1 つのファイルにする)。
// ソース・フィルタ・プリセット・同期グループの名前は、本人の名前などが入りうるので載せず、番号に置き換える

// 名前の代わりに付ける番号。同じ名前には同じ番号を返す
struct Aliases
{
    std::map<std::string, int> numbers;
    std::string of(const std::string& name, const char* key)
    {
        const int n = numbers.emplace(name, (int)numbers.size() + 1).first->second;
        return std::string(obs_module_text(key)) + " " + std::to_string(n);
    }
};

std::string diag_line(const char* key, const std::string& value)
{
    return std::string("- ") + obs_module_text(key) + ": " + value + "\n";
}

// ほかのソースを名前で指している設定。選んだソースが今あるかどうかも書く
std::string diag_source_ref(const std::string& name, Aliases& sources)
{
    if (name.empty() || name == kSideNone)
        return obs_module_text("SidechainNone");
    std::string t = sources.of(name, "DiagSource");
    if (obs_source_t* src = obs_get_source_by_name(name.c_str()))
    {
        const char* id = obs_source_get_unversioned_id(src);
        t += std::string(" (") + (id ? id : "?") + ")";
        obs_source_release(src);
    }
    else
        t += std::string(" ") + obs_module_text("DiagSourceMissing");
    return t;
}

// 付いているフィルタの種類を、かかる順に並べる
void diag_filter_kind(obs_source_t*, obs_source_t* filter, void* param)
{
    auto& t = *static_cast<std::string*>(param);
    const char* id = obs_source_get_unversioned_id(filter);
    t += (t.empty() ? "" : " > ") + std::string(id ? id : "?");
    if (!obs_source_enabled(filter))
        t += std::string(" ") + obs_module_text("DiagOff");
}

std::string diag_filter(FilterData* m, Aliases& sources, Aliases& groups)
{
    std::string t;
    if (obs_source_t* parent = obs_filter_get_parent(m->context))
    {
        const char* name = obs_source_get_name(parent);
        t += diag_line("DiagParent", diag_source_ref(name ? name : "", sources));
        std::string kinds;
        obs_source_enum_filters(parent, diag_filter_kind, &kinds);
        t += diag_line("DiagFilters", kinds);
        t += diag_line("DiagMuted", obs_module_text(obs_source_muted(parent) ? "DiagYes" : "DiagNo"));
        t += diag_line("DiagSyncOffset", format_ms((double)obs_source_get_sync_offset(parent) / 1e6));
        const auto monitoring = obs_source_get_monitoring_type(parent);
        t += diag_line("DiagMonitoring",
                       obs_module_text(monitoring == OBS_MONITORING_TYPE_NONE           ? "DiagMonitorOff"
                                       : monitoring == OBS_MONITORING_TYPE_MONITOR_ONLY ? "DiagMonitorOnly"
                                                                                        : "DiagMonitorAndOutput"));
    }
    t += diag_line("DiagFilterOn", obs_module_text(obs_source_enabled(m->context) ? "DiagYes" : "DiagNo"));
    if (m->chain)
        t += diag_line("DiagChainOn", obs_module_text(vst3host::isChainEnabled(*m->chain) ? "DiagYes" : "DiagNo"));

    obs_data_t* settings = obs_source_get_settings(m->context);
    t += diag_line("DiagSidechain", diag_source_ref(get_string(settings, kSideKey), sources));
    t += diag_line("DiagMeasureRef", diag_source_ref(get_string(settings, kMeasureRefKey), sources));
    obs_data_release(settings);

    t += diag_line("DiagPluginLatency", format_ms(m->pluginLatency.load() * 1000.0 / m->sampleRate));
    t += diag_line("DiagManualDelay", format_ms(m->manualDelayMs.load()));
    std::string group;
    {
        std::lock_guard<std::mutex> lock(g_groupMutex);
        group = m->syncGroup;
    }
    t += diag_line("DiagSyncGroup", group.empty() ? std::string(obs_module_text("SidechainNone"))
                                                  : groups.of(group, "DiagGroup") + " (+"
                                                        + format_ms(m->groupExtraSamples.load() * 1000.0 / m->sampleRate)
                                                        + ")");
    {
        std::lock_guard<std::mutex> lock(m->presetMutex);
        std::string used;
        for (int i = 0; i < kNumPresets; ++i)
            if (m->presets[i].used)
                used += (used.empty() ? "" : ", ") + std::to_string(i + 1);
        t += diag_line("DiagPreset", std::to_string(m->presetIndex + 1));
        t += diag_line("DiagPresetsUsed", used);
    }
    t += std::string("\n") + obs_module_text("DiagPlugins") + "\n\n";
    if (m->chain && m->chainReady->load())
        t += vst3host::diagnosticsChain(*m->chain);
    else
        t += std::string(obs_module_text("DiagChainLoading")) + "\n";
    return t;
}

// UI スレッドで呼ぶ
std::string diagnostics_text(FilterData* f)
{
    std::string t = std::string("# ") + obs_module_text("DiagTitle") + "\n\n";
    t += std::string(obs_module_text("DiagIntro")) + "\n";
    t += "https://github.com/beautyplanets/madoi-totempole\n\n";
    t += std::string("## ") + obs_module_text("DiagSymptom") + "\n\n" + obs_module_text("DiagSymptomHint") + "\n\n";

    t += std::string("## ") + obs_module_text("DiagEnvironment") + "\n\n";
    char now[32] = "";
    const std::time_t clock = std::time(nullptr);
    if (const std::tm* local = std::localtime(&clock))
        std::strftime(now, sizeof(now), "%Y-%m-%d %H:%M", local);
    t += diag_line("DiagWritten", now);
    t += vst3host::diagnosticsEnvironment();
    t += diag_line("DiagObs", obs_get_version_string());
    t += diag_line("DiagLanguage", obs_get_locale());
    t += diag_line("DiagLoadTitle", obs_module_text("DiagLoadNote"));
    t += diag_line("DiagAudio", std::to_string((int)f->sampleRate) + " Hz, " + std::to_string(f->channels) + " ch");

    // このフィルタを先頭に、ほかのソースに付けたものも載せる(同期グループやサイドチェーンは相手も見ないと分からない)。
    // 破棄の途中のものは参照が取れないので飛ばす
    std::vector<std::pair<FilterData*, obs_source_t*>> members;
    {
        std::lock_guard<std::mutex> lock(g_groupMutex);
        for (FilterData* m : g_members)
            if (obs_source_t* ref = obs_source_get_ref(m->context))
                members.insert(m == f ? members.begin() : members.end(), { m, ref });
    }
    Aliases sources, groups;
    int number = 0;
    for (auto& [m, ref] : members)
    {
        t += std::string("\n## ") + obs_module_text("DiagChain") + " " + std::to_string(++number);
        if (m == f)
            t += std::string(" ") + obs_module_text("DiagThisFilter");
        t += "\n\n" + diag_filter(m, sources, groups);
        obs_source_release(ref);
    }

    t += std::string("\n## ") + obs_module_text("DiagScan") + "\n\n" + vst3host::diagnosticsScan();
    return t;
}

void export_diagnostics(FilterData* f)
{
    const char* title = obs_module_text("DiagExport");
    char name[64] = "";
    const std::time_t clock = std::time(nullptr);
    if (const std::tm* local = std::localtime(&clock))
        std::strftime(name, sizeof(name), "MadoiTotemPole-diagnostics-%Y%m%d-%H%M.txt", local);
    const std::string path = proplayout::askSavePath(title, obs_module_text("DiagFileKind"), name, "*.txt");
    if (path.empty())
        return;
    const std::string text = diagnostics_text(f);
    if (os_quick_write_utf8_file(path.c_str(), text.c_str(), text.size(), false))
        proplayout::showInfo(title, obs_module_text("DiagExportDone"));
    else
        proplayout::showWarning(title, obs_module_text("PresetExportFailed"));
}

// プロパティ画面を作り直す。押されたボタンの処理から抜けた後に行う(その場で作り直すとボタンごと消えるため)
void reload_properties_after_click(FilterData* f)
{
    auto weak = makeWeak(f->context);
    proplayout::runLater([weak] {
        if (obs_source_t* src = obs_weak_source_get_source(weak.get()))
        {
            obs_source_update_properties(src);
            obs_source_release(src);
        }
    });
}

// 今の処理から抜けた後に、UI スレッドで action を行い、プロパティ画面を作り直す。その間フィルタは消えない。
// f が生きていれば、任意のスレッドから呼べる(ファイル選択の画面を出すとき、ホットキー、外部制御で使う)
void run_later(FilterData* f, std::function<void(FilterData*)> action)
{
    auto weak = makeWeak(f->context);
    proplayout::runLater([weak, f, action = std::move(action)] {
        if (obs_source_t* src = obs_weak_source_get_source(weak.get()))
        {
            action(f);
            obs_source_update_properties(src);
            obs_source_release(src);
        }
    });
}

//------------------------------------------------------------------------------
// ホットキーと外部制御(obs-websocket)

// 番号の切り替えを頼む。任意のスレッドから呼べる(実際の切り替えは UI スレッドで後から行う)。
// 戻り値: 受け付けられない理由。受け付けたら nullptr。
// 配信中の押し間違いで空の番号を使い始めないように、画面のボタンと違って、未使用の番号には切り替えない
const char* request_preset(FilterData* f, int index)
{
    if (index < 0 || index >= kNumPresets)
        return "preset must be a number from 1 to 8";
    if (!f->chainReady->load())
        return "the chain is still loading";
    {
        std::lock_guard<std::mutex> lock(f->presetMutex);
        if (!f->presets[index].used)
            return "the preset is empty";
    }
    run_later(f, [index](FilterData* self) { switch_preset(self, index); });
    return nullptr;
}

// チェーン全体のオン / オフ。音にはすぐ効き、設定と画面には後から反映する。任意のスレッドから呼べる
void request_enabled(FilterData* f, bool enabled)
{
    vst3host::setChainEnabled(*f->chain, enabled);
    run_later(f, [enabled](FilterData* self) {
        obs_data_t* s = obs_data_create();
        obs_data_set_bool(s, kEnabledKey, enabled);
        obs_source_update(self->context, s);
        obs_data_release(s);
    });
}

void preset_hotkey(void* data, obs_hotkey_id, obs_hotkey_t*, bool pressed)
{
    if (!pressed)
        return;
    const auto* k = static_cast<const FilterData::PresetHotkey*>(data);
    if (const char* reason = request_preset(k->f, k->index))
        blog(LOG_INFO, "[MadoiTotemPole] hotkey for preset %d ignored: %s", k->index + 1, reason);
}

// オンとオフに同じキーを割り当てると、押すたびに切り替わる(OBS の仕組み。変化があったときだけ true を返す)
bool set_enabled_hotkey(void* data, bool pressed, bool enabled)
{
    auto* f = static_cast<FilterData*>(data);
    if (!pressed || vst3host::isChainEnabled(*f->chain) == enabled)
        return false;
    request_enabled(f, enabled);
    return true;
}

bool enable_hotkey(void* data, obs_hotkey_pair_id, obs_hotkey_t*, bool pressed)
{
    return set_enabled_hotkey(data, pressed, true);
}

bool disable_hotkey(void* data, obs_hotkey_pair_id, obs_hotkey_t*, bool pressed)
{
    return set_enabled_hotkey(data, pressed, false);
}

void filter_renamed(void* data, calldata_t*)
{
    static_cast<FilterData*>(data)->stateDirty = true;
}

// 読み込んだフィルタは OBS の中で「非公開」のソースになり、ホットキーを登録できない。
// そのため、フィルタの付いているソースの方に登録する(設定画面でも、そのソースの欄に出る)。
// 作った時点ではどのソースに付くか分からないので、video_tick で行う
void register_hotkeys(FilterData* f, obs_source_t* parent)
{
    if (!obs_obj_is_private(parent))
    {
        const std::string prefix = std::string("MadoiTotemPole.") + obs_source_get_uuid(f->context) + ".";
        for (int i = 0; i < kNumPresets; ++i)
        {
            const std::string key = "preset_" + std::to_string(i + 1);
            auto& k = f->presetHotkeys[i];
            k.f = f;
            k.index = i;
            k.id = obs_hotkey_register_source(parent, (prefix + key).c_str(), key.c_str(), preset_hotkey, &k);
            if (obs_data_array_t* a = f->savedHotkeys ? obs_data_get_array(f->savedHotkeys, key.c_str()) : nullptr)
            {
                obs_hotkey_load(k.id, a);
                obs_data_array_release(a);
            }
        }
        f->enabledHotkeys = obs_hotkey_pair_register_source(parent, (prefix + "on").c_str(), "on",
                                                            (prefix + "off").c_str(), "off", enable_hotkey,
                                                            disable_hotkey, f, f);
        if (f->savedHotkeys)
        {
            obs_data_array_t* on = obs_data_get_array(f->savedHotkeys, "on");
            obs_data_array_t* off = obs_data_get_array(f->savedHotkeys, "off");
            obs_hotkey_pair_load(f->enabledHotkeys, on, off);
            obs_data_array_release(on);
            obs_data_array_release(off);
        }
    }
    {
        std::lock_guard<std::mutex> lock(g_groupMutex);
        f->parentWeak = obs_source_get_weak_source(parent);
    }
    f->hotkeysReady = true;
}

void unregister_hotkeys(FilterData* f)
{
    if (!f->hotkeysReady)
        return;
    for (auto& k : f->presetHotkeys)
        if (k.id != OBS_INVALID_HOTKEY_ID)
            obs_hotkey_unregister(k.id);
    if (f->enabledHotkeys != OBS_INVALID_HOTKEY_PAIR_ID)
        obs_hotkey_pair_unregister(f->enabledHotkeys);
}

// 割り当ては OBS がソースの方に保存するが、フィルタを消して「元に戻す」と失われるので、フィルタの設定にも控える
void save_hotkeys(FilterData* f, obs_data_t* settings)
{
    if (!f->hotkeysReady || f->enabledHotkeys == OBS_INVALID_HOTKEY_PAIR_ID)
        return;
    obs_data_t* data = obs_data_create();
    obs_data_set_string(data, "uuid", obs_source_get_uuid(f->context));
    auto put = [data](const std::string& key, obs_data_array_t* a) {
        if (a)
            obs_data_set_array(data, key.c_str(), a);
        obs_data_array_release(a);
    };
    for (int i = 0; i < kNumPresets; ++i)
        put("preset_" + std::to_string(i + 1), obs_hotkey_save(f->presetHotkeys[i].id));
    obs_data_array_t *on = nullptr, *off = nullptr;
    obs_hotkey_pair_save(f->enabledHotkeys, &on, &off);
    put("on", on);
    put("off", off);
    obs_data_set_obj(settings, kHotkeysKey, data);
    obs_data_release(data);
}

// ホットキーの設定画面に出す文字。フィルタの名前とプリセットの名前を入れる
void describe_hotkeys(FilterData* f)
{
    if (f->enabledHotkeys == OBS_INVALID_HOTKEY_PAIR_ID)
        return;
    std::string label = obs_source_get_name(f->context);
    const std::string standard = obs_module_text("FilterName");
    if (label.compare(0, standard.size(), standard) == 0) // 既定の名前は長いので縮める
        label.replace(0, standard.size(), "MadoiTotemPole");
    label += ": ";

    struct Texts
    {
        FilterData* f;
        std::string preset[kNumPresets], on, off;
    } t { f, {}, label + obs_module_text("HotkeyChainOn"), label + obs_module_text("HotkeyChainOff") };
    {
        std::lock_guard<std::mutex> lock(f->presetMutex);
        for (int i = 0; i < kNumPresets; ++i)
        {
            t.preset[i] = label + obs_module_text("HotkeyPreset") + " " + std::to_string(i + 1);
            if (!f->presets[i].name.empty())
                t.preset[i] += " (" + f->presets[i].name + ")";
        }
    }
    obs_hotkey_update_atomic(
        [](void* data) {
            auto* p = static_cast<Texts*>(data);
            for (int i = 0; i < kNumPresets; ++i)
                obs_hotkey_set_description(p->f->presetHotkeys[i].id, p->preset[i].c_str());
            obs_hotkey_pair_set_descriptions(p->f->enabledHotkeys, p->on.c_str(), p->off.c_str());
        },
        &t);
}

// ソース名・フィルタ名・今の番号・オン / オフを書く。parent はフィルタの付いているソース
void write_state(FilterData* f, obs_source_t* parent, obs_data_t* out)
{
    obs_data_set_string(out, "source", obs_source_get_name(parent));
    obs_data_set_string(out, "filter", obs_source_get_name(f->context));
    obs_data_set_bool(out, "enabled", vst3host::isChainEnabled(*f->chain));
    std::lock_guard<std::mutex> lock(f->presetMutex);
    obs_data_set_int(out, "preset", f->presetIndex + 1);
    obs_data_set_string(out, "preset_name", f->presets[f->presetIndex].name.c_str());
}

// ホットキーの登録と、変わったことの反映(video_tick から呼ぶ)
void update_remote(FilterData* f)
{
    if (f->hotkeysReady && !f->stateDirty)
        return;
    obs_source_t* parent = obs_source_get_ref(obs_filter_get_parent(f->context));
    if (!parent)
        return;
    if (!f->hotkeysReady)
        register_hotkeys(f, parent);
    if (f->stateDirty.exchange(false))
    {
        describe_hotkeys(f);

        int preset = 0;
        std::string name;
        const bool enabled = vst3host::isChainEnabled(*f->chain);
        {
            std::lock_guard<std::mutex> lock(f->presetMutex);
            preset = f->presetIndex;
            name = f->presets[preset].name;
        }
        const bool changed = preset != f->reportedPreset || name != f->reportedName || enabled != f->reportedEnabled;
        if (f->reported && changed)
        {
            obs_data_t* event = obs_data_create();
            write_state(f, parent, event);
            remote::emitEvent("state_changed", event);
            obs_data_release(event);
        }
        f->reported = true;
        f->reportedPreset = preset;
        f->reportedName = name;
        f->reportedEnabled = enabled;
    }
    obs_source_release(parent);
}

// 外部から操作できるフィルタ。持っている間、フィルタもソースも消えない
struct RemoteTarget
{
    FilterData* f;
    std::shared_ptr<obs_source_t> filter, parent;
};

std::vector<RemoteTarget> remote_targets()
{
    std::vector<RemoteTarget> found;
    std::lock_guard<std::mutex> lock(g_groupMutex);
    for (FilterData* m : g_members)
    {
        RemoteTarget t { m, { obs_source_get_ref(m->context), obs_source_release },
                         { m->parentWeak ? obs_weak_source_get_source(m->parentWeak) : nullptr, obs_source_release } };
        if (t.filter && t.parent)
            found.push_back(std::move(t));
    }
    return found;
}

void remote_get_chains(obs_data_t*, obs_data_t* response, void*)
{
    obs_data_array_t* chains = obs_data_array_create();
    for (const RemoteTarget& t : remote_targets())
    {
        obs_data_t* d = obs_data_create();
        write_state(t.f, t.parent.get(), d);
        obs_data_array_t* presets = obs_data_array_create();
        {
            std::lock_guard<std::mutex> lock(t.f->presetMutex);
            for (int i = 0; i < kNumPresets; ++i)
            {
                obs_data_t* p = obs_data_create();
                obs_data_set_int(p, "number", i + 1);
                obs_data_set_string(p, "name", t.f->presets[i].name.c_str());
                obs_data_set_bool(p, "used", t.f->presets[i].used);
                obs_data_array_push_back(presets, p);
                obs_data_release(p);
            }
        }
        obs_data_set_array(d, "presets", presets);
        obs_data_array_release(presets);
        obs_data_array_push_back(chains, d);
        obs_data_release(d);
    }
    obs_data_set_array(response, "chains", chains);
    obs_data_array_release(chains);
}

// 要求の "source" と "filter"(どちらも省ける)に合うフィルタを 1 つに決めて action を行い、結果を書く。
// action は、受け付けられない理由か nullptr を返す
void remote_run(obs_data_t* request, obs_data_t* response, const std::function<const char*(FilterData*)>& action)
{
    const std::string source = get_string(request, "source"), filter = get_string(request, "filter");
    auto targets = remote_targets();
    targets.erase(std::remove_if(targets.begin(), targets.end(),
                                 [&](const RemoteTarget& t) {
                                     return (!source.empty() && source != obs_source_get_name(t.parent.get()))
                                            || (!filter.empty() && filter != obs_source_get_name(t.filter.get()));
                                 }),
                  targets.end());

    const char* error = targets.empty()       ? "no matching MadoiTotemPole filter"
                        : targets.size() > 1 ? "more than one filter matches; specify \"source\" and \"filter\""
                                              : action(targets.front().f);
    obs_data_set_bool(response, "ok", error == nullptr);
    if (error)
        obs_data_set_string(response, "error", error);
}

void remote_set_preset(obs_data_t* request, obs_data_t* response, void*)
{
    const int number = (int)obs_data_get_int(request, "preset");
    remote_run(request, response, [number](FilterData* f) { return request_preset(f, number - 1); });
}

void remote_set_enabled(obs_data_t* request, obs_data_t* response, void*)
{
    remote_run(request, response, [request](FilterData* f) -> const char* {
        if (!obs_data_has_user_value(request, "enabled"))
            return "\"enabled\" (true or false) is required";
        request_enabled(f, obs_data_get_bool(request, "enabled"));
        return nullptr;
    });
}

void remote_toggle(obs_data_t* request, obs_data_t* response, void*)
{
    remote_run(request, response, [response](FilterData* f) -> const char* {
        const bool enabled = !vst3host::isChainEnabled(*f->chain);
        request_enabled(f, enabled);
        obs_data_set_bool(response, "enabled", enabled);
        return nullptr;
    });
}

//------------------------------------------------------------------------------
const char* filter_get_name(void*)
{
    return obs_module_text("FilterName");
}

void filter_update(void* data, obs_data_t* settings)
{
    auto* f = static_cast<FilterData*>(data);

    // 「既定値」ボタンは settings を全部消す。覚えている設定まで消えないように書き戻す
    if (!obs_data_has_user_value(settings, kPresetsKey))
    {
        store_presets(f, settings);
        std::lock_guard<std::mutex> lock(f->presetMutex);
        obs_data_set_string(settings, kPresetNameKey, f->presets[f->presetIndex].name.c_str());
    }

    vst3host::setChainEnabled(*f->chain, obs_data_get_bool(settings, kEnabledKey));
    f->stateDirty = true;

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
    update_remote(f);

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
    vst3host::setChainTuneControls(*f->chain, make_tune_controls(f));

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

    // チェーンの画面でオン / オフが切り替えられたとき。画面はフィルタより長く残らないが、念のため参照を取る
    vst3host::setChainEnabledCallback(*f->chain, [weakSource, f](bool enabled) {
        if (obs_source_t* src = obs_weak_source_get_source(weakSource.get()))
        {
            request_enabled(f, enabled);
            obs_source_release(src);
        }
    });

    // 保存されていたチェーンを復元(VST3 の読み込みはメッセージスレッドで行う)
    const char* saved = obs_data_get_string(settings, kStateKey);
    std::string state = saved ? saved : "";
    if (!state.empty())
    {
        const std::string side = get_string(settings, kSideKey);
        const bool sidechain = !side.empty() && side != kSideNone;
        vst3host::runOnMessageThread([weakChain, state, sidechain, ready = f->chainReady] {
            if (auto chain = weakChain.lock())
                vst3host::restoreChain(*chain, state, sidechain);
            *ready = true;
        });
    }
    else
        *f->chainReady = true;

    load_presets(f, settings);
    filter_update(f, settings);

    // フィルタをコピーしたときは割り当てを引き継がない(1 つのキーで両方が動かないように)
    f->savedHotkeys = obs_data_get_obj(settings, kHotkeysKey);
    if (f->savedHotkeys && get_string(f->savedHotkeys, "uuid") != obs_source_get_uuid(source))
    {
        obs_data_release(f->savedHotkeys);
        f->savedHotkeys = nullptr;
    }
    signal_handler_connect(obs_source_get_signal_handler(source), "rename", filter_renamed, f);
    return f;
}

void filter_destroy(void* data)
{
    auto* f = static_cast<FilterData*>(data);
    signal_handler_disconnect(obs_source_get_signal_handler(f->context), "rename", filter_renamed, f);
    unregister_hotkeys(f);
    side_disconnect(f);
    measure_detach(f);
    if (f->measureWorker.joinable())
        f->measureWorker.join();
    {
        std::lock_guard<std::mutex> lock(g_groupMutex);
        g_members.erase(std::remove(g_members.begin(), g_members.end(), f), g_members.end());
    }
    obs_weak_source_release(f->parentWeak);
    obs_data_release(f->savedHotkeys);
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
    store_presets(f, settings);
    save_hotkeys(f, settings);
    if (!f->chainReady->load())
        return; // 復元がまだなので、settings にある内容をそのまま残す

    // プラグイン内部のパラメータはエディタで随時変わるので、保存のたびに取り直す
    const std::string state = vst3host::isMessageThread() ? vst3host::saveChain(*f->chain)
                                                          : vst3host::cachedChainState(*f->chain);
    obs_data_set_string(settings, kStateKey, state.c_str());
}

void filter_defaults(obs_data_t* settings)
{
    obs_data_set_default_string(settings, kStateKey, "");
    obs_data_set_default_string(settings, kPresetNameKey, "");
    obs_data_set_default_bool(settings, kEnabledKey, true);
    obs_data_set_default_int(settings, kPresetIndexKey, 0);
    obs_data_set_default_string(settings, kSideKey, kSideNone);
    obs_data_set_default_double(settings, kDelayKey, 0.0);
    obs_data_set_default_string(settings, kGroupKey, "");
    obs_data_set_default_string(settings, kMeasureRefKey, kSideNone);
    obs_data_set_default_bool(settings, kMeasureAutoKey, false);
}

// ソースの選択肢: 「なし」と、音声を持つソース(自分の親は除く)
void add_source_choices(obs_property_t* list, FilterData* f)
{
    obs_property_list_add_string(list, obs_module_text("SidechainNone"), kSideNone);
    for (const auto& name : list_audio_sources(f ? obs_filter_get_parent(f->context) : nullptr))
        obs_property_list_add_string(list, name.c_str(), name.c_str());
}

bool open_chain_clicked(obs_properties_t*, obs_property_t*, void* data)
{
    auto* f = static_cast<FilterData*>(data);
    if (f && f->chain)
        vst3host::showChainWindow(*f->chain, makeWindowTitle(f, "VST3 Chain"));
    return false;
}

bool open_tune_clicked(obs_properties_t*, obs_property_t*, void* data)
{
    auto* f = static_cast<FilterData*>(data);
    if (f && f->chain)
        vst3host::showTuneWindow(*f->chain, makeWindowTitle(f, obs_module_text("TuneWindow")));
    return false;
}

bool measure_clicked(obs_properties_t*, obs_property_t*, void* data)
{
    auto* f = static_cast<FilterData*>(data);
    if (f)
        start_measure(f);
    return false; // 表示は start_measure が更新を頼む
}

bool preset_clicked(obs_properties_t*, obs_property_t* property, void* data)
{
    auto* f = static_cast<FilterData*>(data);
    if (!f)
        return false;
    switch_preset(f, std::atoi(obs_property_name(property) + std::strlen(kPresetButtonPrefix)));
    reload_properties_after_click(f); // 同じ番号を押したときも、ボタンの表示を戻すために作り直す
    return false;
}

bool preset_save_clicked(obs_properties_t*, obs_property_t*, void* data)
{
    auto* f = static_cast<FilterData*>(data);
    if (!f)
        return false;
    obs_data_t* settings = obs_source_get_settings(f->context);
    std::string name = get_string(settings, kPresetNameKey);
    const auto b = name.find_first_not_of(" \t");
    name = (b == std::string::npos) ? std::string() : name.substr(b, name.find_last_not_of(" \t") - b + 1);
    {
        std::lock_guard<std::mutex> lock(f->presetMutex);
        f->presets[f->presetIndex].name = name;
    }
    obs_data_set_string(settings, kPresetNameKey, name.c_str());
    store_presets(f, settings);
    obs_data_release(settings);
    reload_properties_after_click(f);
    return false;
}

bool preset_export_clicked(obs_properties_t*, obs_property_t*, void* data)
{
    if (auto* f = static_cast<FilterData*>(data))
        run_later(f, export_presets);
    return false;
}

bool preset_import_clicked(obs_properties_t*, obs_property_t*, void* data)
{
    if (auto* f = static_cast<FilterData*>(data))
        run_later(f, import_presets);
    return false;
}

bool diagnostics_clicked(obs_properties_t*, obs_property_t*, void* data)
{
    if (auto* f = static_cast<FilterData*>(data))
        run_later(f, export_diagnostics);
    return false;
}

bool apply_clicked(obs_properties_t*, obs_property_t*, void* data)
{
    auto* f = static_cast<FilterData*>(data);
    if (!f)
        return false;
    apply_or_explain(f);
    reload_properties_after_click(f);
    return false;
}

bool scan_clicked(obs_properties_t*, obs_property_t*, void*)
{
    vst3host::showPluginScanner();
    return false;
}

bool refresh_clicked(obs_properties_t*, obs_property_t*, void* data)
{
    if (auto* f = static_cast<FilterData*>(data))
        reload_properties_after_click(f);
    return false;
}

bool update_open_clicked(obs_properties_t*, obs_property_t*, void*)
{
    proplayout::runLater(run_update_flow);
    return false;
}

bool update_toggle_clicked(obs_properties_t*, obs_property_t*, void* data)
{
    updatecheck::setEnabled(!updatecheck::enabled());
    reload_properties_after_click(static_cast<FilterData*>(data));
    return false;
}

// 設定を切り替えるボタン。OBS の仕組みでは縦にしか並ばないので、画面ができた後に PropertiesLayout が横に並べ直す
void add_preset_buttons(obs_properties_t* props, FilterData* f)
{
    std::lock_guard<std::mutex> lock(f->presetMutex);
    for (int i = 0; i < kNumPresets; ++i)
    {
        const Preset& p = f->presets[i];
        const std::string number = std::to_string(i + 1);
        std::string text = (i == f->presetIndex) ? proplayout::kActiveMark + number : number;
        std::string tip = std::string(obs_module_text("PresetTip")) + "\n" + number;
        if (!p.used)
        {
            text += std::string(" ") + obs_module_text("PresetEmpty");
            tip += std::string(": ") + obs_module_text("PresetEmptyTip");
        }
        else if (!p.name.empty())
        {
            text += " ";
            for (char c : p.name) // & はボタンではショートカットの印になるので重ねる
                text += (c == '&') ? std::string("&&") : std::string(1, c);
            tip += ": " + p.name;
        }
        obs_property_t* b = obs_properties_add_button2(props, (kPresetButtonPrefix + std::to_string(i)).c_str(),
                                                       text.c_str(), preset_clicked, f);
        obs_property_set_long_description(b, tip.c_str());
    }
}

obs_properties_t* filter_properties(void* data)
{
    auto* f = static_cast<FilterData*>(data);
    obs_properties_t* props = obs_properties_create();

    const std::string newer = updatecheck::newerVersion();
    if (!newer.empty()) // 新しい版があるときだけ、一番上に出す
    {
        char label[256];
        std::snprintf(label, sizeof(label), obs_module_text("UpdateAvailable"), newer.c_str());
        obs_property_t* b = obs_properties_add_button2(props, "update_open", label, update_open_clicked, f);
        obs_property_set_long_description(b, obs_module_text("UpdateAvailableTip"));
    }

    if (f)
    {
        add_preset_buttons(props, f);
        proplayout::arrangeLater({ obs_module_text("PresetSwitch"), obs_module_text("PresetTip"),
                                   obs_module_text("PresetEmpty"), obs_module_text("PresetSaveTip"),
                                   obs_module_text("PresetExportTip"), obs_module_text("PresetImportTip") });
    }

    obs_property_t* on = obs_properties_add_bool(props, kEnabledKey, obs_module_text("ChainEnabled"));
    obs_property_set_long_description(on, obs_module_text("ChainEnabledTip"));

    obs_properties_add_button2(props, "open_chain", obs_module_text("OpenChainWindow"),
                               open_chain_clicked, f);
    obs_properties_add_button2(props, "open_tune", obs_module_text("OpenTuneWindow"), open_tune_clicked, f);
    obs_properties_add_button2(props, "scan", obs_module_text("ScanPlugins"), scan_clicked, f);

    if (f)
    {
        obs_properties_add_text(props, kPresetNameKey, obs_module_text("PresetName"), OBS_TEXT_DEFAULT);
        obs_property_t* b = obs_properties_add_button2(props, "preset_save", obs_module_text("PresetSave"),
                                                       preset_save_clicked, f);
        obs_property_set_long_description(b, obs_module_text("PresetSaveTip"));
    }

    obs_property_t* side = obs_properties_add_list(props, kSideKey, obs_module_text("SidechainSource"),
                                                   OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
    add_source_choices(side, f);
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
    add_source_choices(ref, f);
    obs_property_set_long_description(ref, obs_module_text("SyncMeasureRefHint"));

    obs_property_t* au = obs_properties_add_bool(sync, kMeasureAutoKey, obs_module_text("SyncMeasureAuto"));
    obs_property_set_long_description(au, obs_module_text("SyncMeasureAutoHint"));

    obs_properties_add_button2(sync, "measure_start", obs_module_text("SyncMeasureStart"), measure_clicked, f);
    obs_properties_add_button2(sync, "measure_apply", obs_module_text("SyncMeasureApply"), apply_clicked, f);
    obs_properties_add_text(sync, "sync_status", f ? sync_status_text(f).c_str() : "", OBS_TEXT_INFO);

    obs_properties_add_group(props, "sync_group_box", obs_module_text("SyncSection"), OBS_GROUP_NORMAL, sync);

    if (f)
    {
        obs_property_t* ex = obs_properties_add_button2(props, "preset_export", obs_module_text("PresetExport"),
                                                        preset_export_clicked, f);
        obs_property_set_long_description(ex, obs_module_text("PresetExportTip"));
        obs_property_t* im = obs_properties_add_button2(props, "preset_import", obs_module_text("PresetImport"),
                                                        preset_import_clicked, f);
        obs_property_set_long_description(im, obs_module_text("PresetImportTip"));
        obs_property_t* dg = obs_properties_add_button2(props, "diagnostics", obs_module_text("DiagExport"),
                                                        diagnostics_clicked, f);
        obs_property_set_long_description(dg, obs_module_text("DiagExportTip"));
    }
    obs_properties_add_button2(props, "refresh", obs_module_text("Refresh"), refresh_clicked, f);
    if (f)
    {
        obs_property_t* b = obs_properties_add_button2(
            props, "update_toggle", obs_module_text(updatecheck::enabled() ? "UpdateTurnOff" : "UpdateTurnOn"),
            update_toggle_clicked, f);
        obs_property_set_long_description(b, obs_module_text("UpdateToggleTip"));
    }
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

// obs_module_post_load から呼ぶ
void register_remote_requests()
{
    if (!remote::connect("MadoiTotemPole"))
        return;
    remote::addRequest("get_chains", remote_get_chains);
    remote::addRequest("set_preset", remote_set_preset);
    remote::addRequest("set_chain_enabled", remote_set_enabled);
    remote::addRequest("toggle_chain", remote_toggle);
}
