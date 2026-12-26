// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// HostCore.cpp
// HostApi.h の実装(JUCE側)。JUCE の初期化・終了と、チェーンの安全な破棄を担当する。
#include "HostApi.h"
#include "HostLog.h"
#include "ChainHost.h"
#include "PluginCatalog.h"

#include <mutex>
#include <vector>

// WinModule.cpp(windows.h を使う唯一のファイル)
void* vst3host_getThisModuleHandle();

namespace vst3host {

namespace {

bool g_initialised = false;

std::mutex g_logMutex;
std::function<void(const std::string&)> g_logFunction;

// 音声以外のスレッド(OBS の破棄タスク用スレッドなど)で破棄されたチェーンを一時的に置いておき、
// メッセージスレッドで解放する。VST3 プラグインはメッセージスレッドで破棄するのが安全なため。
std::mutex g_graveyardMutex;
std::vector<std::shared_ptr<ChainHost>> g_graveyard;

void flushGraveyard()
{
    std::vector<std::shared_ptr<ChainHost>> local;
    {
        std::lock_guard<std::mutex> lock(g_graveyardMutex);
        local.swap(g_graveyard);
    }
    local.clear(); // ここで ~ChainHost が走る
}

// 旧名(obs-vst3-host)のときの設定を引き継ぐ。新しいフォルダに設定がまだ無いときだけ写し、元のファイルは残す
void importOldConfig(const juce::File& dir)
{
    if (dir.getChildFile("scanner.settings").existsAsFile() || dir.getChildFile("known-plugins.xml").existsAsFile())
        return;
    const auto oldDir = dir.getSiblingFile("obs-vst3-host");
    if (!oldDir.isDirectory())
        return;

    dir.createDirectory();
    int copied = 0;
    for (auto* name : { "scanner.settings", "known-plugins.xml", "ignore-list.txt", "scan-cache.txt" })
    {
        const auto from = oldDir.getChildFile(name);
        if (from.existsAsFile() && from.copyFileTo(dir.getChildFile(name)))
            ++copied;
    }
    hostLog("settings imported from " + oldDir.getFullPathName() + " (" + juce::String(copied) + " files)");
}

} // namespace

//==============================================================================
void setLogFunction(std::function<void(const std::string&)> fn)
{
    std::lock_guard<std::mutex> lock(g_logMutex);
    g_logFunction = std::move(fn);
}

void hostLog(const juce::String& message)
{
    std::lock_guard<std::mutex> lock(g_logMutex);
    if (g_logFunction)
        g_logFunction(message.toStdString());
}

bool initialise(const std::string& configDirUtf8)
{
    if (g_initialised)
        return true;

    // DLL 内で JUCE を使うので、ウィンドウクラス登録などに使うモジュールハンドルを自分の DLL にする
   #if JUCE_WINDOWS
    juce::Process::setCurrentModuleInstanceHandle(vst3host_getThisModuleHandle());
   #endif

    juce::initialiseJuce_GUI();
    // obs_module_load は OBS の UI(Qt)スレッドから呼ばれる。
    // Qt のイベントループが Win32 メッセージも配送するので、JUCE のメッセージ処理もこのスレッドで回る。
    juce::MessageManager::getInstance()->setCurrentThreadAsMessageThread();

    const juce::File configDir(juce::String::fromUTF8(configDirUtf8.c_str()));
    importOldConfig(configDir);
    PluginCatalog::create(configDir);

    g_initialised = true;
    return true;
}

void shutdown()
{
    if (!g_initialised)
        return;

    flushGraveyard();
    PluginCatalog::destroy();
    juce::shutdownJuce_GUI();
    g_initialised = false;
    setLogFunction(nullptr);
}

bool isMessageThread()
{
    auto* mm = juce::MessageManager::getInstanceWithoutCreating();
    return mm != nullptr && mm->isThisTheMessageThread();
}

void runOnMessageThread(std::function<void()> fn)
{
    if (!fn)
        return;

    if (isMessageThread())
    {
        fn();
        return;
    }

    if (juce::MessageManager::getInstanceWithoutCreating() != nullptr)
        juce::MessageManager::callAsync(std::move(fn));
}

void showPluginScanner()
{
    if (PluginCatalog::exists())
        PluginCatalog::get().showScanner();
}

//==============================================================================
std::shared_ptr<ChainHost> createChain(double sampleRate, int numChannels)
{
    return std::make_shared<ChainHost>(sampleRate, numChannels);
}

void releaseChain(std::shared_ptr<ChainHost> chain)
{
    if (chain == nullptr)
        return;

    chain->detach();

    if (isMessageThread())
    {
        chain.reset();
        return;
    }

    {
        std::lock_guard<std::mutex> lock(g_graveyardMutex);
        g_graveyard.push_back(std::move(chain));
    }

    // 投げられなかった場合(終了処理中など)は shutdown() でまとめて解放される
    if (juce::MessageManager::getInstanceWithoutCreating() != nullptr)
        juce::MessageManager::callAsync([] { flushGraveyard(); });
}

void processChain(ChainHost& chain, float* const* planes, int numChannels, int numFrames,
                  const float* const* side, int numSideChannels)
{
    chain.process(planes, numChannels, numFrames, side, numSideChannels);
}

void setChainSidechain(ChainHost& chain, bool enabled)
{
    chain.setSidechainEnabled(enabled);
}

int chainLatencySamples(ChainHost& chain)
{
    return chain.getReportedLatencySamples();
}

std::string saveChain(ChainHost& chain)
{
    return chain.saveState().toStdString();
}

std::string cachedChainState(ChainHost& chain)
{
    return chain.getCachedState().toStdString();
}

std::string chainStateWithoutPaths(const std::string& stateUtf8)
{
    return ChainHost::withoutPaths(juce::String::fromUTF8(stateUtf8.c_str())).toStdString();
}

void restoreChain(ChainHost& chain, const std::string& stateUtf8, bool sidechain)
{
    chain.restoreState(juce::String::fromUTF8(stateUtf8.c_str()), sidechain);
}

void showChainWindow(ChainHost& chain, const std::string& titleUtf8)
{
    chain.showWindow(juce::String::fromUTF8(titleUtf8.c_str()));
}

std::string describeChain(ChainHost& chain)
{
    return chain.describe().toStdString();
}

void setChainChangedCallback(ChainHost& chain, std::function<void()> cb)
{
    chain.setChangedCallback(std::move(cb));
}

} // namespace vst3host
