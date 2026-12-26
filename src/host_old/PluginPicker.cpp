// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// PluginPicker.cpp
#include "PluginPicker.h"
#include "HostText.h"
#include "PluginCatalog.h"

#include <map>

namespace vst3host {

namespace {

// 設定の保存キー
constexpr const char* kKeyGroupMode = "picker.groupMode";         // 0=種類別 1=メーカー別 2=一覧
constexpr const char* kKeyShowInstruments = "picker.showInstruments";
constexpr const char* kKeyCloseAfterAdd = "picker.closeAfterAdd";

enum GroupMode { byCategory = 0, byMaker = 1, flat = 2 };

//==============================================================================
// 種類(カテゴリ)の表示名(VST3 のサブカテゴリ)
juce::String categoryLabel(const juce::String& raw)
{
    static const std::map<juce::String, const char*> table = {
        { "analyzer", "CategoryAnalyzer" },        { "analysis", "CategoryAnalyzer" },
        { "delay", "CategoryDelay" },                 { "distortion", "CategoryDistortion" },
        { "dynamics", "CategoryDynamics" },          { "eq", "CategoryEq" },
        { "filter", "CategoryFilter" },              { "generator", "CategoryGenerator" },
        { "tone generation", "CategoryGenerator" }, { "mastering", "CategoryMastering" },
        { "modulation", "CategoryModulation" },    { "pitch shift", "CategoryPitch" },
        { "restoration", "CategoryRestoration" },   { "reverb", "CategoryReverb" },
        { "spatial", "CategorySpatial" },             { "spacial", "CategorySpatial" },
        { "surround", "CategorySurround" },            { "tools", "CategoryTools" },
        { "network", "CategoryNetwork" },           { "up-downmix", "CategoryMix" },
        { "vocals", "CategoryVocals" },                { "offline process", "CategoryOffline" },
        { "shell", "CategoryShell" },
        // インストゥルメント
        { "synth", "CategorySynth" },                   { "sampler", "CategorySampler" },
        { "drum", "CategoryDrum" },                    { "piano", "CategoryPiano" },
        { "external", "CategoryExternal" },
    };

    auto it = table.find(raw.toLowerCase());
    if (it != table.end())
        return text(it->second);
    return raw; // 知らないものはそのまま
}

// プラグインの種類の一覧(1 つのプラグインが複数の種類に入ることがある)
juce::StringArray categoriesOf(const juce::PluginDescription& d)
{
    juce::StringArray parts;
    parts.addTokens(d.category, "|", "");
    parts.trim();
    parts.removeEmptyStrings();

    juce::StringArray result;
    for (auto& p : parts)
    {
        const auto lower = p.toLowerCase();
        // 大分類やチャンネル構成は「種類」ではないので外す
        if (lower == "fx" || lower == "instrument" || lower == "effect" || lower == "mono"
            || lower == "stereo" || lower == "unknown")
            continue;
        result.addIfNotAlreadyThere(categoryLabel(p));
    }

    if (result.isEmpty())
        result.add(text("CategoryOther"));
    return result;
}

bool isUsable(const juce::PluginDescription& d)
{
    // 音声入力の無いインストゥルメントは、入れるとそこで音が消えるので追加させない
    return !d.isInstrument || d.numInputChannels > 0;
}

juce::String makerOf(const juce::PluginDescription& d)
{
    return d.manufacturerName.isNotEmpty() ? d.manufacturerName : text("MakerUnknown");
}

} // namespace

//==============================================================================
class PluginPickerWindow::Content : public juce::Component
{
public:
    explicit Content(std::function<bool(const juce::PluginDescription&)> chosen)
        : onChosen(std::move(chosen))
    {
        auto& props = PluginCatalog::get().getProperties();

        addAndMakeVisible(searchBox);
        searchBox.setTextToShowWhenEmpty(text("PickerSearch"),
                                         juce::Colours::grey);
        searchBox.onTextChange = [this] { rebuild(); };
        searchBox.onReturnKey = [this] { addSelectedOrFirst(); };
        searchBox.onEscapeKey = [this] {
            if (searchBox.isEmpty())
                closeWindow();
            else
                searchBox.clear(), rebuild();
        };

        addAndMakeVisible(groupBox);
        groupBox.addItem(text("PickerByCategory"), 1 + byCategory);
        groupBox.addItem(text("PickerByMaker"), 1 + byMaker);
        groupBox.addItem(text("PickerFlat"), 1 + flat);
        groupBox.setSelectedId(1 + juce::jlimit(0, 2, props.getIntValue(kKeyGroupMode, byCategory)),
                               juce::dontSendNotification);
        groupBox.onChange = [this] {
            PluginCatalog::get().getProperties().setValue(kKeyGroupMode, groupBox.getSelectedId() - 1);
            PluginCatalog::get().getProperties().saveIfNeeded();
            rebuild();
        };

        addAndMakeVisible(instrumentToggle);
        instrumentToggle.setToggleState(props.getBoolValue(kKeyShowInstruments, false), juce::dontSendNotification);
        instrumentToggle.onClick = [this] {
            PluginCatalog::get().getProperties().setValue(kKeyShowInstruments, instrumentToggle.getToggleState());
            PluginCatalog::get().getProperties().saveIfNeeded();
            rebuild();
        };

        addAndMakeVisible(closeAfterAddToggle);
        closeAfterAddToggle.setToggleState(props.getBoolValue(kKeyCloseAfterAdd, true), juce::dontSendNotification);
        closeAfterAddToggle.onClick = [this] {
            PluginCatalog::get().getProperties().setValue(kKeyCloseAfterAdd, closeAfterAddToggle.getToggleState());
            PluginCatalog::get().getProperties().saveIfNeeded();
        };

        tree.setRootItem(&root);
        tree.setRootItemVisible(false);
        tree.setDefaultOpenness(false);
        addAndMakeVisible(tree);

        addAndMakeVisible(addButton);
        addButton.onClick = [this] { addSelectedOrFirst(); };
        addAndMakeVisible(closeButton);
        closeButton.onClick = [this] { closeWindow(); };

        addAndMakeVisible(status);
        status.setJustificationType(juce::Justification::centredLeft);

        setSize(640, 620);
    }

