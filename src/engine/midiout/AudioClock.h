#pragma once

#include "core/RealtimeCheck.h"

#include <cmath>

namespace lattice
{

/** When each audio block starts, on the system's steady clock, without the callbacks' jitter
    (docs/07-m6-plugins-external.md, 6d). Callbacks come when the OS gets round to them, often some
    tenths of a millisecond late, so MIDI timed from them directly would jitter as much. This is a
    delay-locked loop (Adriaensen, "Using a DLL to filter time"): it predicts each callback from the
    ones before and corrects the prediction by a little of the error, so it follows the sound card's
    real rate and hardly any of the jitter. Audio thread. */
class AudioClock
{
public:
    /** Not while the audio thread uses it. */
    void prepare(double rate) noexcept
    {
        sampleRate = rate;
        running = false;
    }

    /** A callback that started at callbackSeconds and holds numSamples: when it would have started
        without jitter. */
    double blockStart(double callbackSeconds, int numSamples) noexcept LATTICE_NONBLOCKING
    {
        const double nominal = numSamples / sampleRate;
        const double error = callbackSeconds - next;
        // The first one, or the device stopped for a while (or a debugger did): start again.
        if (!running || std::abs(error) > resyncBlocks * nominal + resyncSeconds)
        {
            running = true;
            secondsPerSample = 1.0 / sampleRate;
            next = callbackSeconds + nominal;
            return callbackSeconds;
        }
        const double omega = 2.0 * 3.14159265358979323846 * bandwidthHz * nominal;
        const double start = next;
        next += std::sqrt(2.0) * omega * error + numSamples * secondsPerSample;
        secondsPerSample += omega * omega * error / numSamples;
        return start;
    }

private:
    static constexpr double bandwidthHz = 0.5;
    static constexpr double resyncBlocks = 4.0;
    static constexpr double resyncSeconds = 0.02;

    double sampleRate = 48000.0;
    double secondsPerSample = 1.0 / 48000.0;
    double next = 0.0;
    bool running = false;
};

} // namespace lattice
