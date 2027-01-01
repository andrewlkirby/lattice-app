// Plugins as devices (docs/07-m6-plugins-external.md, 6b; "Tests" 2): the CLAP host, a plugin loading
// in the background behind a stand-in and then playing on a track, its state and pages through save
// and reload, a missing plugin kept exactly and restored, the plugin's own changes in the document
// (Configure mode included), latency changes followed by delay compensation, sidechain, MIDI out,
// per-note expression, and a plugin's allocations counted without being Lattice's violations.

#include "devices/ChainEditing.h"
#include "devices/framework/ParameterPager.h"
#include "hosting/PluginHost.h"
#include "hosting/PluginTuning.h"
#include "hosting/PluginWindows.h"
#include "hosting/clap/ClapFormat.h"
#include "hosting/clap/ClapInstance.h"
#include "support/MtsEspSupport.h"
#include "support/MessagePump.h"
#include "support/OfflineRenderer.h"
#include "support/Spectrum.h"
#include "support/TestDevices.h"
#include "support/TestFiles.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <thread>

using namespace lattice;
using namespace lattice::hosting;
using namespace lattice::test;

namespace
{
const juce::File testClap{LATTICE_TEST_CLAP};

juce::File testVst3() { return juce::File(LATTICE_TEST_VST3_BINARY_DIR).getParentDirectory().getParentDirectory(); }

/** Runs the message loop until `done` or `seconds` have passed. */
bool pumpUntil(const std::function<bool()>& done, double seconds)
{
    const auto until = juce::Time::getMillisecondCounterHiRes() + seconds * 1000.0;
    while (!done() && juce::Time::getMillisecondCounterHiRes() < until)
        if (!lattice::test::pumpMessage())
            juce::Thread::sleep(2);
    return done();
}

scan::ScannedPlugin clapPlugin(const juce::String& name, const juce::File& file = testClap)
{
    juce::String error;
    for (auto& p : ClapPluginFormat::scanFile(file.getFullPathName(), error))
        if (p.description.name == name)
            return p;
    FAIL("no " << name << " in " << file.getFullPathName() << ": " << error);
}

scan::ScannedPlugin vst3Plugin()
{
    juce::VST3PluginFormat format;
    juce::OwnedArray<juce::PluginDescription> found;
    format.findAllTypesForFile(found, testVst3().getFullPathName());
    REQUIRE(found.size() == 1);
    scan::ScannedPlugin p;
    p.description = *found[0];
    return p;
}

/** A session with a plugin host (no library: plugins are where they were saved from), the test
    devices, and an OfflineRenderer. Tracks start empty. Nothing may allocate on the audio thread
    but the plugins themselves. */
struct Fixture
{
    explicit Fixture(int numTracks = 1) : renderer(engine, BlockPattern::Fixed64)
    {
        session.newSet(numTracks, 2);
        for (int t = 0; t < numTracks; ++t)
        {
            auto chain = LiveSet::chainOf(set().track(t));
            while (chain.getNumChildren() > 0)
                set().removeDevice(chain.getChild(0));
        }
        session.flush();
        violationsBefore = rt::violationCount();
    }
    ~Fixture() { CHECK(rt::violationCount() == violationsBefore); }

    LiveSet& set() { return session.set(); }
    juce::ValueTree chain(int track = 0) { return LiveSet::chainOf(set().track(track)); }

    /** Puts a plugin on a track, as the browser does; it loads with load(). */
    juce::ValueTree insert(const scan::ScannedPlugin& plugin, int track = 0)
    {
        session.beginEdit("Insert", chain(track));
        auto d = chains::insert(set(), chain(track), PluginHost::typeFor(plugin), -1, session.deviceRegistry());
        REQUIRE(d.isValid());
        PluginHost::describeDevice(set(), d, plugin);
        session.flush();
        return d;
    }
    void load() { host.finishLoading(); }
    HostedPluginDevice* live(const juce::ValueTree& device) { return host.liveDevice(LiveSet::idOf(device)); }
    StudioDevice* instance(const juce::ValueTree& device) { return session.snapshots().deviceFor(LiveSet::idOf(device)); }
    void render(std::int64_t samples)
    {
        renderer.renderFor(samples);
        host.idle();
        session.flush();
        session.snapshots().collectGarbage();
    }

    TuningRegistry tunings;
    AudioEngine engine;
    SessionController session{engine, tunings, testRegistry()};
    PluginHost host{session, nullptr};
    OfflineRenderer renderer;
    std::uint64_t violationsBefore = 0;
};

/** Runs a device alone, as a chain does, for `samples`, and returns its left output. */
std::vector<float> runAlone(StudioDevice& device, int samples, const std::vector<TimedMidi>& firstBlockMidi = {},
                            float input = 0.0f, const float* sidechainLevel = nullptr, std::vector<TimedMidi>* midiOut = nullptr)
{
    constexpr int block = 64;
    std::vector<float> out;
    std::vector<float> left(block), right(block), sideL(block), sideR(block);
    std::vector<TimedMidi> inStore(512), outStore(512);
    for (int done = 0; done < samples; done += block)
    {
        std::fill(left.begin(), left.end(), input);
        std::fill(right.begin(), right.end(), input);
        if (sidechainLevel != nullptr)
        {
            std::fill(sideL.begin(), sideL.end(), *sidechainLevel);
            std::fill(sideR.begin(), sideR.end(), *sidechainLevel);
        }
        MidiBlock in{inStore.data(), static_cast<int>(inStore.size()), 0, 0};
        MidiBlock outBlock{outStore.data(), static_cast<int>(outStore.size()), 0, 0};
        if (done == 0)
            for (const auto& e : firstBlockMidi)
                in.add(e);
        float* channels[2]{left.data(), right.data()};
        const float* side[2]{sideL.data(), sideR.data()};
        DeviceBuffers io;
        io.channels = channels;
        io.numSamples = block;
        io.midiIn = &in;
        io.midiOut = &outBlock;
        io.sidechain = sidechainLevel != nullptr ? side : nullptr;
        DeviceTimeInfo time;
        {
            const rt::ScopedAudioThread audio;
            device.processInChain(io, time);
        }
        if (midiOut != nullptr)
            for (const auto& e : outBlock)
                midiOut->push_back(e);
        out.insert(out.end(), left.begin(), left.end());
    }
    return out;
}

TimedMidi midi(std::uint8_t status, std::uint8_t d1, std::uint8_t d2, std::uint8_t flags = 0)
{
    TimedMidi e;
    e.bytes[0] = status;
    e.bytes[1] = d1;
    e.bytes[2] = d2;
    e.size = 3;
    e.flags = flags;
    return e;
}

std::unique_ptr<HostedPluginDevice> hostedAlone(const juce::String& name)
{
    juce::String error;
    auto plugin = ClapPluginInstance::create(clapPlugin(name).description, 48000.0, 64, error);
    INFO(error);
    REQUIRE(plugin != nullptr);
    const auto type = PluginHost::typeFor(clapPlugin(name));
    auto device = std::make_unique<HostedPluginDevice>(1, type, std::move(plugin));
    device->prepareDevice(48000.0, 64);
    return device;
}
} // namespace

