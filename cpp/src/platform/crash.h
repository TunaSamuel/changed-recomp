// Crash log and assertion handler.
//
// A fatal signal or a failed assertion writes a short report with a backtrace
// to a log file, then stops the program. The log path stays open, so it works
// even when the crash is in another thread.
#pragma once

#include <string>

namespace platform {
namespace crash {

// Opens the log and installs the handlers. Falls back to "crash.log" in the
// current folder when `path` cannot be opened. Safe to call once at startup.
void install(const std::string &path);
const std::string &logPath();

// Writes one timestamped line to the crash log and to stderr.
void log(const std::string &message);

// Logs a failed check with file and line, then aborts.
[[noreturn]] void fail(const char *expression, const char *file, int line);

} // namespace crash
} // namespace platform

// Use for conditions that must hold. A failure is reported in the crash log
// before the program stops.
#define PORT_CHECK(expression) \
    ((expression) ? static_cast<void>(0) \
                  : platform::crash::fail(#expression, __FILE__, __LINE__))
