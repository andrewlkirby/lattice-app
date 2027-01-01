#pragma once

#include "engine/midiout/MidiOutputs.h"
#include "tuning/external/TuningExport.h"

#include <array>
#include <chrono>
#include <cmath>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace lattice::test
{

/** A stand-in for a hardware synth on a MIDI cable (docs/07-m6-plugins-external.md, "Hardware here:
    none yet"): keeps every message with its time, and works out the pitch each note really plays from
    the bends, bend ranges and MTS tunings it was sent, as a synth would. */
class HardwareSynth
{
public:
    struct Message
    {
        double due = 0.0, sent = 0.0; // steady-clock seconds
        std::vector<std::uint8_t> bytes;
        int status() const { return bytes[0] & 0xf0; }
        int channel() const { return bytes[0] & 0x0f; }
    };
    struct Note
    {
        double on = 0.0, off = -1.0; // due times; off < 0: still sounding
        int channel = 0, key = 0, velocity = 0;
        double hzAtStart = 0.0, hz = 0.0; // as it began, and as it ended or is now
    };

    void receive(const std::uint8_t* bytes, int size, double due)
    {
        const std::scoped_lock hold(lock);
        messages.push_back({due, std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(),
                            {bytes, bytes + size}});
        take(messages.back());
    }

    std::vector<Message> all() const
    {
        const std::scoped_lock hold(lock);
        return messages;
    }
    std::vector<Note> played() const
    {
        const std::scoped_lock hold(lock);
        return notes;
    }
    int soundingNow() const
    {
        const std::scoped_lock hold(lock);
        int n = 0;
        for (const auto& x : notes)
            n += x.off < 0.0 ? 1 : 0;
        return n;
    }
    int bendRangeOf(int channel) const
    {
        const std::scoped_lock hold(lock);
        return channels[static_cast<std::size_t>(channel)].range;
    }
    int mpeMembers() const
    {
        const std::scoped_lock hold(lock);
        return zone;
    }
    void clear()
    {
        const std::scoped_lock hold(lock);
        messages.clear();
        notes.clear();
    }

private:
    struct Channel
    {
        int bend = 8192, range = 2, parameterHigh = 127, parameterLow = 127;
    };

    double pitchOf(const Note& n) const
    {
        const auto& c = channels[static_cast<std::size_t>(n.channel)];
        const double bent = (c.bend - 8192) / 8192.0 * c.range;
        return table[static_cast<std::size_t>(n.key)] * std::exp2(bent / 12.0);
    }

    void take(const Message& m)
    {
        const auto& b = m.bytes;
        if (b[0] == 0xf0)
        {
            tune(b);
            return;
        }
        auto& c = channels[static_cast<std::size_t>(m.channel())];
        const bool on = m.status() == 0x90 && b[2] > 0;
        if (on)
        {
            Note n;
            n.on = m.due;
            n.channel = m.channel();
            n.key = b[1];
            n.velocity = b[2];
            n.hz = n.hzAtStart = pitchOf(n);
            notes.push_back(n);
        }
        else if (m.status() == 0x80 || m.status() == 0x90)
        {
            for (auto& n : notes)
                if (n.off < 0.0 && n.channel == m.channel() && n.key == b[1])
                    n.off = m.due;
        }
        else if (m.status() == 0xe0)
            c.bend = (b[2] << 7) | b[1];
        else if (m.status() == 0xb0)
        {
            if (b[1] == 101)
                c.parameterHigh = b[2];
            else if (b[1] == 100)
                c.parameterLow = b[2];
            else if (b[1] == 6 && c.parameterHigh == 0 && c.parameterLow == 0)
                c.range = b[2];
            else if (b[1] == 6 && c.parameterHigh == 0 && c.parameterLow == 6)
                zone = b[2];
        }
        for (auto& n : notes)
            if (n.off < 0.0)
                n.hz = pitchOf(n);
    }

    void tune(const std::vector<std::uint8_t>& b)
    {
        const auto set = [&](std::size_t note, std::size_t at) {
            if (const double hz = tuning_export::hzFromMtsBytes({b[at], b[at + 1], b[at + 2]}); hz > 0.0)
                table[note] = hz;
        };
        if (b.size() == 408 && b[1] == 0x7e && b[3] == 0x08 && b[4] == 0x01)
            for (std::size_t n = 0; n < 128; ++n)
                set(n, 22 + 3 * n);
        else if (b.size() > 8 && b[1] == 0x7f && b[3] == 0x08 && b[4] == 0x02)
            for (std::size_t i = 0; i < b[6]; ++i)
                set(b[7 + 4 * i], 8 + 4 * i);
        for (auto& n : notes)
            if (n.off < 0.0)
                n.hz = pitchOf(n);
    }

    static std::array<double, 128> equalTemperament()
    {
        std::array<double, 128> t{};
        for (std::size_t n = 0; n < 128; ++n)
            t[n] = 440.0 * std::exp2((static_cast<double>(n) - 69.0) / 12.0);
        return t;
    }

    mutable std::mutex lock;
    std::vector<Message> messages;
    std::vector<Note> notes;
    std::array<Channel, 16> channels{};
    std::array<double, 128> table = equalTemperament();
    int zone = 0;
};

/** MIDI outputs with a HardwareSynth on each. */
class FakeMidiOuts final : public MidiOutBackend
{
public:
    explicit FakeMidiOuts(const juce::StringArray& names)
    {
        for (const auto& n : names)
            add(n);
    }
    void add(const juce::String& name)
    {
        list.add({name, "id:" + name});
        if (synths[name] == nullptr)
            synths[name] = std::make_shared<HardwareSynth>();
        if (onChange)
            onChange();
    }
    void unplug(const juce::String& name)
    {
        list.removeIf([&](const auto& d) { return d.name == name; });
        if (onChange)
            onChange();
    }
    std::shared_ptr<HardwareSynth> synth(const juce::String& name) { return synths[name]; }
    int timesOpened = 0;
    int openNow() const { return *open_; }

    juce::Array<juce::MidiDeviceInfo> devices() const override { return list; }
    std::unique_ptr<MidiOutConnection> open(const juce::String& identifier) override
    {
        ++timesOpened;
        return std::make_unique<Connection>(synths[identifier.fromFirstOccurrenceOf(":", false, false)], open_);
    }

private:
    struct Connection final : MidiOutConnection
    {
        Connection(std::shared_ptr<HardwareSynth> s, std::shared_ptr<int> o) : synth(std::move(s)), open(std::move(o)) { ++*open; }
        ~Connection() override { --*open; }
        Connection(const Connection&) = delete;
        Connection& operator=(const Connection&) = delete;
        void send(const std::uint8_t* bytes, int size, double due) override { synth->receive(bytes, size, due); }
        std::shared_ptr<HardwareSynth> synth;
        std::shared_ptr<int> open;
    };
    juce::Array<juce::MidiDeviceInfo> list;
    std::map<juce::String, std::shared_ptr<HardwareSynth>> synths;
    std::shared_ptr<int> open_ = std::make_shared<int>(0);
};

/** Until everything queued on a port has left (offline, messages are due long ago). */
inline bool waitSent(const MidiOutPort& port)
{
    for (int i = 0; i < 5000; ++i)
    {
        if (port.waitingToSend() == 0)
            return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return false;
}

inline double centsBetween(double a, double b)
{
    return 1200.0 * std::log2(a / b);
}

} // namespace lattice::test
