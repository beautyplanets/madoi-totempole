// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// PluginPicker.h
// チェーンに追加するプラグインを選ぶウィンドウ。
//   - 検索欄(名前・メーカー・種類・形式を、スペース区切りの全語一致で絞り込む)
//   - 並べ方: 種類別 / メーカー別 / 一覧(名前順)
//   - インストゥルメントは既定で非表示(チェックで表示)
// メッセージスレッド専用。
#pragma once

#include "JuceIncludes.h"

#include <functional>

namespace vst3host {

class PluginPickerWindow : public juce::DocumentWindow
{
public:
    // onChosen: 選ばれたプラグインで呼ばれる。true を返すと追加成功とみなす
    explicit PluginPickerWindow(std::function<bool(const juce::PluginDescription&)> onChosen);
    ~PluginPickerWindow() override;

    // 一覧を読み直して表示し、検索欄にフォーカスする
    void showPicker();

    void closeButtonPressed() override { setVisible(false); }

private:
    class Content;
    Content* content = nullptr; // DocumentWindow が所有
};

} // namespace vst3host
