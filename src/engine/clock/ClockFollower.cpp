#include "engine/clock/ClockFollower.h"

#include <algorithm>
#include <cmath>

namespace lattice
{

bool ClockMessage::fromMidi(const std::uint8_t* bytes, int size, double seconds, ClockMessage& out) noexcept
{
    if (size < 1)
        return false;
    out = {};
    out.seconds = seconds;
    switch (bytes[0])
    {
    case 0xf8:
        out.type = Type::tick;
        return true;
    case 0xfa:
        out.type = Type::start;
        return true;
    case 0xfb:
        out.type = Type::resume;
        return true;
    case 0xfc:
        out.type = Type::stop;
        return true;
    case 0xf2:
        if (size < 3)
            return false;
        out.type = Type::position;
        out.sixteenths = (bytes[1] & 0x7f) | ((bytes[2] & 0x7f) << 7);
        return true;
    default:
        return false;
    }
}

void ClockFollower::reset() noexcept
{
    *this = ClockFollower();
}

void ClockFollower::receive(const ClockMessage& message) noexcept
{
    switch (message.type)
    {
    case ClockMessage::Type::tick:
        tick(message.seconds);
        return;
    case ClockMessage::Type::start:
        nextBeat = 0.0;
        starting = true; // from the next tick, which is the downbeat
        return;
    case ClockMessage::Type::resume:
        starting = !running;
        return;
    case ClockMessage::Type::stop:
        stopped = stopped || running;
        nextBeat = tickBeat + 1.0 / ticksPerBeat; // where Continue carries on
        running = starting = started = false;
        return;
    case ClockMessage::Type::position:
        if (!running) // it's only allowed while stopped
            nextBeat = message.sixteenths * 0.25;
        return;
    }
}

void ClockFollower::tick(double seconds) noexcept
{
    // After a gap the ticks before say nothing about the ones to come: the clock was away.
    if (held > 0 && seconds - arrival(0) > lostSeconds)
        held = window = 0;

    newest = (newest + 1) % longest;
    times[static_cast<std::size_t>(newest)] = seconds;
    held = std::min(held + 1, longest);
    window = std::min(window + 1, longest);

    if (starting)
    {
        tickBeat = startedAt = nextBeat;
        starting = false;
        running = started = true;
    }
    else
        tickBeat += 1.0 / ticksPerBeat;

    lineBeat = tickBeat;
    lineSeconds = seconds;
    if (held < 2)
    {
        bpm = 0.0;
        return;
    }

    // The longest fit that its own newest ticks agree with.
    const double allowed = std::max(1.0e-4, 4.0 * jitter());
    double period = 0.0;
    for (;;)
    {
        fit(window, lineSeconds, period);
        if (window <= shortest)
            break;
        const int checked = std::max(2, window / 8);
        double off = 0.0;
        for (int back = 0; back < checked; ++back)
            off += arrival(back) - (lineSeconds - back * period);
        if (std::abs(off) / checked <= allowed / std::sqrt(static_cast<double>(checked)))
            break;
        window = std::max(shortest, window / 2);
    }
    bpm = held >= shortest && period > 0.0 ? 60.0 / (period * ticksPerBeat) : 0.0;
}

void ClockFollower::fit(int count, double& newestSeconds, double& period) const noexcept
{
    // Least squares on (-back, arrival), from the newest arrival so the sums stay small.
    const double n = count, last = arrival(0);
    const double meanX = -(n - 1.0) * 0.5;
    double sumY = 0.0, sumXY = 0.0;
    for (int back = 0; back < count; ++back)
    {
        const double y = arrival(back) - last;
        sumY += y;
        sumXY += (-back - meanX) * y;
    }
    period = sumXY / (n * (n * n - 1.0) / 12.0);
    newestSeconds = last + sumY / n - meanX * period;
}

double ClockFollower::jitter() const noexcept
{
    // The spread of the arrivals' second differences: a steady tempo has none of its own, and a
    // change of tempo only one large one, which the median ignores. A spread of s in the arrivals
    // gives one of sqrt(6) s in these, and a median size of 0.6745 times that.
    constexpr int most = 32;
    std::array<double, most> d{};
    const int count = std::min(most, held - 2);
    if (count < 1)
        return 0.0;
    for (int i = 0; i < count; ++i)
        d[static_cast<std::size_t>(i)] = std::abs(arrival(i) - 2.0 * arrival(i + 1) + arrival(i + 2));
    const auto middle = d.begin() + count / 2;
    std::nth_element(d.begin(), middle, d.begin() + count);
    return *middle / (0.6745 * std::sqrt(6.0));
}

ClockSyncState ClockFollower::state(double nowSeconds) const noexcept
{
    if (held == 0 || nowSeconds - arrival(0) > lostSeconds)
        return ClockSyncState::waiting;
    return bpm > 0.0 ? ClockSyncState::locked : ClockSyncState::locking;
}

double ClockFollower::beatAt(double seconds) const noexcept
{
    return lineBeat + (seconds - lineSeconds) * bpm / 60.0;
}

} // namespace lattice
