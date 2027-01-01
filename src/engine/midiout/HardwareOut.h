#pragma once

#include "core/RealtimeCheck.h"
#include "core/SettledShared.h"
#include "devices/framework/PerNoteExpression.h"
#include "engine/midiout/HardwareProfile.h"
#include "engine/midiout/MidiOutputs.h"
#include "tuning/TrackTuning.h"

#include <array>
#include <atomic>
#include <cstdint>

namespace lattice
{

/** Plays a track's notes on a hardware synth in the track's tuning (docs/07-m6-plugins-external.md,
    6d, "Retuning external hardware"): takes the track's events, works out what the synth must be
    sent by its profile, and queues it on the port with the time each message is due.

    - Every pitch comes from TrackTuning, as the instruments' do: the tuning, the note offset, the
      track's bend and per-note slides along the table. A note that's held follows a change of any.
    - perNote: the nearest semitone, on a channel of its own, bent the rest of the way. The bend goes
      out before the note. A free channel is taken, the one released longest ago first, so the tails
      of released notes keep their pitch; with none free the oldest note ends.
    - monoBend: the last note played sounds; letting it go returns to the one still held before it.
      With glide, a note played over another slides from its pitch.
    - mts: plain notes; followTuning() sends the synth its table.
    - A note the synth can't reach (unmapped, past the bend's range or MTS's) isn't sent, rather than
      played at the wrong pitch, and is counted.

    Threads: setters, prepare(), followTuning() and destruction on the message thread; process() on
    the audio thread. */
class HardwareOut final : private MidiOutputs::Listener
{
public:
    /** Where the notes go. */
    struct Route
    {
        juce::String port; // its name; empty: nowhere
        int channel = 1;   // 1 to 16, for the methods that use one channel
        HardwareProfile profile;
        bool operator==(const Route&) const = default;
    };

    explicit HardwareOut(const TrackTuning& trackTuning);
    ~HardwareOut() override;
    HardwareOut(const HardwareOut&) = delete;
    HardwareOut& operator=(const HardwareOut&) = delete;

    /** The ports to use; outlives this. Null: none. */
    void setOutputs(MidiOutputs* newOutputs);
    void setRoute(const Route& newRoute);
    const Route& route() const noexcept { return wanted; }
    bool isRouted() const noexcept { return wanted.port.isNotEmpty(); }
    /** Whether its port is open. */
    bool isConnected() const noexcept { return port != nullptr; }

    /** While the audio thread isn't running it: what sounds ends. */
    void prepare(double newSampleRate);

    /** MTS: sends the tuning if it changed since the last time (the whole table, or while notes are
        held only the notes that changed, in real time). Nothing for the other methods. Call when the
        track's tuning may have changed. */
    void followTuning();
    /** Sends the synth its setup again (it was switched on after Lattice): bend range, MPE zone, MTS
        table. */
    void sendSetup();

    /** Notes not sent because the synth can't reach their pitch, since the last call. */
    int takeUnreachable() noexcept { return unreachable.exchange(0, std::memory_order_relaxed); }

    // --- Audio thread -----------------------------------------------------------------------------
    /** One block's events; an event at offset o is due at firstDue + o / sampleRate. */
    void process(const TimedMidi* events, int count, int numSamples, double firstDue) noexcept LATTICE_NONBLOCKING;
    /** Every note ends at the start of the next block (any thread). */
    void endNotes() noexcept { ending.store(true, std::memory_order_relaxed); }

private:
    struct Config
    {
        std::shared_ptr<MidiOutPort> port;
        int channel = 0; // 0 to 15
        HardwareProfile profile;
    };
    struct Voice
    {
        bool on = false, perNote = false;
        std::uint8_t sourceChannel = 0, note = 0, velocity = 0, outChannel = 0, outNote = 0;
        std::uint64_t started = 0;
    };
    struct Channel
    {
        int notes = 0;              // sounding on it
        std::uint64_t released = 0; // when its last one ended
        int bend = -1;              // last sent (0..16383), or -1
    };

    void midiOutputsChanged() override { connect(); }
    void connect();
    void sendChannelSetup();
    std::array<double, 128> currentTable() const;

    void take(const TimedMidi& e, double due) noexcept LATTICE_NONBLOCKING;
    void noteOn(const TimedMidi& e, double due) noexcept LATTICE_NONBLOCKING;
    void noteOff(const TimedMidi& e, double due) noexcept LATTICE_NONBLOCKING;
    /** Takes a voice off the books, without a message. */
    void forget(Voice& v) noexcept LATTICE_NONBLOCKING;
    void stop(Voice& v, int velocity, double due) noexcept LATTICE_NONBLOCKING;
    void endVoices(double due) noexcept LATTICE_NONBLOCKING;
    /** Sends each sounding note's bend if it's no longer what was sent. */
    void retune(double due) noexcept LATTICE_NONBLOCKING;
    /** Moves a glide on, up to a sample of this block. */
    void glideTo(double sample, double firstDue) noexcept LATTICE_NONBLOCKING;
    void sendBend(int channel, double semitones, double due) noexcept LATTICE_NONBLOCKING;
    void send(int status, int channel, int data1, int data2, double due) noexcept LATTICE_NONBLOCKING;
    /** To the channels that what isn't one note's goes to. */
    void sendToAll(const TimedMidi& e, double due) noexcept LATTICE_NONBLOCKING;
    /** A note's pitch now, as a MIDI note with a fraction (69 = 440 Hz); false if it has none. */
    bool pitchOf(const Voice& v, double& semitones) const noexcept LATTICE_NONBLOCKING;
    int chooseChannel(double due) noexcept LATTICE_NONBLOCKING;
    Voice* newestVoice() noexcept LATTICE_NONBLOCKING;
    Voice* oldestVoice() noexcept LATTICE_NONBLOCKING;
    /** Whether the method bends notes into place. */
    bool bends() const noexcept LATTICE_NONBLOCKING
    {
        return active->profile.method == RetuneMethod::perNote || active->profile.method == RetuneMethod::monoBend;
    }
    bool isMono() const noexcept LATTICE_NONBLOCKING { return active->profile.method == RetuneMethod::monoBend; }

    const TrackTuning& tuning;
    MidiOutputs* outputs = nullptr;
    Route wanted;
    std::shared_ptr<MidiOutPort> port; // the message thread's
    SettledShared<Config> configs;
    std::array<double, 128> sentTable{};
    bool tableSent = false;

    // Audio thread
    const SettledShared<Config>::Version* settledOn = nullptr;
    const Config* active = nullptr;
    double sampleRate = 48000.0;
    std::array<Voice, 128> voices{};
    std::array<Channel, 16> channels{};
    PerNoteExpression expression;
    float channelBend = 0.0f;
    std::uint64_t clock = 0; // counts notes, for which came first
    double lastDue = 0.0;
    bool queued = false;
    double glideOffset = 0.0, glideStep = 0.0; // semitones from the pitch, and how much a step takes off
    double glideWait = 0.0;                    // samples to the next step, from the block's start
    std::atomic<bool> ending{false};
    std::atomic<int> sounding{0};
    std::atomic<int> unreachable{0};
};

} // namespace lattice
