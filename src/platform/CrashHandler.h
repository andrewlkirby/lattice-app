#pragma once

#include <juce_core/juce_core.h>

namespace lattice::platform
{

/** When the process crashes, writes what happened to `folder` (docs/10-review-follow-ups.md, A4): a
    report (crash-<when this run started>-<pid>.txt) with the error, the plugin being run at the time,
    the module the code is in, and the stack; on Windows also a minidump beside it (.dmp), which a
    debugger opens. Nothing is sent anywhere. The newest keptReports of each are kept.

    Then whatever handled crashes before takes over (the system's own handling, normally), so the
    process still ends as it would have. What ends a process without telling it can't be recorded:
    Windows' fast-fail (heap corruption, a stack cookie), or being killed.

    Call once, at startup, on the message thread. */
void installCrashHandler(const juce::File& folder, const juce::String& version);
inline constexpr int keptReports = 10;

/** Marks the calling thread as running this plugin's code for its lifetime, so a crash report can name
    it. Real-time safe. `name` must outlive it. */
class ScopedPluginCall
{
public:
    explicit ScopedPluginCall(const char* name) noexcept;
    ~ScopedPluginCall() noexcept;
    ScopedPluginCall(const ScopedPluginCall&) = delete;
    ScopedPluginCall& operator=(const ScopedPluginCall&) = delete;

private:
    const char* const outer;
};

} // namespace lattice::platform
