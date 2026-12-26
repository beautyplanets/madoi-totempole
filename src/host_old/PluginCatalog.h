// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// PluginCatalog.h
// 全フィルタで共有する「プラグインの種類の一覧」「フォーマットマネージャ」「スキャンの安全装置」。
// 特記がない限りメッセージスレッド専用。
#pragma once

#include "JuceIncludes.h"
#include "ScanCache.h"
#include "ScanGuard.h"

#include <functional>

namespace vst3host {

class PluginCatalog : private juce::ChangeListener
{
public:
    static void create(const juce::File& configDir);
    static void destroy();
    static PluginCatalog& get();
    static bool exists();

    juce::AudioPluginFormatManager& getFormatManager() noexcept { return formatManager; }
    juce::KnownPluginList& getKnownList() noexcept { return knownList; }
    ScanGuard& getScanGuard() noexcept { return *guard; }

    juce::Array<juce::PluginDescription> getAvailableTypes() const;   // VST3 のみ

    juce::PropertiesFile& getProperties() noexcept { return *properties; }

    // スキャン対象フォルダ(形式ごと)。保存は即座にファイルへ書く
    juce::FileSearchPath getScanPath(juce::AudioPluginFormat& format);
    void saveScanPath(juce::AudioPluginFormat& format, const juce::FileSearchPath& path);

    void showScanner();

    // 差分スキャンの記録
    ScanCache& getScanCache() noexcept { return *scanCache; }
    // 次のスキャンで、変わっていないものも含めて全部スキャンし直す
    void forceFullRescan();

    // スキャンを別プロセス(MadoiTotemPoleScanner.exe)で行えるか
    bool isOutOfProcessScanning() const noexcept { return scannerExe.existsAsFile(); }
    juce::File getScannerExe() const { return scannerExe; }

    // ---- 無視リストの再チェック ----
    // 指定したプラグインを 1 つずつ別プロセスで読み込み直す。成功したものは無視リストから外して一覧へ登録する
    bool startRecheck(const juce::StringArray& pluginPaths);
    bool isRecheckRunning() const;
    void cancelRecheck();

    // 再チェックの進行状況・無視リストの変化を UI に知らせる(メッセージスレッドで呼ばれる)
    std::function<void(const juce::String& status)> onScanStatus;

private:
    explicit PluginCatalog(const juce::File& configDir);
    ~PluginCatalog() override;

    void changeListenerCallback(juce::ChangeBroadcaster*) override;
    void saveList();
    void migrateJuceBlacklist();
    void purgeUnsupportedFormats();
    void migrateBundlePaths();
    void migrateRenamedPlugins();
    void applyRecheckResult(const juce::String& path, bool ok, const juce::String& detail,
                            const juce::Array<juce::PluginDescription>& found);
    void postStatus(const juce::String& status);

    class ScannerWindow;
    class RecheckThread;
    friend class RecheckThread;

    juce::File configDir, listFile, scannerExe;
    std::unique_ptr<ScanGuard> guard;            // knownList(のカスタムスキャナ)より先に作り、後に壊す
    std::unique_ptr<ScanCache> scanCache;        // formatManager(の VST3 形式)が参照するので、それより先に作り後に壊す
    juce::AudioPluginFormatManager formatManager;
    juce::KnownPluginList knownList;
    std::unique_ptr<juce::PropertiesFile> properties;
    std::unique_ptr<RecheckThread> recheckThread;
    std::unique_ptr<ScannerWindow> scannerWindow;
};

} // namespace vst3host
