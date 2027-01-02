// The Tuning Verifier (docs/07-m6-plugins-external.md, 6e, test 9): how finely pitches are measured,
// the built-in Synth in Colundi, and a synth on a simulated cable, set right and wrong.

#include "devices/external/ExternalDevices.h"
#include "support/HardwareSynth.h"
#include "support/TestDevices.h"
#include "tools/PitchDetector.h"
#include "tools/TuningVerifier.h"
#include "tuning/TuningRegistry.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>

#include <cmath>
#include <numbers>
#include <random>

using namespace lattice;
using namespace lattice::test;

namespace
{
constexpr double rate = 48000.0;
constexpr int block = 256, inLatency = 90, outLatency = 130;

template <typename Shape>
std::vector<float> sound(double hz, double atRate, double seconds, Shape&& shape)
{
    std::vector<float> out(static_cast<std::size_t>(atRate * seconds));
    for (std::size_t i = 0; i < out.size(); ++i)
        out[i] = static_cast<float>(shape(std::fmod(hz * static_cast<double>(i) / atRate, 1.0), static_cast<double>(i) / atRate));
    return out;
}
double sine(double phase) { return std::sin(2.0 * std::numbers::pi * phase); }

/** An engine on an interface. A synth on a cable, if it has one, plays plain tones at the pitches it
    was really sent, `delay` samples later. */
struct Rig
{
    explicit Rig(int hardwareDelay = 0) : delay(hardwareDelay)
    {
        auto backend = std::make_unique<FakeMidiOuts>(juce::StringArray{"Synth"});
        synth = backend->synth("Synth");
        engine.midiOutputs().setBackend(std::move(backend));
        port = engine.midiOutputs().open("Synth");
        AudioEngine::InterfaceLayout layout;
        layout.inputs.setRange(0, 2, true);
        layout.outputs.setRange(0, 2, true);
        layout.buffer = block;
        layout.inputLatency = inLatency;
        layout.outputLatency = outLatency;
        engine.setInterface(layout);
        engine.prepare(rate, block);
        session.newSet(1, 1);
        session.flush();
    }
    ~Rig() { CHECK(rt::violationCount() == violationsBefore); }
    Rig(const Rig&) = delete;
    Rig& operator=(const Rig&) = delete;

    LiveSet& set() { return session.set(); }
    void tune(const juce::String& id) { set().track(0).setProperty(ids::tuningId, id, nullptr); }
    void useHardware(const HardwareProfile& profile)
    {
        auto chain = LiveSet::chainOf(set().track(0));
        while (chain.getNumChildren() > 0)
            set().removeDevice(chain.getChild(0));
        device = set().insertDevice(chain, -1, ExternalInstrumentDevice::typeId);
        auto state = device.getChildWithName(ids::deviceState);
        for (const auto& [id, v] : std::initializer_list<std::pair<juce::Identifier, juce::var>>{
                 {externalIds::port, "Synth"}, {externalIds::channel, 2}, {externalIds::inputLeft, 0}, {externalIds::inputRight, 1}})
            state.setProperty(id, v, nullptr);
        state.removeChild(state.getChildWithName(HardwareProfile::nodeType), nullptr);
        state.appendChild(profile.toTree(), nullptr);
        session.flush();
    }

    void render()
    {
        std::array<std::array<float, block>, 2> in{}, out{};
        for (int i = 0; connected && i < block; ++i)
            in[0][static_cast<std::size_t>(i)] = in[1][static_cast<std::size_t>(i)] = tone(now + i);
        const float* inputs[2] = {in[0].data(), in[1].data()};
        float* outputs[2] = {out[0].data(), out[1].data()};
        {
            const rt::ScopedAudioThread audioThread;
            engine.process(outputs, 2, block, -1.0, inputs, 2);
        }
        now += block;
        REQUIRE(waitSent(*port));
        notes = synth->played();
        if (now / block % 8 == 0)
        {
            session.processEngineEvents();
            session.snapshots().collectGarbage();
            session.flush();
        }
    }
    void run(TuningVerifier& verifier)
    {
        for (int i = 0; i < 200000 && verifier.isRunning(); ++i)
        {
            render();
            if (i % 4 == 0)
                verifier.advance();
        }
        REQUIRE_FALSE(verifier.isRunning());
    }

