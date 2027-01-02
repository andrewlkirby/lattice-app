#pragma once

#include "core/RealtimeCheck.h"

#include <array>
#include <cstdint>

namespace lattice
{

/** One MIDI clock message and when it arrived (MidiInputQueue::nowSeconds()'s clock). */
struct ClockMessage
{
    enum class Type : std::uint8_t
    {
        tick, // 24 a beat
        start,
        resume, // MIDI's Continue
        stop,
        position // song position pointer
    };
    Type type = Type::tick;
    int sixteenths = 0; // position
    double seconds = 0.0;

    /** From a MIDI message's bytes; false if it isn't one of these. */
    static bool fromMidi(const std::uint8_t* bytes, int size, double seconds, ClockMessage& out) noexcept;
};

/** What following an external clock looks like from outside. */
enum class ClockSyncState : std::uint8_t
{
    off,
    waiting, // no clock is coming in
    locking, // ticks, but too few to tell the tempo
    locked
};

/** Follows an external MIDI clock (docs/07-m6-plugins-external.md, 6e, "Clock in"): from ticks that
    arrive unevenly, it works out the tempo and where the other machine is at any moment.

    The position is a line fitted through the last ticks (least squares): a tick's own jitter hardly
    moves it, and it can be read ahead, so what's played can be heard in time in spite of the audio
    buffer. The steadier the clock, the longer the fit (up to four beats); once the newest ticks leave
    the line by more than the clock's own jitter explains, the tempo has changed and the old ones are
    dropped. So a steady clock gives a steady tempo and a change is followed within a beat.

    Audio thread only, but for construction. */
class ClockFollower
{
public:
    static constexpr int ticksPerBeat = 24;

    void reset() noexcept;
    void receive(const ClockMessage& message) noexcept LATTICE_NONBLOCKING;

    /** The other machine is playing. */
    bool isRunning() const noexcept { return running; }
    /** True once for each time it began playing (its first tick came): startBeat() is where. */
    bool takeStarted() noexcept { return take(started); }
    bool takeStopped() noexcept { return take(stopped); }
    double startBeat() const noexcept { return startedAt; }

    ClockSyncState state(double nowSeconds) const noexcept LATTICE_NONBLOCKING;
    /** Beats a minute; 0 until enough ticks came. */
    double tempo() const noexcept { return bpm; }
    /** Where the other machine is at a moment (a little ahead, usually). Only with a tempo. */
    double beatAt(double seconds) const noexcept LATTICE_NONBLOCKING;
    /** Counts its beats from elsewhere (we started on our own, or it skipped). */
    void shift(double beats) noexcept { lineBeat += beats; tickBeat += beats; }

    /** No tick for this long: it has gone. Two ticks at the slowest tempo take a quarter of it. */
    static constexpr double lostSeconds = 0.5;

private:
    static constexpr int longest = 4 * ticksPerBeat, shortest = 6;

    static bool take(bool& flag) noexcept
    {
        const bool was = flag;
        flag = false;
        return was;
    }
    void tick(double seconds) noexcept LATTICE_NONBLOCKING;
    /** An arrival, counted back from the newest (0). */
    double arrival(int back) const noexcept { return times[static_cast<std::size_t>((newest - back + 2 * longest) % longest)]; }
    /** Fits the last `count` ticks: when the newest "should" have come, and the time between ticks. */
    void fit(int count, double& newestSeconds, double& period) const noexcept LATTICE_NONBLOCKING;
    double jitter() const noexcept LATTICE_NONBLOCKING;

    std::array<double, longest> times{};
    int newest = 0, held = 0; // ticks in `times`
    int window = 0;           // how many of them the line goes through
    double lineSeconds = 0.0, lineBeat = 0.0, bpm = 0.0; // the line: this beat, then; and its slope
    double tickBeat = 0.0;                               // the newest tick's beat
    double nextBeat = 0.0;                               // where it will start: its position pointer
    double startedAt = 0.0;
    bool running = false, starting = false, started = false, stopped = false;
};

} // namespace lattice
