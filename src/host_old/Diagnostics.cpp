// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// Diagnostics.cpp
#include "Diagnostics.h"
#include "HostText.h"
#include "PluginCatalog.h"

// 版の番号は installer\MadoiTotemPole.iss の AppVersion(プロジェクトファイルが読み取って渡す)
#ifndef MADOI_APP_VERSION
#define MADOI_APP_VERSION unknown
#endif
#define MADOI_STRINGIFY2(x) #x
#define MADOI_STRINGIFY(x) MADOI_STRINGIFY2(x)

namespace vst3host {

namespace {

constexpr int kMaxProblemLines = 100;
constexpr int kMaxRecentLines = 200;

using Char = juce::juce_wchar;

bool isSlash(Char c) { return c == '/' || c == '\\'; }
bool isAsciiAlnum(Char c) { return c < 128 && juce::CharacterFunctions::isLetterOrDigit(c); }

// i から絶対パスが始まるか。始まるなら、区切りを含む先頭の長さを返す(違えば 0)
int pathStartAt(const std::vector<Char>& s, size_t i)
{
    auto at = [&s](size_t k) { return k < s.size() ? s[k] : (Char)0; };
    const Char prev = i > 0 ? s[i - 1] : (Char)0;
    if (isAsciiAlnum(prev))
        return 0;
    if (isAsciiAlnum(at(i)) && !juce::CharacterFunctions::isDigit(at(i)) && at(i + 1) == ':' && isSlash(at(i + 2)))
        return 3;                                                 // C:\...
    if (at(i) == '\\' && at(i + 1) == '\\' && at(i + 2) != 0)
        return 2;                                                 // \\server\... と \\?\C:\...
    if (at(i) == '/' && !isSlash(at(i + 1)) && at(i + 1) > ' ' && !isSlash(prev) && prev != ':' && prev != '.'
        && prev != '~' && prev < 128)
        return 1;                                                 // /home/...
    return 0;
}

// パスの終わりとみなす所。フォルダ名の空白や括弧では切らない。ログの書式(空白 2 つの後に理由か矢印)では切る
bool pathEndsAt(const std::vector<Char>& s, size_t i)
{
    const Char c = s[i];
    if (c < ' ' || c == '"' || c == '<' || c == '>' || c == '|' || c == '*')
        return true;
    auto at = [&s](size_t k) { return k < s.size() ? s[k] : (Char)0; };
    return c == ' ' && at(i + 1) == ' ' && (at(i + 2) == '(' || (at(i + 2) == '-' && at(i + 3) == '>'));
}

juce::String replaceWord(const juce::String& text, const juce::String& word, const juce::String& with)
{
    if (word.length() < 2) // 1 文字の名前は、ほかの文字と見分けが付かない
        return text;
    juce::String out, rest = text;
    Char before = 0;
    for (;;)
    {
        const int at = rest.indexOfIgnoreCase(word);
        if (at < 0)
            return out + rest;
        const int end = at + word.length();
        const Char prev = at > 0 ? rest[at - 1] : before;
        // 英数字の名前は、ほかの単語の一部なら触らない
        const bool inside = (isAsciiAlnum(word[0]) && isAsciiAlnum(prev))
                            || (isAsciiAlnum(word.getLastCharacter()) && isAsciiAlnum(rest[end]));
        out << rest.substring(0, at) << (inside ? rest.substring(at, end) : with);
        before = rest[end - 1];
        rest = rest.substring(end);
    }
}

juce::String line(const char* key, const juce::String& value)
{
    return "- " + text(key) + ": " + value + "\n";
}

juce::String count(int n) { return juce::String(n); }

juce::String codeBlock(const juce::StringArray& lines)
{
    return "```\n" + (lines.isEmpty() ? text("DiagNone") : lines.joinIntoString("\n")) + "\n```\n";
}

} // namespace

//==============================================================================
juce::String withoutAbsolutePaths(const juce::String& input)
{
    std::vector<Char> s;
    for (auto p = input.getCharPointer(); !p.isEmpty();)
        s.push_back(p.getAndAdvance());

    std::vector<Char> out;
    for (size_t i = 0; i < s.size();)
    {
        const int head = pathStartAt(s, i);
        if (head == 0)
        {
            out.push_back(s[i++]);
            continue;
        }
        size_t end = i + (size_t)head;
        size_t name = end; // 最後の区切りの次
        // 次の絶対パスの先頭でも切る(「C:\a;D:\b」)
        while (end < s.size() && !pathEndsAt(s, end) && !(pathStartAt(s, end) > 1 && !isSlash(s[end - 1])))
        {
            const bool trailing = end + 1 >= s.size() || pathEndsAt(s, end + 1) || s[end + 1] == ';';
            if (isSlash(s[end]) && !trailing)
                name = end + 1;
            ++end;
        }
        out.insert(out.end(), s.begin() + (std::ptrdiff_t)name, s.begin() + (std::ptrdiff_t)end);
        i = end;
    }

    juce::String result;
    result.preallocateBytes(out.size() * 3);
    for (auto c : out)
        result << juce::String::charToString(c);
    return result;
}

juce::String withoutPersonalInfo(const juce::String& input)
{
    auto s = withoutAbsolutePaths(input);
    const auto hidden = text("DiagHidden");
    // 長い方(氏名)から。ログオン名が氏名の一部のことがある
    s = replaceWord(s, juce::SystemStats::getFullUserName().trim(), hidden);
    s = replaceWord(s, juce::SystemStats::getLogonName().trim(), hidden);
    s = replaceWord(s, juce::SystemStats::getComputerName().trim(), hidden);
    return s;
}

ScanLogExcerpt excerptScanLog(const juce::StringArray& input, int maxProblems, int maxRecent)
{
    juce::StringArray lines(input);
    lines.removeEmptyStrings();

    ScanLogExcerpt e;
    const int split = juce::jmax(0, lines.size() - maxRecent);
    for (int i = split; i < lines.size(); ++i)
        e.recent.add(lines[i]);
    for (int i = split; --i >= 0 && e.problems.size() < maxProblems;)
        for (auto* word : { "FAILED", "CRASH", "RECOVER", "IGNORE-LIST", "MISMATCH" })
            if (lines[i].contains(word))
            {
                e.problems.insert(0, lines[i]);
                break;
            }
    return e;
}

//==============================================================================
juce::String describeEnvironment()
{
    using Stats = juce::SystemStats;
    juce::String s;
    s << line("DiagVersion", MADOI_STRINGIFY(MADOI_APP_VERSION));

    // 同じ版の番号でも、自分でビルドしたものは中身が違うことがある
    const auto module = juce::File::getSpecialLocation(juce::File::currentExecutableFile);
    if (module.existsAsFile())
        s << line("DiagFileDate", module.getLastModificationTime().formatted("%Y-%m-%d %H:%M"));

    s << line("DiagOs", Stats::getOperatingSystemName() + (Stats::isOperatingSystem64Bit() ? " (64bit)" : " (32bit)"));
    s << line("DiagCpu", Stats::getCpuModel().trim() + " / " + juce::String(Stats::getNumPhysicalCpus()) + " cores, "
                             + juce::String(Stats::getNumCpus()) + " threads");
    s << line("DiagMemory", juce::String(Stats::getMemorySizeInMegabytes()) + " MB");
    return s;
}

juce::String describeScan()
{
    if (!PluginCatalog::exists())
        return {};
    auto& catalog = PluginCatalog::get();
    auto& guard = catalog.getScanGuard();

    juce::String s;
    s << line("DiagScanner", text(catalog.isOutOfProcessScanning() ? "DiagScannerSeparate" : "DiagScannerInside"));
    s << line("DiagKnown", count(catalog.getAvailableTypes().size()));

    // 対象フォルダは、既定の場所かどうかと、有るか無いかだけ
    for (auto* format : catalog.getFormatManager().getFormats())
    {
        const auto usual = format->getDefaultLocationsToSearch();
        const auto path = catalog.getScanPath(*format);
        int standard = 0, missing = 0;
        for (int i = 0; i < path.getNumPaths(); ++i)
        {
            for (int k = 0; k < usual.getNumPaths(); ++k)
                if (path[i] == usual[k])
                {
                    ++standard;
                    break;
                }
            if (!path[i].isDirectory())
                ++missing;
        }
        s << line("DiagFolders", text("DiagFoldersValue", count(standard), count(path.getNumPaths() - standard),
                                      count(missing)));
    }

    juce::StringArray ignored;
    for (auto& e : guard.getEntries())
        ignored.add(withoutPersonalInfo(e.path + "  (" + e.reason + ")"));
    s << "\n### " << text("DiagIgnored", count(ignored.size())) << "\n\n" << codeBlock(ignored);

    juce::StringArray lines, clean;
    for (auto& file : { guard.getLogFile().getSiblingFile("scan.old.log"), guard.getLogFile() })
        if (file.existsAsFile())
        {
            juce::StringArray part;
            file.readLines(part);
            lines.addArray(part);
        }
    auto excerpt = excerptScanLog(lines, kMaxProblemLines, kMaxRecentLines);
    for (auto* part : { &excerpt.problems, &excerpt.recent })
        for (auto& l : *part)
        {
            // 対象フォルダの一覧は、フォルダの名前も載せない
            const int folders = l.contains("  SCAN PATH ") ? l.indexOf("): ") : -1;
            l = withoutPersonalInfo(folders >= 0 ? l.substring(0, folders + 1) : l);
        }
    if (!excerpt.problems.isEmpty())
        s << "\n### " << text("DiagLogProblems") << "\n\n" << codeBlock(excerpt.problems);
    s << "\n### " << text("DiagLogRecent", count(excerpt.recent.size())) << "\n\n" << codeBlock(excerpt.recent);
    return s;
}

} // namespace vst3host
