// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// ChainHost.h
// VST3 プラグインを直列につないで処理するホスト本体(フィルタ1個につき1つ)。
//
// スレッドの約束:
//   - process() は OBS の音声スレッドから呼ばれる
//   - それ以外(追加・削除・状態の保存/復元・UI)はすべて JUCE のメッセージスレッド
//     (= OBS の UI スレッド)で行う
//   - スロット配列の書き換えは processLock を取って行い、音声スレッドは TryLock で読む。
//     ロックが取れなかったブロックは素通し(無加工)になる。
#pragma once

#include "HostApi.h"
#include "ChainSwitch.h"
#include "ChainTail.h"
#include "JuceIncludes.h"
#include "LevelMeter.h"

#include <atomic>
#include <functional>
#include <memory>
#include <vector>

namespace vst3host {

class ChainWindow;
class PluginEditorWindow;
class TuneWindow;

class ChainHost
{
public:
    // OBS からは 1 回に 1024 フレーム前後で届くが、デバイスによってはもっと長いこともある。
    // これを超えるブロックは分割して処理する。
    static constexpr int maxBlockSize = 1024;
    // 1 プラグインあたりの最大チャンネル数(OBS 側は最大 8ch)
    static constexpr int maxChannels = 16;

    struct SlotInfo
    {
        juce::String name;
        juce::String manufacturer;
        bool bypassed = false;
        bool missing = false;   // 読み込めなかった(アンインストール等)。状態だけ保持している
        bool stopped = false;   // 落ちたので止めてある(missing も true になる)
        bool editorOpen = false;
        int latencySamples = 0;
        int sidechainChannels = 0; // サイドチェーン入力を使っていればそのチャンネル数
    };

    struct Levels
    {
        LevelMeter::Reading in, out;
    };

    ChainHost(double sampleRate, int numObsChannels);
    ~ChainHost();

    // ---- 音声スレッド ----
    // side: サイドチェーンの音(なければ nullptr)。サイドチェーン入力を有効にしたプラグインに渡す
    void process(float* const* planes, int numChannels, int numFrames,
                 const float* const* side = nullptr, int numSideChannels = 0) noexcept;

    // ---- チェーン全体のオン / オフ(任意スレッド) ----
    // オフの間もプラグインは動き続け、出力だけが元の音になる(ChainSwitch.h)
    void setEnabled(bool shouldBeEnabled) noexcept { chainSwitch.setOn(shouldBeEnabled); }
    bool isEnabled() const noexcept { return chainSwitch.isOn(); }

    // ---- メッセージスレッド ----
    // 画面からオン / オフを切り替えるときはこちら(OBS の設定にも書き込まれる)
    void setEnabledFromUi(bool shouldBeEnabled);
    void setEnabledCallback(std::function<void(bool)> cb) { enabledCallback = std::move(cb); }

    bool addPlugin(const juce::PluginDescription& desc, juce::String& errorMessage);
    void removeSlot(int index);
    void moveSlot(int from, int to);
    void setBypassed(int index, bool shouldBypass);
    void openEditor(int index);
    // 落ちて止めたプラグインを、もう一度読み込む。元の設定に戻る
    bool reloadStopped(int index, juce::String& errorMessage);
    // 音声スレッドで落ちたプラグインがあれば、チェーンから切り離す。定期的に呼ぶ
    void collectCrashed();

    // サイドチェーン入力を持つプラグインの、その入力を有効 / 無効にする(読み込み済みのものも組み直す)
    void setSidechainEnabled(bool enabled);
    bool isSidechainEnabled() const noexcept { return sidechainEnabled; }

    int getNumSlots() const noexcept { return (int)slots.size(); }
    SlotInfo getSlotInfo(int index) const;
    int getTotalLatencySamples() const;
    // 音声スレッドが最後に処理したときの合計レイテンシ(バイパス中を除く)。任意スレッド可
    int getReportedLatencySamples() const noexcept { return reportedLatency.load(std::memory_order_relaxed); }
    double getSampleRate() const noexcept { return sampleRate; }

    juce::String saveState();
    juce::String getCachedState() const;
    // saveState の文字列から、プラグインの置き場所を消してファイル名だけにする(書き出し用)
    static juce::String withoutPaths(const juce::String& xmlText);
    void restoreState(const juce::String& xmlText, bool useSidechain);

    // ---- 調整ウィンドウ ----
    Levels getSlotLevels(int index) const;
    Levels getChainLevels() const; // チェーン全体の入口と出口(出力タイミングのディレイの手前)
    // 処理時間の割合(1.0 = 音の長さと同じ)。バイパス中や音が止まっているときは 0
    float getSlotLoad(int index) const;
    // 加工後 - 加工前の音量(dB)。まだ測れていなければ false
    bool getLoudnessDifference(float& db) const noexcept { return loudness.read(db); }
    // チェーンがオフのとき、元の音を加工後の音量にそろえる。調整ウィンドウを出している間だけ効く。保存はしない
    void setLoudnessMatch(bool on);
    bool isLoudnessMatchOn() const noexcept { return matchWanted; }
    void setTuneWindowShowing(bool showing);
    void setTuneControls(TuneControls controls) { tuneControls = std::move(controls); }
    const TuneControls& getTuneControls() const noexcept { return tuneControls; }
    void showTuneWindow(const juce::String& title);

    void showWindow(const juce::String& title);
    juce::String describe() const;
    juce::String describeForDiagnostics() const; // 診断情報に載せる、プラグインごとの詳しい一覧

