// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// TuneWindow.h
// 調整ウィンドウ。入出力のメーター、音量をそろえた比較、出力タイミングの調整をまとめたもの。メッセージスレッド専用。
#pragma once

#include "JuceIncludes.h"

namespace vst3host {

class ChainHost;

// 閉じても破棄せず非表示にするだけ
class TuneWindow : public juce::DocumentWindow
{
public:
    TuneWindow(ChainHost& host, const juce::String& title);
    ~TuneWindow() override;

    void closeButtonPressed() override { setVisible(false); }
    void visibilityChanged() override;

private:
    ChainHost& host;
    JUCE_DECLARE_NON_COPYABLE(TuneWindow)
};

} // namespace vst3host
