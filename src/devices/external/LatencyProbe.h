#pragma once

#include "core/RealtimeCheck.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>

namespace lattice
{

/** Measures how long something outside the computer takes to answer (docs/07-m6-plugins-external.md,
    6d): listens to how loud the input is at rest, sends a ping (a note, a click), times the first
    sound clearly above that, and lets it die away. Five times over; the median counts, so one cough
    doesn't spoil it. */
class LatencyProbe
{
public:
    enum class State : std::uint8_t
    {
        idle,
        running,
        done,
        failed // nothing came back, or the input is never quiet
    };
    static constexpr int rounds = 5;
    static constexpr double listenSeconds = 0.6;

    /** Message thread. */
    void start() noexcept { request.store(1); }
    void cancel() noexcept { request.store(2); }
    /** Any thread. */
    State state() const noexcept { return request.load() == 1 ? State::running : published.load(); }
    /** With State::done: samples from a ping to its answer. */
    int result() const noexcept { return answer.load(); }

    void prepare(double rate) noexcept
    {
        sampleRate = rate;
        if (phase != Phase::off)
            finish(State::failed); // the device restarted under it
    }

    // --- Audio thread, each block: update(), then maybe a ping at the block's start, then listen() ---
    /** True if the ping goes out at this block's first sample. */
    bool update() noexcept LATTICE_NONBLOCKING
    {
        if (const int asked = request.exchange(0); asked == 1)
        {
            round = 0;
            enter(Phase::quiet);
            published.store(State::running);
        }
        else if (asked == 2 && phase != Phase::off)
            finish(State::idle);
        if (phase != Phase::quiet || at < samples(quietSeconds))
            return false;
        threshold = std::max(noise * 4.0f, 0.002f); // 12 dB over the noise, and never under -54 dB
        enter(Phase::listening);
        return true;
    }

    bool isRunning() const noexcept { return phase != Phase::off; }
    /** Whether the last ping has been answered (or given up on): a note can end. */
    bool isListening() const noexcept { return phase == Phase::listening; }

    void listen(const float* left, const float* right, int numSamples) noexcept LATTICE_NONBLOCKING
    {
        if (phase == Phase::off)
            return;
        for (int i = 0; i < numSamples; ++i, ++at)
        {
            const float x = std::max(left != nullptr ? std::abs(left[i]) : 0.0f, right != nullptr ? std::abs(right[i]) : 0.0f);
            if (phase == Phase::quiet)
                noise = std::max(noise, x);
            else if (phase == Phase::listening && (x > threshold || at >= samples(listenSeconds)))
            {
                if (x <= threshold)
                {
                    finish(State::failed);
                    return;
                }
                heard[static_cast<std::size_t>(round)] = at;
                enter(Phase::dying);
            }
            else if (phase == Phase::dying)
            {
                lastLoud = x > threshold ? at : lastLoud;
                if (at - lastLoud >= samples(calmSeconds))
                {
                    if (++round == rounds)
                    {
                        std::sort(heard.begin(), heard.end());
                        answer.store(heard[rounds / 2]);
                        finish(State::done);
                        return;
                    }
                    enter(Phase::quiet);
                }
                else if (at >= samples(dyingSeconds))
                {
                    finish(State::failed);
                    return;
                }
            }
        }
    }

private:
    enum class Phase : std::uint8_t
    {
        off,
        quiet,
        listening,
        dying
    };
    static constexpr double quietSeconds = 0.15, calmSeconds = 0.05, dyingSeconds = 8.0;

    int samples(double seconds) const noexcept { return static_cast<int>(seconds * sampleRate); }
    void enter(Phase p) noexcept
    {
        phase = p;
        at = 0;
        lastLoud = 0;
        if (p == Phase::quiet)
            noise = 0.0f;
    }
    void finish(State s) noexcept
    {
        phase = Phase::off;
        published.store(s);
    }

    std::atomic<int> request{0}; // 1 start, 2 cancel
    std::atomic<State> published{State::idle};
    std::atomic<int> answer{0};
    double sampleRate = 48000.0;
    Phase phase = Phase::off;
    int at = 0, lastLoud = 0, round = 0;
    float noise = 0.0f, threshold = 0.0f;
    std::array<int, rounds> heard{};
};

} // namespace lattice
