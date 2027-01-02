// MIDI clock (docs/07-m6-plugins-external.md, 6e): what's sent to other machines, and following one.

#include "engine/clock/ClockFollower.h"
#include "support/HardwareSynth.h"
#include "support/OfflineRenderer.h"
#include "support/TestDevices.h"
#include "tuning/TuningRegistry.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <deque>
#include <random>

using namespace lattice;
using namespace lattice::test;
using Catch::Approx;

namespace
{
constexpr double rate = OfflineRenderer::sampleRate;
constexpr int ticksPerBeat = 24;

/** Another machine's clock: ticks at a tempo that can change, arriving up to `jitter` seconds late. */
struct Machine
{
    explicit Machine(double startSeconds, double beatsPerMinute, double jitterSeconds = 0.0)
        : bpm(beatsPerMinute), at(startSeconds), late(0.0, std::max(1.0e-12, jitterSeconds))
    {
    }
    /** What arrives until a moment, in order. A command goes just before the next tick. */
    std::vector<ClockMessage> until(double seconds)
    {
        std::vector<ClockMessage> out;
        while (at <= seconds)
        {
            const double arrives = std::max(at + late(random), last);
            last = arrives;
            for (; !commands.empty(); commands.pop_front())
            {
                auto c = commands.front();
                c.seconds = arrives;
                if (c.type == ClockMessage::Type::start || c.type == ClockMessage::Type::resume)
                {
                    running = true;
                    beat = c.type == ClockMessage::Type::start ? 0.0 : pointer;
                }
                else if (c.type == ClockMessage::Type::position)
                    pointer = c.sixteenths * 0.25;
                else
                    running = false;
                out.push_back(c);
            }
            out.push_back({ClockMessage::Type::tick, 0, arrives});
            tickAt = at;
            tickBeat = beat;
            beat += running ? 1.0 / ticksPerBeat : 0.0;
            at += 60.0 / (bpm * ticksPerBeat);
        }
        return out;
    }
    /** Where it is at a moment near its last tick. */
    double beatAt(double seconds) const { return tickBeat + (seconds - tickAt) * bpm / 60.0; }

    double bpm;
    std::deque<ClockMessage> commands;

private:
    double at, last = 0.0, beat = 0.0, pointer = 0.0, tickAt = 0.0, tickBeat = 0.0;
    bool running = false;
    std::mt19937 random{7};
    std::uniform_real_distribution<double> late;
};

juce::MidiMessage toMidi(const ClockMessage& m)
{
    switch (m.type)
    {
    case ClockMessage::Type::tick:
        return juce::MidiMessage::midiClock();
    case ClockMessage::Type::start:
        return juce::MidiMessage::midiStart();
    case ClockMessage::Type::resume:
        return juce::MidiMessage::midiContinue();
    case ClockMessage::Type::stop:
        return juce::MidiMessage::midiStop();
    case ClockMessage::Type::position:
        return juce::MidiMessage::songPositionPointer(m.sixteenths);
    }
    return {};
}

/** An engine whose transport follows a Machine, on a clock of its own. */
struct FollowRig
{
    explicit FollowRig(double bpm = 120.0, double jitter = 0.0) : machine(origin, bpm, jitter), renderer(engine, BlockPattern::Fixed64)
    {
        renderer.useClock(origin);
        AudioEngine::InterfaceLayout layout;
        layout.buffer = 64;
        layout.outputLatency = 96;
        engine.setInterface(layout);
        session.newSet(2, 3);
        renderer.attach(session);
        engine.setClockInput("clock");
        render(64);
    }
    ~FollowRig() { CHECK(rt::violationCount() == violationsBefore); }
    FollowRig(const FollowRig&) = delete;
    FollowRig& operator=(const FollowRig&) = delete;

    /** One block at a time, as messages would come in. */
    void render(std::int64_t samples)
    {
        session.flush();
        for (const auto end = renderer.now() + samples; renderer.now() < end;)
        {
            if (connected)
                for (const auto& m : machine.until(renderer.timeAt(renderer.now())))
                    engine.receiveMidi("clock", toMidi(m), m.seconds);
            renderer.renderFor(64);
            const auto t = state();
            if (t.tempo != lastTempo)
                ++tempoChanges;
            lastTempo = t.tempo;
            fastest = std::max(fastest, t.tempo);
            slowest = std::min(slowest, t.tempo);
        }
        session.processEngineEvents();
        session.snapshots().collectGarbage();
    }
    void renderBeats(double beats) { render(static_cast<std::int64_t>(beats * 60.0 / machine.bpm * rate)); }
    void command(ClockMessage::Type type, int sixteenths = 0) { machine.commands.push_back({type, sixteenths, 0.0}); }
    TransportState state() { return engine.session().transportState(); }
    /** How far what's heard is from the other machine, in milliseconds (positive: we're ahead). */
    double apartMs()
    {
        const auto t = state();
        const double heard = renderer.timeAt(t.sample) + (64 + 96) / rate;
        return (t.beat - machine.beatAt(heard)) * 60.0 / machine.bpm * 1000.0;
    }
    void forgetTempos()
    {
        tempoChanges = 0;
        fastest = 0.0;
        slowest = 1000.0;
    }

