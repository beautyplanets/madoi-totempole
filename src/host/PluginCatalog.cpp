// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// PluginCatalog.cpp
#include "PluginCatalog.h"
#include "RenamedPlugins.h"

#include <set>

// WinModule.cpp
bool vst3host_getThisModulePath(wchar_t* buf, unsigned size);

namespace vst3host {

namespace {

PluginCatalog* g_instance = nullptr;

constexpr const char* kScannerExeName = "MadoiTotemPoleScanner.exe";
constexpr int kScanTimeoutMs = 60 * 1000;         // 通常スキャン: 1 プラグインあたりの制限時間
constexpr int kRecheckTimeoutMs = 5 * 60 * 1000;  // 無視リストからの再チェック: 重いものも待つ

juce::File getThisModuleFile()
{
   #if JUCE_WINDOWS
    static wchar_t buf[32768];
    if (vst3host_getThisModulePath(buf, (unsigned)(sizeof(buf) / sizeof(buf[0]))))
        return juce::File(juce::String(buf));
   #endif
    return {};
}

juce::String describeExitCode(juce::uint32 code)
{
    juce::String s = "exit code 0x" + juce::String::toHexString((juce::int64)code).paddedLeft('0', 8).toUpperCase();
    switch (code)
    {
        case 2:          s << " (bad arguments)"; break;
        case 3:          s << " (exception in plug-in)"; break;
        case 4:          s << " (cannot write result)"; break;
        case 5:          s << " (plug-in file not found)"; break;
        case 0xC0000005: s << " (crash: access violation)"; break;
        case 0xC00000FD: s << " (crash: stack overflow)"; break;
        case 0xC0000409: s << " (crash: stack buffer overrun)"; break;
        case 0xC0000374: s << " (crash: heap corruption)"; break;
        case 0xC000001D: s << " (crash: illegal instruction)"; break;
        case 0xC0000135: s << " (DLL not found)"; break;
        case 0x40010004: s << " (killed)"; break;
        default: break;
    }
    return s;
}

// このホストが扱う形式は VST3 のみ
bool isSupportedFormatName(const juce::String& name)
{
    return name == "VST3";
}

// 一時ファイルを確実に消すための小道具
struct TempFileDeleter
{
    juce::File file;
    ~TempFileDeleter() { file.deleteFile(); }
};

struct ExternalScanResult
{
    enum class Status { ok, failed, cancelled };
    Status status = Status::failed;
    juce::String detail;
    juce::Array<juce::PluginDescription> found;
};

// MadoiTotemPoleScanner.exe でプラグイン 1 ファイルを調べる(どのスレッドから呼んでもよい。結果が出るまで戻らない)
ExternalScanResult runExternalScan(const juce::File& exe,
                                   const juce::String& pluginPath,
                                   const std::function<bool()>& shouldStop,
                                   int timeoutMs)
{
    ExternalScanResult r;

    if (!exe.existsAsFile())
    {
        r.detail = "scanner not found: " + exe.getFullPathName();
        return r;
    }
    if (!juce::File::isAbsolutePath(pluginPath) || !juce::File(pluginPath).exists()) // .vst3 はフォルダのこともある
    {
        r.detail = "plug-in file not found";
        return r;
    }

    TempFileDeleter tmp { juce::File::createTempFile(".MadoiTotemPole-scan.xml") };
    tmp.file.deleteFile();

    juce::ChildProcess proc;
    const juce::StringArray args { exe.getFullPathName(), pluginPath, tmp.file.getFullPathName() };
    if (!proc.start(args, 0)) // 0: 標準出力は受け取らない(読まないパイプが詰まるのを防ぐ)
    {
        r.detail = "cannot start scanner process";
        return r;
    }

    const auto startMs = juce::Time::getMillisecondCounter();
    while (proc.isRunning())
    {
        if (shouldStop && shouldStop())
        {
            proc.kill();
            r.status = ExternalScanResult::Status::cancelled;
            r.detail = "cancelled";
            return r;
        }
        if (juce::Time::getMillisecondCounter() - startMs > (juce::uint32)timeoutMs)
        {
            proc.kill();
            r.detail = "timed out (no response for " + juce::String(timeoutMs / 1000) + " s)";
            return r;
        }
        juce::Thread::sleep(50);
    }

    const auto exitCode = proc.getExitCode();
    if (exitCode != 0)
    {
        r.detail = describeExitCode(exitCode);
        return r;
    }

    if (!tmp.file.existsAsFile() || tmp.file.getSize() == 0)
    {
        r.detail = "scanner produced no result";
        return r;
    }

    auto xml = juce::parseXML(tmp.file);
    if (xml == nullptr || !xml->hasTagName("OBS_VST3_SCAN"))
    {
        r.detail = "invalid result file";
        return r;
    }
    if (!xml->getStringAttribute("file").equalsIgnoreCase(pluginPath))
    {
        r.detail = "result does not match the requested file";
        return r;
    }

    for (auto* e : xml->getChildWithTagNameIterator("PLUGIN"))
    {
        juce::PluginDescription d;
        if (d.loadFromXml(*e) && d.pluginFormatName == "VST3" && d.fileOrIdentifier.isNotEmpty())
            r.found.add(d);
    }

    if (r.found.isEmpty())
    {
        r.detail = "no plug-ins found in file";
        return r;
    }

    r.status = ExternalScanResult::Status::ok;
    r.detail = juce::String(r.found.size()) + " plug-in(s)";
    return r;
}

//==============================================================================
// VST3 形式に「変わったかどうか」の判断だけ差し替えたもの(差分スキャン)。
// JUCE 標準はファイル(バンドルならフォルダ)の更新時刻だけを見るので、
//   - バンドルの中の DLL を差し替えてもフォルダの時刻が変わらず、更新を見逃す
// ことがある。ここでは ScanCache の署名(中のファイルのサイズと時刻)で判断する。
class GuardedVST3Format : public juce::VST3PluginFormat
{
public:
    GuardedVST3Format(ScanCache& c, ScanGuard& g) : cache(c), guard(g) {}

