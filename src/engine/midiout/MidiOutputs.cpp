#include "engine/midiout/MidiOutputs.h"

#include "platform/Platform.h"

#include <algorithm>
#include <bitset>
#include <chrono>
#include <limits>
#include <utility>

namespace lattice
{

namespace
{
double steadyNow() noexcept
{
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

class SystemConnection final : public MidiOutConnection
{
public:
    explicit SystemConnection(std::unique_ptr<juce::MidiOutput> o) : output(std::move(o)) {}
    void send(const std::uint8_t* bytes, int size, double) override { output->sendMessageNow(juce::MidiMessage(bytes, size)); }

private:
    std::unique_ptr<juce::MidiOutput> output;
};

class SystemBackend final : public MidiOutBackend
{
public:
    SystemBackend()
    {
        connection = juce::MidiDeviceListConnection::make([this] {
            if (onChange)
                onChange();
        });
    }
    juce::Array<juce::MidiDeviceInfo> devices() const override { return juce::MidiOutput::getAvailableDevices(); }
    std::unique_ptr<MidiOutConnection> open(const juce::String& identifier) override
    {
        if (auto o = juce::MidiOutput::openDevice(identifier))
            return std::make_unique<SystemConnection>(std::move(o));
        return nullptr;
    }

private:
    juce::MidiDeviceListConnection connection;
};
} // namespace

std::unique_ptr<MidiOutBackend> MidiOutBackend::system()
{
    return std::make_unique<SystemBackend>();
}

// --- The port's thread --------------------------------------------------------------------------------

class MidiOutPort::Sender final : public juce::Thread
{
public:
    Sender(MidiOutPort& p, std::unique_ptr<MidiOutConnection> c)
        : juce::Thread("Lattice MIDI out"), port(p), connection(std::move(c))
    {
        waiting.reserve(static_cast<std::size_t>(queueSize));
    }

    platform::PreciseWaiter waiter;

    /** Once the thread has stopped. */
    void disconnect() { connection.reset(); }

    void run() override
    {
        platform::joinProAudioClass();
        while (!threadShouldExit())
        {
            take();
            if (port.ending.exchange(false))
            {
                port.unsent.fetch_sub(static_cast<int>(waiting.size()), std::memory_order_release);
                waiting.clear();
                endSounding();
            }
            if (port.anySysex.load(std::memory_order_acquire))
                sendSysex();
            sendDue();
            waiter.waitUntil(waiting.empty() ? std::numeric_limits<double>::infinity() : waiting.front().message.due);
        }
        // Going: what has a note-off coming gets it now.
        endSounding();
    }

private:
    struct Waiting
    {
        OutgoingMidi message;
        std::uint64_t order = 0;
    };
    /** For a heap with the next one due in front. */
    static bool later(const Waiting& a, const Waiting& b) noexcept
    {
        return a.message.due != b.message.due ? a.message.due > b.message.due : a.order > b.order;
    }

    void take()
    {
        const double offset = port.offsetSeconds.load(std::memory_order_relaxed);
        OutgoingMidi m;
        while (port.fifo.pop(m))
        {
            m.due += offset;
            waiting.push_back({m, order++});
            std::push_heap(waiting.begin(), waiting.end(), later);
        }
    }

    void sendDue()
    {
        while (!waiting.empty() && !threadShouldExit())
        {
            const double now = steadyNow();
            if (waiting.front().message.due > now + earlySeconds)
                return;
            std::pop_heap(waiting.begin(), waiting.end(), later);
            const auto m = waiting.back().message;
            waiting.pop_back();
            send(m);
            port.late.record(std::max(0.0, now - m.due) * 1000.0);
            take(); // sending can take a while: something earlier may have come
        }
    }

    void send(const OutgoingMidi& m)
    {
        const int status = m.bytes[0] & 0xf0;
        if (status == 0x90 || status == 0x80)
            sounding[index(m.bytes[0] & 0x0f, m.bytes[1])] = status == 0x90 && m.bytes[2] > 0;
        else if (m.bytes[0] == 0xfa || m.bytes[0] == 0xfb || m.bytes[0] == clockStop)
            clockRuns = m.bytes[0] != clockStop;
        connection->send(m.bytes, m.size, m.due);
        port.unsent.fetch_sub(1, std::memory_order_release);
    }

    void sendSysex()
    {
        std::vector<std::vector<std::uint8_t>> messages;
        {
            const std::scoped_lock hold(port.sysexLock);
            messages.swap(port.sysex);
            port.anySysex.store(false, std::memory_order_release);
        }
        for (const auto& m : messages)
            connection->send(m.data(), static_cast<int>(m.size()), steadyNow());
    }

    void endSounding()
    {
        if (std::exchange(clockRuns, false)) // what follows our clock would wait for ticks
            connection->send(&clockStop, 1, steadyNow());
        if (sounding.none())
            return;
        for (int channel = 0; channel < 16; ++channel)
            for (int note = 0; note < 128; ++note)
                if (sounding[index(channel, note)])
                {
                    const std::uint8_t off[3] = {static_cast<std::uint8_t>(0x80 | channel), static_cast<std::uint8_t>(note), 64};
                    connection->send(off, 3, steadyNow());
                }
        sounding.reset();
    }

    static std::size_t index(int channel, int note) noexcept { return static_cast<std::size_t>(channel * 128 + note); }

    /** A timer can't be set finer than this, so what's due within it goes now. */
    static constexpr double earlySeconds = 50.0e-6;