    static constexpr double origin = 1000.0;
    const std::uint64_t violationsBefore = rt::violationCount();
    Machine machine;
    bool connected = true;
    TuningRegistry tunings;
    AudioEngine engine;
    SessionController session{engine, tunings, testRegistry()};
    OfflineRenderer renderer;
    int tempoChanges = 0;
    double lastTempo = 0.0, fastest = 0.0, slowest = 1000.0;
};
} // namespace

// --- Following ------------------------------------------------------------------------------------------

TEST_CASE("Clock in: the tempo and position come through a jittery clock", "[clock]")
{
    for (const double bpm : {60.0, 120.0, 173.5})
        for (const double jitter : {0.0, 0.001, 0.003})
        {
            CAPTURE(bpm, jitter);
            Machine machine(5.0, bpm, jitter);
            machine.commands.push_back({ClockMessage::Type::start, 0, 0.0});
            ClockFollower follower;
            double now = 5.0;
            for (; now < 5.0 + 8.0 * 60.0 / bpm; now += 0.001)
                for (const auto& m : machine.until(now))
                    follower.receive(m);
            CHECK(follower.isRunning());
            CHECK(follower.takeStarted());
            CHECK_FALSE(follower.takeStarted());
            CHECK(follower.state(now) == ClockSyncState::locked);
            CHECK(follower.tempo() == Approx(bpm).epsilon(0.0005));
            // Lateness evens out to half the jitter; what's left is a fraction of it.
            const double off = (machine.beatAt(now - jitter * 0.5) - follower.beatAt(now)) * 60.0 / bpm;
            CHECK(std::abs(off) < 1.0e-6 + jitter * 0.3);
        }
}

TEST_CASE("Clock in: a new tempo is followed within a beat, without overshooting", "[clock]")
{
    for (const double to : {121.0, 126.0, 140.0, 90.0})
        for (const double jitter : {0.0, 0.001})
        {
            CAPTURE(to, jitter);
            Machine machine(5.0, 120.0, jitter);
            ClockFollower follower;
            double now = 5.0;
            for (; now < 9.0; now += 0.001)
                for (const auto& m : machine.until(now))
                    follower.receive(m);
            machine.bpm = to;
            const double changed = now;
            double highest = 0.0, lowest = 1000.0;
            for (; now < changed + 1.1 * 60.0 / to; now += 0.001)
                for (const auto& m : machine.until(now))
                {
                    follower.receive(m);
                    highest = std::max(highest, follower.tempo());
                    lowest = std::min(lowest, follower.tempo());
                }
            CHECK(follower.tempo() == Approx(to).epsilon(0.01));
            CHECK(highest < std::max(120.0, to) * 1.03);
            CHECK(lowest > std::min(120.0, to) * 0.97);
        }
}

TEST_CASE("Clock in: a clock that goes away is missed, and picked up when it's back", "[clock]")
{
    ClockFollower follower;
    CHECK(follower.state(1.0) == ClockSyncState::waiting);
    const auto ticks = [&](double from, double period, int count) {
        for (int i = 0; i < count; ++i)
            follower.receive({ClockMessage::Type::tick, 0, from + i * period});
        return from + (count - 1) * period;
    };
    double last = ticks(10.0, 0.02, 3);
    CHECK(follower.state(last) == ClockSyncState::locking);
    last = ticks(last + 0.02, 0.02, 20);
    CHECK(follower.state(last) == ClockSyncState::locked);
    CHECK(follower.tempo() == Approx(125.0));
    CHECK(follower.state(last + 1.0) == ClockSyncState::waiting);
    last = ticks(last + 5.0, 0.025, 20);
    CHECK(follower.state(last) == ClockSyncState::locked);
    CHECK(follower.tempo() == Approx(100.0)); // the gap isn't taken for a slow tick
}