    const int violationsBefore = static_cast<int>(rt::violationCount());
    const int delay;
    bool connected = true;
    TuningRegistry tunings;
    AudioEngine engine;
    SessionController session{engine, tunings, testRegistry()};
    std::shared_ptr<HardwareSynth> synth;
    std::shared_ptr<MidiOutPort> port;
    std::vector<HardwareSynth::Note> notes;
    juce::ValueTree device;
    std::int64_t now = 0;

private:
    /** What the interface gives the computer at a sample: the newest note's tone, a buffer, the way
        in and the synth's own delay after it was due. */
    float tone(std::int64_t sample) const
    {
        const double at = static_cast<double>(sample - block - inLatency - delay) / rate;
        for (auto n = notes.rbegin(); n != notes.rend(); ++n)
            if (at >= n->on - 1.0e-9 && (n->off < 0.0 || at < n->off))
                return static_cast<float>(0.5 * std::cos(2.0 * std::numbers::pi * n->hz * (at - n->on)));
        return 0.0f;
    }
};
} // namespace

TEST_CASE("Pitch: measured within hundredths of a cent, whatever the waveform and sample rate", "[verifier]")
{
    for (const double atRate : {44100.0, 48000.0, 96000.0})
        for (const double hz : {27.5, 54.321, 110.37, 261.9, 440.0, 1033.7, 2600.3, 4321.0, 9876.5})
        {
            INFO(hz << " Hz at " << atRate);
            const auto off = [&](const std::vector<float>& x) {
                const auto p = pitch::detect(x, atRate);
                return p.hz > 0.0 ? std::abs(centsBetween(p.hz, hz)) : 1.0e9;
            };
            const double finest = hz < 4000.0 ? 0.01 : 0.03; // a period is a few samples up there
            const double seconds = hz < 80.0 ? 0.8 : 0.4;
            CHECK(off(sound(hz, atRate, seconds, [](double p, double) { return 0.3 * sine(p); })) < finest);
            CHECK(off(sound(hz, atRate, seconds, [](double p, double t) { return std::exp(-3.0 * t) * sine(p) + 0.2; })) < 0.05);
            if (hz * 5.0 < atRate * 0.5)
            {
                // Overtones louder than the note itself, then no fundamental at all.
                CHECK(off(sound(hz, atRate, seconds, [](double p, double) { return 0.1 * sine(p) + 0.3 * sine(2 * p) + 0.2 * sine(5 * p); })) < finest);
                CHECK(off(sound(hz, atRate, seconds, [](double p, double) { return 0.3 * sine(2 * p) + 0.3 * sine(3 * p); })) < finest);
            }
        }
}

TEST_CASE("Pitch: none in noise or silence", "[verifier]")
{
    std::mt19937 random(5);
    std::uniform_real_distribution<float> any(-0.5f, 0.5f);
    std::vector<float> noise(24000);
    for (auto& x : noise)
        x = any(random);
    const auto p = pitch::detect(noise, rate);
    CHECK((p.hz == 0.0 || p.unevenness > 0.3));
    CHECK(pitch::detect(std::vector<float>(24000), rate).hz == 0.0);
    CHECK(pitch::detect(std::vector<float>(10), rate).hz == 0.0);
}

TEST_CASE("Tuning Verifier: the built-in Synth plays Colundi within 0.1 cent, and bends right", "[verifier]")
{
    Rig rig;
    rig.tune(TuningRegistry::colundiId);
    rig.set().setDeviceParameter(LiveSet::chainOf(rig.set().track(0)).getChild(0), "osc2.detune", 0.0f); // one plain pitch
    JobPool jobs(2);
    const bool background = GENERATE(false, true);
    TuningVerifier verifier(rig.session, background ? &jobs : nullptr);
    REQUIRE(verifier.start(0, {.from = 30, .to = background ? 34 : 100}).isEmpty());
    if (background)
    {
        for (int i = 0; i < 20000 && verifier.isRunning(); ++i)
        {
            rig.render();
            verifier.advance();
            jobs.deliverFinished();
        }
        jobs.waitUntilIdle(5000);
        jobs.deliverFinished();
        verifier.advance();
    }
    else
        rig.run(verifier);
    INFO(verifier.summary(0.1));
    CHECK(verifier.problem().isEmpty());
    REQUIRE_FALSE(verifier.notes().empty());
    for (const auto& n : verifier.notes())
    {
        INFO("#" << n.note << ": " << n.expectedHz << " Hz, heard " << n.heardHz);
        CHECK(n.outcome == TuningVerifier::Outcome::measured);
        CHECK(std::abs(n.cents()) < 0.1);
    }
    REQUIRE(verifier.bend().has_value());
    CHECK(verifier.bend()->outcome == TuningVerifier::Outcome::measured);
    CHECK_FALSE(verifier.bend()->isOff());
}

