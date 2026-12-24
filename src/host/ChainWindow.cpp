// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// ChainWindow.cpp
#include "ChainWindow.h"
#include "ChainHost.h"
#include "PluginCatalog.h"
#include "PluginPicker.h"

namespace vst3host {

//==============================================================================
PluginEditorWindow::PluginEditorWindow(const juce::String& title,
                                       juce::AudioProcessorEditor* editor,
                                       std::function<void()> deleter)
    : juce::DocumentWindow(title, juce::Colours::darkgrey,
                           juce::DocumentWindow::closeButton | juce::DocumentWindow::minimiseButton),
      requestDelete(std::move(deleter))
{
    setUsingNativeTitleBar(true);
    setContentOwned(editor, true); // エディタのサイズ変更にウィンドウが追従する
    setResizable(editor->isResizable(), false);
    centreWithSize(getWidth(), getHeight());
    setVisible(true);
    toFront(true);
}

void PluginEditorWindow::closeButtonPressed()
{
    setVisible(false);

    // 自分自身のメソッド内で自分を消さないよう、一度メッセージループに戻してから破棄を依頼する
    juce::Component::SafePointer<PluginEditorWindow> safe(this);
    juce::MessageManager::callAsync([safe] {
        if (safe != nullptr && safe->requestDelete)
        {
            auto fn = safe->requestDelete; // fn の中でこのウィンドウが消えるのでコピーしてから呼ぶ
            fn();
        }
    });
}

//==============================================================================
namespace {

class ChainComponent : public juce::Component,
                       private juce::ListBoxModel
{
public:
    explicit ChainComponent(ChainHost& h) : host(h)
    {
        list.setModel(this);
        list.setRowHeight(26);
        list.setMultipleSelectionEnabled(false);
        addAndMakeVisible(list);

        for (auto* b : { &addButton, &removeButton, &upButton, &downButton,
                         &bypassButton, &editButton, &scanButton })
            addAndMakeVisible(b);

        addAndMakeVisible(statusLabel);
        statusLabel.setJustificationType(juce::Justification::centredLeft);

        addButton.onClick = [this] { showPicker(); };
        removeButton.onClick = [this] {
            const int row = list.getSelectedRow();
            if (row >= 0)
                host.removeSlot(row);
        };
        upButton.onClick = [this] { moveSelected(-1); };
        downButton.onClick = [this] { moveSelected(+1); };
        bypassButton.onClick = [this] {
            const int row = list.getSelectedRow();
            if (row >= 0)
                host.setBypassed(row, !host.getSlotInfo(row).bypassed);
        };
        editButton.onClick = [this] {
            const int row = list.getSelectedRow();
            if (row >= 0)
                host.openEditor(row);
        };
        scanButton.onClick = [] {
            if (PluginCatalog::exists())
                PluginCatalog::get().showScanner();
        };

        host.onListChanged = [safe = juce::Component::SafePointer<ChainComponent>(this)] {
            if (safe != nullptr)
                safe->refresh();
        };

        setSize(560, 320);
        refresh();
    }

    ~ChainComponent() override
    {
        host.onListChanged = nullptr;
        list.setModel(nullptr);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced(8);
        statusLabel.setBounds(r.removeFromBottom(24));
        r.removeFromBottom(4);

        auto buttons = r.removeFromRight(150);
        r.removeFromRight(8);
        list.setBounds(r);

        auto place = [&buttons](juce::Button& b) {
            b.setBounds(buttons.removeFromTop(28));
            buttons.removeFromTop(4);
        };
        place(addButton);
        place(removeButton);
        buttons.removeFromTop(8);
        place(upButton);
        place(downButton);
        buttons.removeFromTop(8);
        place(bypassButton);
        place(editButton);
        scanButton.setBounds(buttons.removeFromBottom(28));
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(getLookAndFeel().findColour(juce::ResizableWindow::backgroundColourId));
    }

private:
    // ---- ListBoxModel ----
    int getNumRows() override { return host.getNumSlots(); }

    void paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool selected) override
    {
        if (!juce::isPositiveAndBelow(row, host.getNumSlots()))
            return;

        const auto info = host.getSlotInfo(row);
        auto& lf = getLookAndFeel();

        if (selected)
            g.fillAll(lf.findColour(juce::TextEditor::highlightColourId));

        auto textColour = lf.findColour(juce::ListBox::textColourId);
        if (info.bypassed || info.missing)
            textColour = textColour.withAlpha(0.45f);
        g.setColour(textColour);
        g.setFont(juce::FontOptions(15.0f));

        juce::String text = juce::String(row + 1) + ". " + info.name;
        if (info.manufacturer.isNotEmpty())
            text << "  -  " << info.manufacturer;
        if (info.missing)
            text << U8S("  [読み込み失敗]");
        else if (info.bypassed)
            text << U8S("  [バイパス]");
        if (info.editorOpen)
            text << U8S("  [編集中]");

        g.drawText(text, 6, 0, width - 12, height, juce::Justification::centredLeft, true);
    }