TEST_CASE("Clock in: the transport starts with the other machine and is heard in time with it", "[clock][engine]")
{
    for (const double jitter : {0.0, 0.001})
    {
        CAPTURE(jitter);
        FollowRig rig(133.0, jitter);
        rig.renderBeats(2.0);
        CHECK_FALSE(rig.state().playing); // ticks alone start nothing
        CHECK(rig.state().sync == ClockSyncState::locked);
        CHECK(rig.state().tempo == Approx(133.0).epsilon(0.002));
        rig.command(ClockMessage::Type::start);
        rig.renderBeats(1.5);
        CHECK(rig.state().playing);
        rig.renderBeats(3.0);
        CHECK(std::abs(rig.apartMs()) < 1.1 + jitter * 1000.0);

        // A steady clock leaves the tempo alone: what follows it (delays, LFOs) doesn't waver.
        rig.renderBeats(8.0);
        rig.forgetTempos();
        rig.renderBeats(32.0);
        CHECK(std::abs(rig.apartMs()) < 1.5 + jitter * 1000.0);
        CHECK(rig.fastest < rig.slowest * 1.002);
        CHECK(rig.tempoChanges < 200); // in more than 10,000 blocks

        rig.machine.bpm = 150.0;
        rig.forgetTempos();
        rig.renderBeats(1.2);
        CHECK(rig.state().syncTempo == Approx(150.0).epsilon(0.01));
        CHECK(rig.fastest < 150.0 * 1.2 + 1.0);
        rig.renderBeats(4.0);
        CHECK(std::abs(rig.apartMs()) < 1.5 + jitter * 1000.0);

        rig.command(ClockMessage::Type::stop);
        rig.renderBeats(0.5);
        CHECK_FALSE(rig.state().playing);
    }
}

TEST_CASE("Clock in: clips stop and start again with the other machine, from the top or its position", "[clock][engine]")
{
    FollowRig rig;
    const auto track = rig.session.set().trackId(0);
    addClip(rig.session.set(), 0, 0, 4.0, {{60, 0.0, 0.5, 100}, {62, 2.0, 0.5, 100}});
    addClip(rig.session.set(), 0, 1, 4.0, {{70, 0.0, 0.5, 100}});
    rig.renderBeats(2.0);
    rig.command(ClockMessage::Type::start);
    rig.renderBeats(1.5);
    rig.session.launchSlot(0, 0); // on the next bar, as always
    rig.renderBeats(5.0);
    auto notes = rig.renderer.noteOns(track);
    REQUIRE(notes.size() == 2);
    CHECK(notes[0].data1 == 60);

    rig.command(ClockMessage::Type::stop);
    rig.renderBeats(1.0);
    CHECK_FALSE(rig.state().playing);
    CHECK(rig.renderer.unbalancedNotes(track).empty());
    rig.renderer.events.clear();
    rig.command(ClockMessage::Type::start);
    rig.renderBeats(1.0);
    notes = rig.renderer.noteOns(track);
    REQUIRE(notes.size() == 1); // its first note isn't lost in catching up
    CHECK(notes[0].data1 == 60);

    // Continue from the third bar.
    rig.command(ClockMessage::Type::stop);
    rig.renderBeats(1.0);
    rig.command(ClockMessage::Type::position, 32);
    rig.command(ClockMessage::Type::resume);
    rig.renderBeats(1.0);
    CHECK(rig.state().playing);
    CHECK(rig.state().beat == Approx(9.0).margin(0.15));

    // A clip that waited to record still does.
    rig.command(ClockMessage::Type::stop);
    rig.renderBeats(1.0);
    rig.session.launchSlot(0, 1); // we start by ourselves, at its tempo
    rig.renderBeats(1.25);
    CHECK(rig.state().playing);
    rig.renderer.events.clear();
    rig.command(ClockMessage::Type::start);
    rig.renderBeats(1.0);
    notes = rig.renderer.noteOns(track);
    REQUIRE(notes.size() == 1);
    CHECK(notes[0].data1 == 70);
    CHECK(rig.state().beat == Approx(1.0).margin(0.15));
}

