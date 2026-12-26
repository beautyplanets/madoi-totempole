// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// TuneWindow.cpp
#include "TuneWindow.h"
#include "ChainHost.h"
#include "HostText.h"

namespace vst3host {

namespace {

constexpr float kMinDb = -60.0f;
constexpr int kMeterHz = 30;
constexpr int kStateEvery = 6; // メーター何回につき 1 回、設定の表示を合わせ直すか

float toDb(float gain) { return juce::Decibels::gainToDecibels(gain, -100.0f); }

float positionOf(float db) { return juce::jlimit(0.0f, 1.0f, (db - kMinDb) / -kMinDb); }

//==============================================================================
// 横向きのメーター 1 本。右に直近 2 秒のピークを数字で出す(0dB を超えたら赤)
class MeterBar : public juce::Component
{
public:
    explicit MeterBar(const juce::String& labelText) : label(labelText) { setInterceptsMouseClicks(false, false); }

    void setReading(LevelMeter::Reading r)
    {
        if (r.level == reading.level && r.hold == reading.hold)
            return;
        reading = r;
        repaint();
    }

    void paint(juce::Graphics& g) override
    {
        const auto textColour = getLookAndFeel().findColour(juce::Label::textColourId);
        auto r = getLocalBounds();
        g.setFont(juce::FontOptions(12.0f));
        g.setColour(textColour.withAlpha(0.7f));
        g.drawText(label, r.removeFromLeft(labelWidth), juce::Justification::centredLeft, false);

        const float holdDb = toDb(reading.hold);
        const bool over = reading.hold >= 1.0f;
        g.setColour(over ? juce::Colour(0xffff5a4d) : textColour);
        g.drawText(holdDb <= kMinDb ? juce::String("-") : juce::String(holdDb, 1), r.removeFromRight(numberWidth),
                   juce::Justification::centredRight, false);

        const auto bar = r.toFloat().withSizeKeepingCentre((float)r.getWidth(), 8.0f);
        g.setColour(juce::Colours::black.withAlpha(0.45f));
        g.fillRect(bar);

        const float level = positionOf(toDb(reading.level));
        float from = 0.0f;
        for (const auto& zone : zones) // OBS のメーターと同じ区切り(-20 / -9 dB)
        {
            const float end = positionOf(zone.untilDb);
            if (level > from)
            {
                g.setColour(juce::Colour(zone.colour));
                g.fillRect(bar.withX(bar.getX() + bar.getWidth() * from)
                               .withWidth(bar.getWidth() * (juce::jmin(level, end) - from)));
            }
            from = end;
        }
        if (holdDb > kMinDb)
        {
            g.setColour(over ? juce::Colour(0xffff5a4d) : textColour);
            g.fillRect(bar.withX(bar.getX() + (bar.getWidth() - 2.0f) * positionOf(holdDb)).withWidth(2.0f));
        }
    }

    static constexpr int labelWidth = 32, numberWidth = 44;

private:
    struct Zone { float untilDb; juce::uint32 colour; };
    static constexpr Zone zones[] = { { -20.0f, 0xff4caf50 }, { -9.0f, 0xffe0b030 }, { 0.0f, 0xffe5533d } };

