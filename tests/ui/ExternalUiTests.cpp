// The hardware UI (docs/07-m6-plugins-external.md, 6d): a track's MIDI To, the synth's profile, and
// the external devices' panels.

#include "devices/external/ExternalDevices.h"
#include "platform/Platform.h"
#include "support/HardwareSynth.h"
#include "support/TestDevices.h"
#include "ui/device/DeviceBody.h"
#include "ui/external/HardwareControls.h"
#include "ui/theme/LatticeLookAndFeel.h"

#include <catch2/catch_test_macros.hpp>

using namespace lattice;
using namespace lattice::ui;
using namespace lattice::test;

namespace
{
struct Fixture
{
    Fixture()
    {
        platform::setUserDataFolderForTests(folder);
        auto backend = std::make_unique<FakeMidiOuts>(juce::StringArray{"Synth", "Surface"});
        ports = backend.get();
        engine.midiOutputs().setBackend(std::move(backend));
        engine.midiOutputs().reserve("Surface");
        session.newSet(1, 1);
        auto chain = LiveSet::chainOf(session.set().track(0));
        while (chain.getNumChildren() > 0)
            session.set().removeDevice(chain.getChild(0));
        session.flush();
    }
    ~Fixture()
    {
        platform::setUserDataFolderForTests(previousFolder);
        folder.deleteRecursively();
    }
    std::unique_ptr<HardwareControls> controls()
    {
        auto c = std::make_unique<HardwareControls>(session, engine, HardwareRouteNode::ofTrack(session, 0), HardwareControls::Layout::twoRows);
        c->setLookAndFeel(&laf);
        c->setSize(140, 60);
        return c;
    }
    juce::ValueTree track() { return session.set().track(0); }

    const juce::File previousFolder = platform::userDataFolder(); // the test run's own
    juce::File folder = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("lattice-hw-" + juce::Uuid().toString());
    LatticeLookAndFeel laf;
    TuningRegistry tunings;
    AudioEngine engine;
    SessionController session{engine, tunings, testRegistry()};
    FakeMidiOuts* ports = nullptr;
};
} // namespace

TEST_CASE("MIDI To: chooses a port and channel, with undo, and warns when notes aren't retuned", "[ui][midiout]")
{
    Fixture f;
    f.session.set().setTrackTuning(0, "builtin.colundi");
    auto c = f.controls();
    CHECK(c->portBox()->choicesMenu().getNumItems() == 2); // none, Synth; not the surface's
    CHECK_FALSE(c->profileButton().isEnabled());
    CHECK_FALSE(c->isWatching()); // most tracks send nowhere: a timer each would cost an idle window more than the rest
    c->portBox()->binding().setValue(1.0f);
    CHECK(c->isWatching());
    f.session.flush();
    CHECK(f.track()[ids::midiOutput].toString() == "Synth");
    REQUIRE(f.session.processorForTrack(0)->midiOut().isConnected());
    c->refresh();
    CHECK(c->profileButton().isEnabled());
    CHECK(c->warningText().isEmpty()); // bending each note by default

    HardwareProfileEditor editor(f.session, HardwareRouteNode::ofTrack(f.session, 0));
    editor.methodBox().binding().setValue(static_cast<float>(RetuneMethod::none));
    f.session.flush();
    CHECK(f.session.processorForTrack(0)->midiOut().route().profile.method == RetuneMethod::none);
    c->refresh();
    CHECK(c->warningText().contains("Not retuned"));
    CHECK(c->channelBox()->isEnabled());
    c->channelBox()->binding().setValue(4.0f);
    f.session.flush();
    CHECK(f.session.processorForTrack(0)->midiOut().route().channel == 5);
    f.session.set().setTrackTuning(0, "builtin.12tet");
    c->refresh();
    CHECK(c->warningText().isEmpty());

    f.ports->unplug("Synth");
    c->refresh();
    CHECK(c->warningText().contains("isn't connected"));
    CHECK(c->portBox()->binding().text().contains("not connected"));
    f.ports->add("Synth");
    f.session.flush();
    CHECK(c->warningText().isEmpty());

    while (f.session.undoManager().undo())
    {
    }
    f.session.flush();
    CHECK(f.track()[ids::midiOutput].toString().isEmpty());
    CHECK_FALSE(c->isWatching());
    c->setLookAndFeel(nullptr);
}

TEST_CASE("Hardware profiles: saved by name from the editor and used on another track", "[ui][midiout]")
{
    Fixture f;
    HardwareProfileEditor editor(f.session, HardwareRouteNode::ofTrack(f.session, 0));
    editor.methodBox().binding().setValue(static_cast<float>(RetuneMethod::monoBend));
    CHECK_FALSE(editor.saveAs("  "));
    REQUIRE(editor.saveAs("Bass"));
    CHECK(HardwareRouteNode::ofTrack(f.session, 0).profile().name == "Bass");
    const auto saved = hardwareProfileLibrary().all();
    REQUIRE(saved.size() == 1);
    CHECK(saved[0].method == RetuneMethod::monoBend);
}

TEST_CASE("External devices: their panels edit the device", "[ui][external]")
{
    Fixture f;
    JobPool jobs{1};
    DeviceSpecs specs{f.session.deviceRegistry()};
    EngineStateFeed feed{f.session, f.engine};
    presets::PresetLibrary presets{f.folder.getChildFile("presets"), f.session.deviceRegistry()};
    DeviceContext context{.session = f.session, .feed = feed, .specs = specs, .presets = presets, .tunings = f.tunings, .jobs = jobs};
    for (const juce::String type : {ExternalInstrumentDevice::typeId, ExternalEffectDevice::typeId})
    {
        const auto device = f.session.set().insertDevice(LiveSet::chainOf(f.track()), -1, type);
        f.session.flush();
        CHECK(hasOwnPanel(type));
        auto body = createDeviceBody(context, device, false);
        body->setLookAndFeel(&f.laf);
        const int width = body->preferredWidth(230);
        body->setSize(width, 230);
        CHECK(body->controlFor(type == ExternalInstrumentDevice::typeId ? "extInst.latency" : "extFx.latency") != nullptr);
        if (const auto path = juce::SystemStats::getEnvironmentVariable("LATTICE_LOOK", {}); path.isNotEmpty())
        {
            juce::FileOutputStream out(juce::File(path).getChildFile(type + ".png"));
            juce::PNGImageFormat().writeImageToStream(body->createComponentSnapshot(body->getLocalBounds(), true, 2.0f), out);
        }
        for (auto* child : body->getChildren())
            CHECK(body->getLocalBounds().contains(child->getBounds()));
        body->setLookAndFeel(nullptr);
    }
    if (const auto path = juce::SystemStats::getEnvironmentVariable("LATTICE_LOOK", {}); path.isNotEmpty())
    {
        HardwareProfileEditor editor(f.session, HardwareRouteNode::ofTrack(f.session, 0));
        editor.setLookAndFeel(&f.laf);
        juce::FileOutputStream out(juce::File(path).getChildFile("editor.png"));
        juce::PNGImageFormat().writeImageToStream(editor.createComponentSnapshot(editor.getLocalBounds(), true, 2.0f), out);
        editor.setLookAndFeel(nullptr);
    }
}
