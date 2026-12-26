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

#include "ChainSwitch.h"
#include "ChainTail.h"
#include "JuceIncludes.h"

#include <atomic>
#include <functional>
#include <memory>
#include <vector>

namespace vst3host {

class ChainWindow;
class PluginEditorWindow;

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
        bool editorOpen = false;
        int latencySamples = 0;
        int sidechainChannels = 0; // サイドチェーン入力を使っていればそのチャンネル数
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

    void showWindow(const juce::String& title);
    juce::String describe() const;

    void setChangedCallback(std::function<void()> cb) { changedCallback = std::move(cb); }

    // フィルタ破棄が決まったら呼ぶ(以後コールバックを呼ばない)。任意スレッド可
    void detach() noexcept { detached = true; }

    // UI(ChainWindow)がリスト更新を受け取るためのフック
    std::function<void()> onListChanged;

private:
    struct Slot;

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
    void swapChain(std::vector<std::unique_ptr<Slot>> next); // 前のチェーンは、余韻が終わってから破棄する
    void collectTail(bool force);  // 余韻が終わっていたら(force なら終わっていなくても)前のチェーンを破棄する
    void prepareSlot(Slot& slot);  // バスの構成を決めて prepareToPlay(processLock の外で、音声に使う前に)
    void notifyChanged();

    const double sampleRate;
    const int obsChannels;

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
    juce::AudioBuffer<float> tailScratch;       // 前のチェーンの入力と出力
    ChainTail chainTail;
    juce::TimedCallback tailTimer { [this] { collectTail(false); } };
    std::atomic<juce::uint32> lastProcessTime { 0 };

    mutable juce::CriticalSection cacheLock;
    juce::String cachedState;

    std::function<void()> changedCallback;
    std::function<void(bool)> enabledCallback;
    std::atomic<bool> detached { false };
    std::atomic<int> reportedLatency { 0 };   // process() が毎ブロック更新する

    std::unique_ptr<ChainWindow> window;

    JUCE_DECLARE_NON_COPYABLE(ChainHost)
};

} // namespace vst3host
