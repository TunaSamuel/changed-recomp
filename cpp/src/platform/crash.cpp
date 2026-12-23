#include "crash.h"

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <exception>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0601
#endif
#include <windows.h>
#include <dbghelp.h>
#include <process.h>
#include <csignal>
#else
#include <csignal>
#include <unistd.h>
#if defined(__linux__) || defined(__APPLE__)
#include <execinfo.h>
#define HAS_BACKTRACE 1
#endif
#endif

namespace platform {
namespace crash {
namespace {

std::string g_path = "crash.log";
std::FILE *g_log = nullptr;
#if defined(_WIN32)
HANDLE g_handle = INVALID_HANDLE_VALUE;
volatile LONG g_inHandler = 0;
bool g_symbols = false;
#else
int g_fd = -1;
bool g_inHandler = false;
#endif

void timestamp(char *buffer, size_t size) {
    std::time_t now = std::time(nullptr);
    std::tm local{};
#if defined(_WIN32)
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    std::strftime(buffer, size, "%Y-%m-%d %H:%M:%S", &local);
}

#if defined(_WIN32)

void writeRaw(const char *text, size_t length) {
    if (g_handle == INVALID_HANDLE_VALUE || length == 0) return;
    DWORD written = 0;
    WriteFile(g_handle, text, static_cast<DWORD>(length), &written, nullptr);
}

void writeRaw(const char *text) { writeRaw(text, std::strlen(text)); }

void appendText(char *line, size_t size, size_t &length, const char *format, ...) {
    if (length + 1 >= size) return;
    va_list args;
    va_start(args, format);
    int added = std::vsnprintf(line + length, size - length, format, args);
    va_end(args);
    if (added <= 0) return;
    const size_t room = size - length - 1;
    const size_t count = static_cast<size_t>(added);
    length += count < room ? count : room;
}

const char *exceptionName(DWORD code) {
    switch (code) {
    case EXCEPTION_ACCESS_VIOLATION: return "EXCEPTION_ACCESS_VIOLATION";
    case EXCEPTION_ARRAY_BOUNDS_EXCEEDED: return "EXCEPTION_ARRAY_BOUNDS_EXCEEDED";
    case EXCEPTION_BREAKPOINT: return "EXCEPTION_BREAKPOINT";
    case EXCEPTION_DATATYPE_MISALIGNMENT: return "EXCEPTION_DATATYPE_MISALIGNMENT";
    case EXCEPTION_FLT_DIVIDE_BY_ZERO: return "EXCEPTION_FLT_DIVIDE_BY_ZERO";
    case EXCEPTION_FLT_INVALID_OPERATION: return "EXCEPTION_FLT_INVALID_OPERATION";
    case EXCEPTION_ILLEGAL_INSTRUCTION: return "EXCEPTION_ILLEGAL_INSTRUCTION";
    case EXCEPTION_IN_PAGE_ERROR: return "EXCEPTION_IN_PAGE_ERROR";
    case EXCEPTION_INT_DIVIDE_BY_ZERO: return "EXCEPTION_INT_DIVIDE_BY_ZERO";
    case EXCEPTION_INT_OVERFLOW: return "EXCEPTION_INT_OVERFLOW";
    case EXCEPTION_PRIV_INSTRUCTION: return "EXCEPTION_PRIV_INSTRUCTION";
    case EXCEPTION_STACK_OVERFLOW: return "EXCEPTION_STACK_OVERFLOW";
    default: return "EXCEPTION";
    }
}

void ensureSymbols() {
    if (g_symbols) return;
    SymSetOptions(SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS | SYMOPT_LOAD_LINES |
                  SYMOPT_FAIL_CRITICAL_ERRORS);
    g_symbols = SymInitialize(GetCurrentProcess(), nullptr, TRUE) != FALSE;
}

// Writes one frame as "module!name+offset (file:line) [address]". The name
// and line need symbols; the module and offset still locate the code in a
// release build without them.
void writeFrame(DWORD64 address, int index) {
    char moduleName[MAX_PATH] = "";
    DWORD64 base = 0;
    HMODULE module = nullptr;
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                               GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCSTR>(static_cast<ULONG_PTR>(address)), &module) &&
        module) {
        base = static_cast<DWORD64>(reinterpret_cast<ULONG_PTR>(module));
        char full[MAX_PATH];
        const DWORD length = GetModuleFileNameA(module, full, MAX_PATH);
        if (length > 0) {
            const char *name = full;
            for (DWORD i = 0; i < length; ++i) {
                if (full[i] == '\\' || full[i] == '/') name = full + i + 1;
            }
            std::snprintf(moduleName, sizeof moduleName, "%s", name);
        }
    }