    bool pluginNeedsRescanning(const juce::PluginDescription& d) override
    {
        const auto now = ScanCache::signatureOf(d.fileOrIdentifier);
        juce::String recorded;
        if (cache.get(d.fileOrIdentifier, recorded))
        {
            if (recorded == now)
                return false;
            guard.log("CHANGED  " + d.fileOrIdentifier);
            return true;
        }
        // 記録が無い(この版に上げた直後など): 全部スキャンし直す指定でなければ JUCE 標準の判断に任せ、
        // 変わっていなければ今の署名を記録しておく
        if (!cache.trustsMissing())
            return true;
        const bool changed = juce::VST3PluginFormat::pluginNeedsRescanning(d);
        if (!changed)
            cache.set(d.fileOrIdentifier, now);
        return changed;
    }

private:
    ScanCache& cache;
    ScanGuard& guard;
};

// スキャン結果のパスを、スキャンしたパス(バンドルならフォルダ)にそろえる。
// JUCE は moduleinfo.json の無いバンドルだと中の DLL のパスで登録するため、次回のスキャンで
// 「一覧に無い」と判断されて毎回スキャンし直していた(遅さの主な原因)。
void normalizeFoundPaths(juce::OwnedArray<juce::PluginDescription>& found, const juce::String& file, ScanGuard& guard)
{
    for (auto* d : found)
    {
        if (d == nullptr || d->fileOrIdentifier == file)
            continue;
        if (vst3BundleRootOf(d->fileOrIdentifier).equalsIgnoreCase(file) || d->fileOrIdentifier.equalsIgnoreCase(file))
        {
            d->fileOrIdentifier = file;
            d->lastFileModTime = juce::File(file).getLastModificationTime();
        }
        else
        {
            guard.log("PATH MISMATCH  " + file + "  ->  " + d->fileOrIdentifier);
        }
    }
}

//==============================================================================
// スキャン時に 1 ファイルごとに呼ばれる(JUCE のスキャナから)。
//   - 無視リストに入っていれば読み込まない
//   - 読み込む前にログへ書く
//   - 別プロセスで調べ、落ちた/固まった/読めなかったものは無視リストへ
// 失敗しても true を返す(JUCE 側のブラックリストは使わず、無視リスト 1 本で管理するため)
class GuardedScanner : public juce::KnownPluginList::CustomScanner
{
public:
    GuardedScanner(ScanGuard& g, ScanCache& c, juce::File exe) : guard(g), cache(c), scannerExe(std::move(exe)) {}

    bool findPluginTypesFor(juce::AudioPluginFormat& format,
                            juce::OwnedArray<juce::PluginDescription>& result,
                            const juce::String& file) override
    {
        if (guard.isIgnored(file))
        {
            guard.log("SKIP (ignore list)  " + file);
            return true;
        }

        if (scannerExe.existsAsFile())
        {
            guard.log("SCAN START  " + file);
            const auto r = runExternalScan(scannerExe, file,
                                           [this] { return shouldExit(); }, kScanTimeoutMs);

            switch (r.status)
            {
                case ExternalScanResult::Status::ok:
                    guard.log("SCAN OK  " + file + "  (" + r.detail + ")");
                    for (auto& d : r.found)
                        result.add(new juce::PluginDescription(d));
                    normalizeFoundPaths(result, file, guard);
                    cache.set(file, ScanCache::signatureOf(file));
                    cache.saveIfNeeded();
                    break;
                case ExternalScanResult::Status::cancelled:
                    guard.log("SCAN CANCELLED  " + file);
                    break;
                case ExternalScanResult::Status::failed:
                    guard.log("SCAN FAILED  " + file + "  (" + r.detail + ")");
                    guard.addToIgnoreList(file, r.detail);
                    break;
            }
            return true;
        }

        // スキャナ exe が無いときは OBS 内で読み込む(落ちたら OBS ごと落ちる)。
        // 「スキャン中」印を残しておき、落ちた場合は次回起動時に無視リストへ入れる
        guard.log("SCAN START (in-process)  " + file);
        guard.markInProcessScanStart(file);
        format.findAllTypesForFile(result, file);
        guard.markInProcessScanEnd();

        if (result.isEmpty())
        {
            guard.log("SCAN FAILED (in-process)  " + file + "  (no plug-ins found in file)");
            guard.addToIgnoreList(file, "no plug-ins found in file");
        }
        else
        {
            guard.log("SCAN OK (in-process)  " + file + "  (" + juce::String(result.size()) + " plug-in(s))");
            normalizeFoundPaths(result, file, guard);
            cache.set(file, ScanCache::signatureOf(file));
            cache.saveIfNeeded();
        }
        return true;
    }

private:
    ScanGuard& guard;
    ScanCache& cache;
    juce::File scannerExe;
};

} // namespace

//==============================================================================
// 無視リストのプラグインを 1 つずつ別プロセスで調べ直すスレッド
class PluginCatalog::RecheckThread : public juce::Thread
{
public:
    RecheckThread(PluginCatalog& o, juce::StringArray p)
        : juce::Thread("MadoiTotemPole recheck"), owner(o), paths(std::move(p)), exe(o.scannerExe) {}

