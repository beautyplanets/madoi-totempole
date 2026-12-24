// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// ScanGuard.cpp
#include "ScanGuard.h"
#include "HostLog.h"

namespace vst3host {

namespace {
constexpr juce::int64 kMaxLogBytes = 1024 * 1024; // これを超えたら scan.old.log に回す

const char* const kIgnoreHeader =
    "# MadoiTotemPole ignore list\r\n"
    "# Plug-ins listed here are never loaded during scanning.\r\n"
    "# Delete a line to retry that plug-in on the next scan.\r\n"
    "# Lines starting with '#' are comments. One plug-in path per line.\r\n"
    "\r\n";
} // namespace

ScanGuard::ScanGuard(const juce::File& dir)
{
    dir.createDirectory();
    logFile = dir.getChildFile("scan.log");
    oldLogFile = dir.getChildFile("scan.old.log");
    ignoreFile = dir.getChildFile("ignore-list.txt");
    pendingFile = dir.getChildFile("scan-pending.txt");

    if (logFile.getSize() > kMaxLogBytes)
    {
        oldLogFile.deleteFile();
        logFile.moveFileTo(oldLogFile);
    }
}

juce::String ScanGuard::timestamp()
{
    return juce::Time::getCurrentTime().formatted("%Y-%m-%d %H:%M:%S");
}

void ScanGuard::log(const juce::String& message)
{
    {
        const juce::ScopedLock sl(lock);
        // appendText は開いて書いて閉じる。直後にプロセスが落ちても内容は残る
        logFile.appendText(timestamp() + "  " + message + "\r\n", false, false, nullptr);
    }
    hostLog(message);
}

void ScanGuard::ensureIgnoreListExists()
{
    const juce::ScopedLock sl(lock);
    if (!ignoreFile.existsAsFile())
        ignoreFile.replaceWithText(kIgnoreHeader, false, false, nullptr);
}

juce::StringArray ScanGuard::readIgnoreEntries()
{
    juce::StringArray lines, entries;
    {
        const juce::ScopedLock sl(lock);
        if (!ignoreFile.existsAsFile())
            return entries;
        ignoreFile.readLines(lines);
    }

    for (auto& l : lines)
    {
        auto t = l.trim().unquoted().trim(); // パスを "..." で囲んで書かれても受け付ける
        if (t.isEmpty() || t.startsWithChar('#'))
            continue;
        entries.add(t);
    }
    return entries;
}

bool ScanGuard::samePath(const juce::String& entry, const juce::String& pluginPath)
{
    if (entry.equalsIgnoreCase(pluginPath))
        return true;
    // Windows のパスは大文字小文字を区別しない。区切り文字(/ と \)の違いも吸収する
    if (juce::File::isAbsolutePath(entry) && juce::File::isAbsolutePath(pluginPath))
        return juce::File(entry).getFullPathName().equalsIgnoreCase(juce::File(pluginPath).getFullPathName());
    return false;
}

bool ScanGuard::isIgnored(const juce::String& pluginPath)
{
    for (auto& e : readIgnoreEntries())
        if (samePath(e, pluginPath))
            return true;
    return false;
}

juce::Array<ScanGuard::Entry> ScanGuard::getEntries()
{
    juce::StringArray lines;
    {
        const juce::ScopedLock sl(lock);
        if (ignoreFile.existsAsFile())
            ignoreFile.readLines(lines);
    }

    juce::Array<Entry> result;
    juce::String lastComment;
    for (auto& l : lines)
    {
        const auto t = l.trim();
        if (t.isEmpty())
        {
            lastComment.clear();
            continue;
        }
        if (t.startsWithChar('#'))
        {
            lastComment = t.substring(1).trim();
            continue;
        }
        result.add({ t.unquoted().trim(), lastComment });
        lastComment.clear();
    }
    return result;
}

bool ScanGuard::removeFromIgnoreList(const juce::String& pluginPath, const juce::String& why)
{
    bool removed = false;
    {
        const juce::ScopedLock sl(lock);
        if (!ignoreFile.existsAsFile())
            return false;

        juce::StringArray lines, out;
        ignoreFile.readLines(lines);

        for (auto& l : lines)
        {
            const auto t = l.trim();
            if (t.isNotEmpty() && !t.startsWithChar('#') && samePath(t.unquoted().trim(), pluginPath))
            {
                // 直前の理由コメント(自動で書いた「# 日時  理由」形式のもの)も消す
                if (out.size() > 0 && out[out.size() - 1].trim().startsWith("# 2"))
                    out.remove(out.size() - 1);
                removed = true;
                continue;
            }
            out.add(l);
        }

        // readLines は最後の改行の後に空行を作ることがあるので、末尾の空行を整理する
        while (out.size() > 0 && out[out.size() - 1].trim().isEmpty())
            out.remove(out.size() - 1);

        if (removed)
        {
            auto tmp = ignoreFile.getSiblingFile(ignoreFile.getFileName() + ".tmp");
            if (!tmp.replaceWithText(out.joinIntoString("\r\n") + "\r\n", false, false, nullptr)
                || !tmp.moveFileTo(ignoreFile))
            {
                tmp.deleteFile();
                removed = false;
            }
        }
    }

    if (removed)
        log("IGNORE-LIST REMOVE  " + pluginPath + "  (" + why + ")");
    return removed;
}

int ScanGuard::getIgnoredCount()
{
    return readIgnoreEntries().size();
}

void ScanGuard::addToIgnoreList(const juce::String& pluginPath, const juce::String& reason)
{
    if (isIgnored(pluginPath))
        return;

    ensureIgnoreListExists();
    {
        const juce::ScopedLock sl(lock);
        ignoreFile.appendText("# " + timestamp() + "  " + reason + "\r\n" + pluginPath + "\r\n",
                              false, false, nullptr);
    }
    log("IGNORE-LIST ADD  " + pluginPath + "  (" + reason + ")");
}

int ScanGuard::purgeEntries(const std::function<bool(const juce::String&)>& shouldRemove, const juce::String& why)
{
    int removed = 0;
    {
        const juce::ScopedLock sl(lock);
        if (!ignoreFile.existsAsFile())
            return 0;

        juce::StringArray lines, out;
        ignoreFile.readLines(lines);

        for (auto& l : lines)
        {
            const auto t = l.trim();
            if (t.isNotEmpty() && !t.startsWithChar('#') && shouldRemove(t.unquoted().trim()))
            {
                if (out.size() > 0 && out[out.size() - 1].trim().startsWith("# 2"))
                    out.remove(out.size() - 1);
                ++removed;
                continue;
            }
            out.add(l);
        }

        while (out.size() > 0 && out[out.size() - 1].trim().isEmpty())
            out.remove(out.size() - 1);

        if (removed > 0)
        {
            auto tmp = ignoreFile.getSiblingFile(ignoreFile.getFileName() + ".tmp");
            if (!tmp.replaceWithText(out.joinIntoString("\r\n") + "\r\n", false, false, nullptr)
                || !tmp.moveFileTo(ignoreFile))
            {
                tmp.deleteFile();
                removed = 0;
            }
        }
    }

    if (removed > 0)
        log("IGNORE-LIST PURGE  " + juce::String(removed) + " entr(ies)  (" + why + ")");
    return removed;
}

void ScanGuard::markInProcessScanStart(const juce::String& pluginPath)
{
    const juce::ScopedLock sl(lock);
    pendingFile.replaceWithText(pluginPath, false, false, nullptr);
}

void ScanGuard::markInProcessScanEnd()
{
    const juce::ScopedLock sl(lock);
    pendingFile.deleteFile();
}

void ScanGuard::recoverFromCrash(const juce::File& legacyDeadMansPedal)
{
    // 自前の「スキャン中」印
    if (pendingFile.existsAsFile())
    {
        const auto path = pendingFile.loadFileAsString().trim();
        pendingFile.deleteFile();
        if (path.isNotEmpty())
        {
            log("RECOVER  OBS stopped while scanning: " + path);
            addToIgnoreList(path, "OBS crashed while scanning this plug-in");
        }
    }

    // 旧バージョン(JUCE の dead man's pedal)が残したファイル
    if (legacyDeadMansPedal.existsAsFile())
    {
        juce::StringArray lines;
        legacyDeadMansPedal.readLines(lines);
        legacyDeadMansPedal.deleteFile();
        for (auto& l : lines)
        {
            const auto path = l.trim();
            if (path.isEmpty())
                continue;
            log("RECOVER  OBS stopped while scanning (previous version): " + path);
            addToIgnoreList(path, "OBS crashed while scanning this plug-in");
        }
    }
}

} // namespace vst3host