TEST_CASE("Clock in: Play joins a machine that's running, its tempo counts, and the set's comes back after", "[clock][engine]")
{
    FollowRig rig(100.0);
    addClip(rig.session.set(), 0, 0, 4.0, {{60, 0.0, 0.5, 100}});
    rig.session.set().setSceneTempo(0, 170.0);
    rig.render(64);
    rig.command(ClockMessage::Type::start);
    rig.renderBeats(5.0);
    rig.session.stop();
    rig.renderBeats(1.0);
    CHECK_FALSE(rig.state().playing); // stopped here only
    rig.session.launchScene(0);
    rig.renderBeats(3.0);
    CHECK(rig.state().playing);
    CHECK(std::abs(rig.apartMs()) < 1.1);
    CHECK(rig.state().beat > 8.0);
    const auto notes = rig.renderer.noteOns(rig.session.set().trackId(0));
    REQUIRE(notes.size() == 1); // on the other machine's bar
    CHECK(rig.state().tempo == Approx(100.0).epsilon(0.002));
    rig.session.set().setTempo(90.0);
    rig.renderBeats(1.0);
    CHECK(rig.state().tempo == Approx(100.0).epsilon(0.002));

    rig.connected = false; // the cable comes out: it plays on
    rig.renderBeats(2.0);
    CHECK(rig.state().sync == ClockSyncState::waiting);
    CHECK(rig.state().playing);
    rig.engine.setClockInput({});
    rig.render(128);
    CHECK(rig.state().sync == ClockSyncState::off);
    CHECK(rig.state().tempo == 90.0);
}

TEST_CASE("Clock in: only the chosen input's clock counts, and none reaches the tracks", "[clock][engine]")
{
    FollowRig rig;
    rig.connected = false;
    rig.session.set().setTrackArm(0, true, false);
    rig.render(static_cast<std::int64_t>(rate)); // the tick the rig began with is long past
    rig.renderer.events.clear();
    for (int i = 0; i < 48; ++i)
        rig.engine.receiveMidi("other", juce::MidiMessage::midiClock(), FollowRig::origin + i * 0.02);
    rig.engine.receiveMidi("other", juce::MidiMessage::midiStart());
    rig.engine.receiveMidi("other", juce::MidiMessage(0xfe));
    rig.render(64);
    CHECK(rig.state().sync == ClockSyncState::waiting);
    CHECK_FALSE(rig.state().playing);
    CHECK(rig.renderer.events.empty());
}

// --- Sending ----------------------------------------------------------------------------------------------

namespace
{
struct SendRig
{
    explicit SendRig(BlockPattern pattern = BlockPattern::Fixed64) : renderer(engine, pattern)
    {
        auto backend = std::make_unique<FakeMidiOuts>(juce::StringArray{"A", "B"});
        ports = backend.get();
        engine.midiOutputs().setBackend(std::move(backend));
        session.newSet(1, 2);
        session.flush();
    }
    ~SendRig() { CHECK(rt::violationCount() == violationsBefore); }
    SendRig(const SendRig&) = delete;
    SendRig& operator=(const SendRig&) = delete;
    void render(std::int64_t samples)
    {
        session.flush();
        renderer.renderFor(samples);
        session.processEngineEvents();
        for (const auto& name : engine.clockOut().ports())
            if (const auto port = engine.midiOutputs().open(name))
                REQUIRE(waitSent(*port));
    }
    std::vector<HardwareSynth::Message> sent(const juce::String& port, int status)
    {
        std::vector<HardwareSynth::Message> out;
        for (const auto& m : ports->synth(port)->all())
            if (m.bytes[0] == status)
                out.push_back(m);
        return out;
    }

    const std::uint64_t violationsBefore = rt::violationCount();
    TuningRegistry tunings;
    AudioEngine engine;
    SessionController session{engine, tunings, testRegistry()};
    OfflineRenderer renderer;
    FakeMidiOuts* ports = nullptr;
};
constexpr int tick = 0xf8, start = 0xfa, resume = 0xfb, stopped = 0xfc, position = 0xf2;
} // namespace

TEST_CASE("Clock out: 24 ticks a beat from the downbeat on, whatever the block size and tempo", "[clock][engine]")
{
    for (const auto pattern : allBlockPatterns)
    {
        CAPTURE(describe(pattern));
        SendRig rig(pattern);
        rig.session.set().setTempo(127.3);
        rig.engine.clockOut().setPorts({"A"});
        rig.render(48000); // a second stopped: ticks, for its tempo
        const auto before = rig.sent("A", tick);
        CHECK(static_cast<double>(before.size()) == Approx(127.3 / 60.0 * ticksPerBeat).margin(1.0));
        rig.ports->synth("A")->clear();

        const auto from = static_cast<double>(rig.renderer.now()) / rate;
        rig.session.play();
        rig.render(480000);
        const auto starts = rig.sent("A", start);
        const auto ticks = rig.sent("A", tick);
        REQUIRE(starts.size() == 1);
        REQUIRE(ticks.size() > 500);
        CHECK(rig.sent("A", position).empty());
        // Start leads its downbeat by at least MIDI's millisecond; each tick is at its sample.
        const auto downbeat = std::find_if(ticks.begin(), ticks.end(), [&](const auto& m) { return m.due >= from - 1.0e-9; });
        CHECK(downbeat->due == Approx(from).margin(1.0e-9));
        CHECK(downbeat->due - starts[0].due >= 0.001);
        for (auto t = downbeat; t != ticks.end(); ++t)
        {
            const double ideal = from + static_cast<double>(t - downbeat) * 60.0 / (127.3 * ticksPerBeat);
            REQUIRE(t->due >= ideal - 1.0e-9);
            REQUIRE(t->due < ideal + 1.01 / rate);
        }
        rig.session.stop();
        rig.render(4800);
        CHECK(rig.sent("A", stopped).size() == 1);
    }
}