    void run() override
    {
        auto& guard = *owner.guard; // guard はこのスレッドより長生きする(~PluginCatalog でスレッドを止めてから壊す)

        for (int i = 0; i < paths.size(); ++i)
        {
            if (threadShouldExit())
                break;

            const auto path = paths[i];
            owner.postStatus(U8S("再チェック中 (") + juce::String(i + 1) + "/" + juce::String(paths.size()) + "): "
                             + juce::File::createFileWithoutCheckingPath(path).getFileName()
                             + U8S("(最大 ") + juce::String(kRecheckTimeoutMs / 60000) + U8S(" 分待ちます)"));

            guard.log("RECHECK START  " + path);
            const auto r = runExternalScan(exe, path,
                                           [this] { return threadShouldExit(); }, kRecheckTimeoutMs);

            if (r.status == ExternalScanResult::Status::cancelled)
            {
                guard.log("RECHECK CANCELLED  " + path);
                break;
            }

            const bool ok = (r.status == ExternalScanResult::Status::ok);
            guard.log(juce::String(ok ? "RECHECK OK  " : "RECHECK FAILED  ") + path + "  (" + r.detail + ")");

            const auto found = r.found;
            const auto detail = r.detail;
            juce::MessageManager::callAsync([path, ok, detail, found] {
                if (PluginCatalog::exists())
                    PluginCatalog::get().applyRecheckResult(path, ok, detail, found);
            });
        }

        owner.postStatus(threadShouldExit() ? U8S("再チェックを中止しました") : U8S("再チェックが終わりました"));
    }

private:
    PluginCatalog& owner;
    juce::StringArray paths;
    juce::File exe;
};

//==============================================================================
namespace {

// 無視リストの表示・再チェック用パネル
class IgnoreListPanel : public juce::Component,
                        private juce::ListBoxModel,
                        private juce::Timer
{
public:
    explicit IgnoreListPanel(PluginCatalog& c) : catalog(c)
    {
        addAndMakeVisible(title);
        title.setFont(juce::FontOptions(16.0f, juce::Font::bold));

        list.setModel(this);
        list.setRowHeight(36);
        addAndMakeVisible(list);

        for (auto* b : { &recheckButton, &removeButton, &checkAllButton,
                         &cancelButton, &openListButton, &openLogButton })
            addAndMakeVisible(b);

        addAndMakeVisible(status);
        status.setJustificationType(juce::Justification::centredLeft);

        recheckButton.onClick = [this] { recheckChecked(); };
        removeButton.onClick = [this] { removeChecked(); };
        checkAllButton.onClick = [this] { toggleAll(); };
        cancelButton.onClick = [this] { catalog.cancelRecheck(); };
        openListButton.onClick = [this] {
            catalog.getScanGuard().ensureIgnoreListExists();
            catalog.getScanGuard().getIgnoreListFile().startAsProcess();
        };
        openLogButton.onClick = [this] {
            auto f = catalog.getScanGuard().getLogFile();
            if (f.existsAsFile())
                f.startAsProcess();
            else
                f.getParentDirectory().revealToUser();
        };

        catalog.onScanStatus = [safe = juce::Component::SafePointer<IgnoreListPanel>(this)](const juce::String& s) {
            if (safe != nullptr)
            {
                safe->baseStatus = s;
                safe->refresh();
            }
        };

        if (!catalog.isOutOfProcessScanning())
            baseStatus = U8S("MadoiTotemPoleScanner.exe が見つからないため、スキャンは OBS 内で行います(再チェックは使えません)");

        refresh();
        startTimer(400);
    }

    ~IgnoreListPanel() override
    {
        catalog.onScanStatus = nullptr;
        list.setModel(nullptr);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced(8);
        title.setBounds(r.removeFromTop(24));
        r.removeFromTop(4);
        status.setBounds(r.removeFromBottom(22));
        r.removeFromBottom(4);

        auto buttons = r.removeFromRight(210);
        r.removeFromRight(8);
        list.setBounds(r);

        auto place = [&buttons](juce::Button& b) {
            b.setBounds(buttons.removeFromTop(26));
            buttons.removeFromTop(4);
        };
        place(recheckButton);
        place(cancelButton);
        place(removeButton);
        place(checkAllButton);
        openLogButton.setBounds(buttons.removeFromBottom(26));
        buttons.removeFromBottom(4);
        openListButton.setBounds(buttons.removeFromBottom(26));
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(getLookAndFeel().findColour(juce::ResizableWindow::backgroundColourId).brighter(0.05f));
    }

private:
    // ---- ListBoxModel ----
    int getNumRows() override { return entries.size(); }

    void paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool selected) override
    {
        if (!juce::isPositiveAndBelow(row, entries.size()))
            return;

        auto& lf = getLookAndFeel();
        if (selected)
            g.fillAll(lf.findColour(juce::TextEditor::highlightColourId).withAlpha(0.5f));

        const auto& e = entries.getReference(row);
        lf.drawTickBox(g, *this, 6.0f, (float)(height - 16) * 0.5f, 16.0f, 16.0f,
                       isChecked(e.path), true, false, false);

        const auto text = lf.findColour(juce::ListBox::textColourId);
        g.setColour(text);
        g.setFont(juce::FontOptions(15.0f));
        g.drawText(juce::File::createFileWithoutCheckingPath(e.path).getFileName(),
                   30, 2, width - 36, height / 2, juce::Justification::centredLeft, true);

        g.setColour(text.withAlpha(0.6f));
        g.setFont(juce::FontOptions(12.0f));
        juce::String sub = e.path;
        if (e.reason.isNotEmpty())
            sub << "   - " << e.reason;
        g.drawText(sub, 30, height / 2, width - 36, height / 2 - 2, juce::Justification::centredLeft, true);
    }

