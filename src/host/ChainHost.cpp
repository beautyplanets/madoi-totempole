// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// ChainHost.cpp
#include "ChainHost.h"
#include "ChainWindow.h"
#include "CrashGuard.h"
#include "Diagnostics.h"
#include "HostLog.h"
#include "PluginCatalog.h"
#include "HostText.h"
#include "RenamedPlugins.h"
#include "TuneWindow.h"

namespace vst3host {

//==============================================================================
struct ChainHost::Slot
{
    juce::PluginDescription desc;
    std::unique_ptr<juce::AudioPluginInstance> instance; // 読み込み失敗時は nullptr
    juce::String loadError;           // 読み込めなかった理由(診断情報に載せる)
    juce::MemoryBlock pendingState;   // 最後に分かっている状態。instance が無いときは、これをそのまま保存する
    int crashId = -1;                 // 落ちたときの記録に使う番号(CrashGuard)
    bool stopped = false;             // 落ちたので読み込んでいない
    std::atomic<bool> crashed { false }; // 音声スレッドで落ちた。立ったら、もう instance には触らない
    TrappedFault fault;               // crashed を立てる前に書く
    std::atomic<bool> bypassed { false };
    int numChannels = 0;              // 作業バッファで使うチャンネル数 = max(メイン入力, 出力)
    int mainInChannels = 0;           // メイン入力のチャンネル数
    int sideChannels = 0;             // サイドチェーン入力のチャンネル数(無効なら 0)
    int outChannels = 0;
    LevelMeter inMeter, outMeter;
    LoadMeter loadMeter;

    // instance より後に宣言 → 先に破棄される(エディタはプラグイン本体より先に消す必要がある)
    std::unique_ptr<PluginEditorWindow> editor;
};

// 作った時点の音を入力、抜ける時点の音を出力としてメーターに渡す
struct ChainHost::MeterScope
{
    MeterScope(Slot& s, float* const* w, int numFrames, double rate, juce::uint32 nowMs) noexcept
        : slot(s), work(w), n(numFrames), sampleRate(rate), now(nowMs)
    {
        slot.inMeter.push(work, slot.mainInChannels, n, sampleRate, now);
    }
    ~MeterScope() { slot.outMeter.push(work, slot.outChannels, n, sampleRate, now); }

    Slot& slot;
    float* const* work;
    const int n;
    const double sampleRate;
    const juce::uint32 now;
};

// 作ってから抜けるまでにかかった時間を、プラグインの負荷として測る
struct ChainHost::LoadScope
{
    LoadScope(Slot& s, double seconds, juce::uint32 nowMs) noexcept
        : slot(s), length(seconds), now(nowMs), start(juce::Time::getHighResolutionTicks())
    {
    }
    ~LoadScope()
    {
        slot.loadMeter.push(juce::Time::highResolutionTicksToSeconds(juce::Time::getHighResolutionTicks() - start),
                            length, now);
    }

