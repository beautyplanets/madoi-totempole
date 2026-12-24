// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// ScanCache.h
// 差分スキャン用の記録。プラグインのファイルごとに「中身の署名(ファイル数・合計サイズ・最新の更新時刻)」を覚えておき、
// 署名が変わっていないファイルはスキャンし直さない。
//   - VST3 バンドル(フォルダ)は、フォルダ自体の更新時刻だと中の DLL を差し替えても変わらないことがあるので、
//     Contents\x86_64-win の中身と moduleinfo.json を見る
//   - 記録は scan-cache.txt(1 行 1 ファイル: 署名<TAB>パス)
// どのスレッドから呼んでもよい。
#pragma once

#include "JuceIncludes.h"

#include <map>

namespace vst3host {

class ScanCache
{
public:
    explicit ScanCache(const juce::File& file);
    ~ScanCache();

    // いまのファイルの署名
    static juce::String signatureOf(const juce::String& pluginPath);

    // 記録があれば signature に入れて true
    bool get(const juce::String& pluginPath, juce::String& signature);
    void set(const juce::String& pluginPath, const juce::String& signature);
    void remove(const juce::String& pluginPath);

    // 記録の無いファイルを「変わっていない」と見なしてよいか(全部スキャンし直すときは false)
    bool trustsMissing();

    // 全部スキャンし直す: 記録を消し、記録の無いファイルはすべてスキャン対象にする
    void clear();

    void saveIfNeeded();
    int size();

private:
    static juce::String keyOf(const juce::String& path) { return path.toLowerCase().replaceCharacter('/', '\\'); }
    void load();

    juce::CriticalSection lock;
    juce::File file;
    std::map<juce::String, std::pair<juce::String, juce::String>> entries; // key → (元のパス, 署名)
    bool trustMissing = true;
    bool dirty = false;
};

// VST3 バンドルの中のファイル(...\X.vst3\Contents\x86_64-win\X.vst3)なら、バンドルのパスを返す。違えば空
juce::String vst3BundleRootOf(const juce::String& path);

} // namespace vst3host
