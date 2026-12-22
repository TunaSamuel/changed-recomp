#include "atomic_file.h"

#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <system_error>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <io.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

namespace platform {
namespace {

std::atomic<unsigned long long> g_tempSerial{0};

std::string tempPathFor(const std::string &path) {
#if defined(_WIN32)
    unsigned long pid = GetCurrentProcessId();
#else
    long pid = static_cast<long>(::getpid());
#endif
    unsigned long long serial = g_tempSerial.fetch_add(1, std::memory_order_relaxed);
    return path + ".tmp." + std::to_string(pid) + "." + std::to_string(serial);
}

#if defined(_WIN32)
// Existing paths on Windows use the native narrow code page (argv, getenv
// and fopen all do), so convert with CP_ACP to stay consistent with them.
std::wstring nativeToWide(const std::string &text) {
    if (text.empty()) return std::wstring();
    int len = MultiByteToWideChar(CP_ACP, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (len <= 0) return std::wstring();
    std::wstring wide(static_cast<size_t>(len), L'\0');
    MultiByteToWideChar(CP_ACP, 0, text.data(), static_cast<int>(text.size()), wide.data(), len);
    return wide;
}

std::FILE *openForWrite(const std::string &path) {
    std::wstring wide = nativeToWide(path);
    if (wide.empty()) return nullptr;
    return _wfopen(wide.c_str(), L"wb");
}

void removeFile(const std::string &path) {
    std::wstring wide = nativeToWide(path);
    if (!wide.empty()) _wremove(wide.c_str());
}

bool replaceFile(const std::string &temp, const std::string &target, std::string &error) {
    std::wstring from = nativeToWide(temp);
    std::wstring to = nativeToWide(target);
    if (from.empty() || to.empty()) {
        error = "cannot replace " + target;
        return false;
    }
    if (!MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        error = "cannot replace " + target + ": " +
                std::system_category().message(static_cast<int>(GetLastError()));
        return false;
    }
    return true;
}
#else
std::FILE *openForWrite(const std::string &path) {
    return std::fopen(path.c_str(), "wb");
}

void removeFile(const std::string &path) {
    std::remove(path.c_str());
}

bool replaceFile(const std::string &temp, const std::string &target, std::string &error) {
    if (::rename(temp.c_str(), target.c_str()) != 0) {
        error = "cannot replace " + target + ": " + std::strerror(errno);
        return false;
    }
    // Make the rename itself durable on POSIX file systems.
    size_t slash = target.find_last_of('/');
    std::string dir = slash == std::string::npos ? "." : (slash == 0 ? "/" : target.substr(0, slash));
    int flags = O_RDONLY;
#ifdef O_DIRECTORY
    flags |= O_DIRECTORY;
#endif
    int fd = ::open(dir.c_str(), flags);
    if (fd >= 0) {
        (void)::fsync(fd);
        ::close(fd);
    }
    return true;
}
#endif

bool writeTempFile(const std::string &temp, const char *data, size_t size) {
    std::FILE *f = openForWrite(temp);
    if (!f) return false;
    bool okay = size == 0 || std::fwrite(data, 1, size, f) == size;
    if (okay) okay = std::fflush(f) == 0;
#if defined(_WIN32)
    if (okay) okay = _commit(_fileno(f)) == 0;
#else
    if (okay) okay = ::fsync(fileno(f)) == 0;
#endif
    if (std::fclose(f) != 0) okay = false;
    if (!okay) removeFile(temp);
    return okay;
}

bool readWholeFile(const std::string &path, std::string &out, std::string &error) {
#if defined(_WIN32)
    std::wstring wide = nativeToWide(path);
    if (wide.empty()) {
        error = "cannot read " + path;
        return false;
    }
    std::FILE *f = _wfopen(wide.c_str(), L"rb");
#else
    std::FILE *f = std::fopen(path.c_str(), "rb");
#endif
    if (!f) {
        error = "cannot read " + path;
        return false;
    }
    out.clear();
    char buffer[16384];
    bool okay = true;
    while (okay) {
        size_t n = std::fread(buffer, 1, sizeof buffer, f);
        if (n > 0) out.append(buffer, n);
        if (n < sizeof buffer) {
            if (std::ferror(f)) okay = false;
            break;
        }
    }
    if (std::fclose(f) != 0) okay = false;
    if (!okay) {
        error = "cannot read " + path;
        return false;
    }
    return true;
}

} // namespace

bool writeFileAtomic(const std::string &path, std::string_view data, std::string &error) {
    if (path.empty()) {
        error = "empty file path";
        return false;
    }
    const std::string temp = tempPathFor(path);
    if (!writeTempFile(temp, data.data(), data.size())) {
        error = "cannot write " + path;
        return false;
    }
    if (!replaceFile(temp, path, error)) {
        removeFile(temp);
        return false;
    }
    return true;
}

bool copyFileAtomic(const std::string &from, const std::string &to, std::string &error) {
    std::string data;
    if (!readWholeFile(from, data, error)) return false;
    return writeFileAtomic(to, data, error);
}

} // namespace platform
