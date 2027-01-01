#pragma once

// Platform interfaces. Everything OS-specific lives behind these declarations, with one
// implementation per OS in src/platform/{windows,linux,macos}/ (docs/00-preliminary-plan.md,
// "Platforms"). M0 covers folders, process start time, and audio device-type preferences.

#include <juce_core/juce_core.h>

#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace lattice::platform
{

struct Paths
{
    juce::File userData; // <userdata>: %APPDATA%/Lattice, $XDG_DATA_HOME/Lattice, ~/Library/Application Support/Lattice
    juce::File settings; // %APPDATA%/Lattice, $XDG_CONFIG_HOME/Lattice, ~/Library/Application Support/Lattice

    juce::File logs() const { return userData.getChildFile("logs"); }
    juce::File settingsFile() const { return settings.getChildFile("Lattice.settings"); }
};

/** The folders for the current user on this OS. Folders are not created here. */
Paths defaultPaths();

/** Where the app keeps the user's library (presets, the browser's index, caches): defaultPaths()'s
    userData, unless the tests have put it somewhere of their own. */
juce::File userDataFolder();
/** Tests: every userDataFolder() from now on is this one (an empty File goes back to the default),
    so no test reads or writes the real user's library. */
void setUserDataFolderForTests(const juce::File& folder);

/** Seconds since the OS created this process (not since main()), so startup measurements include
    loader and static-initialisation time. */
double secondsSinceProcessStart();

/** Audio device types in order of preference, by JUCE type name. The first one that exists and
    opens is used when no device setup has been saved (docs/perf/reference-machine.md). */
juce::StringArray preferredAudioDeviceTypes();

/** Prepares the calling (non-message) thread for the OS audio device APIs for its lifetime.
    On Windows this joins the COM multithreaded apartment that WASAPI needs; elsewhere it does
    nothing. */
class ScopedAudioDeviceThread
{
public:
    ScopedAudioDeviceThread();
    ~ScopedAudioDeviceThread(); // NOLINT(performance-trivially-destructible): releases COM on Windows
    ScopedAudioDeviceThread(const ScopedAudioDeviceThread&) = delete;
    ScopedAudioDeviceThread& operator=(const ScopedAudioDeviceThread&) = delete;

private:
    [[maybe_unused]] bool needsRelease = false; // used on Windows only
};

/** Puts the calling thread in the OS's audio scheduling class, for the engine's worker threads:
    on Windows the MMCSS "Pro Audio" task (juce::Thread's real-time start sets the priority
    elsewhere). Returns false if that wasn't possible. */
bool joinProAudioClass();

/** Lets one thread sleep until a moment or until another wakes it, whichever comes first, as
    precisely as the OS allows (the MIDI output threads, docs/07-m6-plugins-external.md, 6d): a
    high-resolution waitable timer on Windows, sem_clockwait on Linux, a Mach semaphore on macOS. */
class PreciseWaiter
{
public:
    PreciseWaiter();
    ~PreciseWaiter();
    PreciseWaiter(const PreciseWaiter&) = delete;
    PreciseWaiter& operator=(const PreciseWaiter&) = delete;

    /** Any thread, the audio thread included: never waits. A wake with nobody waiting ends the next
        wait at once. */
    void wake() noexcept;
    /** One thread: returns at `steadySeconds` (std::chrono::steady_clock's time), or when woken.
        Infinity waits for a wake only. */
    void waitUntil(double steadySeconds) noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl;
};

/** True if this device type must be opened on the message thread (e.g. ASIO drivers, which are
    single-threaded COM objects bound to the thread that creates them). */
bool audioDeviceTypeNeedsMessageThread(const juce::String& typeName);

namespace detail
{
using EnvLookup = std::function<std::optional<std::string>(const char* name)>;

struct XdgDirs
{
    std::string userData; // POSIX paths
    std::string settings;
};

/** The XDG Base Directory rules used on Linux. Works on plain strings so it can be tested on
    every OS. */
XdgDirs resolveXdgDirs(const EnvLookup& env, const std::string& home);
} // namespace detail

} // namespace lattice::platform
