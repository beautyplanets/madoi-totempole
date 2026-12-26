// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// Diagnostics.h
// 「診断情報を書き出す」の JUCE 側。AI などに渡すための文章なので、個人情報と絶対パスを入れない。
#pragma once

#include "JuceIncludes.h"

namespace vst3host {

// 文中の絶対パスを、最後の名前(ファイル名)だけにする。C:\ と \\server\ と / で始まるものを見る
juce::String withoutAbsolutePaths(const juce::String& text);

// さらに、PC のユーザー名とコンピューター名を伏せる。ログやエラーなど、中身を選べない文章に使う
juce::String withoutPersonalInfo(const juce::String& text);

// scan.log の行(古い順)から、載せる分を選ぶ。最後の maxRecent 行と、それより前の
// 失敗・無視リスト・クラッシュの行(新しい方から maxProblems 行)。書き込みの途中で切れた空行は除く
struct ScanLogExcerpt
{
    juce::StringArray problems, recent;
};
ScanLogExcerpt excerptScanLog(const juce::StringArray& lines, int maxProblems, int maxRecent);

// 版・PC・プラグイン一覧・無視リスト・スキャンのログ。メッセージスレッド専用
juce::String describeEnvironment();
juce::String describeScan();

} // namespace vst3host