    void listBoxItemClicked(int row, const juce::MouseEvent&) override
    {
        if (!juce::isPositiveAndBelow(row, entries.size()))
            return;
        const auto& path = entries.getReference(row).path;
        if (isChecked(path))
            checked.removeString(path, true);
        else
            checked.add(path);
        list.repaintRow(row);
        updateButtons();
    }

    // ----
    bool isChecked(const juce::String& path) const { return checked.contains(path, true); }

    void refresh()
    {
        entries = catalog.getScanGuard().getEntries();

        // 無くなった項目のチェックは外す
        juce::StringArray keep;
        for (auto& e : entries)
            if (isChecked(e.path))
                keep.add(e.path);
        checked = keep;

        list.updateContent();
        list.repaint();
        title.setText(U8S("無視リスト(スキャン時に読み込まないプラグイン): ") + juce::String(entries.size()) + U8S(" 件"),
                      juce::dontSendNotification);
        updateButtons();
        updateStatus();
    }

    void updateButtons()
    {
        const bool running = catalog.isRecheckRunning();
        const bool any = checked.size() > 0;
        recheckButton.setEnabled(!running && any && catalog.isOutOfProcessScanning());
        removeButton.setEnabled(!running && any);
        checkAllButton.setEnabled(!running && entries.size() > 0);
        cancelButton.setEnabled(running);
    }

    void updateStatus()
    {
        juce::String s = baseStatus;
        if (catalog.isRecheckRunning())
            s << juce::String::repeatedString(".", 1 + (dots % 3)); // 動いていることが分かるように
        status.setText(s, juce::dontSendNotification);
    }

    void timerCallback() override
    {
        ++dots;
        if (catalog.isRecheckRunning())
        {
            updateStatus();
        }
        else if (dots % 5 == 0)
        {
            // 無視リストを手で編集した場合にも追従する
            refresh();
        }
        else if (cancelButton.isEnabled())
        {
            updateButtons();
        }
    }

    void recheckChecked()
    {
        if (checked.isEmpty())
            return;
        if (catalog.startRecheck(checked))
        {
            baseStatus = U8S("再チェックを開始しました");
            updateButtons();
            updateStatus();
        }
    }

    void removeChecked()
    {
        auto& guard = catalog.getScanGuard();
        for (auto& p : checked)
            guard.removeFromIgnoreList(p, "removed by user");
        checked.clear();
        baseStatus = U8S("リストから外しました。次回のスキャンで読み込みます");
        refresh();
    }

    void toggleAll()
    {
        if (checked.size() == entries.size())
            checked.clear();
        else
        {
            checked.clear();
            for (auto& e : entries)
                checked.add(e.path);
        }
        list.repaint();
        updateButtons();
    }

    PluginCatalog& catalog;
    juce::Label title;
    juce::ListBox list;
    juce::Array<ScanGuard::Entry> entries;
    juce::StringArray checked;
    juce::String baseStatus;
    int dots = 0;

    juce::TextButton recheckButton { U8S("チェックした項目を再チェック") };
    juce::TextButton cancelButton { U8S("再チェックを中止") };
    juce::TextButton removeButton { U8S("チェックした項目をリストから外す") };
    juce::TextButton checkAllButton { U8S("全部チェック / 全部外す") };
    juce::TextButton openListButton { U8S("無視リストを開く(テキスト)") };
    juce::TextButton openLogButton { U8S("スキャンログを開く") };
    juce::Label status;

