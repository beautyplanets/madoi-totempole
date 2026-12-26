// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// HostCore.cpp
// HostApi.h の実装(JUCE側)。JUCE の初期化・終了と、チェーンの安全な破棄を担当する。
#include "HostApi.h"
#include "Diagnostics.h"
#include "HostLog.h"
#include "HostText.h"
#include "ChainHost.h"
#include "MissingPlugins.h"
#include "CrashGuard.h"
#include "PluginCatalog.h"

#include <algorithm>
#include <mutex>
#include <vector>

// WinModule.cpp(windows.h を使う唯一のファイル)
void* vst3host_getThisModuleHandle();

namespace vst3host {

namespace {

bool g_initialised = false;

std::mutex g_logMutex;
std::function<void(const std::string&)> g_logFunction;
std::function<std::string(const char*)> g_textFunction; // initialise の後は変えない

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

// 動いているチェーン(落ちたプラグインを見て回るため)
std::mutex g_chainsMutex;
std::vector<std::weak_ptr<ChainHost>> g_chains;

// 0.5 秒ごとに、落ちたプラグインをチェーンから切り離す。起動してしばらくしたら、前回落ちて止めたものを画面で知らせる
class CrashWatch : private juce::Timer
{
public:
    CrashWatch() { startTimer(500); }

private:
    void timerCallback() override
    {
        std::vector<std::shared_ptr<ChainHost>> chains;
        {
            std::lock_guard<std::mutex> lock(g_chainsMutex);
            g_chains.erase(std::remove_if(g_chains.begin(), g_chains.end(), [](auto& w) { return w.expired(); }),
                           g_chains.end());
            for (auto& w : g_chains)
                if (auto c = w.lock())
                    chains.push_back(std::move(c));
        }
        for (auto& c : chains)
            c->collectCrashed();

        // 知らせるのは起動時だけ。配信中に落ちたときは、画面に映り込まないように窓を出さない
        if (ticks < announceTick && ++ticks == announceTick)
            if (const auto names = crashguard::takeUnannounced(); !names.isEmpty())
                juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, text("CrashNoticeTitle"),
                                                       text("CrashNotice", names.joinIntoString("\n")));
    }

    static constexpr int announceTick = 6; // 約 3 秒後
    int ticks = 0;
};
std::unique_ptr<CrashWatch> g_crashWatch;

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

// JUCE の部品(一覧の見出し、スキャンの進み具合、確認画面のボタンなど)が出す英語を、言語設定に合わせて置き換える
void translateJuceTexts()
{
    static const struct { const char* english; const char* key; } table[] = {
        { "Name", "JuceName" },
        { "Format", "JuceFormat" },
        { "Category", "JuceCategory" },
        { "Manufacturer", "JuceManufacturer" },
        { "Description", "JuceDescription" },
        { "Deactivated after failing to initialise correctly", "JuceDeactivated" },
        { "Clear list", "JuceClearList" },
        { "Remove all XFMTX plug-ins", "JuceRemoveAllXFMTXPlugIns" },
        { "Remove selected plug-in from list", "JuceRemoveSelectedPlugInFromList" },
        { "Remove any plug-ins whose files no longer exist", "JuceRemoveMissing" },
        { "Show folder containing selected plug-in", "JuceShowFolderContainingSelectedPlugIn" },
        { "Scan for new or updated XFMTX plug-ins", "JuceScanForNewOrUpdatedXFMTXPlugIns" },
        { "Remove plug-in from list", "JuceRemovePlugInFromList" },
        { "Show folder containing plug-in", "JuceShowFolderContainingPlugIn" },
        { "Select folders to scan...", "JuceSelectFoldersToScan" },
        { "Scan", "JuceScan" },
        { "Cancel", "JuceCancel" },
        { "OK", "JuceOK" },
        { "Yes", "JuceYes" },
        { "No", "JuceNo" },
        { "Plugin Scanning", "JuceScanWarnTitle" },
        { "If you choose to scan folders that contain non-plugin files, then scanning may take a long time, "
          "and can cause crashes when attempting to load unsuitable files.", "JuceScanWarn" },
        { "Are you sure you want to scan the folder \"XYZ\"?", "JuceScanWarnAsk" },
        { "Scanning for plug-ins...", "JuceScanningForPlugIns" },
        { "Searching for all possible plug-in files...", "JuceSearchingForAllPossiblePlugInFiles" },
        { "Testing", "JuceTesting" },
        { "Scan complete", "JuceScanComplete" },
        { "The following files encountered fatal errors during validation", "JuceScanCrashed" },
        { "The following files appeared to be plugin files, but failed to load correctly", "JuceScanFailed" },
        { "Unable to load XXX plug-in file", "JuceUnableToLoadXXXPlugInFile" },
        { "Auto-size this column", "JuceAutoSizeColumn" },
        { "Auto-size all columns", "JuceAutoSizeAll" },
        { "No compatible plug-in format exists for this plug-in", "JuceNoFormat" },
        { "Couldn't find format for the provided description", "JuceFormatNotFound" },
        { "Cut", "JuceCut" },
        { "Copy", "JuceCopy" },
        { "Paste", "JucePaste" },
        { "Delete", "JuceDelete" },
        { "Select All", "JuceSelectAll" },
        { "Undo", "JuceUndo" },
        { "Redo", "JuceRedo" },
    };
    // LocalisedStrings の書式("英語" = "訳")に合わせて " を \" にする
    auto quoted = [](const juce::String& s) { return "\"" + s.replace("\"", "\\\"") + "\""; };
    juce::String mappings;
    for (auto& t : table)
        mappings << quoted(t.english) << " = " << quoted(text(t.key)) << "\n";
    juce::LocalisedStrings::setCurrentMappings(new juce::LocalisedStrings(mappings, false));
}

} // namespace

