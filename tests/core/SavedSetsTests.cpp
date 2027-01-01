// Sets saved by every milestone's build (docs/10-review-follow-ups.md, C1), one for each format version
// and each milestone since: what's in them must come through loading as it was, with only what the
// newer format needs added, and they must play. (The old milestones were built again to save them. M5's
// build saves the same bytes as M4's, so there's one file for both.)
//
// A phase that changes what a set holds adds a file: run the hidden test below with LATTICE_SAVE_SET
// naming it. Files already here are never saved again: they're what people's sets look like.

#include "engine/SessionController.h"
#include "support/FeatureSet.h"
#include "support/OfflineRenderer.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cmath>

using namespace lattice;
using namespace lattice::test;

namespace
{
const juce::File sets = juce::File(LATTICE_SOURCE_DIR).getChildFile("tests/data/sets");

/** Where `loaded` lacks something `saved` has or has it otherwise; what it has besides goes into
    `added`, as paths. */
juce::String difference(const juce::ValueTree& saved, const juce::ValueTree& loaded, const juce::String& path, juce::StringArray& added)
{
    if (saved.getType() != loaded.getType())
        return path + ": " + saved.getType().toString() + " became " + loaded.getType().toString();
    for (int i = 0; i < saved.getNumProperties(); ++i)
    {
        const auto name = saved.getPropertyName(i);
        if (path.isEmpty() && name == ids::formatVersion)
            continue;
        if (path.isEmpty() && name == ids::nextId) // later, if the conversion made devices
        {
            if (static_cast<juce::int64>(loaded[name]) < static_cast<juce::int64>(saved[name]))
                return "nextId went back";
            continue;
        }
        if (!loaded.hasProperty(name) || saved[name].toString() != loaded[name].toString())
            return path + "/" + name.toString() + ": " + saved[name].toString() + " became " + loaded[name].toString();
    }
    for (int i = 0; i < loaded.getNumProperties(); ++i)
        if (!saved.hasProperty(loaded.getPropertyName(i)))
            added.addIfNotAlreadyThere(path + "/" + loaded.getPropertyName(i).toString());
    if (loaded.getNumChildren() < saved.getNumChildren())
        return path + ": children are missing";
    for (int i = 0; i < loaded.getNumChildren(); ++i)
    {
        const auto child = path + "/" + loaded.getChild(i).getType().toString();
        if (i >= saved.getNumChildren())
            added.addIfNotAlreadyThere(child);
        else if (const auto d = difference(saved.getChild(i), loaded.getChild(i), child, added); d.isNotEmpty())
            return d;
    }
    return {};
}
} // namespace

TEST_CASE("Sets saved by each milestone load as they were, and play", "[core][model][sets]")
{
    struct Saved
    {
        const char* file;
        int version;
        juce::String added; // by the conversion to today's format, and nothing else
    };
    const auto saved = GENERATE(Saved{"v1-m2.lset", 1, "/TRACKS/TRACK/DEVICES /MASTER/DEVICES /RETURNS"},
                                Saved{"v2-m3.lset", 2, "/MASTER/DEVICES /RETURNS"}, Saved{"v3-m3.lset", 3, ""},
                                Saved{"v3-m4.lset", 3, ""}, Saved{"v3-m6.lset", 3, ""},
                                Saved{"v3-m6d.lset", 3, ""});
    INFO(saved.file);
    const auto xml = juce::parseXML(sets.getChildFile(saved.file));
    REQUIRE(xml != nullptr);
    const auto before = juce::ValueTree::fromXml(*xml);
    REQUIRE(static_cast<int>(before[ids::formatVersion]) == saved.version);

    TuningRegistry tunings;
    AudioEngine engine;
    SessionController session(engine, tunings);
    auto& set = session.set();
    REQUIRE(set.loadFromXml(*xml).wasOk());
    CHECK(static_cast<int>(set.state()[ids::formatVersion]) == LiveSet::currentFormatVersion);
    juce::StringArray added;
    CHECK(difference(before, set.state(), {}, added) == juce::String());
    CHECK(added.joinIntoString(" ") == saved.added);

    // What a person would look for.
    CHECK(set.tempo() == Catch::Approx(97.5));
    CHECK(set.timeSigNumerator() == 7);
    CHECK(set.timeSigDenominator() == 8);
    CHECK(set.track(0)[ids::name].toString() == "Lead");
    CHECK(set.track(0)[ids::tuningId].toString() == TuningRegistry::colundiId);
    CHECK(set.scene(1)[ids::name].toString() == "Chorus");
    CHECK(LiveSet::notesOf(set.clip(0, 0)).size() == 6);
    CHECK(LiveSet::chainOf(set.track(0)).getNumChildren() >= 1); // M2's tracks get the instrument they played

    // Saved again and loaded, it's the same.
    LiveSet again;
    REQUIRE(again.loadFromXml(*set.toXml()).wasOk());
    CHECK(again.state().isEquivalentTo(set.state()));

    OfflineRenderer renderer(engine, BlockPattern::Fixed64);
    session.flush();
    session.launchScene(0);
    renderer.captureAudio = true;
    renderer.renderFor(OfflineRenderer::samplesForBeats(4.0));
    float peak = 0.0f;
    for (const float x : renderer.audioLeft)
    {
        REQUIRE(std::isfinite(x));
        peak = std::max(peak, std::abs(x));
    }
    CHECK(peak > 0.001f);
}

TEST_CASE("Saves a set that uses everything, for tests/data/sets", "[.save-set]")
{
    const auto file = juce::SystemStats::getEnvironmentVariable("LATTICE_SAVE_SET", {});
    REQUIRE(file.isNotEmpty());
    LiveSet set;
    buildFeatureSet(set);
    REQUIRE(set.saveToFile(juce::File::getCurrentWorkingDirectory().getChildFile(file), false).wasOk());
}
