// Fuzzing the files a user can be handed (docs/10-review-follow-ups.md, A2): valid files with random
// damage. Whatever is in the file, each parser gives a result or an error: never a crash, a hang
// (an input may take a second, sanitized), an exception, or a result the app can't use. The seeds are
// fixed, so a failure repeats; LATTICE_FUZZ_KEEP (support/Fuzzer.h) keeps the input that crashed.

#include "control/generic/SurfaceDefinition.h"
#include "core/model/MidiImport.h"
#include "devices/presets/Presets.h"
#include "hosting/scan/ScanProtocol.h"
#include "support/FeatureSet.h"
#include "support/Fuzzer.h"
#include "support/OfflineRenderer.h"
#include "support/TestFiles.h"
#include "tuning/external/TuningExport.h"
#include "tuning/parsers/ColundiTextParser.h"
#include "tuning/parsers/ScalaParser.h"
#include "tuning/parsers/TunParser.h"

#include <catch2/catch_test_macros.hpp>

#include <cmath>
#include <functional>
#include <map>

using namespace lattice;
using namespace lattice::test;

namespace
{
using Bytes = Fuzzer::Bytes;

juce::File testData(const juce::String& path)
{
    return juce::File(LATTICE_SOURCE_DIR).getChildFile("tests/data").getChildFile(path);
}

/** Runs `use` on `count` damaged copies of the seeds, and on each seed as it is (`use` returns
    whether it was taken: every seed must be). Some damaged ones must be taken and some refused, or
    the damage is too heavy or too light to test anything. */
void fuzz(const std::vector<Bytes>& seeds, int count, const std::function<bool(const Bytes&)>& use)
{
    for (const auto& seed : seeds)
        REQUIRE(use(seed));
    Fuzzer fuzzer(20270101);
    int taken = 0;
    for (int i = 0; i < count; ++i)
    {
        CAPTURE(i);
        const auto input = fuzzer.damage(seeds[static_cast<std::size_t>(fuzzer.random.nextInt(static_cast<int>(seeds.size())))]);
        const auto start = juce::Time::getMillisecondCounterHiRes();
        const bool ok = use(input);
        REQUIRE(juce::Time::getMillisecondCounterHiRes() - start < 10'000.0);
        taken += ok ? 1 : 0;
    }
    CHECK(taken > 0);
    CHECK(taken < count);
}

/** What the engine relies on in a tuning it's given. */
void checkTable(const TuningTable& table)
{
    for (const double hz : table.hz)
        if (!std::isfinite(hz) || hz < 0.0)
            FAIL("a frequency of " << hz << " Hz");
    REQUIRE(std::isfinite(table.periodRatio));
    REQUIRE(table.periodRatio > 1.0);
    REQUIRE(table.keyboardPageSize > 0);
}

TuningPtr colundi()
{
    const auto text = juce::File(LATTICE_SOURCE_DIR).getChildFile("resources/tunings/colundi_scale.txt").loadFileAsString();
    return ColundiTextParser::parse(text, {}).table;
}

void fuzzScala(int count)
{
    const auto exported = tuning_export::toScala(*colundi());
    REQUIRE(exported);
    const juce::String separator = "\n=====\n"; // one input holds both files
    const auto join = [&](const juce::String& scl, const juce::String& kbm) { return Fuzzer::bytesOf(scl + separator + kbm); };
    fuzz({join(testData("tunings/12tet.scl").loadFileAsString(), testData("tunings/a440.kbm").loadFileAsString()),
          join(testData("tunings/12tet.scl").loadFileAsString(), testData("tunings/white-keys.kbm").loadFileAsString()),
          join(testData("tunings/ptolemy.scl").loadFileAsString(), {}), join(exported->scl, exported->kbm)},
         count, [&](const Bytes& bytes) {
             const auto text = Fuzzer::textOf(bytes);
             const auto r = ScalaParser::parse(text.upToFirstOccurrenceOf(separator, false, false),
                                               text.fromFirstOccurrenceOf(separator, false, false), "id", {}, {});
             if (r.ok())
                 checkTable(*r.table);
             return r.ok();
         });
}

void fuzzTun(int count)
{
    auto table = *colundi();
    auto version1 = tuning_export::toTun(table);
    version1 = version1.replace("[Exact Tuning]", "[Other]");
    fuzz({Fuzzer::bytesOf(tuning_export::toTun(table)), Fuzzer::bytesOf(version1)}, count, [](const Bytes& bytes) {
        const auto r = TunParser::parse(Fuzzer::textOf(bytes), "id", "name", {});
        if (r.ok())
            checkTable(*r.table);
        return r.ok();
    });
}

void fuzzColundi(int count)
{
    auto edited = *colundi();
    edited.labels[3] = "a label";
    edited.hz[5] = 0.0;
    fuzz({Fuzzer::bytesOf(juce::File(LATTICE_SOURCE_DIR).getChildFile("resources/tunings/colundi_scale.txt")),
          Fuzzer::bytesOf(ColundiTextParser::write(edited))},
         count, [](const Bytes& bytes) {
             const auto r = ColundiTextParser::parse(Fuzzer::textOf(bytes), {});
             if (r.ok())
                 checkTable(*r.table);
             return r.ok();
         });
}

void fuzzMidi(int count)
{
    fuzz({Fuzzer::bytesOf(testData("midi/arp-and-bass.mid"))}, count, [](const Bytes& bytes) {
        LiveSet set;
        set.resetToDefault(3, 1);
        juce::MemoryInputStream stream(bytes.data(), bytes.size(), false);
        const auto r = importMidi(set, stream, "fuzz", 0, 0);
        for (int t = 0; r.ok() && t < r.clipsCreated; ++t)
            for (const auto& n : LiveSet::notesOf(set.clip(t, 0)))
                if (!(n.pitch >= 0 && n.pitch < 128 && n.velocity >= 1 && n.velocity <= 127 && std::isfinite(n.start) && n.start >= 0.0 &&
                      std::isfinite(n.length) && n.length > 0.0))
                    FAIL("note " << n.pitch << " at " << n.start << " for " << n.length);
        return r.ok();
    });
}

void fuzzSurfaces(int count)
{
    using control::generic::SurfaceDefinition;
    std::vector<Bytes> seeds;
    for (const auto& file : juce::File(LATTICE_SOURCE_DIR).getChildFile("resources/surfaces").findChildFiles(juce::File::findFiles, false, "*.surface.json"))
        seeds.push_back(Fuzzer::bytesOf(file));
    REQUIRE(seeds.size() > 5);
    fuzz(seeds, count, [](const Bytes& bytes) {
        SurfaceDefinition d;
        if (SurfaceDefinition::parse(Fuzzer::textOf(bytes), d).failed())
            return false;
        // What was read can be written and read again, the same.
        const auto json = d.toJson();
        SurfaceDefinition again;
        const auto r = SurfaceDefinition::parse(json, again);
        INFO(json << "\n" << r.getErrorMessage());
        REQUIRE(r.wasOk());
        REQUIRE(again.toJson() == json);
        return true;
    });
}

void fuzzScanFiles(int count)
{
    using namespace hosting::scan;
    ScannedPlugin p;
    p.description.name = "A \"plugin\"\twith <odd> characters";
    p.description.pluginFormatName = "VST3";
    p.description.fileOrIdentifier = "C:\\Plugins\\A.vst3";
    p.midiInputs = 1;
    const auto jobs = Fuzzer::bytesOf(writeJobs({{"VST3", "C:\\A.vst3"}, {"CLAP", "/odd\tname/with\nnewline.clap"}}));
    fuzz({Fuzzer::bytesOf(beginLine(12)), Fuzzer::bytesOf(pluginLine(7, p)), Fuzzer::bytesOf(endLine(7)), Fuzzer::bytesOf(failLine(3, "can't\tread it")),
          Fuzzer::bytesOf(crashLine(4, "access violation")), Fuzzer::bytesOf(doneLine())},
         count, [](const Bytes& bytes) {
             const auto line = parseLine(Fuzzer::textOf(bytes));
             if (line && line->type != Line::Type::done)
                 REQUIRE(line->job >= 0);
             return line.has_value();
         });
    Fuzzer fuzzer(20270102);
    for (int i = 0; i < count; ++i)
    {
        // What was read can be written and read again, the same.
        auto read = readJobs(Fuzzer::textOf(fuzzer.damage(jobs)));
        std::erase_if(read, [](const Job& j) { return j.format.isEmpty(); });
        REQUIRE(readJobs(writeJobs(read)) == read);
    }
}

/** Sets and presets go further than reading: what was read is built and played, as the app does. */
struct Player
{
    Player() : renderer(engine, BlockPattern::Fixed512) { renderer.captureAudio = true; }

    void play()
    {
        session.launchScene(0);
        session.play();
        session.flush();
        renderer.renderFor(4 * 512);
        session.launchScene(1);
        renderer.renderFor(4 * 512);
        session.stop();
        renderer.renderFor(512);
        for (const auto* side : {&renderer.audioLeft, &renderer.audioRight})
            REQUIRE(std::all_of(side->begin(), side->end(), [](float x) { return std::isfinite(x); }));
        renderer.audioLeft.clear();
        renderer.audioRight.clear();
    }

    TuningRegistry tunings;
    AudioEngine engine;
    SessionController session{engine, tunings};
    OfflineRenderer renderer;
};

void fuzzSets(int count)
{
    LiveSet seed;
    buildFeatureSet(seed);
    const TempFolder folder("lattice-fuzz-sets");
    const auto file = folder / "fuzz.lset";
    REQUIRE(seed.saveToFile(file).wasOk());
    Player player;
    fuzz({Fuzzer::bytesOf(file)}, count, [&](const Bytes& bytes) {
        file.replaceWithData(bytes.data(), bytes.size());
        if (player.session.loadSet(file).failed())
            return false;
        player.play();
        return true;
    });
}

/** Every property of every kind of node in a set, given every value that's trouble (the random edits
    above reach each pair rarely). */
void everyPropertyWrong()
{
    LiveSet seed;
    buildFeatureSet(seed);
    const TempFolder folder("lattice-fuzz-properties");
    const auto file = folder / "fuzz.lset";
    const auto xml = seed.toXml();
    const auto original = xml->toString();
    // The first and the last node with each property (the first track is a plain one, say).
    std::map<juce::String, std::pair<juce::XmlElement*, juce::XmlElement*>> places;
    std::function<void(juce::XmlElement&, const juce::String&)> walk = [&](juce::XmlElement& e, const juce::String& parent) {
        for (int i = 0; i < e.getNumAttributes(); ++i)
        {
            const auto key = (parent == "PARAMS" ? parent : e.getTagName()) + "\t" + e.getAttributeName(i);
            auto& p = places[key];
            p = {p.first != nullptr ? p.first : &e, &e};
        }
        for (auto* child : e.getChildIterator())
            walk(*child, e.getTagName());
    };
    walk(*xml, {});
    REQUIRE(places.size() > 100);
    Player player;
    for (const auto& [key, nodes] : places)
        for (auto* node : {nodes.first, nodes.second})
        {
            const auto name = key.fromFirstOccurrenceOf("\t", false, false);
            const auto before = node->getStringAttribute(name);
            for (const auto* value : {"", "0", "1", "-1", "128", "1000000000", "9223372036854775807", "-1e300", "1e300", "nan", "inf"})
            {
                CAPTURE(key, value);
                node->setAttribute(name, value);
                REQUIRE(xml->writeTo(file));
                if (player.session.loadSet(file).wasOk())
                    player.play();
            }
            node->setAttribute(name, before);
        }
    REQUIRE(xml->toString() == original);
}

void fuzzPresets(int count)
{
    std::vector<Bytes> seeds;
    for (const auto& file : juce::File(LATTICE_SOURCE_DIR).getChildFile("resources/presets").findChildFiles(juce::File::findFiles, false, presets::fileWildcard))
        seeds.push_back(Fuzzer::bytesOf(file));
    REQUIRE(seeds.size() > 3);
    Player player;
    fuzz(seeds, count, [&](const Bytes& bytes) {
        presets::Preset preset;
        if (presets::parse(Fuzzer::textOf(bytes), preset).failed())
            return false;
        player.session.newSet(1, 2);
        auto& set = player.session.set();
        auto chain = LiveSet::chainOf(set.track(0));
        while (chain.getNumChildren() > 0)
            set.removeDevice(chain.getChild(0));
        set.insertDeviceCopy(chain, -1, preset.device);
        addClip(set, 0, 0, 4.0, {NoteData{}});
        player.play();
        return true;
    });
}
} // namespace

TEST_CASE("Fuzzing: Scala scales and keyboard mappings", "[fuzz][tuning]") { fuzzScala(2'000); }
TEST_CASE("Fuzzing: AnaMark tunings", "[fuzz][tuning]") { fuzzTun(500); }
TEST_CASE("Fuzzing: Colundi-format tunings", "[fuzz][tuning]") { fuzzColundi(1'000); }
TEST_CASE("Fuzzing: MIDI files", "[fuzz][core]") { fuzzMidi(1'000); }
TEST_CASE("Fuzzing: surface definitions", "[fuzz][control]") { fuzzSurfaces(500); }
TEST_CASE("Fuzzing: the plugin scanner's files", "[fuzz][hosting]") { fuzzScanFiles(5'000); }
TEST_CASE("Fuzzing: sets, loaded and played", "[fuzz][engine]") { fuzzSets(100); }
TEST_CASE("Fuzzing: presets, loaded and played", "[fuzz][devices]") { fuzzPresets(100); }

TEST_CASE("Fuzzing, long: Scala scales and keyboard mappings", "[fuzz][tuning][slow]") { fuzzScala(100'000); }
TEST_CASE("Fuzzing, long: AnaMark tunings", "[fuzz][tuning][slow]") { fuzzTun(10'000); }
TEST_CASE("Fuzzing, long: Colundi-format tunings", "[fuzz][tuning][slow]") { fuzzColundi(20'000); }
TEST_CASE("Fuzzing, long: MIDI files", "[fuzz][core][slow]") { fuzzMidi(20'000); }
TEST_CASE("Fuzzing, long: surface definitions", "[fuzz][control][slow]") { fuzzSurfaces(10'000); }
TEST_CASE("Fuzzing, long: the plugin scanner's files", "[fuzz][hosting][slow]") { fuzzScanFiles(200'000); }
TEST_CASE("Fuzzing, long: sets, loaded and played", "[fuzz][engine][slow]") { fuzzSets(3'000); }
TEST_CASE("Every property of a set can be wrong", "[fuzz][engine][slow]") { everyPropertyWrong(); }
TEST_CASE("Fuzzing, long: presets, loaded and played", "[fuzz][devices][slow]") { fuzzPresets(3'000); }