    char line[1200];
    size_t length = 0;
    appendText(line, sizeof line, length, "  #%d ", index);
    if (moduleName[0])
        appendText(line, sizeof line, length, "%s", moduleName);
    else
        appendText(line, sizeof line, length, "0x%llX", static_cast<unsigned long long>(address));

    bool named = false;
    if (g_symbols) {
        alignas(SYMBOL_INFO) char storage[sizeof(SYMBOL_INFO) + 256];
        std::memset(storage, 0, sizeof storage);
        SYMBOL_INFO *symbol = reinterpret_cast<SYMBOL_INFO *>(storage);
        symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
        symbol->MaxNameLen = 255;
        DWORD64 displacement = 0;
        if (SymFromAddr(GetCurrentProcess(), address, &displacement, symbol)) {
            appendText(line, sizeof line, length, "!%s+0x%llX", symbol->Name,
                       static_cast<unsigned long long>(displacement));
            named = true;
            IMAGEHLP_LINE64 source{};
            source.SizeOfStruct = sizeof source;
            DWORD lineOffset = 0;
            if (SymGetLineFromAddr64(GetCurrentProcess(), address, &lineOffset, &source)) {
                appendText(line, sizeof line, length, " (%s:%lu)", source.FileName,
                           static_cast<unsigned long>(source.LineNumber));
            }
        }
    }
    if (!named && base)
        appendText(line, sizeof line, length, "+0x%llX",
                   static_cast<unsigned long long>(address - base));
    appendText(line, sizeof line, length, " [0x%llX]\n",
               static_cast<unsigned long long>(address));
    writeRaw(line, length);
}

void writeStackTrace(CONTEXT *context) {
    writeRaw("stack trace:\n");
    ensureSymbols();
    if (context && g_symbols) {
        // Walk from the faulting context so the first frame is the instruction
        // that crashed.
        HANDLE process = GetCurrentProcess();
        CONTEXT walk = *context;
        STACKFRAME64 frame{};
        frame.AddrPC.Offset = walk.Rip;
        frame.AddrPC.Mode = AddrModeFlat;
        frame.AddrFrame.Offset = walk.Rbp;
        frame.AddrFrame.Mode = AddrModeFlat;
        frame.AddrStack.Offset = walk.Rsp;
        frame.AddrStack.Mode = AddrModeFlat;
        int index = 0;
        for (int i = 0; i < 64; ++i) {
            if (!StackWalk64(IMAGE_FILE_MACHINE_AMD64, process, GetCurrentThread(), &frame,
                             &walk, nullptr, SymFunctionTableAccess64, SymGetModuleBase64,
                             nullptr))
                break;
            if (frame.AddrPC.Offset == 0) break;
            writeFrame(frame.AddrPC.Offset, index++);
        }
        if (index > 0) return;
    }
    // No unwind context (for example abort): capture the current call stack.
    void *frames[64];
    const USHORT count = CaptureStackBackTrace(0, 64, frames, nullptr);
    for (USHORT i = 0; i < count; ++i) {
        writeFrame(static_cast<DWORD64>(reinterpret_cast<ULONG_PTR>(frames[i])),
                   static_cast<int>(i));
    }
}

void signalHandler(int signalNumber) {
    // Keep this path small. It runs after abort() or a raised signal, and the
    // crash handler may already be active on another path.
    if (InterlockedExchange(&g_inHandler, 1) != 0) _exit(128 + signalNumber);
    const char *name = "signal";
    switch (signalNumber) {
    case SIGABRT: name = "SIGABRT"; break;
    case SIGFPE: name = "SIGFPE"; break;
    case SIGILL: name = "SIGILL"; break;
    case SIGSEGV: name = "SIGSEGV"; break;
    default: break;
    }
    char header[64];
    std::snprintf(header, sizeof header, "\nCRASH: %s\n", name);
    writeRaw(header);
    writeStackTrace(nullptr);
    _exit(128 + signalNumber);
}

LONG WINAPI exceptionFilter(EXCEPTION_POINTERS *info) {
    // Unhandled Win32 exceptions (access violations, illegal instructions,
    // divide by zero and others) arrive here with the faulting context.
    if (InterlockedExchange(&g_inHandler, 1) != 0) return EXCEPTION_EXECUTE_HANDLER;
    const EXCEPTION_RECORD *record = info ? info->ExceptionRecord : nullptr;
    const DWORD code = record ? record->ExceptionCode : 0;
    char header[256];
    if (record && code == EXCEPTION_ACCESS_VIOLATION && record->NumberParameters >= 2) {
        const ULONG_PTR operation = record->ExceptionInformation[0];
        const char *verb = operation == 0 ? "reading"
                           : operation == 1 ? "writing"
                           : operation == 8 ? "executing" : "accessing";
        std::snprintf(header, sizeof header, "\nCRASH: %s (0x%08lX, %s address 0x%llX)\n",
                      exceptionName(code), static_cast<unsigned long>(code), verb,
                      static_cast<unsigned long long>(record->ExceptionInformation[1]));
    } else {
        std::snprintf(header, sizeof header, "\nCRASH: %s (0x%08lX)\n", exceptionName(code),
                      static_cast<unsigned long>(code));
    }
    writeRaw(header);
    writeStackTrace(info ? info->ContextRecord : nullptr);
    // Stop the process without a Windows error dialog.
    return EXCEPTION_EXECUTE_HANDLER;
}

#else

void writeFd(const char *text) {
    if (g_fd >= 0) {
        ssize_t ignored = ::write(g_fd, text, std::strlen(text));
        (void)ignored;
    }
}

void signalHandler(int signalNumber) {
    // Keep this path as small as possible; it may run on a broken stack.
    if (g_inHandler) _exit(128 + signalNumber);
    g_inHandler = true;
    const char *name = "signal";
    switch (signalNumber) {
    case SIGSEGV: name = "SIGSEGV"; break;
    case SIGABRT: name = "SIGABRT"; break;
    case SIGFPE: name = "SIGFPE"; break;
    case SIGILL: name = "SIGILL"; break;
    case SIGBUS: name = "SIGBUS"; break;
    default: break;
    }
    writeFd("\nCRASH: ");
    writeFd(name);
    writeFd("\n");
#if defined(HAS_BACKTRACE)
    void *frames[32];
    int count = backtrace(frames, 32);
    if (g_fd >= 0) backtrace_symbols_fd(frames, count, g_fd);
#endif
    _exit(128 + signalNumber);
}

#endif

void terminateHandler() {
    log("std::terminate called");
    std::abort();
}

} // namespace

