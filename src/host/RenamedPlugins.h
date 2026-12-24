// RenamedPlugins.h
// ファイル名が変わった VST3 プラグインの追跡(JUCE 側)
#pragma once
#include "JuceIncludes.h"

namespace vst3host {

// desc のファイルが無く、名前の変わったプラグインなら、新しいファイルを指すように書き換えて true を返す。
//  1. 同じフォルダにある新しい名前のファイル
//  2. known(スキャン済みの一覧)にある、新しい名前で同じクラス ID のプラグイン
// クラス ID は変わっていないので、保存した状態はそのまま使える
bool followRenamedPlugin(juce::PluginDescription& desc, const juce::Array<juce::PluginDescription>& known);

} // namespace vst3host
