#include "platform/CrashHandler.h"

#include <algorithm>
#include <csignal>
#include <cstdint>
#include <cstdlib>

#if JUCE_WINDOWS
#include <windows.h>

#include <dbghelp.h>
#else
#include <dlfcn.h>
#include <execinfo.h>
#include <fcntl.h>
#include <unistd.h>
#endif

// What runs in a crash can't trust the heap or wait for a lock: everything it needs is made when the
// handler is installed, and text is put together in a buffer of its own.

namespace lattice::platform
{
namespace
{
thread_local const char* runningPlugin = nullptr;

class Text
{
public:
    Text& operator<<(const char* s) noexcept
    {
        while (s != nullptr && *s != 0 && size < capacity)
            data[size++] = *s++;
        return *this;
    }
    Text& hex(std::uint64_t v) noexcept
    {
        char digits[16];
        int n = 0;
        do
            digits[n++] = "0123456789abcdef"[v & 15u];
        while ((v >>= 4) != 0);
        *this << "0x";
        while (n > 0 && size < capacity)
            data[size++] = digits[--n];
        return *this;
    }
    const char* begin() const noexcept { return data; }
    std::size_t length() const noexcept { return size; }
    void clear() noexcept { size = 0; }

private:
    static constexpr std::size_t capacity = 8192;
    char data[capacity];
    std::size_t size = 0;
};

Text report;
char heading[256] = {}; // "Lattice 0.1.0, started ..."

/** The report's start, the same on every system. */
void beginReport(const char* what, std::uint64_t address) noexcept
{
    report.clear();
    report << heading << "\nCrash: " << what;
    if (address != 0)
        (report << " at ").hex(address);
    report << "\nPlugin running on this thread: " << (runningPlugin != nullptr ? runningPlugin : "none") << "\n";
}

void removeOldReports(const juce::File& folder)
{
    for (const auto* wildcard : {"crash-*.txt", "crash-*.dmp"})
    {
        auto files = folder.findChildFiles(juce::File::findFiles, false, wildcard);
        files.sort(); // their names start with the time
        for (int i = 0; i < files.size() - keptReports; ++i)
            files[i].deleteFile();
    }
}

#if JUCE_WINDOWS
wchar_t reportPath[1024] = {}, dumpPath[1024] = {};
LPTOP_LEVEL_EXCEPTION_FILTER previousFilter = nullptr;

// The dump is written by a thread that waits for a crash: a crashed thread may have no stack left, and
// a minidump of the thread that's writing it isn't reliable.
HANDLE crashed = nullptr, written = nullptr;
EXCEPTION_POINTERS* crash = nullptr;
DWORD crashedThread = 0;
volatile LONG handling = 0;

/** "Surge XT.vst3+0x1234" for a code address. */
void addPlace(const void* address) noexcept
{
    HMODULE module = nullptr;
    char name[MAX_PATH] = {};
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           static_cast<LPCSTR>(address), &module))
        GetModuleFileNameA(module, name, MAX_PATH - 1);
    const char* file = name;
    for (const char* c = name; *c != 0; ++c)
        if (*c == '\\')
            file = c + 1;
    (report << (*file != 0 ? file : "unknown module") << "+")
        .hex(reinterpret_cast<std::uint64_t>(address) - (module != nullptr ? reinterpret_cast<std::uint64_t>(module) : 0));
}

void writeReport() noexcept
{
    const HANDLE file = CreateFileW(reportPath, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE)
        return;
    DWORD n = 0;
    WriteFile(file, report.begin(), static_cast<DWORD>(report.length()), &n, nullptr);
    CloseHandle(file);
}

DWORD WINAPI writeDumps(void*)
{
    WaitForSingleObject(crashed, INFINITE);
    writeReport(); // first: the dump is the part that can fail
    const HANDLE file = CreateFileW(dumpPath, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file != INVALID_HANDLE_VALUE)
    {
        MINIDUMP_EXCEPTION_INFORMATION info{crashedThread, crash, FALSE};
        const auto type = static_cast<MINIDUMP_TYPE>(MiniDumpWithThreadInfo | MiniDumpWithUnloadedModules | MiniDumpWithIndirectlyReferencedMemory);
        MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), file, type, &info, nullptr, nullptr);
        CloseHandle(file);
    }
    SetEvent(written);
    return 0;
}

/** Records a crash on the calling thread, once a process. */
void record(EXCEPTION_POINTERS* info, const char* what) noexcept
{
    if (InterlockedExchange(&handling, 1) != 0)
        return;
    beginReport(what, reinterpret_cast<std::uint64_t>(info->ExceptionRecord->ExceptionAddress));
    report << "In: ";
    addPlace(info->ExceptionRecord->ExceptionAddress);
    report << "\nStack:\n";
    // From where it crashed, not from here (a full stack has little room: nothing large on it).
    CONTEXT context = *info->ContextRecord;
#if defined(_M_X64)
    for (int i = 0; i < 48 && context.Rip != 0; ++i)
    {
        report << "  ";
        addPlace(reinterpret_cast<const void*>(context.Rip));
        report << "\n";
        DWORD64 base = 0;
        if (auto* function = RtlLookupFunctionEntry(context.Rip, &base, nullptr))
        {
            void* handlerData = nullptr;
            DWORD64 frame = 0;
            RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, context.Rip, function, &context, &handlerData, &frame, nullptr);
        }
        else // a leaf function, or a jump to nowhere: the return address is on top of the stack
        {
            MEMORY_BASIC_INFORMATION memory{};
            if (VirtualQuery(reinterpret_cast<const void*>(context.Rsp), &memory, sizeof(memory)) == 0 || memory.State != MEM_COMMIT)
                break;
            context.Rip = *reinterpret_cast<const DWORD64*>(context.Rsp);
            context.Rsp += 8;
        }
    }