// --- The CLAP host -------------------------------------------------------------------------------------------

TEST_CASE("A CLAP plugin is hosted: its parameters and groups, notes, text and state", "[hosting][plugins]")
{
    juce::String error;
    auto plugin = ClapPluginInstance::create(clapPlugin("Lattice Test Plugin").description, 48000.0, 512, error);
    INFO(error);
    REQUIRE(plugin != nullptr);
    CHECK(plugin->getName() == "Lattice Test Plugin");
    CHECK(plugin->acceptsMidi());
    CHECK(plugin->takesClapNotes());
    CHECK(plugin->getTotalNumOutputChannels() == 2);

    const auto& parameters = plugin->getParameters();
    REQUIRE(parameters.size() == 3);
    auto* level = parameters[0];
    CHECK(level->getName(64) == "Level");
    CHECK(level->getValue() == Catch::Approx(0.25f));
    CHECK(level->getText(0.5f, 64) == "50 %");
    CHECK(level->isAutomatable());
    CHECK(plugin->getParameterTree().getGroupsForParameter(level).getFirst()->getName() == "Output");
    CHECK(parameters[1]->getNumSteps() == 3);
    CHECK(parameters[1]->getText(1.0f, 64) == "Saw");
    CHECK_FALSE(parameters[2]->isAutomatable()); // hidden

    plugin->prepareToPlay(48000.0, 512);
    juce::AudioBuffer<float> buffer(2, 512);
    juce::MidiBuffer notes;
    notes.addEvent(juce::MidiMessage::noteOn(1, 69, 1.0f), 0);
    level->setValue(0.8f); // reaches it as an event in the block
    {
        const rt::ScopedAudioThread audio;
        plugin->processBlock(buffer, notes);
    }
    CHECK(buffer.getMagnitude(0, 0, 512) == Catch::Approx(0.8f).margin(0.01f));

    juce::MemoryBlock state;
    plugin->getStateInformation(state);
    CHECK(state.toString().startsWith("LTPS"));
    auto another = ClapPluginInstance::create(clapPlugin("Lattice Test Plugin").description, 48000.0, 512, error);
    REQUIRE(another != nullptr);
    another->setStateInformation(state.getData(), static_cast<int>(state.getSize()));
    CHECK(another->getParameters()[0]->getValue() == Catch::Approx(0.8f));
    plugin->releaseResources();
}

// --- Loading, playing, saving -----------------------------------------------------------------------------------

TEST_CASE("A plugin on a track loads behind a stand-in, then plays", "[hosting][plugins]")
{
    Fixture f;
    const bool clap = GENERATE(true, false);
    const auto plugin = clap ? clapPlugin("Lattice Test Plugin") : vst3Plugin();
    INFO(plugin.description.pluginFormatName);
    const auto device = f.insert(plugin);
    CHECK(device[ids::deviceType].toString() == pluginTypes::instrument);
    CHECK(device[ids::name].toString() == "Lattice Test Plugin");

    // Until it's loaded: a silent stand-in, and the window doesn't wait for it.
    const auto* standIn = dynamic_cast<const PluginStandIn*>(f.instance(device));
    REQUIRE(standIn != nullptr);
    CHECK(standIn->why() == PluginStandIn::Why::loading);
    CHECK(f.host.statusOf(device).state == PluginStatus::State::loading);
    CHECK(f.host.loadsWaiting() == 1);

    f.load();
    auto* hosted = f.live(device);
    REQUIRE(hosted != nullptr);
    CHECK(f.instance(device) == hosted);
    CHECK(f.host.statusOf(device).state == PluginStatus::State::ready);

    // Its pages: the parameters a host may automate, in order (not CLAP's hidden one).
    const auto pages = juce::StringArray::fromTokens(device.getChildWithName(ids::deviceState)[pluginTypes::configured].toString(), " ", {});
    REQUIRE(pages.size() >= 1);
    CHECK(hosted->parameter(hosted->parameterIndex(pages[0])).spec().name == "Level");
    if (clap)
        CHECK(pages.joinIntoString(" ") == "p10 p20");
    // ...in the document, at the plugin's values.
    CHECK(LiveSet::deviceParameter(device, pages[0], -1.0) == Catch::Approx(0.25));
    const auto* described = f.host.describe(device);
    REQUIRE(described != nullptr);
    CHECK(described->numParameters() == pages.size());
    CHECK(described->parameter(0).spec().format(0.5f) == (clap ? "50 %" : described->parameter(0).spec().format(0.5f)));

    addClip(f.set(), 0, 0, 8.0, {NoteData{69, 0.0, 8.0, 127, false}});
    f.session.launchSlot(0, 0);
    f.renderer.captureAudio = true;
    f.render(OfflineRenderer::samplesForBeats(0.25));
    f.renderer.audioLeft.clear();
    f.render(1 << 16);
    const auto [hz, strength] = measureFundamental(f.renderer.audioLeft, 440.0);
    CHECK(hz == Catch::Approx(440.0).margin(0.5));
    CHECK(strength > 0.9);
}