    Slot& slot;
    const double length;
    const juce::uint32 now;
    const juce::int64 start;
};

//==============================================================================
namespace {

// メインバスを OBS のチャンネル数(だめならステレオ)に合わせる。
// useSidechain のときは、2 本目の入力バス(サイドチェーン)をステレオ(だめならモノラル)で有効にする。
// それ以外の補助バスは無効
void configureBuses(juce::AudioPluginInstance& p, int obsChannels, bool useSidechain)
{
    p.disableNonMainBuses();
    struct EnableSidechain
    {
        juce::AudioPluginInstance& p;
        bool use;
        ~EnableSidechain()
        {
            if (!use || p.getBusCount(true) < 2)
                return;
            for (auto set : { juce::AudioChannelSet::stereo(), juce::AudioChannelSet::mono() })
            {
                auto layout = p.getBusesLayout();
                layout.inputBuses.getReference(1) = set;
                if (p.checkBusesLayoutSupported(layout) && p.setBusesLayout(layout))
                    return;
            }
        }
    } enableSidechain { p, useSidechain };

    auto tryLayout = [&p](const juce::AudioChannelSet& set) {
        auto layout = p.getBusesLayout();
        if (layout.inputBuses.size() > 0)
            layout.inputBuses.getReference(0) = set;
        if (layout.outputBuses.size() > 0)
            layout.outputBuses.getReference(0) = set;
        return p.checkBusesLayoutSupported(layout) && p.setBusesLayout(layout);
    };

    if (tryLayout(juce::AudioChannelSet::canonicalChannelSet(obsChannels)))
        return;
    if (obsChannels != 2)
        tryLayout(juce::AudioChannelSet::stereo());
    // どちらも駄目ならプラグインの既定のまま使う
}

} // namespace

//==============================================================================
ChainHost::ChainHost(double sr, int numObsChannels)
    : sampleRate(sr),
      obsChannels(juce::jlimit(1, maxChannels, numObsChannels)),
      chainId(crashguard::acquireChain())
{
    scratch.setSize(maxChannels, maxBlockSize);
    scratch.clear();
    sideScratch.setSize(maxChannels, maxBlockSize);
    sideScratch.clear();
    midi.ensureSize(256);
    loudness.prepare(sampleRate);
    activeChannels = obsChannels;
    chainSwitch.prepare(sampleRate, obsChannels, maxBlockSize);
    tailScratch.setSize(maxChannels, maxBlockSize);
    tailScratch.clear();
    chainTail.prepare(sampleRate);
}

ChainHost::~ChainHost()
{
    detached = true;
    window.reset();
    tuneWindow.reset();
    collectTail(true);
    for (auto& p : parked)
        for (auto& s : p.slots)
            destroySlot(std::move(s));
    parked.clear();
    detachCrashed();

    std::vector<std::unique_ptr<Slot>> old;
    {
        const juce::ScopedLock sl(processLock);
        old.swap(slots);
    }
    for (auto& s : old)
        destroySlot(std::move(s));
    crashguard::releaseChain(chainId);
}

//==============================================================================
// 音声スレッド
bool ChainHost::processSlot(Slot& slot, juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midiBuffer, int chain) noexcept
{
    struct Context
    {
        juce::AudioPluginInstance& instance;
        juce::AudioBuffer<float>& buffer;
        juce::MidiBuffer& midi;
    } context { *slot.instance, buffer, midiBuffer };

    const crashguard::ScopedCall mark(slot.crashId, crashguard::Op::process, chain);
    if (runTrapped([](void* p) {
            auto& c = *static_cast<Context*>(p);
            c.instance.processBlock(c.buffer, c.midi);
        }, &context, slot.fault))
        return true;
    slot.crashed.store(true, std::memory_order_release);
    return false;
}

void ChainHost::process(float* const* planes, int numChannels, int numFrames,
                        const float* const* side, int numSideChannels) noexcept
{
    juce::ScopedNoDenormals noDenormals;
    const int obsCh = juce::jmin(numChannels, maxChannels);
    const int sideCh = (side != nullptr) ? juce::jmin(numSideChannels, maxChannels) : 0;
    lastProcessTime.store(juce::Time::getMillisecondCounter(), std::memory_order_relaxed);

    for (int pos = 0; pos < numFrames; pos += maxBlockSize)
    {
        const int n = juce::jmin(maxBlockSize, numFrames - pos);
        float* block[maxChannels];
        const float* sideBlock[maxChannels];
        for (int c = 0; c < obsCh; ++c)
            block[c] = planes[c] + pos;
        for (int c = 0; c < sideCh; ++c)
            sideBlock[c] = side[c] + pos;

        const auto now = juce::Time::getMillisecondCounter();
        chainMeters.in.push(block, obsCh, n, sampleRate, now);
        chainSwitch.capture(block, obsCh, n);
        // 余韻(前のチェーンの音)を足し終えるまで、ロックを持っておく
        const juce::ScopedTryLock sl(processLock);
        const bool processed = sl.isLocked();
        const bool withTail = processed && chainTail.isActive();
        float* const* tail = tailScratch.getArrayOfWritePointers();
        double tailLoad = 0.0;
        if (processed)
        {
            // 出力タイミングの調整(同期グループ)用に、今のレイテンシを公開する。
            // プラグインがパラメータでレイテンシを変えることもあるので毎回数え直す(int を読むだけ)
            // 切り替えの途中で、まだ前のチェーンの音が出ている間は、そちらのレイテンシ
            const bool oldIsHeard = withTail && !chainTail.hasSwitched();
            reportedLatency.store(latencyOf(oldIsHeard ? tailSlots : slots), std::memory_order_relaxed);

            const float* const* sideIn = sideCh > 0 ? sideBlock : nullptr;
            const auto begin = juce::Time::getHighResolutionTicks();
            if (withTail) // 切り替えた直後
                chainTail.splitInput(block, tail, obsCh, n);
            processSlots(slots, activeChannels, block, obsCh, n, sideIn, sideCh);
            if (withTail)
            {
                processSlots(tailSlots, tailChannels, tail, obsCh, n, sideIn, sideCh);
                tailLoad = juce::Time::highResolutionTicksToSeconds(juce::Time::getHighResolutionTicks() - begin)
                           * sampleRate / n;
            }
        }

        // 元の音と加工後の音の音量差は、オン / オフに関わらず測り続ける(オフの間もプラグインは動いている)
        float* const* dry = chainSwitch.align(n, reportedLatency.load(std::memory_order_relaxed));
        if (processed)
        {
            loudness.pushBefore(dry, chainSwitch.getNumChannels(), n);
            loudness.pushAfter(block, chainSwitch.getNumChannels(), n);
        }
        if (withTail) // 前のチェーンの音は音量差の測定に入れない
            chainTail.addOutput(block, tail, obsCh, n, tailLoad);
        loudness.apply(dry, chainSwitch.getNumChannels(), n, matchActive.load(std::memory_order_relaxed));

        // オフのときに元の音へ差し替えるのは、ここだけ
        chainSwitch.mix(block, n);
        chainMeters.out.push(block, obsCh, n, sampleRate, now);
    }
}

void ChainHost::processSlots(const std::vector<std::unique_ptr<Slot>>& list, int workChannels,
                             float* const* planes, int obsCh, int numFrames,
                             const float* const* side, int sideIn) noexcept
{
    if (list.empty())
        return;

    const auto now = juce::Time::getMillisecondCounter();
    const int workCh = juce::jmax(workChannels, obsCh);
    float* const* work = scratch.getArrayOfWritePointers();
    float* const* sideWork = sideScratch.getArrayOfWritePointers();

    // OBS → 作業バッファ(モノラル入力はステレオ側へ複製、余りのチャンネルは無音)
    for (int c = 0; c < workCh; ++c)
    {
        if (c < obsCh)
            juce::FloatVectorOperations::copy(work[c], planes[c], numFrames);
        else if (obsCh == 1 && c == 1)
            juce::FloatVectorOperations::copy(work[c], planes[0], numFrames);
        else
            juce::FloatVectorOperations::clear(work[c], numFrames);
    }

    // 落ちたら、そのプラグインだけ止めて先へ進む(切り離しは collectCrashed で)。
    // 音が途中まで書き換わっているので、この回(最長約 21ms)は無音にする
    auto silence = [&] {
        for (int c = 0; c < workCh; ++c)
            juce::FloatVectorOperations::clear(work[c], numFrames);
    };

    for (auto& slot : list)
    {
        if (slot->instance == nullptr || slot->crashed.load(std::memory_order_relaxed))
            continue;
        // バイパス中も、通っている音をメーターに出す(入力と出力は同じ振れになる)
        const MeterScope meters(*slot, work, numFrames, sampleRate, now);
        if (slot->bypassed.load(std::memory_order_relaxed) || slot->instance->isSuspended())
            continue;

        const LoadScope load(*slot, numFrames / sampleRate, now);
        midi.clear();
        if (slot->sideChannels == 0)
        {
            // 作業バッファを参照するだけの AudioBuffer(確保は発生しない)
            juce::AudioBuffer<float> view(work, slot->numChannels, numFrames);
            if (!processSlot(*slot, view, midi, chainId))
                silence();
            continue;
        }

        // サイドチェーンあり: [メイン入力][サイドチェーン] の順に並べる(JUCE の約束)。
        // サイドチェーンは毎回コピーし直す(プラグインが書き換えても次のプラグインに影響しない)
        const int mainIn = slot->mainInChannels, sc = slot->sideChannels;
        for (int c = 0; c < sc; ++c)
        {
            if (sideIn > 0)
                juce::FloatVectorOperations::copy(sideWork[c], side[juce::jmin(c, sideIn - 1)], numFrames);
            else
                juce::FloatVectorOperations::clear(sideWork[c], numFrames);
        }
        const int total = juce::jmax(mainIn + sc, slot->outChannels);
        float* ptrs[maxChannels * 2];
        for (int c = 0; c < total; ++c)
            ptrs[c] = (c < mainIn) ? work[c] : (c < mainIn + sc ? sideWork[c - mainIn] : work[c]);
        juce::AudioBuffer<float> view(ptrs, total, numFrames);
        if (!processSlot(*slot, view, midi, chainId))
        {
            silence();
            continue;
        }
        // 出力がサイドチェーンの位置に重なった分(メイン入力より出力が多いとき)を作業バッファへ戻す
        for (int c = mainIn; c < slot->outChannels; ++c)
            if (ptrs[c] != work[c])
                juce::FloatVectorOperations::copy(work[c], ptrs[c], numFrames);
    }

    // 作業バッファ → OBS
    for (int c = 0; c < obsCh; ++c)
        juce::FloatVectorOperations::copy(planes[c], work[c], numFrames);
}

//==============================================================================
std::unique_ptr<ChainHost::Slot> ChainHost::createSlot(const juce::PluginDescription& desc,
                                                       const juce::MemoryBlock* state,
                                                       juce::String& errorMessage)
{
    auto slot = std::make_unique<Slot>();
    slot->desc = desc;
    // 読み込めなくても、保存されていた状態は捨てずに持っておく(再インストール後に復帰できる)
    if (state != nullptr)
        slot->pendingState = *state;

    if (!PluginCatalog::exists())
    {
        errorMessage = "plugin catalog is not initialised";
        return slot;
    }

    const auto known = PluginCatalog::get().getKnownList().getTypes();
    if (followRenamedPlugin(slot->desc, known) || followMovedPlugin(slot->desc, known))
        hostLog(desc.name + " -> " + slot->desc.name + "  (" + slot->desc.fileOrIdentifier + ")");

    if (crashguard::isStopped(slot->desc)) // 前に落ちたもの。読み込まない
    {
        errorMessage = text("ChainStopped");
        slot->stopped = true;
        return slot;
    }
    slot->crashId = crashguard::registerPlugin(slot->desc);
    const crashguard::ScopedCall mark(slot->crashId, crashguard::Op::load, chainId);

    auto instance = PluginCatalog::get().getFormatManager()
                        .createPluginInstance(slot->desc, sampleRate, maxBlockSize, errorMessage);

    if (instance == nullptr)
        return slot;
    crashguard::rememberModule(slot->crashId, *instance);

    if (state != nullptr && state->getSize() > 0)
        instance->setStateInformation(state->getData(), (int)state->getSize());

    {
        // desc は保存したとき(追加したときはスキャンしたとき)の内容なので、版と作者名は今のファイルのものに直す
        const auto now = instance->getPluginDescription();
        slot->desc.version = now.version;
        slot->desc.manufacturerName = now.manufacturerName;
    }
    slot->instance = std::move(instance);
    prepareSlot(*slot);
    if (slot->numChannels <= 0 || slot->numChannels > maxChannels)
    {
        errorMessage = text("ChainBadChannels", juce::String(slot->numChannels));
        slot->instance->releaseResources();
        slot->instance.reset();
        return slot;
    }
    return slot;
}

void ChainHost::prepareSlot(Slot& slot)
{
    auto& p = *slot.instance;
    configureBuses(p, obsChannels, sidechainEnabled);

    slot.mainInChannels = p.getBusCount(true) > 0 ? p.getChannelCountOfBus(true, 0) : 0;
    slot.outChannels = p.getTotalNumOutputChannels();
    slot.sideChannels = 0;
    if (sidechainEnabled && p.getBusCount(true) > 1)
        if (auto* bus = p.getBus(true, 1); bus != nullptr && bus->isEnabled())
            slot.sideChannels = juce::jmin(bus->getNumberOfChannels(), maxChannels);
    slot.numChannels = juce::jmax(slot.mainInChannels, slot.outChannels);

    p.setNonRealtime(false);
    p.prepareToPlay(sampleRate, maxBlockSize);
}

void ChainHost::setSidechainEnabled(bool enabled)
{
    if (sidechainEnabled == enabled)
        return;
    collectCrashed();
    sidechainEnabled = enabled;

    // 読み込み済みのプラグインを組み直す。サイドチェーン入力を持つものだけでよい
    for (size_t i = 0; i < slots.size(); ++i)
    {
        auto& s = *slots[i];
        if (s.instance == nullptr || s.instance->getBusCount(true) < 2)
            continue;
        const crashguard::ScopedCall mark(s.crashId, crashguard::Op::load, chainId);
        const juce::ScopedLock sl(processLock); // 組み直しの間、音声スレッドはこのチェーンを素通しにする
        s.instance->releaseResources();
        prepareSlot(s);
        recalcActiveChannels();
    }
    if (onListChanged)
        onListChanged();
}

void ChainHost::destroySlot(std::unique_ptr<Slot> slot)
{
    if (slot == nullptr)
        return;
    const crashguard::ScopedCall mark(slot->crashId, crashguard::Op::release, chainId);
    slot->editor.reset();
    if (slot->instance != nullptr)
        slot->instance->releaseResources();
    slot->instance.reset();
}

int ChainHost::countChannels(const std::vector<std::unique_ptr<Slot>>& list) const
{
    int ch = obsChannels;
    for (auto& s : list)
        ch = juce::jmax(ch, s->numChannels);
    return juce::jmin(ch, maxChannels);
}

void ChainHost::recalcActiveChannels()
{
    activeChannels = countChannels(slots);
    loudness.reset(); // プラグインが入れ替わったので測り直す
}

//==============================================================================
// 切り替え。前のチェーンは少しの間残して、余韻を鳴らす(ChainTail.h)
bool ChainHost::isAudioRunning() const noexcept
{
    const auto last = lastProcessTime.load(std::memory_order_relaxed);
    return last != 0 && juce::Time::getMillisecondCounter() - last < 500;
}

int ChainHost::latencyOf(const std::vector<std::unique_ptr<Slot>>& list) noexcept
{
    int latency = 0;
    for (auto& slot : list)
        if (slot->instance != nullptr && !slot->bypassed.load(std::memory_order_relaxed)
            && !slot->crashed.load(std::memory_order_relaxed))
            latency += slot->instance->getLatencySamples();
    return latency;
}

void ChainHost::finishTail()
{
    // 交代の途中なら、それが済むまで待つ(レイテンシ + 0.1 秒ほど)。余韻だけなら 20ms で消える
    chainTail.stop();
    for (int i = 0; i < 400 && chainTail.isActive() && isAudioRunning(); ++i)
        juce::Thread::sleep(5);
    collectTail(true);
}

void ChainHost::swapChain(std::vector<std::unique_ptr<Slot>> next, const juce::String& oldState)
{
    finishTail(); // 重ねて鳴らすのは直前のチェーンだけ

    // 音が流れていないときは余韻も無い(後で流れ始めたときに、古い余韻が出ないように残さない)
    const bool keepTail = isAudioRunning();
    {
        const juce::ScopedLock sl(processLock);
        slots.swap(next);
        recalcActiveChannels();
        if (keepTail)
        {
            tailSlots.swap(next);
            tailChannels = countChannels(tailSlots);
            chainTail.start(latencyOf(tailSlots), latencyOf(slots));
        }
    }
    if (keepTail)
    {
        tailState = oldState;
        tailTimer.startTimer(200);
    }
    else
        parkChain(std::move(next), oldState);
}

void ChainHost::parkChain(std::vector<std::unique_ptr<Slot>> list, const juce::String& state)
{
    bool complete = !list.empty();
    for (auto& s : list)
    {
        detachIfCrashed(*s);
        complete = complete && s->instance != nullptr; // 欠けているものは、次に読み込み直す(入れ直されているかもしれない)
    }
    if (complete)
    {
        parked.push_back({ state, std::move(list) });
        if (parked.size() <= maxParked)
            return;
        list = std::move(parked.front().slots);
        parked.erase(parked.begin());
    }
    for (auto& s : list)
        destroySlot(std::move(s));
}

bool ChainHost::takeParked(const juce::String& state, std::vector<std::unique_ptr<Slot>>& list)
{
    for (auto it = parked.begin(); it != parked.end(); ++it)
        if (it->state == state)
        {
            list = std::move(it->slots);
            parked.erase(it);
            for (auto& s : list)
            {
                // 前に鳴らした音の残りを消し、サイドチェーンの有無も今に合わせる
                const crashguard::ScopedCall mark(s->crashId, crashguard::Op::load, chainId);
                s->instance->releaseResources();
                prepareSlot(*s);
            }
            return true;
        }
    return false;
}

void ChainHost::collectTail(bool force)
{
    for (auto& s : tailSlots) // 余韻の間に落ちたもの
        detachIfCrashed(*s);
    if (!force && !chainTail.isDone() && isAudioRunning())
        return;

    tailTimer.stopTimer();
    std::vector<std::unique_ptr<Slot>> old;
    if (chainTail.isActive())
    {
        const juce::ScopedLock sl(processLock);
        chainTail.reset();
        old.swap(tailSlots);
    }
    else // 音声スレッドはもう触らないので、ロックは要らない(取ると、その間のブロックが素通しになる)
    {
        chainTail.reset();
        old.swap(tailSlots);
    }
    parkChain(std::move(old), tailState);
}

//==============================================================================
bool ChainHost::detachIfCrashed(Slot& s)
{
    if (!s.crashed.load(std::memory_order_acquire) || s.instance == nullptr)
        return false;
    // 落ちたプラグインは、ロックを持ったまま、メモリを壊したままかもしれない。片付けを頼むと固まる・また落ちる
    // おそれがあるので、二度と呼ばず、わざと残しておく(メモリは OBS を閉じると戻る)
    if (s.editor != nullptr)
    {
        s.editor->setVisible(false);
        s.editor.release();
    }
    {
        const juce::ScopedLock sl(processLock);
        s.instance.release();
        recalcActiveChannels();
    }
    s.stopped = true;
    crashguard::stoppedWhileRunning(s.desc, s.crashId, chainId, s.fault);
    return true;
}

bool ChainHost::detachCrashed()
{
    bool any = false;
    for (auto& s : slots)
        any = detachIfCrashed(*s) || any;
    return any;
}

void ChainHost::collectCrashed()
{
    if (detachCrashed())
        notifyChanged();
}

bool ChainHost::reloadStopped(int index, juce::String& errorMessage)
{
    collectCrashed();
    if (!juce::isPositiveAndBelow(index, (int)slots.size()) || !slots[(size_t)index]->stopped)
        return false;

    auto& old = *slots[(size_t)index];
    crashguard::allow(old.desc);
    auto slot = createSlot(old.desc, &old.pendingState, errorMessage);
    const bool ok = slot->instance != nullptr;
    slot->bypassed = old.bypassed.load();
    {
        const juce::ScopedLock sl(processLock);
        slots[(size_t)index].swap(slot);
        recalcActiveChannels();
    }
    notifyChanged();
    return ok;
}

void ChainHost::updateChainNames()
{
    juce::StringArray names;
    for (auto& s : slots)
        names.add(s->desc.name + (s->stopped ? " (stopped)" : s->bypassed.load() ? " (bypassed)" : ""));
    crashguard::describeChain(chainId, names.joinIntoString(" > "));
}

//==============================================================================
bool ChainHost::addPlugin(const juce::PluginDescription& desc, juce::String& errorMessage)
{
    crashguard::allow(desc); // 自分で選んで追加したのだから、前に落ちたものでも読み込む
    auto slot = createSlot(desc, nullptr, errorMessage);
    if (slot == nullptr || slot->instance == nullptr)
        return false;

    {
        const juce::ScopedLock sl(processLock);
        slots.push_back(std::move(slot));
        recalcActiveChannels();
    }
    notifyChanged();
    return true;
}

void ChainHost::removeSlot(int index)
{
    if (!juce::isPositiveAndBelow(index, (int)slots.size()))
        return;

    collectCrashed();
    slots[(size_t)index]->editor.reset();

    std::unique_ptr<Slot> removed;
    {
        const juce::ScopedLock sl(processLock);
        removed = std::move(slots[(size_t)index]);
        slots.erase(slots.begin() + index);
        recalcActiveChannels();
    }
    destroySlot(std::move(removed)); // ロックの外で破棄
    notifyChanged();
}

void ChainHost::moveSlot(int from, int to)
{
    const int n = (int)slots.size();
    if (!juce::isPositiveAndBelow(from, n) || !juce::isPositiveAndBelow(to, n) || from == to)
        return;

    {
        const juce::ScopedLock sl(processLock);
        auto item = std::move(slots[(size_t)from]);
        slots.erase(slots.begin() + from);
        slots.insert(slots.begin() + to, std::move(item));
    }
    notifyChanged();
}

void ChainHost::setBypassed(int index, bool shouldBypass)
{
    if (!juce::isPositiveAndBelow(index, (int)slots.size()))
        return;
    slots[(size_t)index]->bypassed = shouldBypass;
    loudness.reset();
    notifyChanged();
}

void ChainHost::setEnabledFromUi(bool shouldBeEnabled)
{
    setEnabled(shouldBeEnabled);
    if (!detached && enabledCallback)
        enabledCallback(shouldBeEnabled);
}

void ChainHost::openEditor(int index)
{
    if (!juce::isPositiveAndBelow(index, (int)slots.size()))
        return;

    collectCrashed();
    auto& s = *slots[(size_t)index];
    if (s.instance == nullptr)
        return;

    if (s.editor != nullptr)
    {
        s.editor->setVisible(true);
        s.editor->toFront(true);
        return;
    }

    const crashguard::ScopedCall mark(s.crashId, crashguard::Op::editor, chainId);
    juce::AudioProcessorEditor* ed = nullptr;
    if (s.instance->hasEditor())
        ed = s.instance->createEditorAndMakeActive();
    if (ed == nullptr)
        ed = new juce::GenericAudioProcessorEditor(*s.instance); // 専用 GUI が無いプラグイン用

    Slot* sp = &s;
    s.editor = std::make_unique<PluginEditorWindow>(s.desc.name, ed, [this, sp] {
        collectCrashed();
        {
            const crashguard::ScopedCall closing(sp->crashId, crashguard::Op::editor, chainId);
            sp->editor.reset();
        }
        notifyChanged(); // パラメータを触った可能性があるので状態を保存し直す
    });

    if (onListChanged)
        onListChanged();
}

//==============================================================================
ChainHost::SlotInfo ChainHost::getSlotInfo(int index) const
{
    SlotInfo info;
    if (!juce::isPositiveAndBelow(index, (int)slots.size()))
        return info;

    const auto& s = *slots[(size_t)index];
    info.name = s.desc.name;
    info.manufacturer = s.desc.manufacturerName;
    info.bypassed = s.bypassed.load();
    info.missing = (s.instance == nullptr);
    info.stopped = s.stopped;
    info.editorOpen = (s.editor != nullptr);
    info.latencySamples = (s.instance != nullptr) ? s.instance->getLatencySamples() : 0;
    info.sidechainChannels = s.sideChannels;
    return info;
}

int ChainHost::getTotalLatencySamples() const
{
    int total = 0;
    for (auto& s : slots)
        if (s->instance != nullptr && !s->bypassed.load())
            total += s->instance->getLatencySamples();
    return total;
}

juce::String ChainHost::describe() const
{
    if (slots.empty())
        return text("ChainNoPlugins");

    juce::StringArray lines;
    for (int i = 0; i < (int)slots.size(); ++i)
    {
        const auto info = getSlotInfo(i);
        juce::String line = juce::String(i + 1) + ". " + info.name;
        if (info.manufacturer.isNotEmpty())
            line << " (" << info.manufacturer << ")";
        if (info.stopped)
            line << " " << text("ChainStopped");
        else if (info.missing)
            line << " " << text("ChainMissing");
        else if (info.bypassed)
            line << " " << text("ChainBypassed");
        if (info.sidechainChannels > 0)
            line << " " << text("ChainSidechain");
        lines.add(line);
    }
    return lines.joinIntoString("\n");
}

juce::String ChainHost::describeForDiagnostics() const
{
    juce::String out;
    const auto known = PluginCatalog::exists() ? PluginCatalog::get().getAvailableTypes()
                                               : juce::Array<juce::PluginDescription>();
    for (int i = 0; i < (int)slots.size(); ++i)
    {
        const auto& s = *slots[(size_t)i];
        const auto info = getSlotInfo(i);
        out << juce::String(i + 1) << ". " << info.name;
        if (s.desc.version.isNotEmpty())
            out << " " << s.desc.version;
        if (info.manufacturer.isNotEmpty())
            out << " (" << info.manufacturer << ")";
        out << "\n";

        juce::StringArray state;
        state.add(text(info.stopped ? "DiagStopped" : info.missing ? "DiagNotLoaded" : info.bypassed ? "DiagBypassed" : "DiagRunning"));
        if (!info.missing)
        {
            state.add(text("DiagLatency", juce::String(info.latencySamples),
                           juce::String(info.latencySamples * 1000.0 / sampleRate, 1)));
            state.add(text("DiagChannels", juce::String(s.mainInChannels), juce::String(s.outChannels)));
            if (info.sidechainChannels > 0)
                state.add(text("DiagSidechainOn"));
            if (!info.bypassed)
                state.add(text("DiagLoad", juce::String(getSlotLoad(i) * 100.0f, 1)));
        }
        out << "   - " << state.joinIntoString(" / ") << "\n";
        out << "   - " << withoutPersonalInfo(s.desc.fileOrIdentifier) << " / ID "
            << juce::String::toHexString(s.desc.uniqueId) << "\n";
        if (!info.missing)
            continue;

        // 読み込めない理由の手がかり
        if (s.loadError.isNotEmpty())
            out << "   - " << text("DiagLoadError") << ": " << withoutPersonalInfo(s.loadError) << "\n";
        bool listed = false;
        for (auto& d : known)
            listed = listed || d.uniqueId == s.desc.uniqueId;
        const auto yesNo = [](bool b) { return text(b ? "DiagYes" : "DiagNo"); };
        out << "   - "
            << text("DiagMissingHints", yesNo(juce::File::createFileWithoutCheckingPath(s.desc.fileOrIdentifier).exists()),
                    yesNo(listed),
                    yesNo(PluginCatalog::exists()
                          && PluginCatalog::get().getScanGuard().isIgnored(s.desc.fileOrIdentifier)))
            << "\n";
    }
    float db = 0.0f;
    if (!slots.empty() && getLoudnessDifference(db))
        out << "\n" << text("DiagLoudness", (db >= 0.0f ? "+" : "") + juce::String(db, 1)) << "\n";
    return out.isEmpty() ? text("ChainNoPlugins") + "\n" : out;
}

//==============================================================================
// 保存形式:
// <OBS_VST3_CHAIN version="1">
//   <SLOT bypass="0" state="(MemoryBlock の base64)"><PLUGIN .../></SLOT>
//   ...
// </OBS_VST3_CHAIN>
juce::MemoryBlock ChainHost::stateOf(Slot& slot, int chain)
{
    if (slot.instance != nullptr && !slot.crashed.load(std::memory_order_acquire))
    {
        const crashguard::ScopedCall mark(slot.crashId, crashguard::Op::state, chain);
        juce::MemoryBlock mb;
        slot.instance->getStateInformation(mb);
        slot.pendingState = mb; // 落ちたときは、最後に取り出せたこの状態を保存する
    }
    return slot.pendingState;
}

juce::String ChainHost::saveState()
{
    juce::XmlElement root("OBS_VST3_CHAIN");
    root.setAttribute("version", 1);

    for (auto& s : slots)
    {
        auto* e = root.createNewChildElement("SLOT");
        e->setAttribute("bypass", s->bypassed.load());

        e->setAttribute("state", stateOf(*s, chainId).toBase64Encoding());

        if (auto d = s->desc.createXml())
            e->addChildElement(d.release());
    }

    const auto text = root.toString(juce::XmlElement::TextFormat().singleLine().withoutHeader());
    {
        const juce::ScopedLock sl(cacheLock);
        cachedState = text;
    }
    return text;
}

juce::String ChainHost::withoutPaths(const juce::String& xmlText)
{
    auto root = juce::parseXML(xmlText);
    if (root == nullptr)
        return {};
    for (auto* slot : root->getChildWithTagNameIterator("SLOT"))
        if (auto* pd = slot->getChildByName("PLUGIN"))
        {
            // 別の OS で書いたパスでも切れるように、区切りは両方見る
            const auto file = pd->getStringAttribute("file");
            pd->setAttribute("file", file.substring(file.lastIndexOfAnyOf("/\\:") + 1));
        }
    return root->toString(juce::XmlElement::TextFormat().singleLine().withoutHeader());
}

juce::String ChainHost::getCachedState() const
{
    const juce::ScopedLock sl(cacheLock);
    return cachedState;
}

void ChainHost::restoreState(const juce::String& xmlText, bool useSidechain)
{
    detachCrashed(); // 前のチェーンはこの後で片付ける。落ちたものは、その前に切り離しておく
    finishTail();    // 続けて切り替えたとき。戻る先が、まだ余韻を鳴らしているチェーンかもしれない
    const auto oldState = saveState();
    {
        const juce::ScopedLock sl(cacheLock);
        cachedState = xmlText;
    }

    // 先に新しいチェーンを全部読み込む。その間、音声スレッドは今のチェーンで処理を続ける
    // (先に空にすると、読み込みが終わるまで加工なしの音が流れてしまう)
    sidechainEnabled = useSidechain; // createSlot が見る
    std::vector<std::unique_ptr<Slot>> loaded;
    if (xmlText.trim().isNotEmpty() && !takeParked(xmlText, loaded))
    {
        auto root = juce::parseXML(xmlText);
        if (root == nullptr || !root->hasTagName("OBS_VST3_CHAIN"))
        {
            DBG("MadoiTotemPole: invalid chain state");
        }
        else
        {
            // 読み込みの途中で落ちたときにも、並びが記録に残るようにする
            juce::StringArray names;
            for (auto* e : root->getChildWithTagNameIterator("SLOT"))
                if (auto* pd = e->getChildByName("PLUGIN"))
                    names.add(pd->getStringAttribute("name"));
            crashguard::describeChain(chainId, names.joinIntoString(" > "));

            for (auto* e : root->getChildWithTagNameIterator("SLOT"))
            {
                auto* pd = e->getChildByName("PLUGIN");
                if (pd == nullptr)
                    continue;

                juce::PluginDescription desc;
                if (!desc.loadFromXml(*pd))
                    continue;

                juce::MemoryBlock mb;
                mb.fromBase64Encoding(e->getStringAttribute("state"));

                juce::String err;
                auto slot = createSlot(desc, &mb, err);
                if (slot == nullptr)
                    continue;
                if (slot->instance == nullptr)
                {
                    slot->loadError = err;
                    DBG("MadoiTotemPole: failed to load " << desc.name << ": " << err);
                }

                slot->bypassed = e->getBoolAttribute("bypass", false);
                loaded.push_back(std::move(slot));
            }
        }
    }

    // エディタは、プラグインを使い終わる前に閉じる
    for (auto& s : slots)
        s->editor.reset();

    swapChain(std::move(loaded), oldState);
    updateChainNames();

    if (onListChanged)
        onListChanged();
}

//==============================================================================
ChainHost::Levels ChainHost::getSlotLevels(int index) const
{
    if (!juce::isPositiveAndBelow(index, (int)slots.size()))
        return {};
    const auto now = juce::Time::getMillisecondCounter();
    const auto& s = *slots[(size_t)index];
    return { s.inMeter.read(now), s.outMeter.read(now) };
}

float ChainHost::getSlotLoad(int index) const
{
    if (!juce::isPositiveAndBelow(index, (int)slots.size()))
        return 0.0f;
    const auto& s = *slots[(size_t)index];
    return s.bypassed.load() ? 0.0f : s.loadMeter.read(juce::Time::getMillisecondCounter());
}

ChainHost::Levels ChainHost::getChainLevels() const
{
    const auto now = juce::Time::getMillisecondCounter();
    return { chainMeters.in.read(now), chainMeters.out.read(now) };
}

void ChainHost::setLoudnessMatch(bool on)
{
    matchWanted = on;
    matchActive = matchWanted && tuneShowing;
}

void ChainHost::setTuneWindowShowing(bool showing)
{
    tuneShowing = showing;
    matchActive = matchWanted && tuneShowing;
}

void ChainHost::showTuneWindow(const juce::String& title)
{
    if (tuneWindow == nullptr)
        tuneWindow = std::make_unique<TuneWindow>(*this, title);
    else
        tuneWindow->setName(title);

    tuneWindow->setVisible(true);
    tuneWindow->toFront(true);
}

void ChainHost::showWindow(const juce::String& title)
{
    if (window == nullptr)
        window = std::make_unique<ChainWindow>(*this, title);
    else
        window->setName(title);

    window->setVisible(true);
    window->toFront(true);
}

void ChainHost::notifyChanged()
{
    updateChainNames();
    saveState(); // キャッシュ更新

    if (onListChanged)
        onListChanged();

    if (!detached && changedCallback)
        changedCallback();
}

} // namespace vst3host