    ~Content() override
    {
        tree.setRootItem(nullptr);
    }

    void reload()
    {
        types = PluginCatalog::exists() ? PluginCatalog::get().getAvailableTypes()
                                        : juce::Array<juce::PluginDescription>();
        std::sort(types.begin(), types.end(), [](const juce::PluginDescription& a, const juce::PluginDescription& b) {
            const int c = a.name.compareIgnoreCase(b.name);
            return c != 0 ? c < 0 : a.manufacturerName.compareIgnoreCase(b.manufacturerName) < 0;
        });
        rebuild();
        searchBox.grabKeyboardFocus();
        searchBox.selectAll();
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced(8);
        auto top = r.removeFromTop(28);
        groupBox.setBounds(top.removeFromRight(150));
        top.removeFromRight(6);
        searchBox.setBounds(top);
        r.removeFromTop(4);

        auto opts = r.removeFromTop(24);
        instrumentToggle.setBounds(opts.removeFromLeft(240));
        closeAfterAddToggle.setBounds(opts.removeFromLeft(200));
        r.removeFromTop(4);

        auto bottom = r.removeFromBottom(28);
        closeButton.setBounds(bottom.removeFromRight(90));
        bottom.removeFromRight(6);
        addButton.setBounds(bottom.removeFromRight(110));
        bottom.removeFromRight(6);
        status.setBounds(bottom);
        r.removeFromBottom(6);

        tree.setBounds(r);
    }

    // ---- 木の項目から呼ばれる ----
    void choose(int index)
    {
        if (!juce::isPositiveAndBelow(index, types.size()))
            return;
        const auto& d = types.getReference(index);
        if (!isUsable(d))
        {
            status.setText(text("PickerNoInput", d.name), juce::dontSendNotification);
            return;
        }

        if (onChosen && onChosen(d))
        {
            status.setText(text("PickerAdded", d.name), juce::dontSendNotification);
            if (closeAfterAddToggle.getToggleState())
                closeWindow();
        }
    }

    const juce::PluginDescription* getType(int index) const
    {
        return juce::isPositiveAndBelow(index, types.size()) ? &types.getReference(index) : nullptr;
    }

private:
    //==========================================================================
    class GroupItem : public juce::TreeViewItem
    {
    public:
        GroupItem(juce::String n, int count) : name(std::move(n)), numItems(count) {}
        bool mightContainSubItems() override { return true; }
        juce::String getUniqueName() const override { return name; }
        int getItemHeight() const override { return 24; }

