#include "core/model/SetRepair.h"

#include "core/model/LiveSet.h"

#include <cmath>
#include <unordered_set>
#include <vector>

namespace lattice::setrepair
{
namespace
{
/** A beat position or length no set reaches (about a week at 120 BPM), small enough that sums of a few
    keep their precision. */
constexpr double maxBeats = 1.0e6;
/** IDs count up from 1; past this (exact in a double, too) one is damage. */
constexpr juce::int64 maxId = juce::int64{1} << 52;

struct Range
{
    const juce::Identifier& node;
    const juce::Identifier& property;
    double low, high, otherwise;
    bool needed = false; // given its default when absent, too
};

const std::vector<Range>& ranges()
{
    constexpr double dbLow = LiveSet::minVolumeDb, dbHigh = LiveSet::maxVolumeDb;
    static const std::vector<Range> all{
        {ids::liveSet, ids::tempo, LiveSet::minTempo, LiveSet::maxTempo, 120.0, true},
        {ids::liveSet, ids::timeSigNum, 1, 99, 4, true},
        {ids::liveSet, ids::globalQuantization, 0, numQuantizationValues - 1, static_cast<double>(Quantization::Bar1)},
        {ids::liveSet, ids::metronomeVolumeDb, dbLow, dbHigh, -12.0},
        {ids::liveSet, ids::fixedRecordBars, 0, 16, 0},
        {ids::track, ids::volumeDb, dbLow, dbHigh, 0.0},
        {ids::track, ids::pan, -1, 1, 0},
        {ids::track, ids::noteOffset, -127, 127, 0},
        {ids::track, ids::highNotePolicy, 0, 1, 0},
        {ids::track, ids::bendMode, 0, 1, 0},
        {ids::track, ids::bendRangeCents, 0, LiveSet::maxBendRangeCents, LiveSet::defaultBendRangeCents},
        {ids::track, ids::bendRangeSteps, 0, LiveSet::maxBendRangeSteps, LiveSet::defaultBendRangeSteps},
        {ids::track, ids::midiChannel, 0, 16, 0},
        {ids::track, ids::monitoring, 0, 2, 0},
        {ids::track, ids::midiOutputChannel, 1, 16, 1},
        {ids::returnTrack, ids::volumeDb, dbLow, dbHigh, 0.0},
        {ids::returnTrack, ids::pan, -1, 1, 0},
        {ids::send, ids::levelDb, dbLow, dbHigh, dbLow},
        {ids::master, ids::volumeDb, dbLow, dbHigh, 0.0},
        {ids::master, ids::pan, -1, 1, 0},
        {ids::scene, ids::sceneTempo, 0, LiveSet::maxTempo, 0},
        {ids::scene, ids::sceneTimeSigNum, 0, 99, 0},
        {ids::clip, ids::loopStart, 0, maxBeats, 0},
        {ids::clip, ids::loopEnd, 0, maxBeats, 4},
        {ids::clip, ids::startMarker, 0, maxBeats, 0},
        {ids::clip, ids::launchMode, 0, 2, 0},
        {ids::clip, ids::quantization, -1, numQuantizationValues - 1, -1},
        {ids::clip, ids::followA, 0, numFollowActions - 1, 0},
        {ids::clip, ids::followB, 0, numFollowActions - 1, 0},
        {ids::clip, ids::followChanceA, 0, 100, 100},
        {ids::clip, ids::followTime, 0, maxBeats, 0},
        {ids::clip, ids::clipTimeSigNum, 0, 99, 0},
        {ids::note, ids::pitch, 0, 127, 60},
        {ids::note, ids::velocity, 1, 127, 100},
        {ids::note, ids::start, 0, maxBeats, 0},
        {ids::note, ids::length, 0, maxBeats, 0.25},
        {ids::rackChain, ids::volumeDb, dbLow, dbHigh, 0.0},
        {ids::rackChain, ids::pan, -1, 1, 0},
        {ids::rackChain, ids::keyLow, 0, 127, 0},
        {ids::rackChain, ids::keyHigh, 0, 127, 127},
        {ids::rackChain, ids::keyFadeLow, 0, 127, 0},
        {ids::rackChain, ids::keyFadeHigh, 0, 127, 0},
        {ids::rackChain, ids::velocityLow, 1, 127, 1},
        {ids::rackChain, ids::velocityHigh, 1, 127, 127},
        {ids::rackChain, ids::velocityFadeLow, 0, 127, 0},
        {ids::rackChain, ids::velocityFadeHigh, 0, 127, 0},
        {ids::rackChain, ids::receiveNote, -1, 127, -1},
        {ids::rackChain, ids::playNote, 0, 127, 60},
        {ids::rackChain, ids::chokeGroup, 0, 16, 0},
        {ids::mapping, ids::minimum, 0, 1, 0},
        {ids::mapping, ids::maximum, 0, 1, 1},
        {ids::mapping, ids::curve, -1, 1, 0}};
    return all;
}

/** A property's number; what's read from a file is text until something changes it. */
double numberOf(const juce::var& v)
{
    return v.isString() ? v.toString().getDoubleValue() : static_cast<double>(v);
}

void repairNumber(juce::ValueTree& node, const Range& r)
{
    const auto* v = node.getPropertyPointer(r.property);
    if (v == nullptr)
    {
        if (r.needed)
            node.setProperty(r.property, r.otherwise, nullptr);
        return;
    }
    const double x = numberOf(*v);
    if (x >= r.low && x <= r.high)
        return;
    node.setProperty(r.property, std::isfinite(x) ? juce::jlimit(r.low, r.high, x) : r.otherwise, nullptr);
}

/** A time signature's lower number has to be a note value. numerator 0 (where allowed) is "none". */
void repairSignature(juce::ValueTree& node, const juce::Identifier& numerator, const juce::Identifier& denominator, bool mayBeNone)
{
    if (!node.hasProperty(numerator) && !node.hasProperty(denominator))
        return;
    const int n = node[numerator], d = node[denominator];
    if (mayBeNone && n == 0)
        return;
    if (n >= 1 && (d == 1 || d == 2 || d == 4 || d == 8 || d == 16))
        return;
    if (mayBeNone)
        node.setProperty(numerator, 0, nullptr);
    else
        node.setProperty(denominator, 4, nullptr);
}

bool hasId(const juce::ValueTree& node)
{
    return node.hasType(ids::track) || node.hasType(ids::clip) || node.hasType(ids::scene) || node.hasType(ids::device) ||
           node.hasType(ids::rackChain) || node.hasType(ids::returnTrack);
}

template <typename Visit>
void forEachNode(juce::ValueTree node, const Visit& visit)
{
    visit(node);
    for (const auto& child : node)
        forEachNode(child, visit);
}
} // namespace

void repairValues(const juce::ValueTree& tree)
{
    forEachNode(tree, [](juce::ValueTree& node) {
        for (const auto& r : ranges())
            if (node.hasType(r.node))
                repairNumber(node, r);
        if (node.hasType(ids::liveSet))
            repairSignature(node, ids::timeSigNum, ids::timeSigDen, false);
        else if (node.hasType(ids::scene))
            repairSignature(node, ids::sceneTimeSigNum, ids::sceneTimeSigDen, true);
        else if (node.hasType(ids::clip))
            repairSignature(node, ids::clipTimeSigNum, ids::clipTimeSigDen, true);
        else if (node.hasType(ids::params))
            for (int i = node.getNumProperties(); --i >= 0;)
                if (const auto name = node.getPropertyName(i); !std::isfinite(numberOf(node[name])))
                    node.removeProperty(name, nullptr);
    });
}

void repairSet(juce::ValueTree liveSet)
{
    repairValues(liveSet);

    // IDs: first what's taken, then new ones for the nodes without one of their own.
    std::unordered_set<juce::int64> used;
    std::vector<juce::ValueTree> without;
    juce::int64 highest = 0;
    forEachNode(liveSet, [&](juce::ValueTree& node) {
        if (!hasId(node))
            return;
        const auto id = static_cast<juce::int64>(node[ids::id]);
        if (id < 1 || id > maxId || !used.insert(id).second)
            without.push_back(node);
        else
            highest = std::max(highest, id);
    });
    auto next = static_cast<juce::int64>(liveSet[ids::nextId]);
    const bool nextIsGood = next > highest && next <= maxId;
    if (!nextIsGood)
        next = highest + 1;
    for (auto& node : without)
        node.setProperty(ids::id, next++, nullptr);
    if (!nextIsGood || !without.empty())
        liveSet.setProperty(ids::nextId, next, nullptr);

    // Groups: the ones open at a track are the track before it, if that's a group, and those it's in.
    std::vector<juce::int64> open;
    for (auto track : liveSet.getChildWithName(ids::tracks))
    {
        const auto group = static_cast<juce::int64>(track[ids::groupId]);
        while (!open.empty() && open.back() != group)
            open.pop_back();
        if (group != 0 && open.empty())
            track.setProperty(ids::groupId, static_cast<juce::int64>(0), nullptr);
        if (LiveSet::isGroup(track))
            open.push_back(LiveSet::idOf(track));
    }
}

} // namespace lattice::setrepair
