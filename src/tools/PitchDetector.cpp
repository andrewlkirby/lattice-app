#include "tools/PitchDetector.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <numeric>

namespace lattice::pitch
{
namespace
{
/** How much the sound differs from itself `lag` samples later, over `window` samples: 0 if it's the
    same, about 1 if it has nothing to do with it. */
double difference(const float* x, int window, int lag)
{
    double off = 0.0, energy = 0.0;
    for (int i = 0; i < window; ++i)
    {
        const double a = x[i], b = x[i + lag];
        off += (a - b) * (a - b);
        energy += a * a + b * b;
    }
    return energy > 0.0 ? off / energy : 1.0;
}

/** Where the parabola through three neighbouring values has its lowest point, from the middle one. */
double lowestPoint(double before, double middle, double after)
{
    const double curve = before - 2.0 * middle + after;
    return curve > 0.0 ? std::clamp(0.5 * (before - after) / curve, -1.0, 1.0) : 0.0;
}

/** YIN's first good dip between two lags, or 0. */
double firstPeriod(const float* x, int count, int shortestLag, int longestLag)
{
    constexpr double good = 0.12;
    const int window = count - longestLag - 1;
    if (window < longestLag / 2)
        return 0.0;
    std::vector<double> d(static_cast<std::size_t>(longestLag) + 2);
    double sum = 0.0;
    d[0] = 1.0;
    for (int lag = 1; lag <= longestLag + 1; ++lag)
    {
        double off = 0.0;
        for (int i = 0; i < window; ++i)
        {
            const double a = static_cast<double>(x[i]) - x[i + lag];
            off += a * a;
        }
        sum += off;
        d[static_cast<std::size_t>(lag)] = sum > 0.0 ? off * lag / sum : 1.0;
    }
    for (int lag = std::max(2, shortestLag); lag <= longestLag; ++lag)
    {
        const auto at = static_cast<std::size_t>(lag);
        if (d[at] < good && d[at] <= d[at + 1] && d[at] <= d[at - 1])
            return lag + lowestPoint(d[at - 1], d[at], d[at + 1]);
    }
    return 0.0;
}

/** The start of the sound with `factor` samples for each one, for periods of only a few samples. */
std::vector<float> finer(const float* x, int count, int factor)
{
    constexpr int reach = 16;
    std::vector<float> out;
    out.reserve(static_cast<std::size_t>((count - 2 * reach) * factor));
    for (int i = reach; i < count - reach; ++i)
        for (int step = 0; step < factor; ++step)
        {
            const double at = static_cast<double>(step) / factor;
            double sum = 0.0;
            for (int k = -reach + 1; k <= reach; ++k)
            {
                const double t = at - k;
                const double sinc = std::abs(t) < 1.0e-9 ? 1.0 : std::sin(std::numbers::pi * t) / (std::numbers::pi * t);
                sum += x[i + k] * sinc * (0.5 + 0.5 * std::cos(std::numbers::pi * t / reach));
            }
            out.push_back(static_cast<float>(sum));
        }
    return out;
}
} // namespace

Result detect(const float* samples, int count, double sampleRate)
{
    const int longest = static_cast<int>(sampleRate / lowestHz);
    if (count < 3 * longest)
        return {};
    // A constant offset repeats at every lag: take it out.
    const double mean = std::accumulate(samples, samples + count, 0.0) / count;
    std::vector<float> x(static_cast<std::size_t>(count));
    std::transform(samples, samples + count, x.begin(), [mean](float s) { return static_cast<float>(s - mean); });

    // High notes first, on a finer grid: a period of a few samples falls between two lags.
    constexpr int factor = 8, highest = 16;
    const auto fine = finer(x.data(), std::min(count, 2048), factor);
    double period = firstPeriod(fine.data(), static_cast<int>(fine.size()), factor * 2, factor * highest) / factor;
    if (period <= 0.0)
        period = firstPeriod(x.data(), std::min(count, 3 * longest), highest - 2, longest);
    if (period <= 0.0)
        return {};

    // Twice as many periods each time: the error in one is shared by all of them. It's never more
    // than a fraction of a period off, so the dip next to the lag is the right one.
    Result result;
    bool judged = false;
    for (int periods = 1;; periods *= 2)
    {
        const int centre = static_cast<int>(std::lround(period * periods));
        const int search = std::max(1, static_cast<int>(period * 0.25));
        if (centre + search + 1 > count / 2)
            break;
        const int window = std::min(count - centre - search - 2, count / 2);
        int best = centre;
        double lowest = 2.0;
        for (int lag = std::max(1, centre - search); lag <= centre + search; ++lag)
            if (const double d = difference(x.data(), window, lag); d < lowest)
            {
                lowest = d;
                best = lag;
            }
        if (lowest > 0.5)
            break; // no longer the same sound: what's known so far is all there is
        const double at = best + lowestPoint(difference(x.data(), window, std::max(1, best - 1)), lowest, difference(x.data(), window, best + 1));
        // A dip at a few samples is too coarse to correct the finer grid's answer.
        if (periods > 1 || period > highest)
            period = at / periods;
        // How steady it is shows soonest: two oscillators a little apart drift over many periods,
        // and still have a pitch. (Under 32 samples the lags are too coarse to tell.)
        if (!judged)
            result.unevenness = lowest;
        judged = judged || best >= 32;
    }
    result.hz = sampleRate / period;
    return result;
}

} // namespace lattice::pitch
