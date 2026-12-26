// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// ScanGuard.h
// プラグインスキャンの安全装置。
//   - スキャン前に「これから読み込むプラグイン」をログに書く(書くたびにファイルを閉じるので、直後に落ちても残る)
//   - 落ちた/固まった/読み込めなかったプラグインを無視リスト(ignore-list.txt)に追記し、次回からは読み込まない
//   - 無視リストはただのテキストファイル。ユーザーが行を消せば次回のスキャンで再挑戦する
//   - OBS ごと落ちた場合(別プロセススキャナが無いとき)も、次回起動時に「スキャン中だったプラグイン」を無視リストへ入れる
// どのスレッドから呼んでもよい。
#pragma once

#include "JuceIncludes.h"

#include <functional>

namespace vst3host {

class ScanGuard
{
public:
    struct Entry
    {
        juce::String path;
        juce::String reason; // 直前のコメント行(自動追記時は「日時  理由」)
    };

    explicit ScanGuard(const juce::File& configDir);

    // 前回 OBS がスキャン中に落ちていたら、そのプラグインを無視リストへ入れる。起動時に 1 回呼ぶ
    void recoverFromCrash(const juce::File& legacyDeadMansPedal);

    void log(const juce::String& message);

    // 無視リストに入っているか(呼ぶたびにファイルを読み直すので、手で編集した内容がすぐ反映される)
    bool isIgnored(const juce::String& pluginPath);
    void addToIgnoreList(const juce::String& pluginPath, const juce::String& reason);
    int getIgnoredCount();
    juce::Array<Entry> getEntries();
    // 無視リストから外す(その項目の直前にある理由コメントも一緒に消す)。外せたら true
    bool removeFromIgnoreList(const juce::String& pluginPath, const juce::String& why);
    // shouldRemove が true を返す項目をまとめて外す。外した件数を返す
    int purgeEntries(const std::function<bool(const juce::String& path)>& shouldRemove, const juce::String& why);

    // OBS のプロセス内で読み込むときだけ使う「スキャン中」印
    void markInProcessScanStart(const juce::String& pluginPath);
    void markInProcessScanEnd();

    juce::File getLogFile() const { return logFile; }
    juce::File getIgnoreListFile() const { return ignoreFile; }
    void ensureIgnoreListExists();

private:
    juce::StringArray readIgnoreEntries();
    static bool samePath(const juce::String& entry, const juce::String& pluginPath);
    static juce::String timestamp();

    juce::CriticalSection lock;
    juce::File logFile, oldLogFile, ignoreFile, pendingFile;
};

} // namespace vst3host