    MidiOutPort& port;
    std::unique_ptr<MidiOutConnection> connection;
    std::vector<Waiting> waiting; // a heap
    std::uint64_t order = 0;
    std::bitset<16 * 128> sounding;
    bool clockRuns = false; // Start or Continue was sent, and no Stop
    static constexpr std::uint8_t clockStop = 0xfc;
};

// --- MidiOutPort ----------------------------------------------------------------------------------------

MidiOutPort::MidiOutPort(juce::String n, std::unique_ptr<MidiOutConnection> connection) : portName(std::move(n))
{
    RT_ASSERT_NOT_AUDIO_THREAD();
    sender = std::make_unique<Sender>(*this, std::move(connection));
    if (!sender->startRealtimeThread(juce::Thread::RealtimeOptions{}.withPriority(9)))
        sender->startThread(juce::Thread::Priority::highest); // no real-time rights: still run
}

MidiOutPort::~MidiOutPort()
{
    close();
}

void MidiOutPort::close()
{
    RT_ASSERT_NOT_AUDIO_THREAD();
    if (closed.exchange(true))
        return;
    sender->signalThreadShouldExit();
    sender->waiter.wake();
    sender->stopThread(5000);
    sender->disconnect();
    unsent.store(0);
}

bool MidiOutPort::queue(const OutgoingMidi& message) noexcept
{
    if (closed.load(std::memory_order_relaxed))
        return true; // nobody listens any more
    unsent.fetch_add(1, std::memory_order_relaxed);
    if (fifo.push(message))
        return true;
    unsent.fetch_sub(1, std::memory_order_relaxed);
    return false;
}

void MidiOutPort::wake() noexcept
{
    LATTICE_RT_NONBLOCKING_SYSCALL;
    sender->waiter.wake();
}

void MidiOutPort::sendSysex(std::vector<std::uint8_t> message)
{
    RT_ASSERT_NOT_AUDIO_THREAD();
    {
        const std::scoped_lock hold(sysexLock);
        sysex.push_back(std::move(message));
        anySysex.store(true, std::memory_order_release);
    }
    sender->waiter.wake();
}

void MidiOutPort::endNotes() noexcept
{
    ending.store(true);
    sender->waiter.wake();
}

// --- MidiOutputs ----------------------------------------------------------------------------------------

MidiOutputs::MidiOutputs() = default;
MidiOutputs::~MidiOutputs() = default;

void MidiOutputs::setBackend(std::unique_ptr<MidiOutBackend> b)
{
    {
        const std::scoped_lock hold(lock);
        ports.clear();
    }
    backend = std::move(b);
    if (backend != nullptr)
        backend->onChange = [this] { changed(); };
    changed();
}

std::vector<MidiOutputs::Info> MidiOutputs::available() const
{
    std::vector<Info> out;
    if (backend != nullptr)
        for (const auto& d : backend->devices())
            out.push_back({d.name, isReserved(d.name)});
    return out;
}

std::shared_ptr<MidiOutPort> MidiOutputs::open(const juce::String& name)
{
    RT_ASSERT_NOT_AUDIO_THREAD();
    if (backend == nullptr || name.isEmpty() || isReserved(name))
        return nullptr;
    const auto devices = backend->devices();
    const auto* device = std::find_if(devices.begin(), devices.end(), [&](const auto& d) { return d.name == name; });
    if (device == devices.end())
        return nullptr;
    if (const auto it = ports.find(name); it != ports.end())
        if (auto shared = it->second.lock())
            return shared;
    auto connection = backend->open(device->identifier);
    if (connection == nullptr)
        return nullptr;
    auto port = std::make_shared<MidiOutPort>(name, std::move(connection));
    port->setOffsetMs(offsetMs(name));
    const std::scoped_lock hold(lock);
    ports[name] = port;
    return port;
}

void MidiOutputs::reserve(const juce::String& name)
{
    if (++reservations[name] > 1)
        return;
    closePort(name); // at once: the surface opens it next
    changed();
}

void MidiOutputs::release(const juce::String& name)
{
    const auto it = reservations.find(name);
    if (it == reservations.end() || --it->second > 0)
        return;
    reservations.erase(it);
    changed();
}

bool MidiOutputs::isReserved(const juce::String& name) const
{
    return reservations.contains(name);
}

void MidiOutputs::setOffsetMs(const juce::String& name, double ms)
{
    offsets[name] = juce::jlimit(-maxOffsetMs, maxOffsetMs, ms);
    if (const auto it = ports.find(name); it != ports.end())
        if (const auto port = it->second.lock())
            port->setOffsetMs(offsets[name]);
}

double MidiOutputs::offsetMs(const juce::String& name) const
{
    const auto it = offsets.find(name);
    return it != offsets.end() ? it->second : 0.0;
}

void MidiOutputs::endAllNotes()
{
    const std::scoped_lock hold(lock);
    for (const auto& [name, weak] : ports)
        if (const auto port = weak.lock())
            port->endNotes();
}

void MidiOutputs::closePort(const juce::String& name)
{
    std::shared_ptr<MidiOutPort> port;
    {
        const std::scoped_lock hold(lock);
        if (const auto it = ports.find(name); it != ports.end())
        {
            port = it->second.lock();
            ports.erase(it);
        }
    }
    if (port != nullptr)
        port->close();
}

void MidiOutputs::changed()
{
    // A port whose device went is closed, so it's opened anew if the device comes back.
    juce::StringArray there, gone;
    for (const auto& d : available())
        there.add(d.name);
    for (const auto& [name, port] : ports)
        if (!there.contains(name))
            gone.add(name);
    for (const auto& name : gone)
        closePort(name);
    listeners.call([](Listener& l) { l.midiOutputsChanged(); });
}

} // namespace lattice
