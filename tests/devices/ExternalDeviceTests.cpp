// External Instrument and External Audio Effect (docs/07-m6-plugins-external.md, 6d), against a
// simulated cable: what the engine puts out comes back on its inputs after the interface's delays and
// the "hardware's" own.

#include "devices/external/ExternalDevices.h"
#include "engine/AudioEngine.h"
#include "engine/SessionController.h"
#include "support/HardwareSynth.h"
#include "support/TestDevices.h"
#include "tuning/TuningRegistry.h"

#include <catch2/catch_approx.hpp>
#include <catch2/catch_test_macros.hpp>

#include <cmath>

using namespace lattice;
using namespace lattice::test;

namespace
{
constexpr double rate = 48000.0;
constexpr int block = 256, inLatency = 90, outLatency = 130;
constexpr int numChannels = 6; // the interface's; 0, 1, 4 and 5 are open

/** An engine on an interface whose outputs 5 and 6 and MIDI port lead to hardware that returns on
    inputs 5 and 6, hardwareDelay samples later. */
struct Loop
{
    explicit Loop(int delay) : hardwareDelay(delay)
    {
        auto backend = std::make_unique<FakeMidiOuts>(juce::StringArray{"Synth"});
        synth = backend->synth("Synth");
        engine.midiOutputs().setBackend(std::move(backend));
        AudioEngine::InterfaceLayout layout;
        for (const int ch : {0, 1, 4, 5})
        {
            layout.inputs.setBit(ch);
            layout.outputs.setBit(ch);
        }
        layout.buffer = block;
        layout.inputLatency = inLatency;
        layout.outputLatency = outLatency;
        engine.setInterface(layout);
        engine.prepare(rate, block);
        session.newSet(2, 1);
        for (int t = 0; t < 2; ++t)
        {
            auto chain = LiveSet::chainOf(set().track(t));
            while (chain.getNumChildren() > 0)
                set().removeDevice(chain.getChild(0));
        }
        set().setTrackArm(0, true, false);
        wire.assign(static_cast<std::size_t>(rate) * 60, {});
        session.flush();
    }

    LiveSet& set() { return session.set(); }
    juce::ValueTree add(int track, const juce::String& type) { return set().insertDevice(LiveSet::chainOf(set().track(track)), -1, type); }
    void configure(const juce::ValueTree& device, const std::vector<std::pair<juce::Identifier, juce::var>>& values)
    {
        auto state = device.getChildWithName(ids::deviceState);
        for (const auto& [id, v] : values)
            state.setProperty(id, v, nullptr);
        session.flush();
    }