    JUCE_DECLARE_NON_COPYABLE(IgnoreListPanel)
};

// 形式ごとのスキャン対象フォルダ。追加・削除・並べ替えのたびに即保存する
class ScanFoldersPanel : public juce::Component,
                         private juce::ListBoxModel
{
public:
    ScanFoldersPanel(PluginCatalog& c, juce::AudioPluginFormat& f, std::function<void(const juce::StringArray&)> scanFn)
        : catalog(c), format(f), startScan(std::move(scanFn))
    {
        path = catalog.getScanPath(format);

        addAndMakeVisible(title);
        title.setFont(juce::FontOptions(15.0f, juce::Font::bold));
        title.setText(format.getName() + U8S(" のスキャン対象フォルダ"),
                      juce::dontSendNotification);

        list.setModel(this);
        list.setRowHeight(22);
        addAndMakeVisible(list);

        for (auto* b : { &addButton, &removeButton, &upButton, &downButton, &defaultButton, &scanButton, &fullScanButton })
            addAndMakeVisible(b);

        addButton.onClick = [this] { chooseFolder(); };
        removeButton.onClick = [this] {
            const int row = list.getSelectedRow();
            if (juce::isPositiveAndBelow(row, path.getNumPaths()))
            {
                path.remove(row);
                changed();
            }
        };
        upButton.onClick = [this] { moveSelected(-1); };
        downButton.onClick = [this] { moveSelected(+1); };
        defaultButton.onClick = [this] {
            path = format.getDefaultLocationsToSearch();
            changed();
        };
        scanButton.onClick = [this] { scan(); };
        fullScanButton.onClick = [this] {
            catalog.forceFullRescan();
            scan();
        };
        fullScanButton.setTooltip(U8S("変わっていないプラグインも含めて、すべて読み込み直します(時間がかかります)"));

        updateButtons();
    }

    ~ScanFoldersPanel() override { list.setModel(nullptr); }

    void resized() override
    {
        auto r = getLocalBounds().reduced(8, 4);
        title.setBounds(r.removeFromTop(22));
        auto buttons = r.removeFromRight(190);
        r.removeFromRight(8);
        list.setBounds(r);

        for (auto* b : { &addButton, &removeButton, &upButton, &downButton, &defaultButton })
        {
            b->setBounds(buttons.removeFromTop(24));
            buttons.removeFromTop(3);
        }
        scanButton.setBounds(buttons.removeFromBottom(28));
        buttons.removeFromBottom(4);
        fullScanButton.setBounds(buttons.removeFromBottom(24));
    }

private:
    int getNumRows() override { return path.getNumPaths(); }

    void paintListBoxItem(int row, juce::Graphics& g, int width, int height, bool selected) override
    {
        auto& lf = getLookAndFeel();
        if (selected)
            g.fillAll(lf.findColour(juce::TextEditor::highlightColourId));
        const auto raw = path.getRawString(row);
        const bool exists = juce::File::isAbsolutePath(raw) && juce::File(raw).isDirectory();
        auto colour = lf.findColour(juce::ListBox::textColourId);
        g.setColour(exists ? colour : colour.withAlpha(0.45f));
        g.setFont(juce::FontOptions(14.0f));
        g.drawText(raw + (exists ? juce::String() : U8S("  (見つかりません)")),
                   6, 0, width - 12, height, juce::Justification::centredLeft, true);
    }

    void selectedRowsChanged(int) override { updateButtons(); }

    void updateButtons()
    {
        const int row = list.getSelectedRow();
        const int n = path.getNumPaths();
        const bool has = juce::isPositiveAndBelow(row, n);
        removeButton.setEnabled(has);
        upButton.setEnabled(has && row > 0);
        downButton.setEnabled(has && row < n - 1);
        scanButton.setEnabled(n > 0);
        fullScanButton.setEnabled(n > 0);
    }

    // 変更のたびに即保存
    void changed()
    {
        catalog.saveScanPath(format, path);
        list.updateContent();
        list.repaint();
        updateButtons();
    }

    void moveSelected(int delta)
    {
        const int row = list.getSelectedRow();
        const int to = row + delta;
        if (!juce::isPositiveAndBelow(row, path.getNumPaths()) || !juce::isPositiveAndBelow(to, path.getNumPaths()))
            return;
        const auto f = path[row];
        path.remove(row);
        path.add(f, to);
        changed();
        list.selectRow(to);
    }

    void chooseFolder()
    {
        auto start = path.getNumPaths() > 0 ? path[path.getNumPaths() - 1]
                                            : juce::File::getSpecialLocation(juce::File::globalApplicationsDirectory);
        chooser = std::make_unique<juce::FileChooser>(U8S("スキャン対象に追加するフォルダ"), start);
        juce::Component::SafePointer<ScanFoldersPanel> safe(this);
        chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                             [safe](const juce::FileChooser& fc) {
                                 if (safe == nullptr)
                                     return;
                                 const auto dir = fc.getResult();
                                 if (dir.isDirectory() && safe->path.addIfNotAlreadyThere(dir))
                                 {
                                     safe->changed(); // 追加した時点で保存
                                     safe->list.selectRow(safe->path.getNumPaths() - 1);
                                 }
                             });
    }