    juce::String label;
    LevelMeter::Reading reading;
};

//==============================================================================
// CPU 負荷とレイテンシ。帯の長さはチェーン全体の負荷に占める割合、色は負荷そのものの大きさ
class LoadView : public juce::Component,
                 public juce::SettableTooltipClient
{
public:
    LoadView() { setTooltip(text("TuneLoadTip")); }

    // active が false なら数字の代わりに「-」を出す
    void set(float newLoad, float newShare, double newLatencyMs, bool newActive)
    {
        load = newLoad;
        share = newShare;
        latencyMs = newLatencyMs;
        active = newActive;
        repaint();
    }

    void paint(juce::Graphics& g) override
    {
        const auto textColour = getLookAndFeel().findColour(juce::Label::textColourId);
        auto r = getLocalBounds().withTrimmedLeft(5);
        g.setFont(juce::FontOptions(12.0f));
        const auto latencyArea = r.removeFromRight(60);
        const auto loadArea = r.removeFromRight(82);
        g.setColour(textColour.withAlpha(active ? 0.9f : 0.5f));
        g.drawText(active ? juce::String(latencyMs, 1) + " ms" : juce::String("-"), latencyArea,
                   juce::Justification::centredRight, false);
        g.drawText("CPU " + (active ? juce::String(load * 100.0f, 1) + "%" : juce::String("-")), loadArea,
                   juce::Justification::centredRight, false);

        const auto bar = r.toFloat().withSizeKeepingCentre((float)r.getWidth(), 6.0f);
        g.setColour(juce::Colours::black.withAlpha(0.45f));
        g.fillRect(bar);
        g.setColour(juce::Colour(load < 0.1f ? 0xff4f9fd8 : load < 0.3f ? 0xffe0b030 : 0xffe5533d));
        g.fillRect(bar.withWidth(bar.getWidth() * juce::jlimit(0.0f, 1.0f, share)));
    }

private:
    float load = 0.0f, share = 0.0f;
    double latencyMs = 0.0;
    bool active = false;
};

//==============================================================================
// 名前と負荷(左)、入力・出力のメーター(右)
class MeterPair : public juce::Component
{
public:
    MeterPair()
    {
        for (auto* c : std::initializer_list<juce::Component*> { &name, &load, &in, &out })
            addAndMakeVisible(c);
        name.setMinimumHorizontalScale(0.8f);
    }

    void setName(const juce::String& text, bool dim)
    {
        name.setText(text, juce::dontSendNotification);
        name.setTooltip(text);
        name.setAlpha(dim ? 0.5f : 1.0f);
    }

    void setLevels(const ChainHost::Levels& levels)
    {
        in.setReading(levels.in);
        out.setReading(levels.out);
    }

    void resized() override
    {
        auto r = getLocalBounds();
        auto left = r.removeFromLeft(r.getWidth() * 42 / 100);
        r.removeFromLeft(10);
        name.setBounds(left.removeFromTop(left.getHeight() / 2));
        load.setBounds(left);
        in.setBounds(r.removeFromTop(r.getHeight() / 2));
        out.setBounds(r);
    }

    LoadView load;