TEST_CASE("A plugin's state and pages come back after saving and loading the set", "[hosting][plugins]")
{
    TempFolder folder;
    const auto file = folder / "plugin.lset";
    {
        Fixture f;
        const auto device = f.insert(clapPlugin("Lattice Test Plugin"));
        f.load();
        f.set().setDeviceParameter(device, "p10", 0.6);
        f.host.removeFromPages(device, "p20"); // Wave: off the pages, so the plugin's own (its state)
        f.live(device)->plugin().getParameters()[1]->setValueNotifyingHost(1.0f);
        f.render(256);
        REQUIRE(f.session.saveSet(file).wasOk());
        CHECK_FALSE(f.session.hasUnsavedChanges());
    }
    Fixture f;
    REQUIRE(f.session.loadSet(file).wasOk());
    f.load();
    const auto device = LiveSet::chainOf(f.set().track(0)).getChild(0);
    auto* hosted = f.live(device);
    REQUIRE(hosted != nullptr);
    f.render(256);
    CHECK(hosted->plugin().getParameters()[0]->getValue() == Catch::Approx(0.6f)); // from the document
    CHECK(hosted->plugin().getParameters()[1]->getValue() == Catch::Approx(1.0f)); // from its state
    CHECK(device.getChildWithName(ids::deviceState)[pluginTypes::configured].toString() == "p10");
    // Loading it doesn't change the set: no unsaved changes come from the plugin starting.
    for (int i = 0; i < 4; ++i)
        f.render(256);
    CHECK_FALSE(f.session.hasUnsavedChanges());
}

TEST_CASE("A missing plugin keeps its state and values exactly, and comes back when installed", "[hosting][plugins]")
{
    TempFolder folder;
    auto copy = folder / "Moved.clap";
    REQUIRE(testClap.copyFileTo(copy));
    std::unique_ptr<juce::XmlElement> saved;
    {
        Fixture f;
        const auto device = f.insert(clapPlugin("Lattice Test Plugin", copy));
        f.load();
        f.set().setDeviceParameter(device, "p10", 0.7);
        f.render(256);
        saved = f.set().toXml();
    }
    REQUIRE(copy.deleteFile()); // uninstalled: the last instance went, and the library with it

    Fixture f;
    const auto savedFile = folder / "missing.lset";
    REQUIRE(saved->writeTo(savedFile));
    REQUIRE(f.session.loadSet(savedFile).wasOk());
    f.session.flush();
    f.load();
    const auto device = LiveSet::chainOf(f.set().track(0)).getChild(0);
    CHECK(f.host.statusOf(device).state == PluginStatus::State::missing);
    CHECK(f.host.statusOf(device).message.contains("isn't installed"));
    const auto* standIn = dynamic_cast<const PluginStandIn*>(f.instance(device));
    REQUIRE(standIn != nullptr);
    CHECK(standIn->why() == PluginStandIn::Why::missing);
    // Saved again, it's what it was.
    const auto again = f.set().toXml();
    const auto deviceXml = [](const juce::XmlElement& set) {
        return juce::ValueTree::fromXml(set).getChildWithName(ids::tracks).getChild(0).getChildWithName(ids::devices).getChild(0);
    };
    CHECK(deviceXml(*again).isEquivalentTo(deviceXml(*saved)));

    // Installed again: it's tried again, and comes back as it was.
    REQUIRE(testClap.copyFileTo(copy));
    f.host.retryMissing();
    f.session.flush();
    f.load();
    auto* hosted = f.live(device);
    REQUIRE(hosted != nullptr);
    f.render(256);
    CHECK(hosted->plugin().getParameters()[0]->getValue() == Catch::Approx(0.7f));
}

TEST_CASE("Removing a plugin and undoing it brings it back with its state", "[hosting][plugins]")
{
    Fixture f;
    const auto device = f.insert(clapPlugin("Lattice Test Plugin"));
    f.load();
    f.host.removeFromPages(device, "p20");
    f.live(device)->plugin().getParameters()[1]->setValueNotifyingHost(1.0f); // in its state only
    f.render(256);

    f.session.beginEdit("Remove", device);
    f.set().removeDevice(device);
    f.render(256);
    f.render(256); // the engine lets go of it, then it goes
    CHECK(f.live(device) == nullptr);

    f.session.undoManager().undo();
    f.session.flush();
    f.load();
    auto* hosted = f.live(device);
    REQUIRE(hosted != nullptr);
    f.render(256);
    CHECK(hosted->plugin().getParameters()[1]->getValue() == Catch::Approx(1.0f));
}

TEST_CASE("A plugin's window closed with its close button opens again", "[hosting][plugins]")
{
#if JUCE_MAC
    SKIP("CLAP plugins' windows on macOS come with the macOS port (docs/07-m6-plugins-external.md)");
#endif
    Fixture f;
    const auto device = f.insert(clapPlugin("Lattice Test Plugin"));
    f.load();
    auto* hosted = f.live(device);
    REQUIRE(hosted != nullptr);
    REQUIRE(hosted->plugin().hasEditor());
    auto& windows = f.host.windows();
    const auto id = LiveSet::idOf(device);
    for (int round = 0; round < 3; ++round)
    {
        INFO("Round " << round);
        REQUIRE(windows.open(*hosted, device)); // the plugin refuses a second window while one is open
        REQUIRE(windows.windowFor(id) != nullptr);
        CHECK(windows.windowFor(id)->isShowing());
        windows.windowFor(id)->closeButtonPressed();
        CHECK(pumpUntil([&] { return !windows.isOpen(id); }, 5.0));
        CHECK(hosted->plugin().getActiveEditor() == nullptr);
    }
}

// --- Tuning through MTS-ESP (6c) -----------------------------------------------------------------------------

