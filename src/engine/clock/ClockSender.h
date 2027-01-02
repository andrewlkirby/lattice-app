#pragma once

#include "core/RealtimeCheck.h"
#include "core/RtShared.h"
#include "engine/Transport.h"
#include "engine/midiout/MidiOutputs.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

namespace lattice
{

/** Sends MIDI clock to the outputs that asked for it (docs/07-m6-plugins-external.md, 6e, "Clock
    out"): 24 ticks a beat, each due when its sample is heard, with Start, Stop, Continue and the song
    position. The transport's own beats are used, so the ticks can't drift from the music.

    Ticks go on while the transport is stopped, so what follows knows the tempo before it starts. A
    position can only be given in sixteenths: playing from between two, or to an output that joins
    while playing, the other machine is told the next one and carries on from there. */
class ClockSender final : private MidiOutputs::Listener
{
public:
    explicit ClockSender(MidiOutputs& outputs);
    ~ClockSender() override;
    ClockSender(const ClockSender&) = delete;
    ClockSender& operator=(const ClockSender&) = delete;

    /** Message thread: which outputs get the clock, by name. */
    void setPorts(const juce::StringArray& names);
    const juce::StringArray& ports() const noexcept { return wanted; }
    /** Message thread. */
    void collectGarbage() { targets.collect(); }
    /** No audio runs any more (the ports have sent Stop: MidiOutputs::endAllNotes). */
    void audioStopped();

    // --- Audio thread -----------------------------------------------------------------------------
    /** Before the first render(): when the chunk's first sample is heard (steady clock, seconds). */
    void beginChunk(std::int64_t firstSample, double heardSeconds, double rate) noexcept LATTICE_NONBLOCKING;
    /** The stretch [from, to) of the chunk, with the transport as it is there. */
    void render(const Transport& transport, std::int64_t from, std::int64_t to) noexcept LATTICE_NONBLOCKING;
    /** After the last render(). */
    void endChunk() noexcept LATTICE_NONBLOCKING;

    static constexpr int ticksPerBeat = 24, ticksPerSixteenth = 6;

private:
    struct Target
    {
        std::shared_ptr<MidiOutPort> port;
        mutable std::atomic<bool> running{false};
        mutable std::int64_t joinAt = -1; // the tick it carries on from (audio thread)
    };
    using Targets = std::vector<std::shared_ptr<const Target>>;

    void midiOutputsChanged() override { connect(); }
    void connect();
    double heardAt(std::int64_t sample) const noexcept { return chunkHeard + static_cast<double>(sample - chunkSample) / sampleRate; }
    static void send(const Target& target, std::uint8_t status, double due, int position = -1) noexcept LATTICE_NONBLOCKING;
    static void stopAll(const Targets& all, double due) noexcept LATTICE_NONBLOCKING;

    MidiOutputs& outputs;
    juce::StringArray wanted;
    RtShared<Targets> targets{std::make_shared<const Targets>()}; // never null

    // Audio thread
    std::int64_t chunkSample = 0;
    double chunkHeard = 0.0, sampleRate = 48000.0;
    bool playing = false;
    std::int64_t nextTick = 0;     // playing: counted from beat 0
    double expectedBeat = 0.0;     // where the transport should be if it just went on
    double untilFreeTick = 0.0;    // stopped: samples to the next tick
};

} // namespace lattice