        void paintItem(juce::Graphics& g, int width, int height) override
        {
            if (isSelected())
                g.fillAll(juce::Colours::white.withAlpha(0.08f));
            g.setColour(juce::Colours::white);
            g.setFont(juce::FontOptions(15.0f, juce::Font::bold));
            g.drawText(name + "  (" + juce::String(numItems) + ")", 4, 0, width - 8, height,
                       juce::Justification::centredLeft, true);
        }

        void itemClicked(const juce::MouseEvent&) override { setOpen(!isOpen()); }

    private:
        juce::String name;
        int numItems;
    };

    class PluginItem : public juce::TreeViewItem
    {
    public:
        PluginItem(Content& o, int i, juce::String sub) : owner(o), index(i), subText(std::move(sub)) {}
        bool mightContainSubItems() override { return false; }
        juce::String getUniqueName() const override { return juce::String(index); }
        int getItemHeight() const override { return 34; }

        void paintItem(juce::Graphics& g, int width, int height) override
        {
            const auto* d = owner.getType(index);
            if (d == nullptr)
                return;

            if (isSelected())
                g.fillAll(juce::Colour(0xff2d5f8a));

            const bool usable = isUsable(*d);
            const auto textColour = usable ? juce::Colours::white : juce::Colours::white.withAlpha(0.4f);

            juce::String title = d->name;
            if (!usable)
                title << "  " << text("PickerNoInputMark");

            g.setColour(textColour);
            g.setFont(juce::FontOptions(15.0f));
            g.drawText(title, 4, 1, width - 8, height / 2, juce::Justification::centredLeft, true);

            g.setColour(textColour.withAlpha(usable ? 0.6f : 0.3f));
            g.setFont(juce::FontOptions(12.0f));
            g.drawText(subText, 4, height / 2, width - 8, height / 2 - 1, juce::Justification::centredLeft, true);
        }

        void itemDoubleClicked(const juce::MouseEvent&) override { owner.choose(index); }

        int getIndex() const noexcept { return index; }

    private:
        Content& owner;
        int index;
        juce::String subText;
    };

    class RootItem : public juce::TreeViewItem
    {
    public:
        bool mightContainSubItems() override { return true; }
    };

    //==========================================================================
    bool matches(const juce::PluginDescription& d, const juce::StringArray& terms) const
    {
        if (terms.isEmpty())
            return true;
        const auto hay = d.name + " " + d.manufacturerName + " " + d.category + " " + d.fileOrIdentifier + " "
                         + categoriesOf(d).joinIntoString(" ")
                         + (d.isInstrument ? " instrument " + text("Instruments") : " effect " + text("Effects"));
        for (auto& t : terms)
            if (!hay.containsIgnoreCase(t))
                return false;
        return true;
    }

    juce::String subTextFor(const juce::PluginDescription& d, int mode) const
    {
        juce::StringArray parts;
        if (mode != byMaker)
            parts.add(makerOf(d));
        if (mode != byCategory)
            parts.add(categoriesOf(d).joinIntoString(", "));
        if (d.isInstrument)
            parts.add(text("Instruments"));
        if (d.version.isNotEmpty())
            parts.add("v" + d.version);
        // 同じ名前・メーカーのものが複数あるときは、どれか分かるように場所を出す
        if (countSameName(d) > 1)
            parts.add(d.fileOrIdentifier);
        return parts.joinIntoString("  /  ");
    }

    int countSameName(const juce::PluginDescription& d) const
    {
        int n = 0;
        for (auto& t : types)
            if (t.name.equalsIgnoreCase(d.name) && t.manufacturerName.equalsIgnoreCase(d.manufacturerName))
                ++n;
        return n;
    }

    // indices を mode に従ってグループ分けし、parent の下に入れる
    void addGrouped(juce::TreeViewItem& parent, const juce::Array<int>& indices, int mode, bool open)
    {
        if (mode == flat)
        {
            for (int i : indices)
                parent.addSubItem(new PluginItem(*this, i, subTextFor(types.getReference(i), mode)));
            return;
        }

        // グループ名 → 添字の並び(グループ名は大文字小文字を無視して並べる)
        std::map<juce::String, juce::Array<int>> groups;
        std::map<juce::String, juce::String> displayName;
        for (int i : indices)
        {
            const auto& d = types.getReference(i);
            const auto names = (mode == byMaker) ? juce::StringArray(makerOf(d)) : categoriesOf(d);
            for (auto& n : names)
            {
                const auto key = n.toLowerCase();
                groups[key].add(i);
                displayName.emplace(key, n);
            }
        }

        for (auto& [key, list] : groups)
        {
            auto* g = new GroupItem(displayName[key], list.size());
            parent.addSubItem(g);
            for (int i : list)
                g->addSubItem(new PluginItem(*this, i, subTextFor(types.getReference(i), mode)));
            if (open)
                g->setOpen(true);
        }
    }

