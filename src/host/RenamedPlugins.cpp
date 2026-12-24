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

} // namespace

bool followRenamedPlugin(juce::PluginDescription& desc, const juce::Array<juce::PluginDescription>& known)
{
    if (desc.pluginFormatName != "VST3" || juce::File(desc.fileOrIdentifier).exists())
        return false;

    for (auto& r : kRenamed)
    {
        const juce::String oldFile = juce::String(r.oldName) + ".vst3", newFile = juce::String(r.newName) + ".vst3";
        // 旧版の記録ではバンドルの中の DLL を指していることがあるので、パスのどこにあっても置き換える
        if (desc.name != r.oldName || !desc.fileOrIdentifier.containsIgnoreCase(oldFile))
            continue;

        const auto sibling = desc.fileOrIdentifier.replace(oldFile, newFile, true);
        if (juce::File(sibling).exists())
        {
            desc.fileOrIdentifier = sibling;
            desc.name = desc.descriptiveName = r.newName;
            return true;
        }
        for (auto& k : known)
        {
            if (k.pluginFormatName == desc.pluginFormatName && k.uniqueId == desc.uniqueId && k.name == r.newName
                && juce::File(k.fileOrIdentifier).exists())
            {
                desc = k;
                return true;
            }
        }
        return false;
    }
    return false;
}

} // namespace vst3host
