#include "platform/Platform.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <objbase.h>
#include <avrt.h>

#include <algorithm>
#include <chrono>
#include <cmath>

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

namespace lattice::platform
{

Paths defaultPaths()
{
    // %APPDATA% (roaming) for both user data and settings.
    const auto appData =
        juce::File::getSpecialLocation(juce::File::userApplicationDataDirectory).getChildFile("Lattice");
    return {appData, appData};
}

double secondsSinceProcessStart()
{
    FILETIME creation{}, exitTime{}, kernel{}, user{};
    if (!GetProcessTimes(GetCurrentProcess(), &creation, &exitTime, &kernel, &user))
        return 0.0;

    FILETIME now{};
    GetSystemTimePreciseAsFileTime(&now);

    const auto toTicks = [](const FILETIME& ft) {
        return (static_cast<unsigned long long>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
    };
    const auto start = toTicks(creation);
    const auto current = toTicks(now);
    return current > start ? static_cast<double>(current - start) * 1.0e-7 : 0.0; // 100 ns ticks
}

juce::StringArray preferredAudioDeviceTypes()
{
    // WASAPI exclusive is the default on the reference laptop (docs/perf/reference-machine.md).
    // If ASIO (e.g. ASIO4ALL) wins the M0 comparison, it moves to the front of this list.
    return {"Windows Audio (Exclusive Mode)", "Windows Audio (Low Latency Mode)", "Windows Audio"};
}

bool joinProAudioClass()
{
    DWORD taskIndex = 0;
    return AvSetMmThreadCharacteristicsW(L"Pro Audio", &taskIndex) != nullptr;
}

ScopedAudioDeviceThread::ScopedAudioDeviceThread()
{
    // S_FALSE means COM was already initialised on this thread; it still needs a matching release.
    const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    needsRelease = SUCCEEDED(hr);
}

ScopedAudioDeviceThread::~ScopedAudioDeviceThread()
{
    if (needsRelease)
        CoUninitialize();
}

bool audioDeviceTypeNeedsMessageThread(const juce::String& typeName)
{
    return typeName == "ASIO";
}

struct PreciseWaiter::Impl
{
    HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    Impl()
    {
        if (timer == nullptr) // before Windows 10 1803
            timer = CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);
    }
    ~Impl()
    {
        if (event != nullptr)
            CloseHandle(event);
        if (timer != nullptr)
            CloseHandle(timer);
    }
    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;
};

PreciseWaiter::PreciseWaiter() : impl(std::make_unique<Impl>()) {}
PreciseWaiter::~PreciseWaiter() = default;

void PreciseWaiter::wake() noexcept
{
    SetEvent(impl->event);
}

void PreciseWaiter::waitUntil(double steadySeconds) noexcept
{
    if (std::isinf(steadySeconds))
    {
        WaitForSingleObject(impl->event, INFINITE);
        return;
    }
    const double left = steadySeconds - std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
    if (left <= 0.0)
        return;
    LARGE_INTEGER due;
    due.QuadPart = -std::max<LONGLONG>(1, static_cast<LONGLONG>(std::min(left, 3600.0) * 1.0e7)); // relative, in 100 ns
    if (impl->timer == nullptr || SetWaitableTimer(impl->timer, &due, 0, nullptr, nullptr, FALSE) == FALSE)
    {
        WaitForSingleObject(impl->event, static_cast<DWORD>(std::min(left, 3600.0) * 1000.0));
        return;
    }
    const HANDLE both[] = {impl->event, impl->timer};
    WaitForMultipleObjects(2, both, FALSE, INFINITE);
}

} // namespace lattice::platform