#else
    juce::ignoreUnused(context);
#endif
    crash = info;
    crashedThread = GetCurrentThreadId();
    SetEvent(crashed);
    WaitForSingleObject(written, 15'000);
}

LONG WINAPI onException(EXCEPTION_POINTERS* info)
{
    const auto code = info->ExceptionRecord->ExceptionCode;
    record(info, code == EXCEPTION_ACCESS_VIOLATION       ? "access violation"
                 : code == EXCEPTION_STACK_OVERFLOW       ? "stack overflow"
                 : code == EXCEPTION_ILLEGAL_INSTRUCTION  ? "illegal instruction"
                 : code == EXCEPTION_INT_DIVIDE_BY_ZERO   ? "division by zero"
                 : code == 0xe06d7363                     ? "C++ exception"
                                                          : "exception");
    return previousFilter != nullptr ? previousFilter(info) : EXCEPTION_CONTINUE_SEARCH;
}

/** abort() and std::terminate() raise no exception of their own. */
void onAbort(int)
{
    CONTEXT context{};
    RtlCaptureContext(&context);
    EXCEPTION_RECORD exception{};
    exception.ExceptionCode = static_cast<DWORD>(STATUS_FATAL_APP_EXIT);
#if defined(_M_X64)
    exception.ExceptionAddress = reinterpret_cast<void*>(context.Rip);
#endif
    EXCEPTION_POINTERS info{&exception, &context};
    record(&info, "abort");
    // Returning lets abort() go on as it does without a handler.
}

void install(const juce::File& base)
{
    base.withFileExtension("txt").getFullPathName().copyToUTF16(reinterpret_cast<juce::CharPointer_UTF16::CharType*>(reportPath), sizeof(reportPath));
    base.withFileExtension("dmp").getFullPathName().copyToUTF16(reinterpret_cast<juce::CharPointer_UTF16::CharType*>(dumpPath), sizeof(dumpPath));
    crashed = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    written = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (const HANDLE thread = CreateThread(nullptr, 64 * 1024, writeDumps, nullptr, 0, nullptr))
        CloseHandle(thread);
    previousFilter = SetUnhandledExceptionFilter(onException);
    std::signal(SIGABRT, onAbort);
    // Room for the handler itself when the message thread's stack runs out.
    ULONG reserve = 32 * 1024;
    SetThreadStackGuarantee(&reserve);
}
#else
constexpr int signals[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT};
struct sigaction previous[std::size(signals)];
char reportPath[4096] = {};
volatile std::sig_atomic_t handling = 0;

void onSignal(int signal, siginfo_t* info, void*)
{
    if (handling == 0)
    {
        handling = 1;
        const bool hasAddress = signal != SIGABRT && info != nullptr;
        beginReport(signal == SIGSEGV   ? "segmentation fault"
                    : signal == SIGBUS  ? "bus error"
                    : signal == SIGILL  ? "illegal instruction"
                    : signal == SIGFPE  ? "arithmetic error"
                    : signal == SIGABRT ? "abort"
                                        : "signal",
                    hasAddress ? reinterpret_cast<std::uint64_t>(info->si_addr) : 0);
        report << "Stack (the first lines are this handler):\n";
        const int file = ::open(reportPath, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (file >= 0)
        {
            [[maybe_unused]] const auto n = ::write(file, report.begin(), report.length());
            void* frames[64];
            backtrace_symbols_fd(frames, backtrace(frames, 64), file); // writes without allocating
            ::close(file);
        }
    }
    // Back to what there was, which the same crash then reaches (again at once, or by raise()).
    for (std::size_t i = 0; i < std::size(signals); ++i)
        sigaction(signals[i], &previous[i], nullptr);
    ::raise(signal);
}

void install(const juce::File& base)
{
    base.withFileExtension("txt").getFullPathName().copyToUTF8(reportPath, sizeof(reportPath));
    void* frame[1];
    backtrace(frame, 1); // its first call loads a library: not in a crash

    // A stack of its own for the handler, for when the message thread's runs out.
    static char stack[64 * 1024];
    stack_t alternative{};
    alternative.ss_sp = stack;
    alternative.ss_size = sizeof(stack);
    sigaltstack(&alternative, nullptr);

    struct sigaction action{};
    action.sa_sigaction = onSignal;
    action.sa_flags = SA_SIGINFO | SA_ONSTACK;
    sigemptyset(&action.sa_mask);
    for (std::size_t i = 0; i < std::size(signals); ++i)
        sigaction(signals[i], &action, &previous[i]);
}
#endif
} // namespace

void installCrashHandler(const juce::File& folder, const juce::String& version)
{
    static bool installed = false;
    if (installed || folder.createDirectory().failed())
        return;
    installed = true;
    removeOldReports(folder);
    const auto now = juce::Time::getCurrentTime();
#if JUCE_WINDOWS
    const auto pid = static_cast<juce::int64>(GetCurrentProcessId());
#else
    const auto pid = static_cast<juce::int64>(getpid());
#endif
    ("Lattice " + version + ", " + juce::SystemStats::getOperatingSystemName() + ", started " + now.toISO8601(true)).copyToUTF8(heading, sizeof(heading));
    install(folder.getChildFile("crash-" + now.formatted("%Y%m%d-%H%M%S") + "-" + juce::String(pid) + ".txt"));
}

ScopedPluginCall::ScopedPluginCall(const char* name) noexcept : outer(runningPlugin)
{
    runningPlugin = name;
}

ScopedPluginCall::~ScopedPluginCall() noexcept
{
    runningPlugin = outer;
}

} // namespace lattice::platform
