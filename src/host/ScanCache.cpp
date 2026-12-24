// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// ScanCache.cpp
#include "ScanCache.h"

namespace vst3host {

ScanCache::ScanCache(const juce::File& f) : file(f)
{
    load();
}

ScanCache::~ScanCache()
{
    saveIfNeeded();
}

void ScanCache::load()
{
    const juce::ScopedLock sl(lock);
    entries.clear();
    trustMissing = true;
    if (!file.existsAsFile())
        return;

    juce::StringArray lines;
    file.readLines(lines);
    for (auto& line : lines)
    {
        if (line.startsWith("#"))
        {
            if (line.contains("trust=0"))
                trustMissing = false;
            continue;
        }
        const int tab = line.indexOfChar('\t');
        if (tab <= 0)
            continue;
        const auto sig = line.substring(0, tab);
        const auto path = line.substring(tab + 1).trim();
        if (path.isNotEmpty())
            entries[keyOf(path)] = { path, sig };
    }
}

void ScanCache::saveIfNeeded()
{
    const juce::ScopedLock sl(lock);
    if (!dirty)
        return;
    juce::String text;
    text << "# MadoiTotemPole scan cache (signature<TAB>path)  trust=" << (trustMissing ? "1" : "0") << "\r\n";
    for (auto& [key, v] : entries)
        text << v.second << "\t" << v.first << "\r\n";
    if (file.replaceWithText(text, false, false, "\r\n"))
        dirty = false;
}

int ScanCache::size()
{
    const juce::ScopedLock sl(lock);
    return (int)entries.size();
}

bool ScanCache::get(const juce::String& path, juce::String& signature)
{
    const juce::ScopedLock sl(lock);
    auto it = entries.find(keyOf(path));
    if (it == entries.end())
        return false;
    signature = it->second.second;
    return true;
}

void ScanCache::set(const juce::String& path, const juce::String& signature)
{
    const juce::ScopedLock sl(lock);
    auto& e = entries[keyOf(path)];
    if (e.first == path && e.second == signature)
        return;
    e = { path, signature };
    dirty = true;
}

void ScanCache::remove(const juce::String& path)
{
    const juce::ScopedLock sl(lock);
    if (entries.erase(keyOf(path)) > 0)
        dirty = true;
}

bool ScanCache::trustsMissing()
{
    const juce::ScopedLock sl(lock);
    return trustMissing;
}

void ScanCache::clear()
{
    const juce::ScopedLock sl(lock);
    entries.clear();
    trustMissing = false;
    dirty = true;
}

juce::String ScanCache::signatureOf(const juce::String& pluginPath)
{
    const juce::File f(pluginPath);
    if (f.existsAsFile())
        return "f:" + juce::String(f.getSize()) + ":" + juce::String(f.getLastModificationTime().toMilliseconds());
    if (!f.isDirectory())
        return "missing";

    juce::int64 total = 0, latest = 0;
    int count = 0;
    auto add = [&](juce::int64 size, juce::Time t) {
        total += size;
        latest = juce::jmax(latest, t.toMilliseconds());
        ++count;
    };

    const auto contents = f.getChildFile("Contents");
    const auto bin = contents.getChildFile("x86_64-win");
    if (bin.isDirectory())
        for (const auto& e : juce::RangedDirectoryIterator(bin, true, "*", juce::File::findFiles))
            add(e.getFileSize(), e.getModificationTime());
    for (const auto& mi : { contents.getChildFile("Resources").getChildFile("moduleinfo.json"),
                            contents.getChildFile("moduleinfo.json") })
        if (mi.existsAsFile())
            add(mi.getSize(), mi.getLastModificationTime());
    if (count == 0 && contents.isDirectory()) // 形が違うバンドル: Contents 直下だけ見る
        for (const auto& e : juce::RangedDirectoryIterator(contents, false, "*", juce::File::findFiles))
            add(e.getFileSize(), e.getModificationTime());

    return "d:" + juce::String(count) + ":" + juce::String(total) + ":" + juce::String(latest);
}

juce::String vst3BundleRootOf(const juce::String& path)
{
    const juce::File p(path);
    for (auto q = p.getParentDirectory(); q != q.getParentDirectory(); q = q.getParentDirectory())
    {
        if (q.getFileName().endsWithIgnoreCase(".vst3") && q.isDirectory()
            && p.isAChildOf(q.getChildFile("Contents")))
            return q.getFullPathName();
    }
    return {};
}

} // namespace vst3host
