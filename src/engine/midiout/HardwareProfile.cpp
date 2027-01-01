#include "engine/midiout/HardwareProfile.h"

#include <algorithm>
#include <cmath>

namespace lattice
{

namespace
{
const juce::Identifier nameId{"name"}, methodId{"method"}, bendRangeId{"bendRange"}, firstId{"firstChannel"}, lastId{"lastChannel"},
    mpeId{"mpe"}, setupId{"sendsSetup"}, glideId{"glideMs"};

/** A whole number; a default for what isn't one. */
int whole(const juce::ValueTree& tree, const juce::Identifier& id, int otherwise)
{
    if (!tree.hasProperty(id))
        return otherwise;
    const double v = tree[id].toString().getDoubleValue();
    return std::isfinite(v) ? static_cast<int>(std::clamp(v, -1.0e6, 1.0e6)) : otherwise;
}
} // namespace

const juce::Identifier HardwareProfile::nodeType{"HARDWARE"};

int midiChannelFrom(const juce::ValueTree& tree, const juce::Identifier& id)
{
    return std::clamp(whole(tree, id, 1), 1, 16);
}

void HardwareProfile::repair()
{
    if (method >= RetuneMethod::count)
        method = RetuneMethod::perNote;
    bendRange = std::clamp(bendRange, minBendRange, maxBendRange);
    if (mpe)
        firstChannel = 2; // an MPE lower zone
    firstChannel = std::clamp(firstChannel, 1, 16);
    lastChannel = std::clamp(lastChannel, firstChannel, 16);
    glideMs = std::isfinite(glideMs) ? std::clamp(glideMs, 0.0, maxGlideMs) : 0.0;
}

juce::ValueTree HardwareProfile::toTree() const
{
    juce::ValueTree t(nodeType);
    t.setProperty(nameId, name, nullptr);
    t.setProperty(methodId, static_cast<int>(method), nullptr);
    t.setProperty(bendRangeId, bendRange, nullptr);
    t.setProperty(firstId, firstChannel, nullptr);
    t.setProperty(lastId, lastChannel, nullptr);
    t.setProperty(mpeId, mpe, nullptr);
    t.setProperty(setupId, sendsSetup, nullptr);
    t.setProperty(glideId, glideMs, nullptr);
    return t;
}

HardwareProfile HardwareProfile::fromTree(const juce::ValueTree& tree)
{
    HardwareProfile p;
    if (!tree.hasType(nodeType))
        return p;
    p.name = tree[nameId].toString();
    const int m = whole(tree, methodId, static_cast<int>(p.method));
    p.method = m >= 0 && m < static_cast<int>(RetuneMethod::count) ? static_cast<RetuneMethod>(m) : RetuneMethod::perNote;
    p.bendRange = whole(tree, bendRangeId, p.bendRange);
    p.firstChannel = whole(tree, firstId, p.firstChannel);
    p.lastChannel = whole(tree, lastId, p.lastChannel);
    p.mpe = tree.getProperty(mpeId, p.mpe);
    p.sendsSetup = tree.getProperty(setupId, p.sendsSetup);
    p.glideMs = tree.getProperty(glideId, p.glideMs).toString().getDoubleValue();
    p.repair();
    return p;
}

juce::String HardwareProfile::methodName(RetuneMethod m)
{
    switch (m)
    {
    case RetuneMethod::none: return "No Retuning";
    case RetuneMethod::perNote: return "Bend Each Note";
    case RetuneMethod::mts: return "MTS SysEx";
    case RetuneMethod::monoBend: return "Mono Bend";
    case RetuneMethod::count: break;
    }
    return {};
}

juce::String HardwareProfile::description() const
{
    const auto range = juce::String::fromUTF8(", \xc2\xb1") + juce::String(bendRange);
    if (method == RetuneMethod::perNote)
        return methodName(method) + (mpe ? juce::String(", MPE") : ", Ch. " + juce::String(firstChannel) + "-" + juce::String(lastChannel)) + range;
    if (method == RetuneMethod::monoBend)
        return methodName(method) + range;
    return methodName(method);
}

// --- The library ----------------------------------------------------------------------------------------

juce::File HardwareProfiles::fileFor(const juce::String& name) const
{
    return folder.getChildFile(juce::File::createLegalFileName(name).trim() + extension);
}

std::vector<HardwareProfile> HardwareProfiles::all() const
{
    std::vector<HardwareProfile> out;
    for (const auto& f : folder.findChildFiles(juce::File::findFiles, false, juce::String("*") + extension))
        if (const auto xml = juce::parseXML(f))
            if (const auto tree = juce::ValueTree::fromXml(*xml); tree.hasType(HardwareProfile::nodeType))
            {
                out.push_back(HardwareProfile::fromTree(tree));
                if (out.back().name.isEmpty())
                    out.back().name = f.getFileNameWithoutExtension();
            }
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.name.compareNatural(b.name) < 0; });
    return out;
}

bool HardwareProfiles::save(const HardwareProfile& profile) const
{
    if (juce::File::createLegalFileName(profile.name).trim().isEmpty() || !folder.createDirectory())
        return false;
    const auto xml = profile.toTree().createXml();
    return xml != nullptr && xml->writeTo(fileFor(profile.name));
}

bool HardwareProfiles::remove(const juce::String& name) const
{
    return fileFor(name).deleteFile();
}

} // namespace lattice
