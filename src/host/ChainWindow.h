// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// ChainWindow.h
// チェーン編集ウィンドウと、各プラグインのエディタを入れるウィンドウ。メッセージスレッド専用。
#pragma once

#include "JuceIncludes.h"

#include <functional>

namespace vst3host {

class ChainHost;

//==============================================================================
// プラグインのエディタ(専用 GUI または汎用エディタ)を入れるウィンドウ
class PluginEditorWindow : public juce::DocumentWindow
{
public:
    // editor の所有権はこのウィンドウに移る。
    // 閉じるボタンが押されると、メッセージループに戻ってから requestDelete が呼ばれる
    // (requestDelete の中でこのウィンドウを破棄してよい)
    PluginEditorWindow(const juce::String& title,
                       juce::AudioProcessorEditor* editor,
                       std::function<void()> requestDelete);

    void closeButtonPressed() override;

private:
    std::function<void()> requestDelete;
    JUCE_DECLARE_NON_COPYABLE(PluginEditorWindow)
};

//==============================================================================
// チェーン編集ウィンドウ(閉じても破棄せず非表示にするだけ)
class ChainWindow : public juce::DocumentWindow
{
public:
    ChainWindow(ChainHost& host, const juce::String& title);
    ~ChainWindow() override;

    void closeButtonPressed() override { setVisible(false); }

private:
    ChainHost& host;
    JUCE_DECLARE_NON_COPYABLE(ChainWindow)
};

} // namespace vst3host