    /** One callback. Audio out comes back after both buffers and latencies; the synth answers a
        note with a pulse at its due time plus its delay and the input's way in. */
    void run(int blocks)
    {
        const auto port = engine.midiOutputs().open("Synth");
        for (int b = 0; b < blocks; ++b)
        {
            std::array<std::array<float, block>, 4> in{}, out{};
            for (int i = 0; i < block; ++i)
                for (std::size_t side = 0; side < 2; ++side)
                    in[2 + side][static_cast<std::size_t>(i)] = wire[static_cast<std::size_t>(now + i)][side];
            const float* inputs[4];
            float* outputs[4];
            for (std::size_t ch = 0; ch < 4; ++ch)
            {
                inputs[ch] = in[ch].data();
                outputs[ch] = out[ch].data();
            }
            {
                const rt::ScopedAudioThread audioThread;
                engine.process(outputs, 4, block, -1.0, inputs, 4);
            }
            const auto back = now + 2 * block + outLatency + inLatency + hardwareDelay;
            for (int i = 0; i < block; ++i)
            {
                main.push_back(out[0][static_cast<std::size_t>(i)]);
                for (std::size_t side = 0; side < 2; ++side)
                    if (connected)
                        wire[static_cast<std::size_t>(back + i)][side] += out[2 + side][static_cast<std::size_t>(i)];
            }
            REQUIRE(waitSent(*port));
            const auto notes = synth->played();
            for (; answered < notes.size(); ++answered)
            {
                // Heard by the input at its due time: in the callback one buffer and the way in later.
                const auto at = std::llround(notes[answered].on * rate) + block + inLatency + hardwareDelay;
                for (int i = 0; connected && i < 200; ++i)
                    wire[static_cast<std::size_t>(at + i)] = {0.5f, 0.5f};
            }
            now += block;
            if (b % 8 == 0)
            {
                session.processEngineEvents();
                session.snapshots().collectGarbage();
                session.flush();
            }
        }
    }
    void hit(int note = 60) { engine.midiInput().push(juce::MidiMessage::noteOn(1, note, static_cast<juce::uint8>(100))); }
    /** The first sample from `from` on that's louder than this. */
    std::int64_t firstLoud(std::int64_t from, float level = 0.1f) const
    {
        for (auto i = static_cast<std::size_t>(from); i < main.size(); ++i)
            if (std::abs(main[i]) > level)
                return static_cast<std::int64_t>(i);
        return -1;
    }
    template <typename Device>
    Device& live(int track)
    {
        for (const auto& d : session.processorForTrack(track)->chain()->devices)
            if (auto* found = dynamic_cast<Device*>(d.get()))
                return *found;
        FAIL("no such device");
        throw std::logic_error("unreachable");
    }

    const int hardwareDelay;
    bool connected = true;
    TuningRegistry tunings;
    AudioEngine engine;
    SessionController session{engine, tunings, testRegistry()};
    std::shared_ptr<HardwareSynth> synth;
    std::vector<std::array<float, 2>> wire;
    std::vector<float> main;
    std::int64_t now = 0;
    std::size_t answered = 0;
};

const std::vector<std::pair<juce::Identifier, juce::var>> synthWiring{
    {externalIds::port, "Synth"}, {externalIds::channel, 2}, {externalIds::inputLeft, 4}, {externalIds::inputRight, 5}};
const std::vector<std::pair<juce::Identifier, juce::var>> effectWiring{
    {externalIds::outputLeft, 4}, {externalIds::outputRight, 5}, {externalIds::inputLeft, 4}, {externalIds::inputRight, 5}};

LatencyProbe::State measure(Loop& loop, LatencyProbe& probe)
{
    probe.start();
    for (int i = 0; i < 100 && probe.state() == LatencyProbe::State::running; ++i)
        loop.run(32);
    return probe.state();
}
} // namespace

TEST_CASE("External Instrument: measures the synth's delay, and its latency is the whole round trip", "[external]")
{
    const auto violations = rt::violationCount();
    for (const int delay : {0, 37, 1000})
    {
        Loop loop(delay);
        auto node = loop.add(0, ExternalInstrumentDevice::typeId);
        loop.configure(node, synthWiring);
        loop.run(16);
        auto& device = loop.live<ExternalInstrumentDevice>(0);
        REQUIRE(measure(loop, device.probe()) == LatencyProbe::State::done);
        INFO("the synth takes " << delay << " samples");
        CHECK(device.measuredLatencyMs() == Catch::Approx(delay / rate * 1000.0).margin(0.03));
        CHECK(loop.synth->soundingNow() == 0);

        loop.set().setDeviceParameter(node, "extInst.latency", device.measuredLatencyMs());
        loop.session.flush();
        loop.run(200);
        CHECK(std::abs(loop.session.processorForTrack(0)->latencySamples() - (2 * block + inLatency + delay)) <= 1);

        // A note sounds in the mix exactly that much after it was played.
        const auto at = loop.now;
        loop.hit();
        loop.run(40);
        const auto heard = loop.firstLoud(at);
        REQUIRE(heard >= 0);
        CHECK(std::abs(heard - at - (2 * block + inLatency + delay)) <= 1);
        CHECK(loop.synth->played().back().channel >= 1);
    }
    CHECK(rt::violationCount() == violations);
}