    void scan()
    {
        // 保存済みのフォルダからファイル一覧を作って渡す(JUCE のフォルダ選択ダイアログは出さない)
        const auto files = format.searchPathsForPlugins(path, true, false);
        if (files.isEmpty())
        {
            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::InfoIcon, U8S("スキャン"),
                                                   U8S("対象フォルダにプラグインが見つかりませんでした。"));
            return;
        }
        catalog.getScanGuard().log("SCAN REQUEST  " + juce::String(files.size()) + " file(s), "
                                   + juce::String(catalog.getScanCache().size()) + " in scan cache");
        if (startScan)
            startScan(files);
    }

    PluginCatalog& catalog;
    juce::AudioPluginFormat& format;
    std::function<void(const juce::StringArray&)> startScan;
    juce::FileSearchPath path;
    std::unique_ptr<juce::FileChooser> chooser;

    juce::Label title;
    juce::ListBox list;
    juce::TextButton addButton { U8S("フォルダを追加...") };
    juce::TextButton removeButton { U8S("削除") };
    juce::TextButton upButton { U8S("上へ") };
    juce::TextButton downButton { U8S("下へ") };
    juce::TextButton defaultButton { U8S("既定のフォルダに戻す") };
    juce::TextButton scanButton { U8S("このフォルダ群をスキャン") };
    juce::TextButton fullScanButton { U8S("全部スキャンし直す") };

    JUCE_DECLARE_NON_COPYABLE(ScanFoldersPanel)
};

class ScanFoldersPage : public juce::Component
{
public:
    ScanFoldersPage(PluginCatalog& catalog, std::function<void(juce::AudioPluginFormat&, const juce::StringArray&)> scanFn)
    {
        addAndMakeVisible(note);
        note.setText(U8S("フォルダの追加・削除はその場で保存されます。スキャンは「このフォルダ群をスキャン」から。"),
                     juce::dontSendNotification);
        note.setJustificationType(juce::Justification::topLeft);

        for (auto* f : catalog.getFormatManager().getFormats())
        {
            if (!isSupportedFormatName(f->getName()))
                continue;
            auto* fmt = f;
            panels.add(new ScanFoldersPanel(catalog, *fmt, [scanFn, fmt](const juce::StringArray& files) {
                scanFn(*fmt, files);
            }));
            addAndMakeVisible(panels.getLast());
        }
    }

    void resized() override
    {
        auto r = getLocalBounds();
        note.setBounds(r.removeFromTop(40).reduced(8, 4));
        if (panels.isEmpty())
            return;
        const int h = r.getHeight() / panels.size();
        for (auto* p : panels)
            p->setBounds(r.removeFromTop(h));
    }

private:
    juce::Label note;
    juce::OwnedArray<ScanFoldersPanel> panels;
};

// タブ: プラグイン一覧 / スキャン対象フォルダ / 無視リスト
class ScannerContent : public juce::Component
{
public:
    ScannerContent(PluginCatalog& catalog, juce::PropertiesFile* props)
        : tabs(juce::TabbedButtonBar::TabsAtTop)
    {
        pluginList = new juce::PluginListComponent(catalog.getFormatManager(), catalog.getKnownList(),
                                                   juce::File(), // JUCE の dead man's pedal は使わない(無視リストで管理する)
                                                   props, false);
        pluginList->setOptionsButtonText(U8S("その他の操作"));
        // 別プロセススキャンなら OBS 内でプラグインを読み込まないので、バックグラウンドで回してよい
        if (catalog.isOutOfProcessScanning())
            pluginList->setNumberOfThreadsForScanning(1);

        auto* list = pluginList;
        juce::Component::SafePointer<ScannerContent> safe(this);
        auto* folders = new ScanFoldersPage(catalog, [safe, list](juce::AudioPluginFormat& f, const juce::StringArray& files) {
            if (safe == nullptr)
                return;
            safe->tabs.setCurrentTabIndex(0); // 進捗が見えるように一覧タブへ
            list->scanFor(f, files);
        });

        const auto bg = getLookAndFeel().findColour(juce::ResizableWindow::backgroundColourId);
        tabs.addTab(U8S("プラグイン一覧"), bg, pluginList, true);
        tabs.addTab(U8S("スキャン対象フォルダ"), bg, folders, true);
        tabs.addTab(U8S("無視リスト"), bg, new IgnoreListPanel(catalog), true);
        addAndMakeVisible(tabs);
        setSize(880, 640);
    }

    void resized() override { tabs.setBounds(getLocalBounds()); }

private:
    juce::TabbedComponent tabs;
    juce::PluginListComponent* pluginList = nullptr; // tabs が所有
};

} // namespace

//==============================================================================
class PluginCatalog::ScannerWindow : public juce::DocumentWindow
{
public:
    explicit ScannerWindow(PluginCatalog& owner)
        : juce::DocumentWindow(U8S("VST プラグイン一覧 / スキャン"),
                               juce::Colours::darkgrey,
                               juce::DocumentWindow::closeButton | juce::DocumentWindow::minimiseButton)
    {
        setUsingNativeTitleBar(true);
        setContentOwned(new ScannerContent(owner, owner.properties.get()), true);
        setResizable(true, false);
        setResizeLimits(640, 520, 3000, 2000);
        centreWithSize(getWidth(), getHeight());
    }

    void closeButtonPressed() override { setVisible(false); }
};