    void setChangedCallback(std::function<void()> cb) { changedCallback = std::move(cb); }

    // フィルタ破棄が決まったら呼ぶ(以後コールバックを呼ばない)。任意スレッド可
    void detach() noexcept { detached = true; }

    // UI(ChainWindow)がリスト更新を受け取るためのフック
    std::function<void()> onListChanged;

private:
    struct Slot;
    struct MeterScope;
    struct LoadScope;

    // list のプラグインを順にかける。numFrames は maxBlockSize 以下。processLock を取った状態で呼ぶ。
    // workChannels は list に要る作業バッファのチャンネル数(countChannels)
    void processSlots(const std::vector<std::unique_ptr<Slot>>& list, int workChannels,
                      float* const* planes, int numChannels, int numFrames,
                      const float* const* side, int numSideChannels) noexcept;

    std::unique_ptr<Slot> createSlot(const juce::PluginDescription& desc,
                                     const juce::MemoryBlock* state,
                                     juce::String& errorMessage);
    void destroySlot(std::unique_ptr<Slot> slot);
    int countChannels(const std::vector<std::unique_ptr<Slot>>& list) const;
    void recalcActiveChannels();   // processLock を取った状態で呼ぶ
    bool isAudioRunning() const noexcept;
    static int latencyOf(const std::vector<std::unique_ptr<Slot>>& list) noexcept;
    // 今のチェーンを next と替える。前のチェーンは、余韻が終わってから parkChain へ。
    // oldState は前のチェーンの状態(saveState の文字列)
    void swapChain(std::vector<std::unique_ptr<Slot>> next, const juce::String& oldState);
    void finishTail();             // 余韻を早めに終わらせて片付ける
    void collectTail(bool force);  // 余韻が終わっていたら(force なら終わっていなくても)前のチェーンを片付ける
    void parkChain(std::vector<std::unique_ptr<Slot>> list, const juce::String& state);
    bool takeParked(const juce::String& state, std::vector<std::unique_ptr<Slot>>& list);
    void prepareSlot(Slot& slot);  // バスの構成を決めて prepareToPlay(processLock の外で、音声に使う前に)
    void notifyChanged();
    // 音声スレッド。スロット 1 つの音の処理。中で落ちたら受け止めて crashed を立て、false を返す(buffer の中身は当てにならない)。
    // instance があり、crashed が立っていないものだけに使う
    static bool processSlot(Slot& slot, juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiBuffer, int chainId) noexcept;
    // メッセージスレッド。落ちていれば instance を切り離して true。スロットを破棄する前にも必ず通す
    bool detachIfCrashed(Slot& slot);
    bool detachCrashed();          // slots 全部に対して。切り離したものがあれば true
    static juce::MemoryBlock stateOf(Slot& slot, int chainId);
    void updateChainNames();       // 落ちたときの記録に残す、今の並び

    const double sampleRate;
    const int obsChannels;
    const int chainId;                           // 落ちたときの記録に使う番号(CrashGuard)

    juce::CriticalSection processLock;
    std::vector<std::unique_ptr<Slot>> slots;   // 書き換えはメッセージスレッドのみ(processLock 内)
    int activeChannels = 0;                      // processLock 内で更新
    bool sidechainEnabled = false;               // メッセージスレッドのみ

    // 音声スレッド用の作業領域(事前確保。音声スレッドではメモリ確保しない)
    juce::AudioBuffer<float> scratch;
    juce::AudioBuffer<float> sideScratch;       // サイドチェーンの作業領域
    juce::MidiBuffer midi;
    ChainSwitch chainSwitch;

    // 切り替える前のチェーン(ChainTail.h)。音声スレッドが触るのは chainTail.isActive() の間だけ
    std::vector<std::unique_ptr<Slot>> tailSlots;
    int tailChannels = 0;
    juce::String tailState;
    juce::AudioBuffer<float> tailScratch;       // 前のチェーンの入力と出力
    ChainTail chainTail;
    juce::TimedCallback tailTimer { [this] { collectTail(false); } };
    std::atomic<juce::uint32> lastProcessTime { 0 };

    // 切り替えで離れたチェーン。戻ったときに読み込み直さなくて済むように、止めて取っておく(古い順。メッセージスレッドのみ)
    struct Parked
    {
        juce::String state;
        std::vector<std::unique_ptr<Slot>> slots;
    };
    static constexpr size_t maxParked = 7; // プリセットは 8 つなので、今のもの以外の全部
    std::vector<Parked> parked;

    mutable juce::CriticalSection cacheLock;
    juce::String cachedState;

    std::function<void()> changedCallback;
    std::function<void(bool)> enabledCallback;
    std::atomic<bool> detached { false };
    std::atomic<int> reportedLatency { 0 };   // process() が毎ブロック更新する

    struct MeterPoint { LevelMeter in, out; };
    MeterPoint chainMeters;
    LoudnessMatch loudness;
    bool matchWanted = false, tuneShowing = false; // メッセージスレッドのみ
    std::atomic<bool> matchActive { false };       // matchWanted かつ tuneShowing
    TuneControls tuneControls;                     // 作った直後に決まり、以後は変わらない

    std::unique_ptr<ChainWindow> window;
    std::unique_ptr<TuneWindow> tuneWindow;

    JUCE_DECLARE_NON_COPYABLE(ChainHost)
};

} // namespace vst3host
