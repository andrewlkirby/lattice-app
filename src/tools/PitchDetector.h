#pragma once

#include <vector>

namespace lattice
{

/** Measures the pitch of a steady sound very finely (docs/07-m6-plugins-external.md, 6e, "Tuning
    Verifier"). YIN (de Cheveigné and Kawahara, 2002) finds the period; then the same sound is
    compared with itself ever more periods later, each time narrowing the period down, so a third of
    a second gives a hundredth of a cent or better from a sound that's steady.

    Any waveform that repeats will do: the fundamental needn't be strong, or there at all. Allocates:
    not for the audio thread. */
namespace pitch
{
struct Result
{
    double hz = 0.0;         // 0: no pitch found
    double unevenness = 1.0; // from one period to the next: 0 repeats exactly, about 1 is noise
};

constexpr double lowestHz = 20.0;

Result detect(const float* samples, int count, double sampleRate);
inline Result detect(const std::vector<float>& samples, double sampleRate)
{
    return detect(samples.data(), static_cast<int>(samples.size()), sampleRate);
}
} // namespace pitch

} // namespace lattice
