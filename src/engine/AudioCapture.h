#pragma once

#include "core/RealtimeCheck.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

namespace lattice
{

/** Stereo audio from the audio thread to one reader on the message thread, without locks: a ring that
    drops what the reader was too slow for, and says so. Made on the message thread. */
class AudioCapture
{
public:
    explicit AudioCapture(int samples) : ring(static_cast<std::size_t>(std::max(1, samples))) {}

    /** The audio thread (or the worker rendering the track). */
    void write(const float* left, const float* right, int count) noexcept LATTICE_NONBLOCKING
    {
        const auto size = static_cast<std::int64_t>(ring.size());
        const auto at = written.load(std::memory_order_relaxed);
        if (at + count - taken.load(std::memory_order_acquire) > size)
        {
            lost.store(true, std::memory_order_release);
            return;
        }
        for (int i = 0; i < count; ++i)
            ring[static_cast<std::size_t>((at + i) % size)] = {left[i], right[i]};
        written.store(at + count, std::memory_order_release);
    }

    /** Message thread: everything new, added to both. False if some was lost since the last call. */
    bool read(std::vector<float>& left, std::vector<float>& right)
    {
        const auto size = static_cast<std::int64_t>(ring.size());
        const bool whole = !lost.exchange(false, std::memory_order_acquire);
        const auto end = written.load(std::memory_order_acquire);
        for (auto i = taken.load(std::memory_order_relaxed); i < end; ++i)
        {
            const auto& s = ring[static_cast<std::size_t>(i % size)];
            left.push_back(s.left);
            right.push_back(s.right);
        }
        taken.store(end, std::memory_order_release);
        return whole;
    }

private:
    struct Sample
    {
        float left = 0.0f, right = 0.0f;
    };
    std::vector<Sample> ring;
    std::atomic<std::int64_t> written{0}, taken{0};
    std::atomic<bool> lost{false};
};

/** What RtShared publishes (it hands out const objects; the ring is written through it). */
struct AudioCaptureTarget
{
    std::shared_ptr<AudioCapture> audio;
};

} // namespace lattice