TEST_CASE("Clock out: Continue and the song position agree on a sixteenth", "[clock][engine]")
{
    SendRig rig;
    rig.engine.clockOut().setPorts({"A"});
    rig.session.play();
    rig.render(OfflineRenderer::samplesForBeats(5.1));
    rig.session.stop();
    rig.render(4800);
    rig.ports->synth("A")->clear();
    const auto from = static_cast<double>(rig.renderer.now()) / rate;
    rig.session.continuePlayback();
    rig.render(OfflineRenderer::samplesForBeats(2.0));
    const auto where = rig.sent("A", position);
    const auto goes = rig.sent("A", resume);
    REQUIRE(where.size() == 1);
    REQUIRE(goes.size() == 1);
    CHECK(rig.sent("A", start).empty());
    CHECK((where[0].bytes[1] | (where[0].bytes[2] << 7)) == 21); // 5.25, the sixteenth after 5.1
    CHECK(where[0].due < goes[0].due);
    // The first tick after Continue is that sixteenth's.
    const auto ticks = rig.sent("A", tick);
    const auto first = std::find_if(ticks.begin(), ticks.end(), [&](const auto& m) { return m.due > goes[0].due; });
    REQUIRE(first != ticks.end());
    CHECK(first->due == Approx(from + 0.15 * 0.5).margin(0.002));
}

TEST_CASE("Clock out: an output joins while playing, and is stopped when it's switched off", "[clock][engine]")
{
    SendRig rig;
    rig.engine.clockOut().setPorts({"A"});
    rig.session.play();
    rig.render(30000);
    rig.engine.clockOut().setPorts({"A", "B"});
    rig.render(30000);
    CHECK(rig.sent("A", start).size() == 1);
    CHECK(rig.sent("A", stopped).empty()); // it goes on without a break
    CHECK(rig.sent("B", position).size() == 1);
    CHECK(rig.sent("B", resume).size() == 1);
    CHECK_FALSE(rig.sent("B", tick).empty());

    rig.engine.clockOut().setPorts({"B"});
    rig.engine.collectGarbage(); // the last to hold the port lets go: it closes, and says Stop first
    CHECK(rig.sent("A", stopped).size() == 1);
    rig.ports->unplug("B");
    rig.render(4800);
    rig.ports->add("B");
    rig.ports->synth("B")->clear();
    rig.render(30000);
    CHECK(rig.sent("B", resume).size() == 1);

    rig.engine.audioDeviceStopped();
    REQUIRE(waitSent(*rig.engine.midiOutputs().open("B")));
    juce::Thread::sleep(50);
    CHECK(rig.sent("B", stopped).size() == 1);
}

TEST_CASE("Clock: one Lattice follows another", "[clock][engine]")
{
    SendRig leader;
    leader.session.set().setTempo(111.0);
    leader.engine.clockOut().setPorts({"A"});
    leader.render(48000);
    leader.session.play();
    leader.render(480000);
    FollowRig follower;
    follower.connected = false;
    std::size_t next = 0;
    const auto sent = leader.ports->synth("A")->all();
    while (follower.renderer.now() < 500000)
    {
        const double now = static_cast<double>(follower.renderer.now()) / rate;
        for (; next < sent.size() && sent[next].due <= now; ++next)
            follower.engine.receiveMidi("clock", juce::MidiMessage(sent[next].bytes.data(), static_cast<int>(sent[next].bytes.size())),
                                        FollowRig::origin + sent[next].due);
        follower.render(64);
    }
    const auto t = follower.state();
    REQUIRE(t.playing);
    const double heard = (static_cast<double>(t.sample) + 64 + 96) / rate; // the leader has no latency here
    CHECK(t.beat == Approx((heard - 1.0) * 111.0 / 60.0).margin(0.003));
}