TEST_CASE("Plugins play their tracks' tunings through MTS-ESP, a channel each when they differ", "[hosting][plugins][mts]")
{
    test::MtsEspTurn turn; // before the plugins load: the test synth becomes a client
    if (!turn.ours())
        return;
    mts::Master master(test::mtsLibraryFile());
    master.setEnabled(true);
    REQUIRE(master.status() == mts::Master::Status::active);

    Fixture f(2);
    f.set().setTrackTuning(0, TuningRegistry::colundiId); // track 2 stays 12-TET
    f.session.flush();
    const auto onColundi = f.insert(clapPlugin("Lattice Test Plugin"), 0);
    const auto onTet = f.insert(clapPlugin("Lattice Test Plugin"), 1);
    f.load();
    f.render(256); // the tracks' tunings, at the engine's sample rate
    hosting::PluginTuning tunings(f.session, f.host, master);
    tunings.update();
    CHECK(master.clients() == 2);
    CHECK(f.live(onColundi)->mtsChannel() == 0);
    CHECK(f.live(onTet)->mtsChannel() == 1);

    const auto colundi = TuningRegistry::makeBuiltinColundi();
    const int note = colundi->nearestNoteTo(440.0);
    const double expected = colundi->hz[static_cast<std::size_t>(note)];
    REQUIRE(std::abs(1200.0 * std::log2(expected / (440.0 * std::pow(2.0, (note - 69) / 12.0)))) > 50.0); // 12-TET's would be far off
    addClip(f.set(), 0, 0, 8.0, {NoteData{note, 0.0, 8.0, 127, false}});
    addClip(f.set(), 1, 1, 8.0, {NoteData{note, 0.0, 8.0, 127, false}});
    const auto measure = [&](int track, int scene, double hz) {
        f.session.stopAllClips();
        f.render(OfflineRenderer::samplesForBeats(1.0)); // the other track's note ends
        f.session.launchSlot(track, scene);
        f.renderer.captureAudio = true;
        f.render(OfflineRenderer::samplesForBeats(0.25));
        f.renderer.audioLeft.clear();
        f.render(1 << 16);
        f.renderer.captureAudio = false;
        const auto [measured, strength] = measureFundamental(f.renderer.audioLeft, hz);
        CHECK(std::abs(1200.0 * std::log2(measured / hz)) < 0.5);
        CHECK(strength > 0.9);
    };
    SECTION("Two tunings: each plugin its own, on its own channel")
    {
        measure(0, 0, expected);
        measure(1, 1, 440.0 * std::pow(2.0, (note - 69) / 12.0));
    }
    SECTION("One tuning: the master table, and no channels")
    {
        f.set().setTrackTuning(1, TuningRegistry::colundiId);
        f.session.flush();
        f.render(256);
        tunings.update();
        CHECK(f.live(onColundi)->mtsChannel() == -1);
        CHECK(f.live(onTet)->mtsChannel() == -1);
        measure(1, 1, expected);
    }
    SECTION("A note the track mutes doesn't sound")
    {
        int high = 127;
        while (high > 0 && f.session.snapshots().processorFor(f.set().trackId(0))->tuning().hzFor(high) <= 0.0)
            --high;
        ++high; // the lowest muted note
        REQUIRE(high <= 127);
        addClip(f.set(), 0, 2, 8.0, {NoteData{high, 0.0, 8.0, 127, false}});
        f.session.stopAllClips();
        f.render(OfflineRenderer::samplesForBeats(1.0));
        f.session.launchSlot(0, 2);
        f.renderer.captureAudio = true;
        f.render(1 << 14);
        float peak = 0.0f;
        for (const float x : f.renderer.audioLeft)
            peak = std::max(peak, std::abs(x));
        CHECK(peak < 1e-6f);
    }
}

TEST_CASE("MPE is held off while a plugin's tuning has an MTS-ESP channel", "[hosting][plugins]")
{
    auto device = hostedAlone("Lattice Test Plugin");
    device->setMpe(true);
    CHECK(device->mpe());
    device->setMtsChannel(3);
    CHECK_FALSE(device->mpe());
    // A member channel's note arrives on the tuning's channel, without its own bend.
    const auto bend = static_cast<int>(8192 + 8191 / 4);
    const std::vector<TimedMidi> notes{midi(0xe1, static_cast<std::uint8_t>(bend & 127), static_cast<std::uint8_t>(bend >> 7), TimedMidi::perNote),
                                       midi(0x91, 69, 127, TimedMidi::perNote)};
    const auto out = runAlone(*device, (1 << 16) + 64, notes);
    CHECK(measureFundamental(out, 440.0).first == Catch::Approx(440.0).margin(0.5));
    device->setMtsChannel(-1);
    CHECK(device->mpe()); // as it was asked for
}

// --- Pages and the plugin's own changes -----------------------------------------------------------------------

TEST_CASE("A plugin's groups become pages for any encoder count", "[hosting][plugins]")
{
    Fixture f;
    const auto device = f.insert(clapPlugin("Lattice Test Plugin"));
    f.load();
    const auto* described = f.host.describe(device);
    REQUIRE(described != nullptr);
    REQUIRE(described->parameterGroups().size() == 2);
    CHECK(described->parameterGroups()[0].name == "Output");
    CHECK(described->parameterGroups()[1].name == "Oscillator");
    for (const int encoders : {8, 16, 32})
    {
        const auto pages = ParameterPager::pagesFor(*described, encoders);
        int shown = 0;
        for (const auto& page : pages)
        {
            CHECK(static_cast<int>(page.parameters.size()) <= encoders);
            shown += static_cast<int>(page.parameters.size());
        }
        CHECK(shown == described->numParameters());
    }
    // The same description while nothing changed; a new one when the pages change.
    CHECK(f.host.describe(device) == described);
    f.host.removeFromPages(device, "p20");
    CHECK(f.host.describe(device)->numParameters() == 1);
}

