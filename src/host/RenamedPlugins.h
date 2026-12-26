// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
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

// ファイルが見つからないとき、スキャン済みの一覧から同じプラグイン(固有 ID が同じもの)を探して付け替える。
// 置き場所の違う PC の設定や、書き出したファイル(パスはファイル名だけ)を読み込めるようにするため
bool followMovedPlugin(juce::PluginDescription& desc, const juce::Array<juce::PluginDescription>& known);

// desc のファイルがあるか、上の 2 つの方法で見つけられるか
bool canFindPlugin(const juce::PluginDescription& desc, const juce::Array<juce::PluginDescription>& known);

} // namespace vst3host
