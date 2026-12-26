// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// HostText.h
// 画面に出す文字(JUCE 側)。中身は data\locale\*.ini にあり、OBS の言語設定に従う。
#pragma once

#include "JuceIncludes.h"

namespace vst3host {

// key の文字を返す。文中の {1} {2} {3} は引数に置き換わる。任意スレッド可
juce::String text(const char* key, const juce::String& arg1 = {}, const juce::String& arg2 = {},
                  const juce::String& arg3 = {});

} // namespace vst3host
