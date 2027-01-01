// MIDI out to hardware (docs/07-m6-plugins-external.md, 6d): ports and their timing, retuning, and a
// track's MIDI To. The synth at the other end is a stand-in that works out the pitch it was told to
// play (support/HardwareSynth.h).

#include "engine/midiout/AudioClock.h"
#include "engine/midiout/HardwareOut.h"
#include "support/HardwareSynth.h"
#include "support/OfflineRenderer.h"
#include "support/TestDevices.h"
#include "support/TestFiles.h"
#include "tuning/TuningRegistry.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <limits>

using namespace lattice;
using namespace lattice::test;

namespace
{
constexpr double rate = 48000.0;

double steadyNow()
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

OutgoingMidi message(double due, int status, int data1, int data2)
{
    OutgoingMidi m;
    m.due = due;
    m.bytes[0] = static_cast<std::uint8_t>(status);
    m.bytes[1] = static_cast<std::uint8_t>(data1);
    m.bytes[2] = static_cast<std::uint8_t>(data2);
    m.size = 3;
    return m;
}

/** A HardwareOut on a port with a synth, run offline: event times in samples. */
struct Rig
{
    explicit Rig(const HardwareProfile& profile, const TuningPtr& t = nullptr)
    {
        auto backend = std::make_unique<FakeMidiOuts>(juce::StringArray{"Synth"});
        ports = backend.get();
        outputs.setBackend(std::move(backend));
        synth = ports->synth("Synth");
        tuning.setSampleRate(rate);
        tuning.setTuning(t != nullptr ? t : registry.findById("builtin.colundi"));
        out = std::make_unique<HardwareOut>(tuning);
        out->prepare(rate);
        out->setOutputs(&outputs);
        out->setRoute({"Synth", 1, profile});
        port = outputs.open("Synth");
        block({});
        sent();
    }

    static TimedMidi event(int offset, int status, int data1, int data2, std::uint8_t flags = 0)
    {
        TimedMidi e;
        e.sampleOffset = offset;
        e.bytes[0] = static_cast<std::uint8_t>(status);
        e.bytes[1] = static_cast<std::uint8_t>(data1);
        e.bytes[2] = static_cast<std::uint8_t>(data2);
        e.size = 3;
        e.flags = flags;
        return e;
    }
    void block(const std::vector<TimedMidi>& events, int samples = 64)
    {
        {
            const rt::ScopedAudioThread audioThread;
            out->process(events.data(), static_cast<int>(events.size()), samples, static_cast<double>(position) / rate);
        }
        position += samples;
    }
    void on(int note, int velocity = 100, int channel = 0, std::uint8_t flags = 0) { block({event(0, 0x90 | channel, note, velocity, flags)}); }
    void off(int note, int channel = 0) { block({event(0, 0x80 | channel, note, 0)}); }
    void sent() { REQUIRE(waitSent(*port)); }
    std::vector<HardwareSynth::Note> played()
    {
        sent();
        return synth->played();
    }

    const std::uint64_t violationsBefore = rt::violationCount();
    TuningRegistry registry;
    MidiOutputs outputs;
    FakeMidiOuts* ports = nullptr;
    std::shared_ptr<HardwareSynth> synth;
    TrackTuning tuning;
    std::unique_ptr<HardwareOut> out;
    std::shared_ptr<MidiOutPort> port;
    std::int64_t position = 0;
};

HardwareProfile profileOf(RetuneMethod method, int range = 48)
{
    HardwareProfile p;
    p.method = method;
    p.bendRange = range;
    return p;
}
} // namespace

// --- Ports --------------------------------------------------------------------------------------------------

TEST_CASE("MIDI out: a port sends in time order, whatever order it's given", "[midiout]")
{
    MidiOutputs outputs;
    auto backend = std::make_unique<FakeMidiOuts>(juce::StringArray{"A"});
    const auto synth = backend->synth("A");
    outputs.setBackend(std::move(backend));
    const auto port = outputs.open("A");
    REQUIRE(port != nullptr);
    const double start = steadyNow() + 0.02;
    port->queue(message(start + 0.010, 0x90, 62, 100));
    port->queue(message(start, 0xe0, 1, 2)); // the same time: as queued
    port->queue(message(start, 0x90, 60, 100));
    port->queue(message(start + 0.005, 0x90, 61, 100));
    port->wake();
    REQUIRE(waitSent(*port));
    const auto got = synth->all();
    REQUIRE(got.size() == 4);
    CHECK(got[0].status() == 0xe0);
    CHECK(got[1].bytes[1] == 60);
    CHECK(got[2].bytes[1] == 61);
    CHECK(got[3].bytes[1] == 62);
    for (const auto& m : got)
        CHECK(m.sent >= m.due - 0.0002);
}