TEST_CASE("The plugin's own changes reach the document: a gesture is one undo step", "[hosting][plugins]")
{
    Fixture f;
    const auto device = f.insert(clapPlugin("Lattice Test Plugin"));
    f.load();
    auto* hosted = f.live(device);
    REQUIRE(hosted != nullptr);
    auto& undo = f.session.undoManager();
    undo.clearUndoHistory();

    SECTION("From the plugin's audio thread (its automation out, or its window through it)")
    {
        // CC 20 makes the test plugin move Level itself, with a gesture, from process().
        REQUIRE(f.engine.midiInput().push(juce::MidiMessage::controllerEvent(1, 20, 127)));
        f.render(256);
        f.render(256);
        CHECK(LiveSet::deviceParameter(device, "p10", 0.0) == Catch::Approx(1.0));
        CHECK(undo.getNumActionsInCurrentTransaction() + (undo.canUndo() ? 1 : 0) >= 1);
        CHECK(undo.getUndoDescription().startsWith("Level"));
        undo.undo();
        f.render(256);
        CHECK(LiveSet::deviceParameter(device, "p10", 0.0) == Catch::Approx(0.25));
        CHECK(hosted->plugin().getParameters()[0]->getValue() == Catch::Approx(0.25f)); // sent back to it
    }
    SECTION("From its window on the message thread, in several moves")
    {
        auto* level = hosted->plugin().getParameters()[0];
        level->beginChangeGesture();
        for (const float v : {0.3f, 0.4f, 0.5f})
        {
            level->setValueNotifyingHost(v);
            f.render(64);
        }
        level->endChangeGesture();
        f.render(64);
        CHECK(LiveSet::deviceParameter(device, "p10", 0.0) == Catch::Approx(0.5));
        undo.undo();
        CHECK(LiveSet::deviceParameter(device, "p10", 0.0) == Catch::Approx(0.25)); // the whole gesture
    }
    SECTION("Configure: a parameter touched in the window joins the pages")
    {
        f.host.removeFromPages(device, "p20");
        CHECK_FALSE(device.getChildWithName(ids::params).hasProperty("p20"));
        hosted->plugin().getParameters()[1]->setValueNotifyingHost(0.5f); // not configuring: its own
        f.render(64);
        CHECK_FALSE(device.getChildWithName(ids::params).hasProperty("p20"));

        f.host.setConfiguring(LiveSet::idOf(device), true);
        auto* wave = hosted->plugin().getParameters()[1];
        wave->beginChangeGesture();
        wave->setValueNotifyingHost(1.0f);
        wave->endChangeGesture();
        f.render(64);
        CHECK(device.getChildWithName(ids::deviceState)[pluginTypes::configured].toString() == "p10 p20");
        CHECK(LiveSet::deviceParameter(device, "p20", -1.0) == Catch::Approx(2.0)); // Wave's choices: 0, 1, 2
    }
}

TEST_CASE("Pages saved as a plugin's default are what its new devices start with", "[hosting][plugins]")
{
    Fixture f;
    std::map<juce::String, juce::String> settings;
    f.host.storeDefaultPages = [&](const juce::String& key, const juce::String& pages) { settings[key] = pages; };
    f.host.loadDefaultPages = [&](const juce::String& key) { return settings[key]; };
    const auto first = f.insert(clapPlugin("Lattice Test Plugin"));
    f.load();
    f.host.removeFromPages(first, "p10");
    f.host.saveDefaultPages(first);
    const auto second = f.insert(clapPlugin("Lattice Test Plugin"));
    f.load();
    CHECK(second.getChildWithName(ids::deviceState)[pluginTypes::configured].toString() == "p20");
}

// --- Latency, sidechain, MIDI out, expression, diagnostics ------------------------------------------------------

TEST_CASE("A plugin's latency change reaches delay compensation", "[hosting][plugins]")
{
    Fixture f(2);
    SECTION("A CLAP plugin restarts to change it, keeping its state")
    {
        const auto device = f.insert(clapPlugin("Lattice Test Latency"));
        f.load();
        REQUIRE(f.live(device) != nullptr);
        f.render(256);
        CHECK(f.session.processorForTrack(0)->latencySamples() == 64);

        f.set().setDeviceParameter(device, "p1", 0.25); // 1000 of 0..4000: asks for a restart, as CLAP says it must
        for (int i = 0; i < 10 && f.session.processorForTrack(0)->latencySamples() != 1000; ++i)
        {
            f.render(256);
            f.host.finishLoading();
        }
        CHECK(f.session.processorForTrack(0)->latencySamples() == 1000);
        CHECK(f.live(device)->plugin().getParameters()[0]->getValue() == Catch::Approx(0.25f)); // a new device, its plugin as it was
        // The other track waits for it.
        f.render(256);
        CHECK(f.session.processorForTrack(1)->latencySamples() == 0);
    }
    SECTION("A VST3 plugin reports it")
    {
        const auto device = f.insert(vst3Plugin());
        f.load();
        auto* hosted = f.live(device);
        REQUIRE(hosted != nullptr);
        f.host.addToPages(device, hosted->parameter(1).id());
        f.set().setDeviceParameter(device, hosted->parameter(1).id(), 500.0 / 4000.0);
        CHECK(pumpUntil(
            [&] {
                f.render(64);
                return f.session.processorForTrack(0)->latencySamples() == 500;
            },
            5.0));
        CHECK(f.live(device) == hosted); // followed without a restart
    }
}

TEST_CASE("A plugin's sidechain input gets the sidechain", "[hosting][plugins]")
{
    auto device = hostedAlone("Lattice Test Sidechain");
    const float side = 0.25f;
    const auto out = runAlone(*device, 256, {}, 0.5f, &side);
    CHECK(out.back() == Catch::Approx(0.75f));
    const auto without = runAlone(*device, 256, {}, 0.5f);
    CHECK(without.back() == Catch::Approx(0.5f));
}