    void listBoxItemDoubleClicked(int row, const juce::MouseEvent&) override
    {
        host.openEditor(row);
    }

    void selectedRowsChanged(int) override { updateButtons(); }

    // ----
    void refresh()
    {
        list.updateContent();
        list.repaint();
        updateButtons();

        const int lat = host.getTotalLatencySamples();
        const double ms = host.getSampleRate() > 0 ? lat * 1000.0 / host.getSampleRate() : 0.0;
        statusLabel.setText(U8S("プラグイン数: ") + juce::String(host.getNumSlots())
                                + U8S("   合計レイテンシ: ") + juce::String(lat) + U8S(" サンプル (")
                                + juce::String(ms, 1) + " ms)",
                            juce::dontSendNotification);
    }

    void updateButtons()
    {
        const int row = list.getSelectedRow();
        const int n = host.getNumSlots();
        const bool has = juce::isPositiveAndBelow(row, n);

        removeButton.setEnabled(has);
        upButton.setEnabled(has && row > 0);
        downButton.setEnabled(has && row < n - 1);
        bypassButton.setEnabled(has);
        editButton.setEnabled(has && !host.getSlotInfo(row).missing);
        if (has)
            bypassButton.setButtonText(host.getSlotInfo(row).bypassed ? U8S("バイパス解除")
                                                                      : U8S("バイパス"));
    }

    void moveSelected(int delta)
    {
        const int row = list.getSelectedRow();
        const int to = row + delta;
        if (row < 0 || !juce::isPositiveAndBelow(to, host.getNumSlots()))
            return;
        host.moveSlot(row, to);
        list.selectRow(to);
    }

    // プラグイン選択ウィンドウ(検索・種類別/メーカー別)を開く
    void showPicker()
    {
        if (picker == nullptr)
        {
            juce::Component::SafePointer<ChainComponent> safe(this);
            picker = std::make_unique<PluginPickerWindow>([safe](const juce::PluginDescription& d) {
                if (safe == nullptr)
                    return false;
                juce::String err;
                if (safe->host.addPlugin(d, err))
                {
                    safe->list.selectRow(safe->host.getNumSlots() - 1);
                    return true;
                }
                juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                                       U8S("プラグインを読み込めませんでした"),
                                                       d.name + "\n" + err);
                return false;
            });
        }
        picker->showPicker();
    }

    ChainHost& host;
    juce::ListBox list;
    juce::TextButton addButton { U8S("追加...") };
    juce::TextButton removeButton { U8S("削除") };
    juce::TextButton upButton { U8S("上へ") };
    juce::TextButton downButton { U8S("下へ") };
    juce::TextButton bypassButton { U8S("バイパス") };
    juce::TextButton editButton { U8S("エディタを開く") };
    juce::TextButton scanButton { U8S("プラグイン一覧/スキャン") };
    juce::Label statusLabel;
    std::unique_ptr<PluginPickerWindow> picker;

    JUCE_DECLARE_NON_COPYABLE(ChainComponent)
};

} // namespace

//==============================================================================
ChainWindow::ChainWindow(ChainHost& h, const juce::String& title)
    : juce::DocumentWindow(title, juce::Colours::darkgrey,
                           juce::DocumentWindow::closeButton | juce::DocumentWindow::minimiseButton),
      host(h)
{
    setUsingNativeTitleBar(true);
    setContentOwned(new ChainComponent(host), true);
    setResizable(true, false);
    setResizeLimits(420, 240, 2000, 1600);
    centreWithSize(getWidth(), getHeight());
}

ChainWindow::~ChainWindow()
{
    clearContentComponent();
}

} // namespace vst3host
