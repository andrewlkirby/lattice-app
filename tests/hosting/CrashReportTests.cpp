// The app's crash reports (docs/10-review-follow-ups.md, A4): a test process of its own crashes inside
// a plugin's process call, and what it leaves names the plugin.

#include "core/RealtimeCheck.h"
#include "hosting/PluginDevice.h"
#include "hosting/clap/ClapFormat.h"
#include "hosting/clap/ClapInstance.h"
#include "platform/CrashHandler.h"
#include "support/TestFiles.h"

#include <catch2/catch_test_macros.hpp>

#include <cstdlib>

#if JUCE_WINDOWS
#include <windows.h>
#endif

using namespace lattice;
using namespace lattice::hosting;
using namespace lattice::test;

namespace
{
constexpr auto folderVariable = "LATTICE_TEST_CRASH_FOLDER";

void setFolderVariable(const juce::String& value)
{
#if JUCE_WINDOWS
    _putenv_s(folderVariable, value.toRawUTF8());
#else
    setenv(folderVariable, value.toRawUTF8(), 1);
#endif
}

/** Runs one of the hidden tests below in a process of its own, until it ends. */
void crashIn(const juce::String& tag, const juce::File& folder)
{
    setFolderVariable(folder.getFullPathName());
    juce::ChildProcess process;
    REQUIRE(process.start(juce::StringArray{juce::File::getSpecialLocation(juce::File::currentExecutableFile).getFullPathName(), tag}));
    const auto said = process.readAllProcessOutput();
    CHECK(process.waitForProcessToFinish(60'000));
    INFO(said);
#if JUCE_WINDOWS
    CHECK(process.getExitCode() != 0); // elsewhere JUCE gives 0 for a process a signal ended
#endif
    setFolderVariable({});
}

juce::String onlyReport(const juce::File& folder)
{
    const auto reports = folder.findChildFiles(juce::File::findFiles, false, "crash-*.txt");
    REQUIRE(reports.size() == 1);
    const auto text = reports[0].loadFileAsString();
    UNSCOPED_INFO(text);
    return text;
}
} // namespace

TEST_CASE("Crashes inside a plugin's process call (run by the test below)", "[.crash-in-plugin]")
{
    const auto folder = juce::SystemStats::getEnvironmentVariable(folderVariable, {});
    REQUIRE(folder.isNotEmpty());
#if JUCE_WINDOWS
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX); // no dialog to wait for
#endif
    juce::String error;
    const auto found = ClapPluginFormat::scanFile(juce::File(LATTICE_TEST_CLAP).getFullPathName(), error);
    REQUIRE_FALSE(found.empty());
    auto plugin = ClapPluginInstance::create(found.front().description, 48000.0, 64, error);
    REQUIRE(plugin != nullptr);
    HostedPluginDevice device(1, pluginTypes::instrument, std::move(plugin));
    device.prepareDevice(48000.0, 64);

    platform::installCrashHandler(juce::File(folder), "test");
    TimedMidi crash; // the test plugin's controller 21
    crash.bytes[0] = 0xb0;
    crash.bytes[1] = 21;
    crash.bytes[2] = 127;
    crash.size = 3;
    TimedMidi store[4];
    MidiBlock in{store, 4, 0, 0};
    in.add(crash);
    float left[64]{}, right[64]{};
    float* channels[2]{left, right};
    DeviceBuffers io;
    io.channels = channels;
    io.numSamples = 64;
    io.midiIn = &in;
    const rt::ScopedAudioThread audio;
    device.processInChain(io, DeviceTimeInfo{});
}

TEST_CASE("Aborts outside any plugin (run by the test below)", "[.crash-abort]")
{
#if JUCE_WINDOWS
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#endif
    platform::installCrashHandler(juce::File(juce::SystemStats::getEnvironmentVariable(folderVariable, {})), "test");
    std::abort();
}

TEST_CASE("A crash in a plugin leaves a report that names it", "[hosting][crash]")
{
    const TempFolder folder("lattice-crash");
    // Old reports go as new ones come: the newest ten stay.
    for (int i = 0; i < 12; ++i)
        REQUIRE((folder / ("crash-20200101-0000" + juce::String(i).paddedLeft('0', 2) + "-1.dmp")).replaceWithText("old"));
    crashIn("[.crash-in-plugin]", folder.folder);
    const auto report = onlyReport(folder.folder);
    CHECK(report.startsWith("Lattice test, "));
    CHECK(report.contains("Plugin running on this thread: Lattice Test Plugin (CLAP)"));
    CHECK(report.contains("Lattice Test Clap.clap")); // the module, in the stack
#if JUCE_WINDOWS
    CHECK(report.contains("Crash: access violation"));
    CHECK(report.contains("In: Lattice Test Clap.clap+0x"));
    const auto dumps = folder.folder.findChildFiles(juce::File::findFiles, false, "crash-*.dmp");
    CHECK(dumps.size() == platform::keptReports + 1);
    const auto dump = folder.folder.findChildFiles(juce::File::findFiles, false, "crash-*.txt")[0].withFileExtension("dmp");
    juce::FileInputStream start(dump);
    REQUIRE(start.openedOk());
    CHECK(start.readInt() == 0x504d444d); // "MDMP"
    CHECK(dump.getSize() > 10'000);
#else
    CHECK(folder.folder.findChildFiles(juce::File::findFiles, false, "crash-*.dmp").size() == platform::keptReports);
#endif
}

TEST_CASE("An abort outside any plugin leaves a report too", "[hosting][crash]")
{
    const TempFolder folder("lattice-crash");
    crashIn("[.crash-abort]", folder.folder);
    const auto report = onlyReport(folder.folder);
    CHECK(report.contains("Crash: abort"));
    CHECK(report.contains("Plugin running on this thread: none"));
}