void install(const std::string &path) {
#if defined(_WIN32)
    auto openLog = [](const std::string &file) {
        return CreateFileA(file.c_str(), FILE_APPEND_DATA,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    };
    g_path = path;
    g_handle = openLog(g_path);
    if (g_handle == INVALID_HANDLE_VALUE && path != "crash.log") {
        g_path = "crash.log";
        g_handle = openLog(g_path);
    }
    // A Win32 handle bypasses the C library's stdio locks, so crash reports
    // still get written when the crash happens inside stdio or memory code.
    g_log = std::fopen(g_path.c_str(), "ab");
    // SIGABRT covers std::abort(), failed PORT_CHECK assertions and
    // std::terminate. Hardware faults such as access violations arrive at
    // exceptionFilter with their exception record and faulting context; a
    // SIGSEGV handler would make the MinGW runtime turn them into a plain
    // signal first.
    std::signal(SIGABRT, signalHandler);
    SetUnhandledExceptionFilter(exceptionFilter);
#else
    g_path = path;
    g_log = std::fopen(path.c_str(), "ab");
    if (!g_log && path != "crash.log") {
        g_path = "crash.log";
        g_log = std::fopen(g_path.c_str(), "ab");
    }
    if (g_log) {
        g_fd = fileno(g_log);
        std::setvbuf(g_log, nullptr, _IOLBF, 0);
    }
    struct sigaction action {};
    action.sa_handler = signalHandler;
    sigemptyset(&action.sa_mask);
    action.sa_flags = SA_RESTART;
    sigaction(SIGSEGV, &action, nullptr);
    sigaction(SIGABRT, &action, nullptr);
    sigaction(SIGFPE, &action, nullptr);
    sigaction(SIGILL, &action, nullptr);
    sigaction(SIGBUS, &action, nullptr);
#endif
    std::set_terminate(terminateHandler);
    if (g_log) {
        char stamp[32];
        timestamp(stamp, sizeof stamp);
        std::fprintf(g_log, "[%s] crash handler installed\n", stamp);
        std::fflush(g_log);
    }
}

const std::string &logPath() { return g_path; }

void log(const std::string &message) {
    char stamp[32];
    timestamp(stamp, sizeof stamp);
    if (g_log) {
        std::fprintf(g_log, "[%s] %s\n", stamp, message.c_str());
        std::fflush(g_log);
    }
    std::fprintf(stderr, "[%s] %s\n", stamp, message.c_str());
    std::fflush(stderr);
}

void fail(const char *expression, const char *file, int line) {
    char buffer[512];
    std::snprintf(buffer, sizeof buffer, "assertion failed: %s at %s:%d", expression, file, line);
    log(buffer);
    std::abort();
}

} // namespace crash
} // namespace platform
