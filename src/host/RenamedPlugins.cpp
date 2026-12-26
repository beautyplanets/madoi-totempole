// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// RenamedPlugins.cpp
#include "RenamedPlugins.h"

namespace vst3host {

namespace {

struct Renamed
{
    const char* oldName;
    const char* newName;
};

// プラグイン名とファイル名(拡張子を除く)は同じ
const Renamed kRenamed[] = {
    { "SplineEQ", "MadoiBendEQ" },
    { "MadoiAutoKey", "MadoiAutoAdapt" },
    { "MadoiDeRoom", "MadoiDeRev" },
};

// 書き出したファイルではファイル名だけになっているので、絶対パスでなければ「無い」とみなす
bool existsAt(const juce::String& path)
{
    return juce::File::isAbsolutePath(path) && juce::File(path).exists();
}

} // namespace

bool followMovedPlugin(juce::PluginDescription& desc, const juce::Array<juce::PluginDescription>& known)
{
    if (desc.pluginFormatName != "VST3" || desc.uniqueId == 0 || existsAt(desc.fileOrIdentifier))
        return false;

    const juce::PluginDescription* found = nullptr;
    for (auto& k : known)
    {
        if (k.pluginFormatName != desc.pluginFormatName || k.uniqueId != desc.uniqueId || !existsAt(k.fileOrIdentifier))
            continue;
        if (found == nullptr || (k.name == desc.name && found->name != desc.name)) // 名前も同じものを優先
            found = &k;
    }
    if (found == nullptr)
        return false;
    desc = *found;
    return true;
}

bool followRenamedPlugin(juce::PluginDescription& desc, const juce::Array<juce::PluginDescription>& known)
{
    if (desc.pluginFormatName != "VST3" || existsAt(desc.fileOrIdentifier))
        return false;

    for (auto& r : kRenamed)
    {
        const juce::String oldFile = juce::String(r.oldName) + ".vst3", newFile = juce::String(r.newName) + ".vst3";
        // 旧版の記録ではバンドルの中の DLL を指していることがあるので、パスのどこにあっても置き換える
        if (desc.name != r.oldName || !desc.fileOrIdentifier.containsIgnoreCase(oldFile))
            continue;

        const auto sibling = desc.fileOrIdentifier.replace(oldFile, newFile, true);
        if (existsAt(sibling))
        {
            desc.fileOrIdentifier = sibling;
            desc.name = desc.descriptiveName = r.newName;
            return true;
        }
        for (auto& k : known)
        {
            if (k.pluginFormatName == desc.pluginFormatName && k.uniqueId == desc.uniqueId && k.name == r.newName
                && existsAt(k.fileOrIdentifier))
            {
                desc = k;
                return true;
            }
        }
        return false;
    }
    return false;
}

bool canFindPlugin(const juce::PluginDescription& desc, const juce::Array<juce::PluginDescription>& known)
{
    auto found = desc;
    return existsAt(desc.fileOrIdentifier) || followRenamedPlugin(found, known) || followMovedPlugin(found, known);
}

} // namespace vst3host