    void rebuild()
    {
        const int mode = groupBox.getSelectedId() - 1;
        const bool showInst = instrumentToggle.getToggleState();

        juce::StringArray terms;
        terms.addTokens(searchBox.getText(), " \t", "\"");
        terms.trim();
        terms.removeEmptyStrings();
        const bool searching = !terms.isEmpty();

        juce::Array<int> effects, instruments;
        int hiddenInstruments = 0;
        for (int i = 0; i < types.size(); ++i)
        {
            const auto& d = types.getReference(i);
            if (!matches(d, terms))
                continue;
            if (d.isInstrument)
            {
                if (showInst)
                    instruments.add(i);
                else
                    ++hiddenInstruments;
            }
            else
            {
                effects.add(i);
            }
        }

        const auto openness = tree.getOpennessState(true); // 開閉状態を覚えておく
        root.clearSubItems();

        if (!showInst || instruments.isEmpty())
        {
            addGrouped(root, effects, mode, searching);
        }
        else
        {
            // インストゥルメントを表示するときは、エフェクトと別枠にする
            auto* fx = new GroupItem(text("Effects"), effects.size());
            root.addSubItem(fx);
            addGrouped(*fx, effects, mode, searching);
            fx->setOpen(true);

            auto* inst = new GroupItem(text("Instruments"), instruments.size());
            root.addSubItem(inst);
            addGrouped(*inst, instruments, mode, searching);
            inst->setOpen(searching);
        }

        if (!searching && openness != nullptr)
            tree.restoreOpennessState(*openness, true);

        // 検索中は最初の候補を選んでおく(Enter で追加できるように)
        if (searching)
            if (auto* first = findFirstPluginItem(root))
                first->setSelected(true, true);

        juce::String s = text("PickerCount", juce::String(effects.size() + instruments.size()));
        if (hiddenInstruments > 0)
            s << " " << text("PickerHidden", juce::String(hiddenInstruments));
        if (types.isEmpty())
            s = text("PickerEmpty");
        status.setText(s, juce::dontSendNotification);
    }

    static PluginItem* findFirstPluginItem(juce::TreeViewItem& item)
    {
        for (int i = 0; i < item.getNumSubItems(); ++i)
        {
            auto* sub = item.getSubItem(i);
            if (auto* p = dynamic_cast<PluginItem*>(sub))
                return p;
            if (auto* found = findFirstPluginItem(*sub))
                return found;
        }
        return nullptr;
    }

    void addSelectedOrFirst()
    {
        auto* selected = dynamic_cast<PluginItem*>(tree.getSelectedItem(0));
        if (selected == nullptr)
            selected = findFirstPluginItem(root);
        if (selected != nullptr)
            choose(selected->getIndex());
    }

    void closeWindow()
    {
        if (auto* w = findParentComponentOfClass<PluginPickerWindow>())
            w->setVisible(false);
    }

    std::function<bool(const juce::PluginDescription&)> onChosen;
    juce::Array<juce::PluginDescription> types;

    juce::TextEditor searchBox;
    juce::ComboBox groupBox;
    juce::ToggleButton instrumentToggle { text("PickerShowInstruments") };
    juce::ToggleButton closeAfterAddToggle { text("PickerCloseAfterAdd") };
    juce::TreeView tree;
    RootItem root;
    juce::TextButton addButton { text("PickerAdd") };
    juce::TextButton closeButton { text("PickerClose") };
    juce::Label status;
};

//==============================================================================
PluginPickerWindow::PluginPickerWindow(std::function<bool(const juce::PluginDescription&)> onChosen)
    : juce::DocumentWindow(text("PickerWindow"), juce::Colours::darkgrey,
                           juce::DocumentWindow::closeButton)
{
    content = new Content(std::move(onChosen));
    setUsingNativeTitleBar(true);
    setContentOwned(content, true);
    setResizable(true, false);
    setResizeLimits(420, 360, 2000, 2000);
    centreWithSize(getWidth(), getHeight());
}

PluginPickerWindow::~PluginPickerWindow()
{
    clearContentComponent();
}

void PluginPickerWindow::showPicker()
{
    setVisible(true);
    toFront(true);
    if (content != nullptr)
        content->reload();
}

} // namespace vst3host