TEST_CASE("MIDI out: a port has one owner, is shared by name, and ends its notes when it goes", "[midiout]")
{
    MidiOutputs outputs;
    CHECK(outputs.open("A") == nullptr); // none until there's a backend
    auto owned = std::make_unique<FakeMidiOuts>(juce::StringArray{"A", "B"});
    auto& backend = *owned;
    outputs.setBackend(std::move(owned));
    auto port = outputs.open("A");
    REQUIRE(port != nullptr);
    CHECK(outputs.open("A") == port);
    CHECK(backend.timesOpened == 1);
    CHECK(outputs.open("nowhere") == nullptr);

    port->queue(message(0.0, 0x91, 60, 100));
    port->wake();
    REQUIRE(waitSent(*port));
    const auto synth = backend.synth("A");
    CHECK(synth->soundingNow() == 1);

    SECTION("dropped") { port.reset(); }
    SECTION("asked to")
    {
        port->endNotes();
        for (int i = 0; i < 2000 && synth->soundingNow() > 0; ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    SECTION("taken by a control surface")
    {
        outputs.reserve("A");
        CHECK(backend.openNow() == 0); // closed at once, though this still holds it
        CHECK(outputs.open("A") == nullptr);
        CHECK(outputs.available()[0].reserved);
        CHECK_FALSE(outputs.available()[1].reserved);
        outputs.release("A");
        CHECK(outputs.open("A") != nullptr);
    }
    SECTION("unplugged")
    {
        backend.unplug("A");
        CHECK(backend.openNow() == 0);
        CHECK(outputs.open("A") == nullptr);
        backend.add("A");
        CHECK(outputs.open("A") != nullptr);
    }
    CHECK(synth->soundingNow() == 0);
}

TEST_CASE("MIDI out: a port's offset moves everything it sends", "[midiout]")
{
    MidiOutputs outputs;
    auto backend = std::make_unique<FakeMidiOuts>(juce::StringArray{"A"});
    const auto synth = backend->synth("A");
    outputs.setBackend(std::move(backend));
    outputs.setOffsetMs("A", 25.0); // kept for when it's opened
    const auto port = outputs.open("A");
    port->queue(message(100.0, 0x90, 60, 100));
    port->wake();
    REQUIRE(waitSent(*port));
    outputs.setOffsetMs("A", -1000.0);
    CHECK(outputs.offsetMs("A") == -MidiOutputs::maxOffsetMs);
    port->queue(message(100.0, 0x90, 61, 100));
    port->wake();
    REQUIRE(waitSent(*port));
    CHECK(synth->all()[0].due == Catch::Approx(100.025));
    CHECK(synth->all()[1].due == Catch::Approx(99.8));
}

TEST_CASE("MIDI out: messages leave within a millisecond of their time", "[midiout][timing]")
{
    MidiOutputs outputs;
    outputs.setBackend(std::make_unique<FakeMidiOuts>(juce::StringArray{"A"}));
    const auto port = outputs.open("A");
    // 20 seconds of sixteenths and MIDI clock at 120 BPM, queued a block ahead as the engine does.
    const double start = steadyNow() + 0.05;
    for (int i = 0; i < 1000; ++i)
    {
        const double due = start + i * 0.02;
        while (steadyNow() < due - 0.0107)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        port->queue(message(due, 0x90, 60, 100));
        port->wake();
    }
    REQUIRE(waitSent(*port));
    const auto late = port->lateness().summary();
    WARN("MIDI out lateness: median " << late.p50Ms << " ms, p99 " << late.p99Ms << " ms, max " << late.maxMs << " ms");
    CHECK(late.p99Ms <= 1.0);
}

TEST_CASE("AudioClock: follows the card's rate and takes out the callbacks' jitter", "[midiout]")
{
    AudioClock clock;
    clock.prepare(rate);
    juce::Random random(7);
    constexpr int block = 256;
    const double real = block / (rate * 1.0002); // the card runs 200 ppm fast
    double worst = 0.0, worstStep = 0.0, before = 0.0;
    for (int i = 0; i < 20000; ++i)
    {
        const double ideal = 1000.0 + i * real;
        const double got = clock.blockStart(ideal + random.nextDouble() * 0.001, block); // up to 1 ms late
        if (i > 4000)
        {
            worst = std::max(worst, std::abs(got - ideal - 0.0005)); // (the average lateness stays)
            worstStep = std::max(worstStep, std::abs(got - before - real));
        }
        before = got;
    }
    CHECK(worst < 0.0002);
    CHECK(worstStep < 0.00003);
    // A dropout: it starts again rather than drifting back for seconds.
    const double later = before + 1.0;
    CHECK(clock.blockStart(later, block) == later);
}

// --- Retuning -----------------------------------------------------------------------------------------------

TEST_CASE("Hardware: bending each note plays Colundi in tune", "[midiout][retune]")
{
    for (const int range : {2, 12, 48})
        for (const bool mpe : {true, false})
        {
            auto profile = profileOf(RetuneMethod::perNote, range);
            profile.mpe = mpe;
            profile.firstChannel = 3;
            profile.lastChannel = 10;
            Rig rig(profile);
            CHECK(rig.synth->bendRangeOf(5) == range);
            CHECK(rig.synth->mpeMembers() == (mpe ? 9 : 0));
            int unreachable = 0;
            const double stepCents = range * 100.0 / 8192.0;
            for (int n = 0; n < 128; ++n)
            {
                rig.synth->clear();
                rig.on(n);
                rig.off(n);
                const auto notes = rig.played();
                const double hz = rig.tuning.hzFor(n);
                const double semitones = hz > 0.0 ? 69.0 + 12.0 * std::log2(hz / 440.0) : 0.0;
                INFO("note " << n << " at " << hz << " Hz, range " << range);
                if (hz <= 0.0 || semitones > 127.0 + range)
                {
                    CHECK(notes.empty());
                    ++unreachable;
                    continue;
                }
                REQUIRE(notes.size() == 1);
                // Right from the first moment. At the very top of the range MIDI is one step short:
                // the largest bend is 8191 up, 8192 down.
                const double steps = semitones > 127.0 + range - 0.001 ? 1.01 : 0.51;
                CHECK(std::abs(centsBetween(notes[0].hzAtStart, hz)) <= stepCents * steps);
                CHECK(notes[0].off >= 0.0);
                CHECK(notes[0].channel >= (mpe ? 1 : 2));
                CHECK(notes[0].channel <= 9);
            }
            CHECK(rig.out->takeUnreachable() == unreachable);
            CHECK(rt::violationCount() == rig.violationsBefore);
        }
}

TEST_CASE("Hardware: each note has its own channel, released ones rest, and the oldest is stolen", "[midiout][retune]")
{
    auto profile = profileOf(RetuneMethod::perNote);
    profile.lastChannel = 4; // members 2, 3, 4
    Rig rig(profile);
    rig.synth->clear();
    rig.on(60);
    rig.off(60);
    rig.on(61);
    rig.on(62);
    rig.on(63); // the first's channel is the only one free
    auto notes = rig.played();
    REQUIRE(notes.size() == 4);
    CHECK(notes[1].channel != notes[0].channel); // its tail keeps its pitch
    CHECK(notes[2].channel != notes[0].channel);
    CHECK(notes[3].channel == notes[0].channel);
    rig.on(64); // none free: 61 ends first
    notes = rig.played();
    REQUIRE(notes.size() == 5);
    CHECK(notes[4].channel == notes[1].channel);
    CHECK(notes[1].off >= 0.0);
    CHECK(rig.synth->soundingNow() == 3);
    rig.off(61); // already gone: nothing else ends
    rig.sent();
    CHECK(rig.synth->soundingNow() == 3);
}

TEST_CASE("Hardware: bends, slides and a new tuning move held notes", "[midiout][retune]")
{
    Rig rig(profileOf(RetuneMethod::perNote));
    const auto now = [&](std::size_t i) { return rig.played()[i].hz; };
    rig.tuning.setBendRangeCents(200.0f);
    rig.on(50, 100, 2, TimedMidi::perNote);
    rig.on(53, 100, 3, TimedMidi::perNote);

    // One note's own slide, along the table.
    rig.block({Rig::event(0, 0xe2, 0, 64 + 64 / 48 * 2, TimedMidi::perNote)});
    const double steps = ((64 + 64 / 48 * 2) * 128 - 8192) / 8191.0 * perNoteBendSteps;
    CHECK(std::abs(centsBetween(now(0), rig.tuning.hzAt(50 + steps))) < 0.4);
    CHECK(std::abs(centsBetween(now(1), rig.tuning.hzFor(53))) < 0.4);
    // Pressure and timbre go to that note's channel only.
    rig.synth->clear();
    rig.block({Rig::event(0, 0xd3, 77, 0, TimedMidi::perNote), Rig::event(1, 0xb3, 74, 99, TimedMidi::perNote)});
    rig.sent();
    const auto own = rig.synth->all();
    REQUIRE(own.size() == 2);
    CHECK(own[0].channel() == own[1].channel());
    CHECK(own[0].bytes.size() == 2);
    CHECK(own[0].channel() > 0);
    // What's everyone's goes to the zone's own channel.
    rig.synth->clear();
    rig.block({Rig::event(0, 0xb0, 64, 127)});
    rig.sent();
    REQUIRE(rig.synth->all().size() == 1);
    CHECK(rig.synth->all()[0].channel() == 0);

    // The track's own bend, and another tuning under held notes.
    Rig held(profileOf(RetuneMethod::perNote));
    held.on(60);
    held.block({Rig::event(0, 0xe0, 127, 127)});
    CHECK(std::abs(centsBetween(held.played()[0].hz, held.tuning.hzFor(60) * std::exp2(200.0 / 1200.0))) < 0.4);
    held.block({Rig::event(0, 0xe0, 0, 64)});
    held.tuning.setTuning(held.registry.findById("builtin.12tet"));
    held.block({});
    CHECK(held.played()[0].hz == Catch::Approx(held.tuning.hzFor(60)).epsilon(0.0003));
}

TEST_CASE("Hardware: MTS sends the whole table, then only what changed under held notes", "[midiout][retune]")
{
    Rig rig(profileOf(RetuneMethod::mts));
    auto messages = rig.synth->all();
    for (int i = 0; i < 2000 && messages.empty(); ++i)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
        messages = rig.synth->all();
    }
    REQUIRE(messages.size() == 1);
    CHECK(messages[0].bytes.size() == 408);
    rig.out->followTuning();
    for (int n = 0; n < 128; ++n)
    {
        rig.synth->clear();
        rig.on(n);
        rig.off(n);
        const auto notes = rig.played();
        const double hz = rig.tuning.hzFor(n);
        if (hz <= 0.0 || hz > 13289.0)
        {
            CHECK(notes.empty());
            continue;
        }
        REQUIRE(notes.size() == 1);
        CHECK(notes[0].channel == 0);
        CHECK(std::abs(centsBetween(notes[0].hzAtStart, hz)) < 0.0035);
    }
    rig.synth->clear();
    rig.on(60);
    rig.sent();
    rig.tuning.setNoteOffset(1);
    rig.out->followTuning();
    for (int i = 0; i < 2000 && rig.synth->all().size() < 2; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    messages = rig.synth->all();
    REQUIRE(messages.size() >= 2);
    CHECK(messages[1].bytes[1] == 0x7f); // real time
    CHECK(std::abs(centsBetween(rig.synth->played()[0].hz, rig.tuning.hzFor(60))) < 0.0035);
}

TEST_CASE("Hardware: mono bend plays the last note, goes back to the one held, and glides", "[midiout][retune]")
{
    auto profile = profileOf(RetuneMethod::monoBend, 12);
    Rig rig(profile);
    rig.synth->clear();
    rig.on(50, 90);
    rig.on(55, 80);
    CHECK(rig.played().size() == 2);
    CHECK(rig.synth->soundingNow() == 1);
    CHECK(std::abs(centsBetween(rig.played()[1].hzAtStart, rig.tuning.hzFor(55))) < 0.1);
    rig.off(55);
    auto notes = rig.played();
    REQUIRE(notes.size() == 3);
    CHECK(notes[2].velocity == 90);
    CHECK(std::abs(centsBetween(notes[2].hzAtStart, rig.tuning.hzFor(50))) < 0.1);
    rig.off(50);
    rig.sent();
    CHECK(rig.synth->soundingNow() == 0);

    for (const int blockSize : {16, 64, 512}) // as long whatever the blocks
    {
        profile.glideMs = 100.0;
        Rig glide(profile);
        glide.synth->clear();
        glide.on(50);
        const auto began = static_cast<double>(glide.position) / rate;
        glide.on(54);
        CHECK(std::abs(centsBetween(glide.played()[1].hzAtStart, glide.tuning.hzFor(50))) < 0.5);
        for (int done = 0; done < 9600; done += blockSize)
            glide.block({}, blockSize);
        CHECK(std::abs(centsBetween(glide.played()[1].hz, glide.tuning.hzFor(54))) < 0.1);
        double last = 0.0;
        for (const auto& m : glide.synth->all())
            if (m.status() == 0xe0)
                last = m.due;
        INFO(blockSize << "-sample blocks");
        CHECK(last - began == Catch::Approx(0.1).margin(0.004));
    }
}

TEST_CASE("Hardware: another route, or going away, ends what sounds", "[midiout][retune]")
{
    Rig rig(profileOf(RetuneMethod::none));
    rig.ports->add("Other");
    rig.on(60);
    rig.on(64);
    rig.sent();
    CHECK(rig.synth->soundingNow() == 2);
    SECTION("another port")
    {
        rig.out->setRoute({"Other", 5, profileOf(RetuneMethod::none)});
        rig.on(67);
        rig.sent();
        REQUIRE(waitSent(*rig.outputs.open("Other")));
        REQUIRE(rig.ports->synth("Other")->played().size() == 1);
        CHECK(rig.ports->synth("Other")->played()[0].channel == 4);
    }
    SECTION("destroyed")
    {
        rig.out.reset();
        rig.sent();
    }
    SECTION("the device restarts")
    {
        rig.out->prepare(rate);
        rig.sent();
    }
    CHECK(rig.synth->soundingNow() == 0);
}

TEST_CASE("Hardware profiles: saved and read back, and put right when damaged", "[midiout][retune]")
{
    HardwareProfile p;
    p.name = "My Synth: bass?";
    p.method = RetuneMethod::monoBend;
    p.bendRange = 7;
    p.mpe = false;
    p.firstChannel = 4;
    p.lastChannel = 9;
    p.glideMs = 35.5;
    p.sendsSetup = false;
    CHECK(HardwareProfile::fromTree(p.toTree()) == p);

    const auto folder = juce::File::createTempFile("profiles");
    const HardwareProfiles library(folder);
    CHECK(library.all().empty());
    CHECK(library.save(p));
    REQUIRE(library.all().size() == 1);
    CHECK(library.all()[0] == p);
    CHECK(library.remove(p.name));
    CHECK(library.all().empty());
    folder.deleteRecursively();

    for (const auto& bad : {juce::var("nan"), juce::var(-5), juce::var(1.0e30), juce::var("text"), juce::var()})
    {
        auto tree = p.toTree();
        for (int i = 0; i < tree.getNumProperties(); ++i)
            tree.setProperty(tree.getPropertyName(i), bad, nullptr);
        const auto read = HardwareProfile::fromTree(tree);
        CHECK(read.method < RetuneMethod::count);
        CHECK(read.bendRange >= 1);
        CHECK(read.bendRange <= 96);
        CHECK(read.firstChannel >= 1);
        CHECK(read.lastChannel <= 16);
        CHECK(read.firstChannel <= read.lastChannel);
        CHECK(read.glideMs >= 0.0);
        CHECK(read.glideMs <= HardwareProfile::maxGlideMs);
    }
}

// --- A track's MIDI To --------------------------------------------------------------------------------------

namespace
{
struct TrackRig
{
    explicit TrackRig(BlockPattern pattern = BlockPattern::Fixed64) : renderer(engine, pattern)
    {
        auto backend = std::make_unique<FakeMidiOuts>(juce::StringArray{"Synth"});
        synth = backend->synth("Synth");
        engine.midiOutputs().setBackend(std::move(backend));
        session.newSet(2, 1);
        for (int t = 0; t < 2; ++t)
        {
            auto chain = LiveSet::chainOf(set().track(t));
            while (chain.getNumChildren() > 0)
                set().removeDevice(chain.getChild(0));
        }
        set().setTrackArm(0, true, false);
        set().setTrackMidiOutput(0, "Synth");
        set().setTrackMidiOutputChannel(0, 3);
        set().track(0).appendChild(profileOf(RetuneMethod::none).toTree(), nullptr);
        render(480);
    }
    ~TrackRig() { CHECK(rt::violationCount() == violationsBefore); }
    TrackRig(const TrackRig&) = delete;
    TrackRig& operator=(const TrackRig&) = delete;

    LiveSet& set() { return session.set(); }
    void render(std::int64_t samples)
    {
        session.flush();
        renderer.renderFor(samples);
        session.processEngineEvents();
        session.snapshots().collectGarbage();
        if (const auto port = engine.midiOutputs().open("Synth"))
            REQUIRE(waitSent(*port));
    }
    void note(bool on, int n = 60)
    {
        engine.midiInput().push(on ? juce::MidiMessage::noteOn(1, n, static_cast<juce::uint8>(100)) : juce::MidiMessage::noteOff(1, n));
        render(480);
    }

    const std::uint64_t violationsBefore = rt::violationCount();
    TuningRegistry tunings;
    AudioEngine engine;
    SessionController session{engine, tunings, testRegistry()};
    OfflineRenderer renderer;
    std::shared_ptr<HardwareSynth> synth;
};
} // namespace

TEST_CASE("MIDI To: a track with no instrument plays the hardware, and one with an instrument doesn't", "[midiout][engine]")
{
    TrackRig rig;
    const auto at = static_cast<double>(rig.renderer.now()) / rate;
    rig.note(true);
    REQUIRE(rig.synth->played().size() == 1);
    CHECK(rig.synth->played()[0].channel == 2);
    CHECK(rig.synth->played()[0].on == Catch::Approx(at).margin(1.0e-9));

    // An instrument takes over: the hardware's note ends, and no more come.
    rig.set().insertDevice(LiveSet::chainOf(rig.set().track(0)), -1, TestRecorderDevice::typeId);
    rig.render(4800);
    CHECK(rig.synth->soundingNow() == 0);
    rig.note(false);
    rig.note(true, 64);
    CHECK(rig.synth->played().size() == 1);

    // And back; its MIDI effects are in the way the notes go.
    rig.note(false, 64);
    rig.set().removeDevice(LiveSet::chainOf(rig.set().track(0)).getChild(0));
    rig.set().insertDevice(LiveSet::chainOf(rig.set().track(0)), -1, "lattice.chord");
    rig.render(4800);
    rig.synth->clear();
    rig.note(true);
    CHECK(rig.synth->played().size() >= 1);
    // The track goes: nothing hangs.
    rig.set().deleteTrack(0);
    rig.render(4800);
    rig.render(4800);
    CHECK(rig.synth->soundingNow() == 0);
}

TEST_CASE("MIDI To: waits for the mix's delay compensation and the interface's output", "[midiout][engine]")
{
    TrackRig rig;
    AudioEngine::InterfaceLayout layout;
    layout.outputs.setRange(0, 2, true);
    layout.buffer = 512;
    layout.outputLatency = 100;
    rig.engine.setInterface(layout);
    auto device = rig.set().insertDevice(LiveSet::chainOf(rig.set().track(1)), -1, TestLatencyDevice::typeId);
    rig.render(4800);
    const int latency = rig.session.processorForTrack(1)->latencySamples();
    REQUIRE(latency > 0);
    const auto at = static_cast<double>(rig.renderer.now());
    rig.note(true);
    REQUIRE(rig.synth->played().size() == 1);
    CHECK(rig.synth->played()[0].on * rate == Catch::Approx(at + 512 + 100 + latency).margin(1.0e-6));
}