    static constexpr int rowHeight = 38;

private:
    juce::Label name;
    MeterBar in { text("TuneIn") }, out { text("TuneOut") };
};

//==============================================================================
class TuneComponent : public juce::Component,
                      private juce::Timer
{
public:
    explicit TuneComponent(ChainHost& h) : host(h)
    {
        for (auto* c : std::initializer_list<juce::Component*> {
                 &total, &chainOn, &match, &difference, &pluginsView, &noPlugins, &timing, &delayLabel, &delay,
                 &groupLabel, &group, &refLabel, &ref, &measure, &apply, &autoApply, &statusView })
            addAndMakeVisible(c);

        total.setName(text("TuneTotal"), false);
        pluginsView.setViewedComponent(&plugins, false);
        pluginsView.setScrollBarsShown(true, false);
        noPlugins.setText(text("ChainNoPlugins"), juce::dontSendNotification);
        noPlugins.setJustificationType(juce::Justification::centred);
        difference.setJustificationType(juce::Justification::centredLeft);
        difference.setTooltip(text("TuneMatchTip"));

        chainOn.setTooltip(text("TuneChainOnTip"));
        chainOn.onClick = [this] { host.setEnabledFromUi(chainOn.getToggleState()); };
        match.setTooltip(text("TuneMatchTip"));
        match.onClick = [this] { host.setLoudnessMatch(match.getToggleState()); };

        setUpTiming();

        setSize(600, 660);
        refreshState();
    }

    ~TuneComponent() override
    {
        pluginsView.setViewedComponent(nullptr, false);
    }

    // ウィンドウが見えている間だけ動かす
    void setRunning(bool shouldRun)
    {
        if (shouldRun)
        {
            match.setToggleState(host.isLoudnessMatchOn(), juce::dontSendNotification);
            refreshState();
            startTimerHz(kMeterHz);
        }
        else
            stopTimer();
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(getLookAndFeel().findColour(juce::ResizableWindow::backgroundColourId));
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced(10);
        total.setBounds(r.removeFromTop(MeterPair::rowHeight).withTrimmedRight(scrollGutter())); // 下の行と縦にそろえる
        r.removeFromTop(6);
        {
            auto row = r.removeFromTop(26);
            chainOn.setBounds(row.removeFromLeft(row.getWidth() * 3 / 10));
            match.setBounds(row);
        }
        difference.setBounds(r.removeFromTop(22));
        r.removeFromTop(6);

        auto box = r.removeFromBottom(timingHeight);
        r.removeFromBottom(8);
        pluginsView.setBounds(r);
        noPlugins.setBounds(r);
        layoutPlugins();

        timing.setBounds(box);
        box = box.reduced(12).withTrimmedTop(10);
        const int labels = 130;
        auto line = [&box](int height) {
            auto l = box.removeFromTop(height);
            box.removeFromTop(6);
            return l;
        };
        auto row = line(26);
        delayLabel.setBounds(row.removeFromLeft(labels));
        delay.setBounds(row);
        row = line(26);
        groupLabel.setBounds(row.removeFromLeft(labels));
        group.setBounds(row);
        row = line(26);
        refLabel.setBounds(row.removeFromLeft(labels));
        ref.setBounds(row);
        row = line(28);
        measure.setBounds(row.removeFromLeft((row.getWidth() - 6) / 2));
        row.removeFromLeft(6);
        apply.setBounds(row);
        autoApply.setBounds(line(24));
        statusView.setBounds(box);
    }

private:
    void setUpTiming()
    {
        timing.setText(text("SyncSection"));
        delayLabel.setText(text("SyncDelay"), juce::dontSendNotification);
        groupLabel.setText(text("SyncGroup"), juce::dontSendNotification);
        refLabel.setText(text("SyncMeasureRef"), juce::dontSendNotification);
        for (auto* l : { &delayLabel, &groupLabel, &refLabel })
            l->setMinimumHorizontalScale(0.7f);

        delay.setSliderStyle(juce::Slider::LinearHorizontal);
        delay.setTextBoxStyle(juce::Slider::TextBoxRight, false, 80, 22);
        delay.setTextValueSuffix(" ms");
        delay.setNumDecimalPlacesToDisplay(1);
        delay.setTooltip(text("SyncDelayHint"));
        delay.onValueChange = [this] {
            if (controls().setDelay)
                controls().setDelay(delay.getValue(), !delay.isMouseButtonDown());
        };
        delay.onDragEnd = [this] {
            if (controls().setDelay)
                controls().setDelay(delay.getValue(), true);
        };

        group.setTooltip(text("SyncGroupHint"));
        group.onReturnKey = [this] { commitGroup(); };
        group.onFocusLost = [this] { commitGroup(); };
        group.onEscapeKey = [this] { group.setText(state.group, false); };

        ref.setTooltip(text("SyncMeasureRefHint"));
        ref.beforePopup = [this] { fillSources(); };
        ref.onChange = [this] {
            const int i = ref.getSelectedItemIndex();
            if (controls().setMeasureRef && i >= 0)
                controls().setMeasureRef(i == 0 ? std::string() : ref.getText().toStdString());
        };

        measure.onClick = [this] {
            if (controls().startMeasure)
                controls().startMeasure();
            refreshState();
        };
        apply.onClick = [this] {
            if (controls().applyMeasure)
                controls().applyMeasure();
            refreshState();
        };
        autoApply.setTooltip(text("SyncMeasureAutoHint"));
        autoApply.onClick = [this] {
            if (controls().setMeasureAuto)
                controls().setMeasureAuto(autoApply.getToggleState());
        };

        statusView.setMultiLine(true, true);
        statusView.setReadOnly(true);
        statusView.setCaretVisible(false);
        statusView.setColour(juce::TextEditor::backgroundColourId, juce::Colours::transparentBlack);
        statusView.setColour(juce::TextEditor::outlineColourId, juce::Colours::transparentBlack);
        statusView.setColour(juce::TextEditor::focusedOutlineColourId, juce::Colours::transparentBlack);
    }

    const TuneControls& controls() const { return host.getTuneControls(); }

    void commitGroup()
    {
        const auto name = group.getText().toStdString();
        if (controls().setGroup && name != state.group)
            controls().setGroup(name);
        refreshState();
    }

    // 選択肢を今あるソースに合わせる。選んであるソースが無くなっていても、名前は残す
    void fillSources()
    {
        ref.clear(juce::dontSendNotification);
        int id = 1, selected = 1;
        ref.addItem(text("SidechainNone"), id);
        auto add = [&](const std::string& name) {
            ref.addItem(juce::String::fromUTF8(name.c_str()), ++id);
            if (name == state.measureRef)
                selected = id;
        };
        if (controls().listSources)
            for (const auto& name : controls().listSources())
                add(name);
        if (selected == 1 && !state.measureRef.empty())
            add(state.measureRef);
        ref.setSelectedId(selected, juce::dontSendNotification);
    }

    // OBS のフィルタ画面での変更やプリセットの切り替えも、ここで取り込む
    void refreshState()
    {
        const bool on = host.isEnabled();
        chainOn.setToggleState(on, juce::dontSendNotification);

        float db = 0.0f;
        if (!host.getLoudnessDifference(db))
            difference.setText(text("TuneDifferenceNone"), juce::dontSendNotification);
        else
            difference.setText(text("TuneDifference", (db > 0.05f ? "+" : "") + juce::String(db, 1)),
                               juce::dontSendNotification);

        refreshPlugins();

        TuneState now;
        const bool ok = controls().read && controls().read(now);
        for (auto* c : std::initializer_list<juce::Component*> { &delay, &group, &ref, &autoApply })
            c->setEnabled(ok);
        measure.setEnabled(ok && !now.measuring && !now.measureRef.empty());
        apply.setEnabled(ok && now.canApply);
        if (!ok)
            return;

        const bool refChanged = now.measureRef != state.measureRef || ref.getNumItems() == 0;
        const bool groupChanged = now.group != state.group;
        state = now;
        delay.setRange(0.0, juce::jmax(1.0, state.maxDelayMs), 0.5);
        if (!delay.isMouseButtonDown())
            delay.setValue(state.delayMs, juce::dontSendNotification);
        if (groupChanged || !group.hasKeyboardFocus(true)) // 入力中の文字は消さない
            if (const auto t = juce::String::fromUTF8(state.group.c_str()); group.getText() != t)
                group.setText(t, false);
        if (refChanged)
            fillSources();
        autoApply.setToggleState(state.measureAuto, juce::dontSendNotification);
        if (const auto t = juce::String::fromUTF8(state.status.c_str()); statusView.getText() != t)
            statusView.setText(t, false);
    }

    void refreshPlugins()
    {
        const int n = host.getNumSlots();
        const bool countChanged = (int)rows.size() != n;
        while ((int)rows.size() > n)
            rows.pop_back();
        while ((int)rows.size() < n)
        {
            rows.push_back(std::make_unique<MeterPair>());
            plugins.addAndMakeVisible(*rows.back());
        }
        for (int i = 0; i < n; ++i)
        {
            const auto info = host.getSlotInfo(i);
            juce::String name = juce::String(i + 1) + ". " + info.name;
            if (info.stopped)
                name << " " << text("ChainStopped");
            else if (info.missing)
                name << " " << text("ChainMissing");
            else if (info.bypassed)
                name << " " << text("ChainBypassed");
            rows[(size_t)i]->setName(name, info.missing || info.bypassed);
        }
        noPlugins.setVisible(n == 0);

        float sum = 0.0f;
        for (int i = 0; i < n; ++i)
            sum += host.getSlotLoad(i);
        // 帯はどれが重いかの目安。全体が 2% も無いときは、長い帯で重そうに見えないようにする
        const double msPerSample = host.getSampleRate() > 0.0 ? 1000.0 / host.getSampleRate() : 0.0;
        for (int i = 0; i < n; ++i)
        {
            const auto info = host.getSlotInfo(i);
            const float load = host.getSlotLoad(i);
            rows[(size_t)i]->load.set(load, load / juce::jmax(sum, 0.02f), info.latencySamples * msPerSample,
                                      !info.bypassed && !info.missing);
        }
        total.load.set(sum, sum, host.getTotalLatencySamples() * msPerSample, true); // 帯は 100% で振り切れる
        if (countChanged)
            layoutPlugins();
    }

    int scrollGutter() const { return pluginsView.getScrollBarThickness() + 4; }

    void layoutPlugins()
    {
        const int height = MeterPair::rowHeight + 6;
        const int contentHeight = height * (int)rows.size();
        const int width = pluginsView.getWidth() - scrollGutter();
        plugins.setSize(juce::jmax(1, width), juce::jmax(1, contentHeight));
        for (size_t i = 0; i < rows.size(); ++i)
            rows[i]->setBounds(0, height * (int)i, width, MeterPair::rowHeight);
    }

    void timerCallback() override
    {
        if (++ticks % kStateEvery == 0)
            refreshState();
        total.setLevels(host.getChainLevels());
        for (int i = 0; i < juce::jmin((int)rows.size(), host.getNumSlots()); ++i)
            rows[(size_t)i]->setLevels(host.getSlotLevels(i));
    }

    // 開く直前に選択肢を作り直せるコンボボックス
    struct SourceBox : juce::ComboBox
    {
        std::function<void()> beforePopup;
        void showPopup() override
        {
            if (beforePopup)
                beforePopup();
            juce::ComboBox::showPopup();
        }
    };

    static constexpr int timingHeight = 300;

    ChainHost& host;
    TuneState state; // 最後に読んだ設定
    int ticks = 0;

    MeterPair total;
    juce::ToggleButton chainOn { text("TuneChainOn") }, match { text("TuneMatch") };
    juce::Label difference;

    std::vector<std::unique_ptr<MeterPair>> rows;
    juce::Component plugins;
    juce::Viewport pluginsView;
    juce::Label noPlugins;

    juce::GroupComponent timing;
    juce::Label delayLabel, groupLabel, refLabel;
    juce::Slider delay;
    juce::TextEditor group;
    SourceBox ref;
    juce::TextButton measure { text("SyncMeasureStart") }, apply { text("SyncMeasureApply") };
    juce::ToggleButton autoApply { text("SyncMeasureAuto") };
    juce::TextEditor statusView;
    juce::TooltipWindow tooltips { this };

    JUCE_DECLARE_NON_COPYABLE(TuneComponent)
};

} // namespace

//==============================================================================
TuneWindow::TuneWindow(ChainHost& h, const juce::String& title)
    : juce::DocumentWindow(title, juce::Colours::darkgrey,
                           juce::DocumentWindow::closeButton | juce::DocumentWindow::minimiseButton),
      host(h)
{
    setUsingNativeTitleBar(true);
    setContentOwned(new TuneComponent(host), true);
    setResizable(true, false);
    setResizeLimits(440, 480, 2000, 1600);
    centreWithSize(getWidth(), getHeight());
}

TuneWindow::~TuneWindow()
{
    clearContentComponent();
}

void TuneWindow::visibilityChanged()
{
    juce::DocumentWindow::visibilityChanged();
    // 音量合わせは比較用なので、このウィンドウを出している間だけ効かせる
    host.setTuneWindowShowing(isVisible());
    if (auto* c = dynamic_cast<TuneComponent*>(getContentComponent()))
        c->setRunning(isVisible());
}

} // namespace vst3host
