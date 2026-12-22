#include "crash.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <exception>

#if !defined(_WIN32)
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
#if !defined(_WIN32)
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

#if !defined(_WIN32)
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
    g_path = path;
    g_log = std::fopen(path.c_str(), "ab");
    if (!g_log && path != "crash.log") {
        g_path = "crash.log";
        g_log = std::fopen(g_path.c_str(), "ab");
    }
    if (g_log) {
#if !defined(_WIN32)
        g_fd = fileno(g_log);
#endif
        std::setvbuf(g_log, nullptr, _IOLBF, 0);
    }
    std::set_terminate(terminateHandler);
#if !defined(_WIN32)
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
