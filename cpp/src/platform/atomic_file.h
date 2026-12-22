// Crash-safe file replacement.
//
// The data goes to a temporary file in the same folder. The file is flushed
// to disk, then renamed over the target. A crash leaves either the old file
// or the new file, never a half-written one.
#pragma once

#include <string>
#include <string_view>

namespace platform {

// Replaces `path` with `data`. Returns false and fills `error` on failure.
// The old file is kept when writing or renaming fails.
bool writeFileAtomic(const std::string &path, std::string_view data, std::string &error);

// Copies `from` to `to` through a temporary file and rename.
bool copyFileAtomic(const std::string &from, const std::string &to, std::string &error);

} // namespace platform
