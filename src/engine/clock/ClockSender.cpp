#include "engine/clock/ClockSender.h"

#include <algorithm>
#include <cmath>

namespace lattice
{
namespace
{
constexpr std::uint8_t tickByte = 0xf8, startByte = 0xfa, continueByte = 0xfb, stopByte = 0xfc, positionByte = 0xf2;
/** Start and Continue go this much before the tick they're about: MIDI asks for at least a
    millisecond. The position goes as long again before that. */
constexpr double leadSeconds = 0.0015;
constexpr double beatTolerance = 1.0e-6;
constexpr int positions = 1 << 14; // the song position's range; it starts over after 1,024 bars of 4/4
} // namespace

ClockSender::ClockSender(MidiOutputs& o) : outputs(o)
{
    outputs.addListener(this);
}

ClockSender::~ClockSender()
{
    outputs.removeListener(this);
    setPorts({});
}

void ClockSender::setPorts(const juce::StringArray& names)
{
    wanted = names;
    wanted.removeEmptyStrings();
    wanted.removeDuplicates(false);
    connect();
}

void ClockSender::connect()
{
    const auto now = targets.published();
    auto next = std::make_shared<Targets>();
    for (const auto& name : wanted)
    {
        const auto port = outputs.open(name);
        if (port == nullptr)
            continue;
        // One that's already getting the clock goes on without a break.
        std::shared_ptr<const Target> target;
        for (const auto& t : *now)
            if (t->port == port)
                target = t;
        if (target == nullptr)
        {
            auto fresh = std::make_shared<Target>();
            fresh->port = port;
            target = fresh;
        }
        next->push_back(target);
    }
    if (*now == *next)
        return;
    targets.publish(next);
    // One that no longer gets it stops. (A port nobody else uses does so as it closes.)
    for (const auto& t : *now)
        if (std::find(next->begin(), next->end(), t) == next->end() && t->running.exchange(false))
        {
            send(*t, stopByte, 0.0); // at once
            t->port->wake();
        }
}

void ClockSender::audioStopped()
{
    const RtShared<Targets>::ReadScope scope(targets);
    for (const auto& t : *scope.get())
    {
        t->running.store(false);
        t->joinAt = -1;
    }
    playing = false;
}

void ClockSender::send(const Target& target, std::uint8_t status, double due, int position) noexcept
{
    OutgoingMidi m;
    m.due = due;
    m.bytes[0] = status;
    m.size = 1;
    if (position >= 0)
    {
        m.bytes[1] = static_cast<std::uint8_t>(position & 0x7f);
        m.bytes[2] = static_cast<std::uint8_t>((position >> 7) & 0x7f);
        m.size = 3;
    }
    target.port->queue(m);
}

void ClockSender::stopAll(const Targets& all, double due) noexcept
{
    for (const auto& t : all)
    {
        if (t->running.exchange(false))
            send(*t, stopByte, due);
        t->joinAt = -1;
    }
}

void ClockSender::beginChunk(std::int64_t firstSample, double heardSeconds, double rate) noexcept
{
    chunkSample = firstSample;
    chunkHeard = heardSeconds;
    sampleRate = rate;
}

void ClockSender::render(const Transport& transport, std::int64_t from, std::int64_t to) noexcept
{
    if (to <= from)
        return;
    const RtShared<Targets>::ReadScope scope(targets);
    const auto& all = *scope.get();

    const double beat = transport.beatAt(from);
    // Stopped, started again or moved since the last stretch: what follows has to hear of it.
    if (playing && (!transport.isPlaying() || std::abs(beat - expectedBeat) > beatTolerance))
    {
        stopAll(all, heardAt(from));
        playing = false;
        untilFreeTick = 0.0;
    }

    if (!transport.isPlaying())
    {
        const double period = transport.samplesPerBeat() / ticksPerBeat;
        const auto length = static_cast<double>(to - from);
        untilFreeTick = std::min(untilFreeTick, period); // the tempo may have gone up
        for (; untilFreeTick < length; untilFreeTick += period)
            for (const auto& t : all)
                send(*t, tickByte, heardAt(from) + untilFreeTick / sampleRate);
        untilFreeTick -= length;
        return;
    }

    if (!playing)
    {
        playing = true;
        nextTick = static_cast<std::int64_t>(std::ceil(beat * ticksPerBeat - ticksPerBeat * beatTolerance));
    }
    for (;;)
    {
        const auto sample = std::max(from, transport.sampleAtBeat(static_cast<double>(nextTick) / ticksPerBeat));
        for (const auto& t : all)
            if (!t->running.load(std::memory_order_relaxed) && t->joinAt < nextTick)
                t->joinAt = (nextTick + ticksPerSixteenth - 1) / ticksPerSixteenth * ticksPerSixteenth;
        if (sample >= to)
            break;
        const double due = heardAt(sample);
        for (const auto& t : all)
        {
            if (!t->running.load(std::memory_order_relaxed) && t->joinAt == nextTick)
            {
                if (nextTick == 0)
                    send(*t, startByte, due - leadSeconds);
                else
                {
                    send(*t, positionByte, due - 2.0 * leadSeconds, static_cast<int>(nextTick / ticksPerSixteenth % positions));
                    send(*t, continueByte, due - leadSeconds);
                }
                t->running.store(true, std::memory_order_relaxed);
                t->joinAt = -1;
            }
            send(*t, tickByte, due);
        }
        ++nextTick;
    }
    expectedBeat = transport.beatAt(to);
}

void ClockSender::endChunk() noexcept
{
    const RtShared<Targets>::ReadScope scope(targets);
    for (const auto& t : *scope.get())
        t->port->wake();
}

} // namespace lattice