//==============================================================================
void PluginCatalog::create(const juce::File& dir)
{
    if (g_instance == nullptr)
        g_instance = new PluginCatalog(dir);
}

void PluginCatalog::destroy()
{
    delete g_instance;
    g_instance = nullptr;
}

PluginCatalog& PluginCatalog::get()
{
    jassert(g_instance != nullptr);
    return *g_instance;
}

bool PluginCatalog::exists()
{
    return g_instance != nullptr;
}

PluginCatalog::PluginCatalog(const juce::File& dir)
    : configDir(dir)
{
    configDir.createDirectory();
    listFile = configDir.getChildFile("known-plugins.xml");
    guard = std::make_unique<ScanGuard>(configDir);

    // 前回スキャン中に OBS が落ちていたら、そのプラグインを無視リストへ
    guard->recoverFromCrash(configDir.getChildFile("scan-in-progress.txt"));

    // 差分スキャンのため、VST3 形式は「変わったかどうか」の判断を差し替えたものを使う(扱うのは VST3 のみ)
    scanCache = std::make_unique<ScanCache>(configDir.getChildFile("scan-cache.txt"));
    formatManager.addFormat(std::make_unique<GuardedVST3Format>(*scanCache, *guard));

    juce::PropertiesFile::Options opt;
    opt.applicationName = "MadoiTotemPole";
    opt.filenameSuffix = ".settings";
    opt.storageFormat = juce::PropertiesFile::storeAsXML;
    properties = std::make_unique<juce::PropertiesFile>(configDir.getChildFile("scanner.settings"), opt);

    if (listFile.existsAsFile())
        if (auto xml = juce::parseXML(listFile))
            knownList.recreateFromXml(*xml);

    migrateJuceBlacklist();
    purgeUnsupportedFormats();
    migrateBundlePaths();
    migrateRenamedPlugins();

    // スキャナ exe が DLL と同じフォルダにあれば、スキャンは別プロセスで行う
    scannerExe = getThisModuleFile().getSiblingFile(kScannerExeName);
    guard->log(isOutOfProcessScanning() ? "scanner: out-of-process (" + scannerExe.getFullPathName() + ")"
                                        : juce::String("scanner: in-process (MadoiTotemPoleScanner.exe not found)"));
    knownList.setCustomScanner(std::make_unique<GuardedScanner>(*guard, *scanCache, scannerExe));

    knownList.addChangeListener(this);
}

PluginCatalog::~PluginCatalog()
{
    onScanStatus = nullptr;
    scannerWindow.reset();

    if (recheckThread != nullptr)
        recheckThread->stopThread(juce::Seconds { 10.0 }); // 子プロセスは 50ms 以内に kill される

    knownList.removeChangeListener(this);
    saveList();
    if (properties != nullptr)
        properties->saveIfNeeded();

    knownList.setCustomScanner(nullptr); // guard を参照しているので guard より先に外す
    scanCache->saveIfNeeded();
}

void PluginCatalog::migrateJuceBlacklist()
{
    // 旧バージョンで JUCE 側のブラックリストに入ったものは無視リストへ移す(リストを 1 本にするため)
    const auto old = knownList.getBlacklistedFiles();
    for (auto& f : old)
        guard->addToIgnoreList(f, "moved from previous blacklist");
    if (!old.isEmpty())
        knownList.clearBlacklistedFiles();
}

void PluginCatalog::purgeUnsupportedFormats()
{
    // 扱うのは VST3 だけ。旧バージョンが残した、ほかの形式の登録・無視リスト・スキャン対象フォルダを片付ける
    int removedTypes = 0;
    for (auto& d : knownList.getTypes())
    {
        if (d.pluginFormatName != "VST3")
        {
            knownList.removeType(d);
            ++removedTypes;
        }
    }

    const int removedIgnored = guard->purgeEntries(
        [](const juce::String& path) { return !path.endsWithIgnoreCase(".vst3"); },
        "not a VST3 plug-in");

    if (properties->containsKey("lastPluginScanPath_VST"))
    {
        properties->removeValue("lastPluginScanPath_VST");
        properties->save();
    }

    if (removedTypes > 0 || removedIgnored > 0)
        guard->log("FORMAT CLEANUP  removed " + juce::String(removedTypes) + " plug-in(s) from list, "
                   + juce::String(removedIgnored) + " ignore-list entr(ies)");
}

void PluginCatalog::migrateBundlePaths()
{
    // 旧版はバンドルの中の DLL のパスで登録していた。バンドルのパスに付け替える(同じものは 1 件にまとまる)。
    // 登録時から変わっていないものは今の署名を記録し、次のスキャンで読み直さないようにする
    int moved = 0;
    for (auto d : knownList.getTypes())
    {
        if (d.pluginFormatName != "VST3")
            continue;
        const auto bundle = vst3BundleRootOf(d.fileOrIdentifier);
        if (bundle.isEmpty())
            continue;
        const bool unchanged = juce::File(d.fileOrIdentifier).getLastModificationTime() == d.lastFileModTime;
        auto nd = d;
        nd.fileOrIdentifier = bundle;
        nd.lastFileModTime = juce::File(bundle).getLastModificationTime();
        knownList.removeType(d);
        knownList.addType(nd);
        scanCache->set(bundle, unchanged ? ScanCache::signatureOf(bundle) : juce::String("stale"));
        ++moved;
    }
    if (moved > 0)
    {
        guard->log("PATH MIGRATION  " + juce::String(moved) + " entr(ies) now use the bundle path");
        scanCache->saveIfNeeded();
        saveList();
    }
}

