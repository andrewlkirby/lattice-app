#pragma once

#include "core/LatencyStats.h"
#include "core/RealtimeCheck.h"
#include "core/RtFifo.h"

#include <juce_audio_devices/juce_audio_devices.h>

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <vector>

namespace lattice
{

/** A short MIDI message and when it leaves the computer, on the steady clock in seconds. */
struct OutgoingMidi
{
    double due = 0.0;
    std::uint8_t bytes[3]{};
    std::uint8_t size = 0;
};

/** An open MIDI output, as the OS gives it. Called on the port's own thread only. */
class MidiOutConnection
{
public:
    virtual ~MidiOutConnection() = default;
    /** Sends now: a short message, or a whole SysEx (F0 ... F7). May wait for the driver. due: the
        time it was meant for (OutgoingMidi), for an API that stamps messages. */
    virtual void send(const std::uint8_t* bytes, int size, double due) = 0;
};

/** The MIDI outputs there are: the system's, or a test's. Message thread. */
class MidiOutBackend
{
public:
    virtual ~MidiOutBackend() = default;
    virtual juce::Array<juce::MidiDeviceInfo> devices() const = 0;
    virtual std::unique_ptr<MidiOutConnection> open(const juce::String& identifier) = 0;
    /** Called when outputs come or go. */
    std::function<void()> onChange;

    static std::unique_ptr<MidiOutBackend> system();
};

/** One open MIDI output with its thread (docs/07-m6-plugins-external.md, 6d, "Sending MIDI to
    hardware with accurate timing"). Messages are queued with the time they're due, from any thread
    without waiting, and the port's thread sends each at its time. A thread per port, so a slow one
    (a 5-pin MIDI cable takes a millisecond per note) never holds up the others.

    It knows which notes sound on it, and ends them when it goes, so unplugging a track or quitting
    leaves nothing hanging. The same goes for MIDI clock: it's stopped. */
class MidiOutPort
{
public:
    static constexpr int queueSize = 8192;

    MidiOutPort(juce::String portName, std::unique_ptr<MidiOutConnection> connection);
    ~MidiOutPort();
    MidiOutPort(const MidiOutPort&) = delete;
    MidiOutPort& operator=(const MidiOutPort&) = delete;

    const juce::String& name() const noexcept { return portName; }

    /** Any thread: queues a message. Messages due at the same time leave in the order queued. False
        if the queue was full. Call wake() after the last of a batch. */
    bool queue(const OutgoingMidi& message) noexcept LATTICE_NONBLOCKING;
    /** Any thread: the port's thread looks at the queue. */
    void wake() noexcept LATTICE_NONBLOCKING;
    /** Not the audio thread: a whole SysEx message (F0 ... F7), sent as soon as it can be, in order
        with other SysEx. */
    void sendSysex(std::vector<std::uint8_t> message);
    /** Any thread but the audio thread: what's queued is dropped, every sounding note ends, and a
        clock that runs is stopped. */
    void endNotes() noexcept;

    /** Message thread: ends its notes and closes the OS's port now, though others may still hold this
        object (what they send goes nowhere): the port is wanted by someone else, or is unplugged. */
    void close();

    /** How far this port is from being on time: added to every message's time (negative: earlier). */
    void setOffsetMs(double ms) noexcept { offsetSeconds.store(ms * 0.001, std::memory_order_relaxed); }

    /** How late messages left, in milliseconds after they were due. */
    LatencyStats& lateness() noexcept { return late; }
    /** Any thread: short messages queued and not sent yet. */
    int waitingToSend() const noexcept { return unsent.load(std::memory_order_acquire); }
    /** Messages lost because the queue was full. */
    std::uint32_t droppedCount() const noexcept { return fifo.droppedCount(); }

private:
    class Sender;
    std::unique_ptr<Sender> sender;
    const juce::String portName;
    MpscQueue<OutgoingMidi> fifo{queueSize};
    std::mutex sysexLock; // message thread and the port's thread
    std::vector<std::vector<std::uint8_t>> sysex;
    std::atomic<bool> anySysex{false}, ending{false}, closed{false};
    std::atomic<int> unsent{0};
    std::atomic<double> offsetSeconds{0.0};
    LatencyStats late;
};

/** The one owner of the computer's MIDI outputs, so none is opened twice (docs/07, 6d): tracks and
    devices share an open port by name; a control surface takes one for itself (reserve()), and it's
    then not offered to, or taken away from, the tracks. Found by name, as identifiers can change
    between sessions. Message thread, but for the ports themselves. */
class MidiOutputs
{
public:
    struct Listener
    {
        virtual ~Listener() = default;
        /** Outputs came or went, or a surface took or let go of one: open() again. */
        virtual void midiOutputsChanged() = 0;
    };

    MidiOutputs();
    ~MidiOutputs();

    /** Until then there are none (tests never touch the machine's). */
    void setBackend(std::unique_ptr<MidiOutBackend> b);

    struct Info
    {
        juce::String name;
        bool reserved = false; // a control surface's
    };
    std::vector<Info> available() const;

    /** The open port of that name, shared with everyone else using it; opened if need be. Null if it
        isn't there, can't be opened, or is a control surface's. It closes when the last user lets go. */
    std::shared_ptr<MidiOutPort> open(const juce::String& name);

    /** Takes a port for a control surface, which opens it itself. Anyone using it loses it. */
    void reserve(const juce::String& name);
    void release(const juce::String& name);
    bool isReserved(const juce::String& name) const;

    /** A port's offset (MidiOutPort::setOffsetMs), kept whether it's open or not. */
    void setOffsetMs(const juce::String& name, double ms);
    double offsetMs(const juce::String& name) const;
    static constexpr double maxOffsetMs = 200.0;

    /** Every open port ends its notes (the audio device stopped). */
    void endAllNotes();

    void addListener(Listener* l) { listeners.add(l); }
    void removeListener(Listener* l) { listeners.remove(l); }

private:
    void changed();
    void closePort(const juce::String& name);

    std::unique_ptr<MidiOutBackend> backend;
    std::map<juce::String, std::weak_ptr<MidiOutPort>> ports;
    std::map<juce::String, int> reservations;
    std::map<juce::String, double> offsets;
    mutable std::mutex lock; // endAllNotes() comes from the thread that stops the audio device
    juce::ListenerList<Listener> listeners;
};

} // namespace lattice
