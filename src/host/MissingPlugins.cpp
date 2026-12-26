// Copyright (c) 2026 Madoi Mihoshi
// GNU Affero General Public License v3.0 (AGPL-3.0)。詳細は LICENSE 参照
// MissingPlugins.cpp
#include "MissingPlugins.h"
#include "RenamedPlugins.h"

#include <algorithm>
#include <utility>
#include <vector>

namespace vst3host {

namespace {

constexpr int kMaxAlternatives = 6;

// 名前を単語に分ける(記号、大文字、数字の境目で切る)。"MadoiDeEsser 2" → madoi, de, esser, 2
juce::StringArray wordsOf(const juce::String& name)
{
    juce::StringArray words;
    juce::String word;
    juce::juce_wchar prev = 0;
    for (auto p = name.getCharPointer(); !p.isEmpty();)
    {
        const auto c = p.getAndAdvance();
        using CF = juce::CharacterFunctions;
        if (!CF::isLetterOrDigit(c))
        {
            words.add(word);
            word.clear();
            prev = 0;
            continue;
        }
        const bool digitEdge = prev != 0 && CF::isDigit(prev) != CF::isDigit(c);
        const bool upperEdge = prev != 0 && CF::isUpperCase(c)
                               && (CF::isLowerCase(prev) || (!p.isEmpty() && CF::isLowerCase(*p)));
        if (digitEdge || upperEdge)
        {
            words.add(word);
            word.clear();
        }
        word << juce::String::charToString(CF::toLowerCase(c));
        prev = c;
    }
    words.add(word);
    words.removeEmptyStrings();
    return words;
}

// 版の数字を除いた名前。"Some EQ 3" と "Some EQ 4" は同じになる
juce::String baseName(const juce::String& name)
{
    juce::String base;
    for (auto& w : wordsOf(name))
        if (!w.containsOnly("0123456789") && w != "v")
            base << w;
    return base;
}

// 名前から分かる働き。VST3 の種類(Dynamics など)だけでは、ゲートとコンプの区別が付かないため
int rolesOf(const juce::String& name)
{
    struct Role
    {
        const char* word;
        bool whole; // 単語の全体が同じときだけ(短くて、ほかの単語の頭にも現れるもの)
        int bit;
    };
    static const Role table[] = {
        { "eq", true, 1 << 0 },          { "equalizer", false, 1 << 0 },
        { "comp", true, 1 << 1 },        { "compressor", false, 1 << 1 },
        { "leveler", false, 1 << 1 },    { "limiter", false, 1 << 2 },
        { "maximizer", false, 1 << 2 },  { "gate", true, 1 << 3 },
        { "expander", false, 1 << 3 },   { "esser", false, 1 << 4 },
        { "deesser", false, 1 << 4 },    { "denoise", false, 1 << 5 },
        { "denoiser", false, 1 << 5 },   { "noise", true, 1 << 5 },
        { "reverb", false, 1 << 6 },     { "verb", true, 1 << 6 },
        { "delay", false, 1 << 7 },      { "echo", false, 1 << 7 },
        { "saturator", false, 1 << 8 },  { "saturation", false, 1 << 8 },
        { "exciter", false, 1 << 8 },    { "tune", false, 1 << 9 },
        { "pitch", false, 1 << 9 },      { "shift", false, 1 << 9 },
        { "chorus", false, 1 << 10 },    { "doubler", false, 1 << 10 },
        { "derev", false, 1 << 11 },     { "dereverb", false, 1 << 11 },
    };
    const auto words = wordsOf(name);
    int roles = 0;
    for (int i = 0; i < words.size(); ++i)
    {
        // "De-Esser" "DeNoise" のように分かれた de は、次の単語につなげる
        const bool joined = words[i] == "de" && i + 1 < words.size();
        const auto w = joined ? words[i] + words[++i] : words[i];
        for (auto& r : table)
            if (r.whole ? w == r.word : w.startsWith(r.word))
                roles |= r.bit;
    }
    return roles;
}

// VST3 の種類のうち、働きを表すもの
juce::StringArray categoriesOf(const juce::PluginDescription& d)
{
    juce::StringArray parts;
    parts.addTokens(d.category.toLowerCase(), "|", "");
    parts.trim();
    parts.removeEmptyStrings();
    for (auto* general : { "fx", "instrument", "effect", "mono", "stereo", "unknown", "tools", "vocals" })
        parts.removeString(general);
    return parts;
}

juce::String labelOf(const juce::PluginDescription& d)
{
    return d.manufacturerName.isNotEmpty() ? d.name + " (" + d.manufacturerName + ")" : d.name;
}

std::string keyOf(const juce::PluginDescription& d)
{
    return (d.name + "|" + d.manufacturerName + "|" + juce::String::toHexString(d.uniqueId)).toStdString();
}

// fn(SLOT, プラグインの情報) を、見つからないプラグインの全部に対して呼ぶ
template <typename Fn>
void forEachMissing(juce::XmlElement& root, const juce::Array<juce::PluginDescription>& known, Fn&& fn)
{
    for (auto* slot : root.getChildWithTagNameIterator("SLOT"))
    {
        auto* pd = slot->getChildByName("PLUGIN");
        juce::PluginDescription desc;
        if (pd != nullptr && desc.loadFromXml(*pd) && !canFindPlugin(desc, known))
            fn(*slot, desc);
    }
}

} // namespace

juce::Array<juce::PluginDescription> findAlternatives(const juce::PluginDescription& missing,
                                                      const juce::Array<juce::PluginDescription>& known,
                                                      int maxCount)
{
    const auto name = baseName(missing.name);
    const int roles = rolesOf(missing.name);
    const auto categories = categoriesOf(missing);

    std::vector<std::pair<int, const juce::PluginDescription*>> scored;
    for (auto& k : known)
    {
        // 音声入力の無いインストゥルメントは、入れるとそこで音が消える
        if ((k.isInstrument && k.numInputChannels <= 0) || !canFindPlugin(k, known))
            continue;
        int score = 0;
        if (name.isNotEmpty() && baseName(k.name) == name) // 版違い
            score += 100;
        const int otherRoles = rolesOf(k.name);
        if ((roles & otherRoles) != 0)
            score += 40;
        // 名前から働きが分かっていて、それが違うなら、種類が同じでも後ろに回す
        const bool different = roles != 0 && otherRoles != 0 && (roles & otherRoles) == 0;
        for (auto& c : categoriesOf(k))
            if (categories.contains(c))
                score += different ? 5 : 20;
        if (score == 0)
            continue;
        if (missing.manufacturerName.isNotEmpty() && k.manufacturerName.equalsIgnoreCase(missing.manufacturerName))
            score += 3;
        scored.emplace_back(score, &k);
    }
    std::sort(scored.begin(), scored.end(), [](const auto& a, const auto& b) {
        return a.first != b.first ? a.first > b.first : a.second->name.compareIgnoreCase(b.second->name) < 0;
    });

    juce::Array<juce::PluginDescription> result;
    for (auto& s : scored)
    {
        if (result.size() >= maxCount)
            break;
        // 同じプラグインが 2 か所に入っていることがある
        if (std::none_of(result.begin(), result.end(), [&](const auto& r) { return keyOf(r) == keyOf(*s.second); }))
            result.add(*s.second);
    }
    return result;
}

std::vector<MissingPlugin> findMissing(const juce::StringArray& chainStates,
                                       const juce::Array<juce::PluginDescription>& known)
{
    std::vector<MissingPlugin> result;
    for (auto& state : chainStates)
    {
        auto root = juce::parseXML(state);
        if (root == nullptr)
            continue;
        forEachMissing(*root, known, [&](juce::XmlElement&, const juce::PluginDescription& desc) {
            const auto key = keyOf(desc);
            if (std::any_of(result.begin(), result.end(), [&](const MissingPlugin& m) { return m.key == key; }))
                return;
            MissingPlugin m { key, labelOf(desc).toStdString(), {} };
            for (auto& a : findAlternatives(desc, known, kMaxAlternatives))
                m.alternatives.push_back({ a.createIdentifierString().toStdString(), labelOf(a).toStdString() });
            result.push_back(std::move(m));
        });
    }
    return result;
}

juce::String replaceMissing(const juce::String& chainState, const std::vector<PluginReplacement>& replacements,
                            const juce::Array<juce::PluginDescription>& known)
{
    auto root = juce::parseXML(chainState);
    if (root == nullptr || replacements.empty())
        return chainState;
    forEachMissing(*root, known, [&](juce::XmlElement& slot, const juce::PluginDescription& desc) {
        const auto key = keyOf(desc);
        for (auto& r : replacements)
        {
            if (r.key != key)
                continue;
            for (auto& k : known)
            {
                if (k.createIdentifierString().toStdString() != r.alternativeId)
                    continue;
                slot.removeChildElement(slot.getChildByName("PLUGIN"), true);
                slot.addChildElement(k.createXml().release());
                slot.setAttribute("state", ""); // 別のプラグインの設定は渡さない
                return;
            }
        }
    });
    return root->toString(juce::XmlElement::TextFormat().singleLine().withoutHeader());
}

} // namespace vst3host