TEST_CASE("A MIDI effect plugin's notes go to the next device", "[hosting][plugins]")
{
    auto device = hostedAlone("Lattice Test Clap Arp");
    CHECK(device->kind() == DeviceKind::MidiEffect);
    std::vector<TimedMidi> out;
    runAlone(*device, 64, {midi(0x90, 60, 100)}, 0.0f, nullptr, &out);
    REQUIRE(out.size() == 2);
    CHECK(out[0].bytes[1] == 60);
    CHECK(out[1].bytes[1] == 72);
}

TEST_CASE("Per-note pitch reaches a CLAP plugin as note expressions, or not at all without MPE", "[hosting][plugins]")
{
    auto device = hostedAlone("Lattice Test Plugin");
    // A member channel's note, and its own bend of +12 semitones (a quarter of 48).
    const auto bend = static_cast<int>(8192 + 8191 / 4);
    const std::vector<TimedMidi> notes{midi(0xe1, static_cast<std::uint8_t>(bend & 127), static_cast<std::uint8_t>(bend >> 7), TimedMidi::perNote),
                                       midi(0x91, 69, 127, TimedMidi::perNote)};
    SECTION("MPE on")
    {
        device->setMpe(true);
        const auto out = runAlone(*device, (1 << 16) + 64, notes);
        CHECK(measureFundamental(out, 880.0).first == Catch::Approx(880.0).margin(1.0));
    }
    SECTION("MPE off: the note, on channel 1, with no bend")
    {
        device->setMpe(false);
        const auto out = runAlone(*device, (1 << 16) + 64, notes);
        CHECK(measureFundamental(out, 440.0).first == Catch::Approx(440.0).margin(0.5));
    }
}

TEST_CASE("A plugin that allocates on the audio thread is counted, not reported as Lattice's", "[hosting][plugins]")
{
    const auto before = rt::violationCount();
    auto device = hostedAlone("Lattice Test Allocator");
    runAlone(*device, 640, {}, 0.5f);
    CHECK(rt::violationCount() == before);
#if !JUCE_WINDOWS
    if (rt::hooksInstalled())
        CHECK(device->allocationsInPlugin() > 0); // its operator new is Lattice's here
#endif
}

TEST_CASE("Another track's compensation fades to a new latency, without a jump", "[hosting][plugins]")
{
    Fixture f(2);
    const auto latency = f.insert(clapPlugin("Lattice Test Latency"), 0); // silent: a MIDI track's input
    f.set().insertDevice(f.chain(1), -1, TestSineDevice::typeId);
    f.load();
    f.render(4800);
    REQUIRE(f.session.processorForTrack(1)->latencySamples() == 0);

    f.renderer.captureAudio = true;
    f.render(4800);
    f.set().setDeviceParameter(latency, "p1", 0.25); // 1000 samples: track 2 now waits 1000, not 64
    for (int i = 0; i < 20; ++i)
    {
        f.render(256);
        f.host.finishLoading();
    }
    f.render(4800);
    REQUIRE(f.session.processorForTrack(0)->latencySamples() == 1000);

    // A 100 Hz sine moves at most 2pi * 100 / 48000 of its level per sample; a jump in its delay
    // would be a step of up to twice its level. The fade keeps every step near the sine's own.
    const auto& out = f.renderer.audioLeft;
    float level = 0.0f, step = 0.0f;
    for (std::size_t i = 1; i < out.size(); ++i)
    {
        level = std::max(level, std::abs(out[i]));
        step = std::max(step, std::abs(out[i] - out[i - 1]));
    }
    REQUIRE(level > 0.1f);
    CHECK(step < 0.03f * level);
}

TEST_CASE("Each device's share of the audio time is measured", "[hosting][plugins]")
{
    Fixture f;
    const auto device = f.insert(clapPlugin("Lattice Test Plugin"));
    f.load();
    addClip(f.set(), 0, 0, 8.0, {NoteData{69, 0.0, 8.0, 127, false}});
    f.session.launchSlot(0, 0);
    auto* hosted = f.live(device);
    REQUIRE(hosted != nullptr);
    hosted->takeCpuLoad(); // from now
    f.render(48000);
    const double load = hosted->takeCpuLoad();
    CHECK(load > 0.0);
    CHECK(load < 1.0);
    CHECK(hosted->takeCpuLoad() < 0.0); // nothing since
}

TEST_CASE("A VST3 plugin's presets save and load as .vstpreset files, as one undo step", "[hosting][plugins]")
{
    Fixture f;
    TempFolder folder;
    const auto device = f.insert(vst3Plugin());
    f.load();
    REQUIRE(f.host.takesVstPresets(device));
    auto* hosted = f.live(device);
    REQUIRE(hosted != nullptr);
    const auto level = hosted->parameter(0).id();

    f.set().setDeviceParameter(device, level, 0.9);
    f.render(256);
    const auto file = folder / "Loud.vstpreset";
    REQUIRE(f.host.saveVstPreset(device, file));
    CHECK(file.getSize() > 0);

    f.set().setDeviceParameter(device, level, 0.1);
    f.render(256);
    f.session.undoManager().clearUndoHistory();
    REQUIRE(f.host.loadVstPreset(device, file));
    CHECK(LiveSet::deviceParameter(device, level, 0.0) == Catch::Approx(0.9).margin(0.001));
    f.render(256);
    CHECK(hosted->plugin().getParameters()[0]->getValue() == Catch::Approx(0.9f).margin(0.001f));
    CHECK(f.session.undoManager().getUndoDescription().startsWith("Load preset Loud"));
    f.session.undoManager().undo();
    CHECK(LiveSet::deviceParameter(device, level, 0.0) == Catch::Approx(0.1).margin(0.001));

    CHECK_FALSE(f.host.loadVstPreset(device, folder / "nothing.vstpreset"));
    const auto clap = f.insert(clapPlugin("Lattice Test Sidechain"));
    f.load();
    CHECK_FALSE(f.host.takesVstPresets(clap));
}

// --- Rest, calm and what's kept (docs/10-review-follow-ups.md, B1-B3) ---------------------------------------------

