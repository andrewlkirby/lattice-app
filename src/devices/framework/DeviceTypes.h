#pragma once

#include "core/RealtimeCheck.h"
#include "engine/MidiInputQueue.h"

#include <atomic>
#include <cstdint>

namespace lattice
{

class MidiOutputs;
class TrackTuning;
class SamplePool;

enum class DeviceKind : std::uint8_t
{
    MidiEffect,
    Instrument,
    AudioEffect,
    Rack // an Instrument or Effect Rack; it says itself which one it acts as
};

/** MIDI events for one block, at sample offsets within it, in non-decreasing time order. Fixed
    capacity: events beyond it are dropped and counted, never allocated. */
struct MidiBlock
{
    TimedMidi* events = nullptr;
    int capacity = 0;
    int count = 0;
    std::uint32_t dropped = 0;

    void clear() noexcept { count = 0; }

    void add(int offset, std::uint8_t status, std::uint8_t data1, std::uint8_t data2) noexcept LATTICE_NONBLOCKING
    {
        if (count >= capacity)
        {
            ++dropped;
            return;
        }
        auto& e = events[count++];
        e.sampleOffset = offset;
        e.bytes[0] = status;
        e.bytes[1] = data1;
        e.bytes[2] = data2;
        e.size = 3;
    }

    void add(const TimedMidi& e) noexcept LATTICE_NONBLOCKING
    {
        if (count >= capacity)
        {
            ++dropped;
            return;
        }
        events[count++] = e;
    }

    /** Inserts keeping time order (after events at the same offset). For MIDI effects that make
        events out of order. */
    void insertSorted(const TimedMidi& e) noexcept LATTICE_NONBLOCKING
    {
        if (count >= capacity)
        {
            ++dropped;
            return;
        }
        int i = count;
        while (i > 0 && events[i - 1].sampleOffset > e.sampleOffset)
        {
            events[i] = events[i - 1];
            --i;
        }
        events[i] = e;
        ++count;
    }

    const TimedMidi* begin() const noexcept { return events; }
    const TimedMidi* end() const noexcept { return events + count; }
};

inline bool isNoteOn(const TimedMidi& e) noexcept
{
    return (e.bytes[0] & 0xf0) == 0x90 && e.bytes[2] > 0;
}

inline bool isNoteOff(const TimedMidi& e) noexcept
{
    return (e.bytes[0] & 0xf0) == 0x80 || ((e.bytes[0] & 0xf0) == 0x90 && e.bytes[2] == 0);
}

/** Where a device's sidechain audio comes from: another track's output, before or after its audio
    effects (docs/04-m3-devices.md, "Sidechain"). trackId 0 = none. */
struct SidechainRoute
{
    std::int64_t trackId = 0;
    bool preFx = false;

    bool operator==(const SidechainRoute&) const = default;
};

/** Finds a source track's audio for this block (audio thread; the engine provides it). The source
    has always been rendered already: the engine orders tracks so sources come first. */
struct SidechainLookup
{
    virtual ~SidechainLookup() = default;
    /** Two channels from the block's start, or nullptr if the track isn't there. */
    virtual const float* const* channels(const SidechainRoute& route) const noexcept = 0;
};

/** Audio a device sends straight to outputs of the audio interface (an outboard effect's), from the
    chunk's start. It belongs to the device and is in the engine's list for one chunk. */
struct ExternalSend
{
    const float* channels[2] = {nullptr, nullptr};
    int outputs[2] = {-1, -1}; // the interface's output channels, from 0; -1: none
    ExternalSend* next = nullptr;
};

/** The outside world during one chunk (docs/07-m6-plugins-external.md, 6d): the audio interface's
    inputs and outputs, and when things happen on the steady clock, for timing MIDI that leaves the
    computer. */
struct LiveIo
{
    /** By the interface's channel number; null where a channel isn't open. From the chunk's start. */
    const float* const* inputs = nullptr;
    int numInputs = 0;
    double chunkSeconds = 0.0;  // when the chunk starts being computed (without the callbacks' jitter)
    double bufferSeconds = 0.0; // the interface's buffer
    double outputSeconds = 0.0; // from then until the chunk's first sample is heard
    std::atomic<ExternalSend*>* sends = nullptr;

    const float* input(int channel) const noexcept { return channel >= 0 && channel < numInputs ? inputs[channel] : nullptr; }

    /** Any of the engine's threads: these outputs get this audio as well, once the chunk is done. */
    void send(ExternalSend& s) const noexcept LATTICE_NONBLOCKING
    {
        if (sends == nullptr)
            return;
        s.next = sends->load(std::memory_order_relaxed);
        while (!sends->compare_exchange_weak(s.next, &s, std::memory_order_release, std::memory_order_relaxed))
        {
        }
    }
};

/** The audio interface's delays in samples, as its driver reports them (0 with none open). Written
    before devices are prepared for it, so a device reads them in prepare(). */
struct InterfaceTiming
{
    std::atomic<int> buffer{0}, inputLatency{0}, outputLatency{0};

    /** What goes out as MIDI one buffer after it's computed (the soonest that's steady) comes back
        in, as audio, this much later; the synth's own delay comes on top. */
    int midiRoundTrip() const noexcept { return 2 * buffer.load() + inputLatency.load(); }
    /** The same for audio sent out of the interface. */
    int audioRoundTrip() const noexcept { return 2 * buffer.load() + outputLatency.load() + inputLatency.load(); }
};

/** Musical time for one block, as devices see it. While the transport is stopped, beatAtStart is
    a free-running beat at the current tempo, so tempo-synced devices (LFOs, delays, the
    arpeggiator) keep working. */
struct DeviceTimeInfo
{
    double sampleRate = 48000.0;
    double tempo = 120.0;
    double samplesPerBeat = 24000.0;
    double beatAtStart = 0.0;
    std::int64_t blockStartSample = 0;
    int timeSigNumerator = 4;
    int timeSigDenominator = 4;
    double barStartBeat = 0.0; // where the bar at beatAtStart began
    int barIndex = 0;          // that bar, from 0
    bool playing = false;
    bool recording = false; // the session records: a clip is recorded, or overdub is on
    const SidechainLookup* sidechains = nullptr; // the engine's; null outside it
    int sidechainOffset = 0;                     // where this block starts in the chunk (the sources' buffers, io)
    const LiveIo* io = nullptr;                  // the engine's; null outside it
    double mixDelaySeconds = 0.0; // how much later than it's computed the mix plays this block: delay compensation

    double beatAt(int offset) const noexcept { return beatAtStart + offset / samplesPerBeat; }
};

/** What a device processes in one block: stereo audio in place, MIDI in, and (MIDI effects) MIDI
    out. Instruments overwrite the audio; audio effects transform it. */
struct DeviceBuffers
{
    float* const* channels = nullptr;
    int numChannels = 2;
    int numSamples = 0;
    MidiBlock* midiIn = nullptr;
    MidiBlock* midiOut = nullptr; // MIDI effects only
    const float* const* sidechain = nullptr; // a sidechain source's audio, or nullptr (3e)
};

/** What a device gets from its track when it is created. */
struct DeviceCreateContext
{
    const TrackTuning* tuning = nullptr; // the track's tuning; outlives the device
    SamplePool* samples = nullptr;       // the shared sample pool (3b)
    MidiOutputs* midiOutputs = nullptr;  // the computer's MIDI outputs (6d); null: none
    const InterfaceTiming* interfaceTiming = nullptr; // outlives the device; null: no interface
};

} // namespace lattice
