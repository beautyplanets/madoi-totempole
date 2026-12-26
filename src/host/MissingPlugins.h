// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// MissingPlugins.h
// 読み込むプリセットの中で、この PC に見つからないプラグインを調べ、代わりになりそうなものを探す(JUCE 側)
#pragma once
#include "HostApi.h"
#include "JuceIncludes.h"

namespace vst3host {

// known はスキャン済みの一覧。同じプラグインは、いくつ使われていても 1 件にまとめる
std::vector<MissingPlugin> findMissing(const juce::StringArray& chainStates,
                                       const juce::Array<juce::PluginDescription>& known);

// 見つからないプラグインを、選ばれたものに差し替えた状態を返す。つまみの設定は引き継げないので消す
juce::String replaceMissing(const juce::String& chainState, const std::vector<PluginReplacement>& replacements,
                            const juce::Array<juce::PluginDescription>& known);

// 代わりになりそうな順に、最大 maxCount 件。似たものが無ければ空
juce::Array<juce::PluginDescription> findAlternatives(const juce::PluginDescription& missing,
                                                      const juce::Array<juce::PluginDescription>& known,
                                                      int maxCount);

} // namespace vst3host