namespace
{
/** What a device plays over `samples`: bursts of notes and of input sound, with long gaps, at odd
    places. The same every time. */
std::vector<float> runBursts(HostedPluginDevice& device, int samples, bool playing = false)
{
    constexpr int block = 64;
    std::vector<float> out;
    std::vector<float> left(block), right(block), side(block);
    std::vector<TimedMidi> inStore(64), outStore(64);
    juce::Random random(6);
    int noteUntil = -1, soundUntil = -1, sideUntil = -1, key = 60;
    for (int done = 0; done < samples; done += block)
    {
        MidiBlock in{inStore.data(), static_cast<int>(inStore.size()), 0, 0};
        MidiBlock outBlock{outStore.data(), static_cast<int>(outStore.size()), 0, 0};
        if (noteUntil < 0 && random.nextInt(60) == 0)
        {
            key = 48 + random.nextInt(24);
            auto on = midi(0x90, static_cast<std::uint8_t>(key), 100);
            on.sampleOffset = random.nextInt(block);
            in.add(on);
            noteUntil = done + random.nextInt(4000);
        }
        else if (noteUntil >= 0 && done >= noteUntil)
        {
            in.add(midi(0x80, static_cast<std::uint8_t>(key), 0));
            noteUntil = -1;
        }
        if (random.nextInt(80) == 0)
            soundUntil = done + random.nextInt(3000);
        if (random.nextInt(80) == 0)
            sideUntil = done + random.nextInt(3000);
        for (int i = 0; i < block; ++i)
        {
            const auto k = static_cast<std::size_t>(i);
            left[k] = done < soundUntil ? random.nextFloat() - 0.5f : 0.0f;
            right[k] = -left[k];
            side[k] = done < sideUntil ? 0.25f : 0.0f;
        }
        float* channels[2]{left.data(), right.data()};
        const float* sides[2]{side.data(), side.data()};
        DeviceBuffers io;
        io.channels = channels;
        io.numSamples = block;
        io.midiIn = &in;
        io.midiOut = &outBlock;
        io.sidechain = sides;
        DeviceTimeInfo time;
        time.playing = playing;
        {
            const rt::ScopedAudioThread audio;
            device.processInChain(io, time);
        }
        out.insert(out.end(), left.begin(), left.end());
        for (const auto& e : outBlock) // a MIDI effect's notes count as what it plays
            out.push_back(static_cast<float>(e.bytes[0] * 1000 + e.bytes[1]) + static_cast<float>(e.sampleOffset) / 64.0f);
    }
    return out;
}
} // namespace

TEST_CASE("A plugin with nothing to do isn't called, and sounds exactly the same", "[hosting][plugins][rest]")
{
    const juce::String name = GENERATE("Lattice Test Plugin", "Lattice Test Clap Arp", "Lattice Test Latency", "Lattice Test Sidechain");
    INFO(name);
    const auto play = [&](bool mayRest) {
        auto device = hostedAlone(name);
        device->setRestAllowed(mayRest);
        auto out = runBursts(*device, 1 << 19);
        const auto blocks = static_cast<std::uint64_t>((1 << 19) / 64);
        INFO(device->blocksRested() << " of " << blocks << " blocks rested");
        if (mayRest)
            CHECK(device->blocksRested() > blocks / 20);
        else
            CHECK(device->blocksRested() == 0);
        return out;
    };
    CHECK(play(true) == play(false));
}

TEST_CASE("What wakes a resting plugin", "[hosting][plugins][rest]")
{
    auto device = hostedAlone("Lattice Test Plugin");
    runAlone(*device, 256);
    const auto restsIn = [&](const std::vector<TimedMidi>& events = {}) {
        const auto before = device->blocksRested();
        runAlone(*device, 64, events);
        return device->blocksRested() == before + 1;
    };
    REQUIRE(restsIn());

    SECTION("An event")
    {
        CHECK_FALSE(restsIn({midi(0xb0, 7, 100)}));
        CHECK(restsIn());
    }
    SECTION("A value from the document: the plugin has it at once")
    {
        const int level = device->parameterIndex("p10");
        const juce::var value(0.75);
        device->applyDocumentValue(level, &value);
        CHECK_FALSE(restsIn());
        CHECK(restsIn());
        runAlone(*device, 64, {midi(0x90, 69, 127)});
        const auto out = runAlone(*device, 1024);
        CHECK(*std::max_element(out.begin(), out.end()) == Catch::Approx(0.75f).margin(0.01f));
    }
    SECTION("The plugin asks to be processed")
    {
        auto& clap = dynamic_cast<ClapPluginInstance&>(device->plugin());
        clap.hostForTests()->request_process(clap.hostForTests());
        CHECK_FALSE(restsIn());
        CHECK(restsIn());
    }
    SECTION("Its window is open")
    {
        device->setAttended(true);
        CHECK_FALSE(restsIn());
        CHECK_FALSE(restsIn());
        device->setAttended(false);
        CHECK(restsIn());
    }
    SECTION("The transport starts")
    {
        const auto before = device->blocksRested();
        runBursts(*device, 64, true); // one block; its first has no note
        CHECK(device->blocksRested() == before);
    }
}

TEST_CASE("A VST3 plugin rests after ten seconds of silence, with the transport stopped", "[hosting][plugins][rest]")
{
    const auto description = vst3Plugin().description;
    juce::AudioPluginFormatManager formats;
    formats.addFormat(std::make_unique<juce::VST3PluginFormat>());
    juce::String error;
    auto plugin = formats.createPluginInstance(description, 48000.0, 64, error);
    INFO(error);
    REQUIRE(plugin != nullptr);
    HostedPluginDevice device(1, pluginTypes::instrument, std::move(plugin));
    device.prepareDevice(48000.0, 64);

    constexpr int tenSeconds = static_cast<int>(HostedPluginDevice::restAfterSeconds * 48000.0);
    runAlone(device, tenSeconds + 128);
    CHECK(device.blocksRested() > 0);
    // A note wakes it, and it plays on for as long as it's held, however long that is.
    const auto before = device.blocksRested();
    runAlone(device, 64, {midi(0x90, 69, 127)});
    const auto out = runAlone(device, tenSeconds + 6400);
    CHECK(device.blocksRested() == before);
    CHECK(*std::max_element(out.end() - 1024, out.end()) > 0.1f);
    // Held and silent (a slow swell, say), it isn't taken for one with nothing to play.
    const juce::var silent(0.0);
    device.applyDocumentValue(0, &silent); // Level
    const auto quiet = runAlone(device, tenSeconds + 6400);
    REQUIRE(*std::max_element(quiet.end() - 1024, quiet.end()) == 0.0f);
    CHECK(device.blocksRested() == before);
    runAlone(device, 64, {midi(0x80, 69, 0)});
    runAlone(device, tenSeconds + 128);
    CHECK(device.blocksRested() > before);
}