void PluginCatalog::migrateRenamedPlugins()
{
    // 名前の変わったプラグインの登録を、新しいファイルへ付け替える。
    // 中身は読んでいないので「変わった」印を付けておき、次のスキャンで読み直す
    int moved = 0;
    for (auto& d : knownList.getTypes())
    {
        auto nd = d;
        if (!followRenamedPlugin(nd, knownList.getTypes()))
            continue;
        knownList.removeType(d);
        nd.lastFileModTime = juce::File(nd.fileOrIdentifier).getLastModificationTime();
        knownList.addType(nd);
        scanCache->remove(d.fileOrIdentifier);
        scanCache->set(nd.fileOrIdentifier, "stale");
        guard->log("RENAMED  " + d.name + " -> " + nd.name + "  (" + nd.fileOrIdentifier + ")");
        ++moved;
    }
    if (moved > 0)
    {
        scanCache->saveIfNeeded();
        saveList();
    }
}

void PluginCatalog::forceFullRescan()
{
    scanCache->clear();
    scanCache->saveIfNeeded();
    guard->log("SCAN CACHE CLEARED (next scan rescans everything)");
}

juce::Array<juce::PluginDescription> PluginCatalog::getAvailableTypes() const
{
    juce::Array<juce::PluginDescription> result;
    for (auto& d : knownList.getTypes())
        if (isSupportedFormatName(d.pluginFormatName))
            result.add(d);
    return result;
}

void PluginCatalog::showScanner()
{
    if (scannerWindow == nullptr)
        scannerWindow = std::make_unique<ScannerWindow>(*this);

    scannerWindow->setVisible(true);
    scannerWindow->toFront(true);
}

//==============================================================================
juce::FileSearchPath PluginCatalog::getScanPath(juce::AudioPluginFormat& format)
{
    return juce::PluginListComponent::getLastSearchPath(*properties, format);
}

void PluginCatalog::saveScanPath(juce::AudioPluginFormat& format, const juce::FileSearchPath& path)
{
    // JUCE 標準のスキャン画面と同じキー(lastPluginScanPath_<形式名>)に書くので、両者で設定を共有する
    juce::PluginListComponent::setLastSearchPath(*properties, format, path);
    const bool ok = properties->save(); // 遅延保存ではなく、その場でファイルに書く
    guard->log("SCAN PATH " + juce::String(ok ? "SAVED" : "SAVE FAILED") + " (" + format.getName() + "): "
               + path.toString());
}

//==============================================================================
bool PluginCatalog::startRecheck(const juce::StringArray& pluginPaths)
{
    if (!isOutOfProcessScanning() || pluginPaths.isEmpty() || isRecheckRunning())
        return false;

    if (recheckThread != nullptr)
        recheckThread->stopThread(juce::Seconds { 1.0 }); // 終わっているはずだが念のため

    recheckThread = std::make_unique<RecheckThread>(*this, pluginPaths);
    return recheckThread->startThread();
}

bool PluginCatalog::isRecheckRunning() const
{
    return recheckThread != nullptr && recheckThread->isThreadRunning();
}

void PluginCatalog::cancelRecheck()
{
    if (recheckThread != nullptr)
        recheckThread->signalThreadShouldExit();
}

void PluginCatalog::applyRecheckResult(const juce::String& path, bool ok, const juce::String& detail,
                                       const juce::Array<juce::PluginDescription>& found)
{
    const auto name = juce::File::createFileWithoutCheckingPath(path).getFileName();

    if (ok)
    {
        juce::OwnedArray<juce::PluginDescription> fixed;
        for (auto& d : found)
            fixed.add(new juce::PluginDescription(d));
        normalizeFoundPaths(fixed, path, *guard);
        for (auto* d : fixed)
            knownList.addType(*d);
        scanCache->set(path, ScanCache::signatureOf(path));
        scanCache->saveIfNeeded();
        guard->removeFromIgnoreList(path, "recheck OK");
        postStatus(U8S("OK: ") + name + U8S(" を無視リストから外し、一覧に登録しました"));
    }
    else
    {
        postStatus(U8S("失敗: ") + name + " (" + detail + U8S(")。無視リストに残します"));
    }
}

void PluginCatalog::postStatus(const juce::String& status)
{
    // どのスレッドからでも呼べるように、必ずメッセージスレッド経由で UI に渡す
    juce::MessageManager::callAsync([status] {
        if (PluginCatalog::exists() && PluginCatalog::get().onScanStatus)
            PluginCatalog::get().onScanStatus(status);
    });
}

void PluginCatalog::changeListenerCallback(juce::ChangeBroadcaster*)
{
    saveList();
}

void PluginCatalog::saveList()
{
    if (auto xml = knownList.createXml())
        xml->writeTo(listFile);
}

} // namespace vst3host