//==============================================================================
void setLogFunction(std::function<void(const std::string&)> fn)
{
    std::lock_guard<std::mutex> lock(g_logMutex);
    g_logFunction = std::move(fn);
}

void setTextFunction(std::function<std::string(const char*)> fn)
{
    g_textFunction = std::move(fn);
}

juce::String text(const char* key, const juce::String& arg1, const juce::String& arg2, const juce::String& arg3)
{
    const juce::String s = g_textFunction ? juce::String::fromUTF8(g_textFunction(key).c_str()) : juce::String(key);
    // 引数(プラグイン名など)の中の {2} などを置き換えないよう、前から 1 回だけ見る
    juce::String out;
    for (int i = 0; i < s.length();)
    {
        const auto n = s[i + 1];
        if (s[i] == '{' && n >= '1' && n <= '3' && s[i + 2] == '}')
        {
            out << (n == '1' ? arg1 : n == '2' ? arg2 : arg3);
            i += 3;
        }
        else
            out << juce::String::charToString(s[i++]);
    }
    return out;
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

    translateJuceTexts();

    const juce::File configDir(juce::String::fromUTF8(configDirUtf8.c_str()));
    importOldConfig(configDir);
    PluginCatalog::create(configDir);
    crashguard::start(configDir);
    g_crashWatch = std::make_unique<CrashWatch>();

    g_initialised = true;
    return true;
}

void shutdown()
{
    if (!g_initialised)
        return;

    g_crashWatch.reset();
    flushGraveyard();
    PluginCatalog::destroy();
    crashguard::stop();
    juce::LocalisedStrings::setCurrentMappings(nullptr);
    juce::shutdownJuce_GUI();
    g_initialised = false;
    setLogFunction(nullptr);
    setTextFunction(nullptr);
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
    auto chain = std::make_shared<ChainHost>(sampleRate, numChannels);
    std::lock_guard<std::mutex> lock(g_chainsMutex);
    g_chains.push_back(chain);
    return chain;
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

void setChainEnabled(ChainHost& chain, bool enabled)
{
    chain.setEnabled(enabled);
}

bool isChainEnabled(ChainHost& chain)
{
    return chain.isEnabled();
}

void setChainEnabledCallback(ChainHost& chain, std::function<void(bool)> cb)
{
    chain.setEnabledCallback(std::move(cb));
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

bool isChainState(const std::string& stateUtf8)
{
    const auto root = juce::parseXML(juce::String::fromUTF8(stateUtf8.c_str()));
    return root != nullptr && root->hasTagName("OBS_VST3_CHAIN");
}

std::vector<MissingPlugin> findMissingPlugins(const std::vector<std::string>& statesUtf8)
{
    if (!PluginCatalog::exists())
        return {};
    juce::StringArray states;
    for (auto& s : statesUtf8)
        states.add(juce::String::fromUTF8(s.c_str()));
    return findMissing(states, PluginCatalog::get().getAvailableTypes());
}

std::string replaceMissingPlugins(const std::string& stateUtf8, const std::vector<PluginReplacement>& replacements)
{
    if (!PluginCatalog::exists())
        return stateUtf8;
    return replaceMissing(juce::String::fromUTF8(stateUtf8.c_str()), replacements,
                          PluginCatalog::get().getAvailableTypes()).toStdString();
}

void restoreChain(ChainHost& chain, const std::string& stateUtf8, bool sidechain)
{
    chain.restoreState(juce::String::fromUTF8(stateUtf8.c_str()), sidechain);
}

void showChainWindow(ChainHost& chain, const std::string& titleUtf8)
{
    chain.showWindow(juce::String::fromUTF8(titleUtf8.c_str()));
}

void setChainTuneControls(ChainHost& chain, TuneControls controls)
{
    chain.setTuneControls(std::move(controls));
}

void showTuneWindow(ChainHost& chain, const std::string& titleUtf8)
{
    chain.showTuneWindow(juce::String::fromUTF8(titleUtf8.c_str()));
}

std::string describeChain(ChainHost& chain)
{
    return chain.describe().toStdString();
}

void setChainChangedCallback(ChainHost& chain, std::function<void()> cb)
{
    chain.setChangedCallback(std::move(cb));
}

std::string diagnosticsEnvironment()
{
    return describeEnvironment().toStdString();
}

std::string diagnosticsScan()
{
    return describeScan().toStdString();
}

std::string diagnosticsChain(ChainHost& chain)
{
    return chain.describeForDiagnostics().toStdString();
}

} // namespace vst3host