TEST_CASE("The plugin tick calms down when nothing happens, and wakes", "[hosting][plugins][calm]")
{
    Fixture f;
    CHECK(f.host.ticksPerSecond() == 0);
    const auto device = f.insert(clapPlugin("Lattice Test Plugin"));
    f.load();
    CHECK(f.host.ticksPerSecond() == PluginHost::tickHz);
    REQUIRE(pumpUntil([&] { return f.host.ticksPerSecond() == PluginHost::calmHz; }, 10.0));

    SECTION("An edit wakes it")
    {
        f.session.beginEdit("Level");
        f.set().setDeviceParameter(device, "p10", 0.5);
        addClip(f.set(), 0, 0, 4.0, {});
        f.session.flush();
        CHECK(f.host.ticksPerSecond() == PluginHost::tickHz);
    }
    SECTION("The plugin asking for something wakes it, from any thread")
    {
        auto& clap = dynamic_cast<ClapPluginInstance&>(f.live(device)->plugin());
        std::thread([&] { clap.hostForTests()->request_callback(clap.hostForTests()); }).join();
        CHECK(pumpUntil([&] { return f.host.ticksPerSecond() == PluginHost::tickHz; }, 1.0));
    }
    SECTION("It stops with the last plugin")
    {
        f.session.beginEdit("Remove");
        f.set().removeDevice(device);
        f.session.flush();
        f.render(4096); // the engine lets go of it
        REQUIRE(f.live(device) == nullptr);
        CHECK(pumpUntil([&] { return f.host.ticksPerSecond() == 0; }, 2.0));
    }
}

TEST_CASE("Nothing is kept about a plugin device that's gone", "[hosting][plugins][leaks]")
{
    Fixture f;
    const auto atStart = f.host.entriesKept();
    REQUIRE(atStart == 0);

    SECTION("Its pages changed a thousand times")
    {
        const auto device = f.insert(clapPlugin("Lattice Test Plugin"));
        f.load();
        REQUIRE(f.host.describe(device) != nullptr);
        const auto entries = f.host.entriesKept();
        int version = f.host.descriptionVersion(device);
        for (int i = 0; i < 1000; ++i)
        {
            if (i % 2 == 0)
                f.host.removeFromPages(device, "p20");
            else
                f.host.addToPages(device, "p20");
            REQUIRE(f.host.describe(device)->numParameters() == (i % 2 == 0 ? 1 : 2));
            REQUIRE(f.host.descriptionVersion(device) == ++version);
        }
        CHECK(f.host.entriesKept() == entries);
        f.host.setConfiguring(LiveSet::idOf(device), true);
        f.session.beginEdit("Remove");
        f.set().removeDevice(device);
        f.session.flush();
        f.render(4096);
        CHECK(f.host.entriesKept() == atStart);
    }
    SECTION("It was never installed")
    {
        auto gone = clapPlugin("Lattice Test Plugin");
        gone.description.fileOrIdentifier = testClap.getSiblingFile("Not There.clap").getFullPathName();
        const auto device = f.insert(gone);
        f.load();
        CHECK(f.host.statusOf(device).state == PluginStatus::State::missing);
        CHECK(f.host.entriesKept() > atStart);
        f.session.beginEdit("Remove");
        f.set().removeDevice(device);
        f.session.flush();
        f.render(4096);
        CHECK(f.host.entriesKept() == atStart);
    }
    SECTION("It went before it loaded")
    {
        const auto device = f.insert(clapPlugin("Lattice Test Plugin"));
        CHECK(f.host.loadsWaiting() == 1);
        f.session.beginEdit("Remove");
        f.set().removeDevice(device);
        f.session.flush();
        f.render(4096);
        CHECK(f.host.entriesKept() == atStart);
    }
}

TEST_CASE("A plugin can ask for the time from any thread, and hears of recording", "[hosting][plugins]")
{
    auto device = hostedAlone("Lattice Test Plugin");
    auto* head = device->plugin().getPlayHead();
    REQUIRE(head != nullptr);
    std::atomic<bool> stop{false};
    std::atomic<int> torn{0}, reads{0};
    std::thread window([&] { // as a plugin's window would
        while (!stop)
        {
            const auto p = head->getPosition();
            const auto sample = static_cast<double>(p->getTimeInSamples().orFallback(0));
            if (p->getBpm().orFallback(0.0) != 100.0 + sample || p->getPpqPosition().orFallback(0.0) != sample)
                if (sample != 0.0)
                    ++torn;
            ++reads;
        }
    });
    std::vector<float> left(64), right(64);
    float* channels[2]{left.data(), right.data()};
    DeviceBuffers io;
    io.channels = channels;
    io.numSamples = 64;
    DeviceTimeInfo time;
    for (int i = 1; i < 20000 || reads < 1000; ++i)
    {
        time.blockStartSample = i;
        time.tempo = 100.0 + i;
        time.beatAtStart = i;
        time.playing = time.recording = true;
        const rt::ScopedAudioThread audio;
        device->processInChain(io, time);
    }
    stop = true;
    window.join();
    CHECK(torn == 0);
    CHECK(head->getPosition()->getIsPlaying());
    CHECK(head->getPosition()->getIsRecording());
    CHECK_FALSE(head->getPosition()->getIsLooping());
}