TEST_CASE("Tuning Verifier: two oscillators a little apart still have a pitch", "[verifier]")
{
    Rig rig; // the Synth as it comes, its second oscillator 7 cents sharp
    rig.tune(TuningRegistry::colundiId);
    TuningVerifier verifier(rig.session);
    REQUIRE(verifier.start(0, {.from = 30, .to = 90}).isEmpty());
    rig.run(verifier);
    INFO(verifier.summary(3.0));
    for (const auto& n : verifier.notes())
        CHECK((n.outcome == TuningVerifier::Outcome::measured && !n.isOff(TuningVerifier::defaultThreshold)));
}

TEST_CASE("Tuning Verifier: a synth on a cable, its latency, and a wrong bend range named", "[verifier][external]")
{
    constexpr int delay = 333;
    Rig rig(delay);
    rig.tune(TuningRegistry::colundiId);
    HardwareProfile profile;
    profile.method = RetuneMethod::perNote;
    profile.bendRange = 48;
    profile.sendsSetup = true;
    rig.useHardware(profile);
    TuningVerifier verifier(rig.session);
    REQUIRE(verifier.start(0, {.from = 48, .to = 60, .latency = true}).isEmpty());
    rig.run(verifier);
    INFO(verifier.summary(3.0));
    CHECK(verifier.problem().isEmpty());
    REQUIRE(verifier.latencyMs().has_value());
    CHECK(std::abs(*verifier.latencyMs() * rate / 1000.0 - delay) <= 1.0);
    for (const auto& n : verifier.notes())
        CHECK((n.outcome == TuningVerifier::Outcome::measured && !n.isOff(1.0))); // 48 semitones in 8192 steps: 0.6 cent
    REQUIRE(verifier.bend().has_value());
    CHECK_FALSE(verifier.bend()->isOff());

    // The same synth, but it never hears about the range: it stays at its own.
    Rig wrong;
    wrong.tune(TuningRegistry::colundiId);
    profile.sendsSetup = false;
    wrong.useHardware(profile);
    TuningVerifier second(wrong.session);
    REQUIRE(second.start(0, {.from = 48, .to = 60}).isEmpty());
    wrong.run(second);
    INFO(second.summary(3.0));
    REQUIRE(second.bend().has_value());
    CHECK(second.bend()->isOff());
    CHECK(std::lround(second.bend()->heardRange) == 2);
    CHECK(second.bend()->profileRange == 48);
    CHECK(std::any_of(second.notes().begin(), second.notes().end(), [](const auto& n) { return n.isOff(3.0); }));
    CHECK(second.summary(3.0).contains("its profile says"));
}

TEST_CASE("Tuning Verifier: says why it can't, gives up on silence, and leaves no note behind", "[verifier][external]")
{
    Rig rig;
    TuningVerifier verifier(rig.session);
    CHECK(verifier.start(7, {}).isNotEmpty());
    rig.session.play();
    for (int i = 0; i < 4; ++i)
        rig.render();
    CHECK(verifier.start(0, {}).isNotEmpty()); // playing
    rig.session.stop();
    for (int i = 0; i < 4; ++i)
        rig.render();

    rig.useHardware({});
    rig.connected = false;
    REQUIRE(verifier.start(0, {}).isEmpty());
    rig.run(verifier);
    CHECK(verifier.problem().isNotEmpty());
    CHECK(verifier.notes()[0].outcome == TuningVerifier::Outcome::silent);
    CHECK(verifier.notes()[10].outcome == TuningVerifier::Outcome::waiting); // it didn't try them all

    rig.connected = true;
    REQUIRE(verifier.start(0, {}).isEmpty());
    for (int i = 0; i < 80 && verifier.playing() < 0; ++i)
    {
        rig.render();
        verifier.advance();
    }
    INFO(verifier.problem());
    REQUIRE(verifier.playing() >= 0);
    for (int i = 0; i < 4; ++i)
        rig.render();
    CHECK(rig.synth->soundingNow() == 1);
    verifier.stop();
    for (int i = 0; i < 4; ++i)
        rig.render();
    CHECK(rig.synth->soundingNow() == 0);

    auto chain = LiveSet::chainOf(rig.set().track(0));
    while (chain.getNumChildren() > 0)
        rig.set().removeDevice(chain.getChild(0));
    CHECK(verifier.start(0, {}).contains("no instrument"));
}
