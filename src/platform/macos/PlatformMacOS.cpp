#include "platform/Platform.h"

#include <mach/mach_init.h>
#include <mach/semaphore.h>
#include <mach/task.h>

#include <chrono>
#include <cmath>

#include <sys/sysctl.h>
#include <sys/time.h>
#include <unistd.h>

namespace lattice::platform
{

Paths defaultPaths()
{
    const auto support = juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory)
                             .getChildFile("Application Support")
                             .getChildFile("Lattice");
    return {support, support};
}

double secondsSinceProcessStart()
{
    int mib[4] = {CTL_KERN, KERN_PROC, KERN_PROC_PID, getpid()};
    kinfo_proc info{};
    size_t size = sizeof(info);
    if (sysctl(mib, 4, &info, &size, nullptr, 0) != 0)
        return 0.0;

    timeval now{};
    gettimeofday(&now, nullptr);
    const auto& start = info.kp_proc.p_starttime;
    const double elapsed = static_cast<double>(now.tv_sec - start.tv_sec)
                         + static_cast<double>(now.tv_usec - start.tv_usec) * 1.0e-6;
    return elapsed > 0.0 ? elapsed : 0.0;
}

juce::StringArray preferredAudioDeviceTypes()
{
    return {"CoreAudio"};
}

ScopedAudioDeviceThread::ScopedAudioDeviceThread() = default;
ScopedAudioDeviceThread::~ScopedAudioDeviceThread() = default;

bool joinProAudioClass()
{
    return true; // juce::Thread::startRealtimeThread already asks for real-time scheduling
}

bool audioDeviceTypeNeedsMessageThread(const juce::String&)
{
    return false;
}

struct PreciseWaiter::Impl
{
    semaphore_t semaphore{};
    Impl() { semaphore_create(mach_task_self(), &semaphore, SYNC_POLICY_FIFO, 0); }
    ~Impl() { semaphore_destroy(mach_task_self(), semaphore); }
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
};

PreciseWaiter::PreciseWaiter() : impl(std::make_unique<Impl>()) {}
PreciseWaiter::~PreciseWaiter() = default;

void PreciseWaiter::wake() noexcept
{
    semaphore_signal(impl->semaphore);
}

void PreciseWaiter::waitUntil(double steadySeconds) noexcept
{
    if (std::isinf(steadySeconds))
    {
        semaphore_wait(impl->semaphore);
        return;
    }
    const double left = steadySeconds - std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    if (left <= 0.0)
        return;
    mach_timespec_t wait{};
    const double whole = std::floor(std::min(left, 3600.0));
    wait.tv_sec = static_cast<unsigned int>(whole);
    wait.tv_nsec = static_cast<clock_res_t>((std::min(left, 3600.0) - whole) * 1.0e9);
    semaphore_timedwait(impl->semaphore, wait);
}

} // namespace lattice::platform