TEST_CASE("External Instrument: measuring gives up when nothing comes back", "[external]")
{
    Loop loop(10);
    loop.connected = false;
    auto node = loop.add(0, ExternalInstrumentDevice::typeId);
    loop.configure(node, synthWiring);
    loop.run(16);
    CHECK(measure(loop, loop.live<ExternalInstrumentDevice>(0).probe()) == LatencyProbe::State::failed);
    loop.run(8);
    CHECK(loop.synth->soundingNow() == 0);
}

TEST_CASE("External Instrument: switched off or removed, its notes end", "[external]")
{
    Loop loop(10);
    auto node = loop.add(0, ExternalInstrumentDevice::typeId);
    loop.configure(node, synthWiring);
    loop.run(16);
    loop.hit();
    loop.run(8);
    REQUIRE(loop.synth->soundingNow() == 1);
    SECTION("off") { loop.set().setDeviceEnabled(node, false); }
    SECTION("removed") { loop.set().removeDevice(node); }
    SECTION("another port") { loop.configure(node, {{externalIds::port, ""}}); }
    loop.session.flush();
    loop.run(64);
    CHECK(loop.synth->soundingNow() == 0);
}

TEST_CASE("External Audio Effect: what comes back lines up with the dry signal and other tracks", "[external]")
{
    const auto violations = rt::violationCount();
    Loop loop(333);
    loop.add(0, TestRecorderDevice::typeId); // a steady 0.25 while a note is held
    auto node = loop.add(0, ExternalEffectDevice::typeId);
    loop.configure(node, effectWiring);
    loop.run(16);
    auto& device = loop.live<ExternalEffectDevice>(0);
    REQUIRE(measure(loop, device.probe()) == LatencyProbe::State::done);
    CHECK(device.measuredLatencyMs() == Catch::Approx(333 / rate * 1000.0).margin(0.03));
    loop.set().setDeviceParameter(node, "extFx.latency", device.measuredLatencyMs());
    loop.session.flush();
    loop.run(200);
    const int expected = 2 * block + outLatency + inLatency + 333;
    CHECK(std::abs(loop.session.processorForTrack(0)->latencySamples() - expected) <= 1);

    // Wet alone, then dry alone: the note starts at the same place.
    std::array<std::int64_t, 2> starts{};
    for (const int dry : {0, 1})
    {
        loop.set().setDeviceParameter(node, "extFx.mix", dry == 1 ? 0.0f : 1.0f);
        loop.session.flush();
        loop.run(64);
        const auto at = loop.now;
        loop.hit();
        loop.run(32);
        const auto heard = loop.firstLoud(at, 0.01f);
        REQUIRE(heard >= 0);
        starts[static_cast<std::size_t>(dry)] = heard - at;
        loop.engine.midiInput().push(juce::MidiMessage::noteOff(1, 60));
        loop.run(64);
    }
    CHECK(std::abs(starts[0] - starts[1]) <= 1);
    CHECK(std::abs(starts[1] - expected) <= 1);
    CHECK(rt::violationCount() == violations);
}

TEST_CASE("External devices: damaged state is harmless", "[external]")
{
    Loop loop(0);
    auto instrument = loop.add(0, ExternalInstrumentDevice::typeId);
    auto effect = loop.add(0, ExternalEffectDevice::typeId);
    for (const auto& bad : {juce::var("nan"), juce::var(-7), juce::var(1.0e300), juce::var(99999), juce::var(5000000000LL), juce::var("x")})
    {
        for (const auto& node : {instrument, effect})
            loop.configure(node, {{externalIds::port, bad}, {externalIds::channel, bad}, {externalIds::inputLeft, bad},
                                  {externalIds::inputRight, bad}, {externalIds::outputLeft, bad}, {externalIds::outputRight, bad}});
        loop.hit();
        loop.run(4);
    }
    for (const float x : loop.main)
        REQUIRE(std::isfinite(x));
}
