// parity: compare Whiteout with the original RPG Maker VX game on Windows.
//
// The original game runs from a small trace copy (junctions for Graphics/ and
// Audio/, a patched copy of Scripts.rvdata with a Ruby tracer before Main).
// Both engines load the same save, run the same number of map updates, and
// write JSON-lines snapshots and command traces. This tool runs both sides and
// compares the results. It never changes the user's game copy or saves.
#include <algorithm>
#include <chrono>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <process.h>
#else
#include <unistd.h>
#endif

#include "game/game.h"
#include "rgss/inflate.h"
#include "rgss/marshal.h"
#include "tools/trace_inject.h"

namespace fs = std::filesystem;

// ---------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------
static std::string jsonQuote(const std::string &s) {
    std::string out = "\"";
    for (unsigned char c : s) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (c < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof buf, "\\u%04x", c);
                out += buf;
            } else {
                out += static_cast<char>(c);
            }
        }
    }
    out += '"';
    return out;
}

static std::string trimText(const std::string &s) {
    size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

static std::string lowerAscii(std::string s) {
    for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

static bool readBytes(const fs::path &path, std::vector<uint8_t> &out, std::string &error) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        error = "cannot read " + path.string();
        return false;
    }
    in.seekg(0, std::ios::end);
    std::streamoff n = in.tellg();
    in.seekg(0, std::ios::beg);
    if (n < 0) {
        error = "cannot read " + path.string();
        return false;
    }
    out.resize(static_cast<size_t>(n));
    if (n > 0) in.read(reinterpret_cast<char *>(out.data()), n);
    if (!in) {
        error = "cannot read " + path.string();
        return false;
    }
    return true;
}

static bool writeBytes(const fs::path &path, const void *data, size_t size, std::string &error) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) {
        error = "cannot write " + path.string();
        return false;
    }
    if (size) out.write(static_cast<const char *>(data), static_cast<std::streamsize>(size));
    if (!out) {
        error = "cannot write " + path.string();
        return false;
    }
    return true;
}

static bool isRegular(const fs::path &p) {
    std::error_code ec;
    return fs::is_regular_file(p, ec);
}

static bool isDirectory(const fs::path &p) {
    std::error_code ec;
    return fs::is_directory(p, ec);
}

static int processId() {
#ifdef _WIN32
    return _getpid();
#else
    return static_cast<int>(getpid());
#endif
}

static fs::path absolutePath(const fs::path &p) {
    std::error_code ec;
    fs::path a = fs::absolute(p, ec);
    if (ec) return p;
    return a.lexically_normal();
}

static bool pathInside(const fs::path &child, const fs::path &parent) {
    std::string c = lowerAscii(absolutePath(child).generic_string());
    std::string p = lowerAscii(absolutePath(parent).generic_string());
    if (p.empty()) return false;
    if (c == p) return true;
    if (p.back() != '/') p += '/';
    return c.compare(0, p.size(), p) == 0;
}

static void removeTreeWithoutFollowingLinks(const fs::path &path) {
    if (path.empty()) return;
#ifdef _WIN32
    // Remove junctions/symlinks first with a non-recursive remove. This keeps
    // user folders (Graphics/Audio) safe even if remove_all would follow one.
    std::error_code ec;
    for (fs::directory_iterator it(path, fs::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec)) {
        std::wstring w = it->path().wstring();
        DWORD attrs = GetFileAttributesW(w.c_str());
        if (attrs == INVALID_FILE_ATTRIBUTES) continue;
        if ((attrs & FILE_ATTRIBUTE_DIRECTORY) && (attrs & FILE_ATTRIBUTE_REPARSE_POINT)) {
            if (!RemoveDirectoryW(w.c_str())) {
                // Fall back to rmdir without /s, which never removes target files.
                std::wstring cmd = L"cmd.exe /d /c rmdir \"" + w + L"\"";
                std::wstring mutableCmd = cmd;
                STARTUPINFOW si{};
                si.cb = sizeof(si);
                si.dwFlags = STARTF_USESHOWWINDOW;
                si.wShowWindow = SW_HIDE;
                PROCESS_INFORMATION pi{};
                if (CreateProcessW(nullptr, &mutableCmd[0], nullptr, nullptr, FALSE,
                                   CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
                    WaitForSingleObject(pi.hProcess, 10000);
                    CloseHandle(pi.hThread);
                    CloseHandle(pi.hProcess);
                }
            }
        }
    }
#endif
    std::error_code ec2;
    fs::remove_all(path, ec2);
}

struct TempDir {
    fs::path path;
    bool keep = false;
    ~TempDir() {
        if (keep || path.empty()) return;
        removeTreeWithoutFollowingLinks(path);
    }
};

static bool makeTempDir(const std::string &tag, TempDir &tmp, bool keep, std::string &error) {
    static int counter = 0;
    std::error_code ec;
    fs::path base = fs::temp_directory_path(ec);
    if (ec) base = fs::current_path(ec);
    auto now = std::chrono::steady_clock::now().time_since_epoch().count();
    std::string name = "whiteout_parity_" + tag + "_" + std::to_string(processId()) + "_" +
                       std::to_string(static_cast<long long>(now)) + "_" + std::to_string(++counter);
    tmp.path = base / name;
    tmp.keep = keep;
    fs::create_directories(tmp.path, ec);
    if (ec || !isDirectory(tmp.path)) {
        error = "cannot create temporary folder " + tmp.path.string();
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Ruby Marshal injection: add a script entry before Main without re-encoding
// the existing entries (keeps their symbol and object link indexes intact).
// ---------------------------------------------------------------------------
static void appendFixnum(std::vector<uint8_t> &out, long long v) {
    if (v == 0) {
        out.push_back(0);
    } else if (v > 0 && v < 123) {
        out.push_back(static_cast<uint8_t>(v + 5));
    } else if (v >= 123 && v < 256) {
        out.push_back(1);
        out.push_back(static_cast<uint8_t>(v));
    } else if (v >= 256 && v < 65536) {
        out.push_back(2);
        out.push_back(static_cast<uint8_t>(v & 0xff));
        out.push_back(static_cast<uint8_t>((v >> 8) & 0xff));
    } else if (v >= 65536 && v < 16777216) {
        out.push_back(3);
        for (int k = 0; k < 3; ++k) out.push_back(static_cast<uint8_t>((v >> (8 * k)) & 0xff));
    } else {
        out.push_back(4);
        for (int k = 0; k < 4; ++k) out.push_back(static_cast<uint8_t>((v >> (8 * k)) & 0xff));
    }
}

static bool readFixnum(const std::vector<uint8_t> &b, size_t &p, long long &out) {
    if (p >= b.size()) return false;
    uint8_t c = b[p++];
    if (c == 0) { out = 0; return true; }
    if (c >= 5 && c < 128) { out = static_cast<long long>(c) - 5; return true; }
    if (c >= 128 && c < 252) {
        out = static_cast<long long>(static_cast<int8_t>(c)) + 5;
        return true;
    }
    bool neg = c >= 252;
    int n = neg ? 256 - static_cast<int>(c) : static_cast<int>(c);
    if (n < 1 || n > 8 || p + static_cast<size_t>(n) > b.size()) return false;
    uint64_t v = 0;
    for (int k = 0; k < n; ++k) v |= static_cast<uint64_t>(b[p++]) << (8 * k);
    if (neg) {
        int shift = 64 - 8 * n;
        out = static_cast<long long>(v << shift) >> shift;
    } else {
        out = static_cast<long long>(v);
    }
    return true;
}

static bool skipSymbol(const std::vector<uint8_t> &b, size_t &p, std::string &name, bool wantName);
static bool skipMarshalValue(const std::vector<uint8_t> &b, size_t &p, int depth);

static bool skipSymbol(const std::vector<uint8_t> &b, size_t &p, std::string &name, bool wantName) {
    if (p >= b.size()) return false;
    uint8_t c = b[p++];
    if (c == ':') {
        long long n = 0;
        if (!readFixnum(b, p, n) || n < 0) return false;
        if (p + static_cast<size_t>(n) > b.size()) return false;
        if (wantName) name.assign(reinterpret_cast<const char *>(b.data() + p), static_cast<size_t>(n));
        p += static_cast<size_t>(n);
        return true;
    }
    if (c == ';') {
        long long idx = 0;
        if (!readFixnum(b, p, idx)) return false;
        return true;
    }
    return false;
}

static bool skipMarshalValue(const std::vector<uint8_t> &b, size_t &p, int depth) {
    if (depth > 256 || p >= b.size()) return false;
    uint8_t c = b[p++];
    long long n = 0;
    switch (c) {
    case '0': case 'T': case 'F':
        return true;
    case 'i':
        return readFixnum(b, p, n);
    case 'l': {
        if (p >= b.size()) return false;
        ++p;   // sign
        if (!readFixnum(b, p, n) || n < 0) return false;
        if (p + static_cast<size_t>(n) * 2 > b.size()) return false;
        p += static_cast<size_t>(n) * 2;
        return true;
    }
    case 'f': case '"': case ':': case 'c': case 'm': case 'M': {
        if (!readFixnum(b, p, n) || n < 0) return false;
        if (p + static_cast<size_t>(n) > b.size()) return false;
        p += static_cast<size_t>(n);
        return true;
    }
    case ';': case '@':
        return readFixnum(b, p, n);
    case '[': {
        if (!readFixnum(b, p, n) || n < 0 || n > 10000000) return false;
        for (long long k = 0; k < n; ++k)
            if (!skipMarshalValue(b, p, depth + 1)) return false;
        return true;
    }
    case '{': {
        if (!readFixnum(b, p, n) || n < 0 || n > 10000000) return false;
        for (long long k = 0; k < n * 2; ++k)
            if (!skipMarshalValue(b, p, depth + 1)) return false;
        return true;
    }
    case 'o': {
        std::string dummy;
        if (!skipSymbol(b, p, dummy, false)) return false;
        if (!readFixnum(b, p, n) || n < 0) return false;
        for (long long k = 0; k < n; ++k) {
            if (!skipSymbol(b, p, dummy, false)) return false;
            if (!skipMarshalValue(b, p, depth + 1)) return false;
        }
        return true;
    }
    case 'S': {
        std::string dummy;
        if (!skipSymbol(b, p, dummy, false)) return false;
        if (!readFixnum(b, p, n) || n < 0) return false;
        for (long long k = 0; k < n; ++k)
            if (!skipMarshalValue(b, p, depth + 1)) return false;
        return true;
    }
    case 'u': {
        std::string dummy;
        if (!skipSymbol(b, p, dummy, false)) return false;
        if (!readFixnum(b, p, n) || n < 0) return false;
        if (p + static_cast<size_t>(n) > b.size()) return false;
        p += static_cast<size_t>(n);
        return true;
    }
    case 'U': {
        std::string dummy;
        if (!skipSymbol(b, p, dummy, false)) return false;
        return skipMarshalValue(b, p, depth + 1);
    }
    case 'C': {
        std::string dummy;
        return skipSymbol(b, p, dummy, false);
    }
    case 'e': {
        if (!readFixnum(b, p, n) || n < 0) return false;
        if (p + static_cast<size_t>(n) > b.size()) return false;
        p += static_cast<size_t>(n);
        return skipMarshalValue(b, p, depth + 1);
    }
    case 'I': {
        if (!skipMarshalValue(b, p, depth + 1)) return false;
        if (!readFixnum(b, p, n) || n < 0) return false;
        for (long long k = 0; k < n; ++k) {
            std::string dummy;
            if (!skipSymbol(b, p, dummy, false)) return false;
            if (!skipMarshalValue(b, p, depth + 1)) return false;
        }
        return true;
    }
    default:
        return false;
    }
}

static bool parseScriptEntry(const uint8_t *data, size_t size, long long &id, std::string &name) {
    std::vector<uint8_t> tmp(data, data + size);
    size_t p = 0;
    if (p >= tmp.size() || tmp[p++] != '[') return false;
    long long count = 0;
    if (!readFixnum(tmp, p, count) || count < 3) return false;
    if (p >= tmp.size() || tmp[p++] != 'i') return false;
    if (!readFixnum(tmp, p, id)) return false;
    if (p >= tmp.size()) return false;
    if (tmp[p] == 'I') {
        ++p;
        if (p >= tmp.size() || tmp[p] != '"') return false;
    }
    if (p >= tmp.size() || tmp[p++] != '"') return false;
    long long len = 0;
    if (!readFixnum(tmp, p, len) || len < 0 || p + static_cast<size_t>(len) > tmp.size()) return false;
    name.assign(reinterpret_cast<const char *>(tmp.data() + p), static_cast<size_t>(len));
    return true;
}

static uint32_t adler32(const uint8_t *data, size_t size) {
    uint32_t a = 1, b = 0;
    for (size_t i = 0; i < size; ++i) {
        a = (a + data[i]) % 65521;
        b = (b + a) % 65521;
    }
    return (b << 16) | a;
}

// A valid zlib stream made of stored deflate blocks. Zlib::Inflate.inflate
// accepts it, and it avoids needing a deflate compressor in the tool.
static std::vector<uint8_t> zlibStore(const std::string &data) {
    std::vector<uint8_t> out;
    out.push_back(0x78);
    out.push_back(0x01);
    size_t pos = 0;
    if (data.empty()) {
        out.push_back(1);   // final stored block
        out.push_back(0); out.push_back(0);
        out.push_back(0xff); out.push_back(0xff);
    }
    while (pos < data.size()) {
        size_t chunk = std::min<size_t>(65535, data.size() - pos);
        bool final = pos + chunk >= data.size();
        out.push_back(final ? 1 : 0);
        out.push_back(static_cast<uint8_t>(chunk & 0xff));
        out.push_back(static_cast<uint8_t>((chunk >> 8) & 0xff));
        uint16_t nlen = static_cast<uint16_t>(~chunk);
        out.push_back(static_cast<uint8_t>(nlen & 0xff));
        out.push_back(static_cast<uint8_t>((nlen >> 8) & 0xff));
        out.insert(out.end(), data.begin() + static_cast<long>(pos),
                   data.begin() + static_cast<long>(pos + chunk));
        pos += chunk;
    }
    uint32_t sum = adler32(reinterpret_cast<const uint8_t *>(data.data()), data.size());
    out.push_back(static_cast<uint8_t>((sum >> 24) & 0xff));
    out.push_back(static_cast<uint8_t>((sum >> 16) & 0xff));
    out.push_back(static_cast<uint8_t>((sum >> 8) & 0xff));
    out.push_back(static_cast<uint8_t>(sum & 0xff));
    return out;
}

static bool injectTraceScript(const std::vector<uint8_t> &input, const std::string &source,
                              std::vector<uint8_t> &output, std::string &error) {
    if (input.size() < 4 || input[0] != 4 || input[1] != 8) {
        error = "Scripts.rvdata is not a Ruby Marshal 4.8 file";
        return false;
    }
    size_t p = 2;
    if (p >= input.size() || input[p++] != '[') {
        error = "Scripts.rvdata does not start with an array";
        return false;
    }
    long long count = 0;
    if (!readFixnum(input, p, count) || count <= 0 || count > 100000) {
        error = "Scripts.rvdata has a bad script count";
        return false;
    }
    struct Entry {
        size_t begin, end;
        long long id;
        std::string name;
    };
    std::vector<Entry> entries;
    entries.reserve(static_cast<size_t>(count));
    long long maxId = 0;
    int mainIndex = -1;
    for (long long k = 0; k < count; ++k) {
        size_t begin = p;
        if (!skipMarshalValue(input, p, 0)) {
            error = "cannot parse Scripts.rvdata entry " + std::to_string(k);
            return false;
        }
        Entry e{begin, p, 0, ""};
        parseScriptEntry(input.data() + begin, p - begin, e.id, e.name);
        if (e.id > maxId) maxId = e.id;
        if (mainIndex < 0 && e.name == "Main") mainIndex = static_cast<int>(entries.size());
        entries.push_back(std::move(e));
    }
    if (p != input.size()) {
        error = "Scripts.rvdata has trailing bytes after the script array";
        return false;
    }
    int insertAt = mainIndex >= 0 ? mainIndex : static_cast<int>(entries.size());

    // New entry: [id, "Whiteout Trace", zlib(source)]. Plain name string adds no
    // symbols, so the original entries' symbol link indexes stay valid.
    std::string name = "Whiteout Trace";
    std::vector<uint8_t> blob = zlibStore(source);
    std::vector<uint8_t> entry;
    entry.push_back('[');
    appendFixnum(entry, 3);
    entry.push_back('i');
    appendFixnum(entry, maxId + 1);
    entry.push_back('"');
    appendFixnum(entry, static_cast<long long>(name.size()));
    entry.insert(entry.end(), name.begin(), name.end());
    entry.push_back('"');
    appendFixnum(entry, static_cast<long long>(blob.size()));
    entry.insert(entry.end(), blob.begin(), blob.end());

    output.clear();
    output.push_back(4);
    output.push_back(8);
    output.push_back('[');
    appendFixnum(output, count + 1);
    for (int i = 0; i <= static_cast<int>(entries.size()); ++i) {
        if (i == insertAt) output.insert(output.end(), entry.begin(), entry.end());
        if (i < static_cast<int>(entries.size()))
            output.insert(output.end(), input.begin() + static_cast<long>(entries[i].begin),
                          input.begin() + static_cast<long>(entries[i].end));
    }

    // Decode the result to catch writer mistakes before the original game sees it.
    try {
        VPtr root = marshalParse(output);
        if (!root || root->type != Value::ARRAY ||
            root->items.size() != static_cast<size_t>(count + 1)) {
            error = "internal error: injected Scripts.rvdata did not decode";
            return false;
        }
        for (const VPtr &ev : root->items) {
            if (!ev || ev->type != Value::ARRAY || ev->items.size() < 3) continue;
            if (!ev->items[1] || ev->items[1]->type != Value::STR ||
                ev->items[1]->s != name) continue;
            if (!ev->items[2] || ev->items[2]->type != Value::STR) {
                error = "internal error: injected script blob is not a string";
                return false;
            }
            std::string decoded = rgss::zlibInflate(
                reinterpret_cast<const uint8_t *>(ev->items[2]->s.data()), ev->items[2]->s.size());
            if (decoded != source) {
                error = "internal error: injected script did not decompress to the tracer";
                return false;
            }
            return true;
        }
        error = "internal error: injected script entry not found";
        return false;
    } catch (const std::exception &e) {
        error = std::string("injected Scripts.rvdata decode failed: ") + e.what();
        return false;
    }
}

// ---------------------------------------------------------------------------
// Harness preparation
// ---------------------------------------------------------------------------
static bool copyFileSimple(const fs::path &from, const fs::path &to, std::string &error) {
    std::error_code ec;
    fs::create_directories(to.parent_path(), ec);
    fs::copy_file(from, to, fs::copy_options::overwrite_existing, ec);
    if (ec) {
        error = "cannot copy " + from.string() + " -> " + to.string() + ": " + ec.message();
        return false;
    }
    return true;
}

static bool copyDirRecursive(const fs::path &from, const fs::path &to, std::string &error) {
    std::error_code ec;
    fs::create_directories(to, ec);
    if (ec) {
        error = "cannot create " + to.string() + ": " + ec.message();
        return false;
    }
    for (fs::directory_iterator it(from, fs::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec)) {
        const fs::directory_entry &de = *it;
        fs::path dst = to / de.path().filename();
        std::error_code sec;
        if (de.is_directory(sec)) {
            if (!copyDirRecursive(de.path(), dst, error)) return false;
        } else if (de.is_regular_file(sec)) {
            if (!copyFileSimple(de.path(), dst, error)) return false;
        }
    }
    if (ec) {
        error = "cannot read folder " + from.string() + ": " + ec.message();
        return false;
    }
    return true;
}

#ifdef _WIN32
static bool runHiddenCommand(const std::wstring &cmdline, std::string &error) {
    std::wstring mutableCmd = cmdline;
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, &mutableCmd[0], nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
                        nullptr, nullptr, &si, &pi)) {
        error = "CreateProcess failed (" + std::to_string(GetLastError()) + ")";
        return false;
    }
    WaitForSingleObject(pi.hProcess, 30000);
    DWORD code = 0;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (code != 0) {
        error = "command failed with exit code " + std::to_string(code);
        return false;
    }
    return true;
}
#endif

static bool makeDirLink(const fs::path &link, const fs::path &target, std::string &error) {
#ifdef _WIN32
    std::wstring cmd = L"cmd.exe /d /c mklink /J \"" + link.wstring() + L"\" \"" +
                       absolutePath(target).wstring() + L"\"";
    std::string cmdError;
    if (!runHiddenCommand(cmd, cmdError)) {
        error = "cannot make folder link " + link.string() + " -> " + target.string() + ": " + cmdError;
        return false;
    }
    if (!isDirectory(link)) {
        error = "folder link was not created: " + link.string();
        return false;
    }
    return true;
#else
    std::error_code ec;
    fs::create_directory_symlink(absolutePath(target), link, ec);
    if (ec) {
        error = "cannot make folder link " + link.string() + " -> " + target.string() + ": " + ec.message();
        return false;
    }
    return true;
#endif
}

static bool prepareHarness(const fs::path &gameDir, const fs::path &harnessDir, std::string &error) {
    if (!isDirectory(gameDir)) {
        error = "game folder not found: " + gameDir.string();
        return false;
    }
    if (pathInside(harnessDir, gameDir)) {
        error = "the trace harness folder must be outside the game folder";
        return false;
    }
    std::error_code ec;
    bool harnessEmpty = !fs::exists(harnessDir, ec);
    if (!harnessEmpty && isDirectory(harnessDir)) {
        harnessEmpty = fs::is_empty(harnessDir, ec);
    }
    if (!harnessEmpty) {
        error = "harness folder already exists and is not empty: " + harnessDir.string();
        return false;
    }
    fs::create_directories(harnessDir, ec);
    if (ec) {
        error = "cannot create harness folder " + harnessDir.string() + ": " + ec.message();
        return false;
    }

    // Copy only the game's own small files. Never copy the whole folder:
    // it may contain source checkouts, tools or saves next to the game.
    std::vector<std::string> linkDirs;
    auto copyFileAllowed = [](const std::string &lower) -> bool {
        if (lower.empty() || lower[0] == '.') return false;
        if (lower == "game.exe") return true;
        auto ends = [&](const char *ext) {
            size_t n = std::strlen(ext);
            return lower.size() >= n && lower.compare(lower.size() - n, n, ext) == 0;
        };
        return ends(".rvdata") || ends(".rb") || ends(".dll") || ends(".ini") ||
               ends(".rvproj") || ends(".exe") || ends(".ttf") || ends(".otf");
    };
    for (fs::directory_iterator it(gameDir, ec), end; !ec && it != end; it.increment(ec)) {
        const fs::directory_entry &de = *it;
        std::string name = de.path().filename().string();
        std::string lower = lowerAscii(name);
        if (lower.empty() || lower[0] == '.') continue;
        std::error_code sec;
        if (de.is_directory(sec)) {
            if (lower == "data") {
                if (!copyDirRecursive(de.path(), harnessDir / name, error)) return false;
            } else if (lower == "graphics" || lower == "audio" || lower == "animations") {
                linkDirs.push_back(name);
            }
            continue;
        }
        if (copyFileAllowed(lower)) {
            if (!copyFileSimple(de.path(), harnessDir / name, error)) return false;
        }
    }
    if (ec) {
        error = "cannot read game folder " + gameDir.string() + ": " + ec.message();
        return false;
    }
    for (const std::string &dir : linkDirs) {
        if (!makeDirLink(harnessDir / dir, gameDir / dir, error)) return false;
    }

    // A flat copy (data files next to Game.exe) still works with the original
    // scripts, which load "Data/*.rvdata": put those rvdata files in Data/.
    bool standard = isRegular(gameDir / "Data" / "Scripts.rvdata") ||
                    isRegular(gameDir / "Data" / "System.rvdata");
    if (!standard && isRegular(gameDir / "Scripts.rvdata")) {
        fs::path dataDir = harnessDir / "Data";
        fs::create_directories(dataDir, ec);
        if (ec) {
            error = "cannot create " + dataDir.string() + ": " + ec.message();
            return false;
        }
        for (fs::directory_iterator it(gameDir, ec), end; !ec && it != end; it.increment(ec)) {
            const fs::directory_entry &de = *it;
            if (!de.is_regular_file(ec)) continue;
            std::string lower = lowerAscii(de.path().extension().string());
            if (lower != ".rvdata") continue;
            if (!copyFileSimple(de.path(), dataDir / de.path().filename(), error)) return false;
        }
        if (ec) {
            error = "cannot read game folder " + gameDir.string() + ": " + ec.message();
            return false;
        }
    }

    // Find the script archive the same way Game.exe does: from Game.ini.
    fs::path scripts;
    fs::path iniPath = harnessDir / "Game.ini";
    std::vector<uint8_t> iniBytes;
    std::string ignoredIniError;
    if (isRegular(iniPath) && readBytes(iniPath, iniBytes, ignoredIniError)) {
        std::string ini(reinterpret_cast<const char *>(iniBytes.data()), iniBytes.size());
        std::istringstream lines(ini);
        std::string line;
        while (std::getline(lines, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            std::string t = trimText(line);
            std::string low = lowerAscii(t);
            if (low.compare(0, 8, "scripts=") != 0) continue;
            std::string rel = trimText(t.substr(8));
            for (char &c : rel)
                if (c == '\\') c = '/';
            while (rel.size() >= 2 && rel[0] == '.' && rel[1] == '/') rel.erase(0, 2);
            if (rel.empty() || rel[0] == '/' || rel.find("..") != std::string::npos) break;
            fs::path candidate = harnessDir / fs::path(rel);
            if (isRegular(candidate)) scripts = candidate;
            break;
        }
    }
    if (scripts.empty()) {
        fs::path a = harnessDir / "Data" / "Scripts.rvdata";
        fs::path b = harnessDir / "Scripts.rvdata";
        if (isRegular(a)) scripts = a;
        else if (isRegular(b)) scripts = b;
    }
    if (scripts.empty()) {
        error = "Scripts.rvdata not found in " + gameDir.string() +
                " (expected Data/Scripts.rvdata or Scripts.rvdata)";
        return false;
    }
    std::vector<uint8_t> original, patched;
    if (!readBytes(scripts, original, error)) return false;
    if (!injectTraceScript(original, kParityTraceRuby, patched, error)) return false;
    if (!writeBytes(scripts, patched.data(), patched.size(), error)) return false;

    fs::create_directories(harnessDir / "whiteout_trace", ec);
    fs::create_directories(harnessDir / "Saves", ec);
    if (ec) {
        error = "cannot create trace folders in " + harnessDir.string() + ": " + ec.message();
        return false;
    }
    return true;
}

static fs::path findGameExe(const fs::path &dir) {
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        if (lowerAscii(it->path().filename().string()) == "game.exe") return it->path();
    }
    return {};
}

// ---------------------------------------------------------------------------
// A small JSON reader for comparing the trace files
// ---------------------------------------------------------------------------
struct J {
    enum Type { NUL, BOOL, NUM, STR, ARR, OBJ } type = NUL;
    bool b = false;
    long long inum = 0;
    double dnum = 0;
    bool isInt = true;
    std::string s;
    std::vector<J> arr;
    std::vector<std::pair<std::string, J>> obj;

    const J *get(const std::string &key) const {
        if (type != OBJ) return nullptr;
        for (const auto &kv : obj)
            if (kv.first == key) return &kv.second;
        return nullptr;
    }
    J *get(const std::string &key) {
        if (type != OBJ) return nullptr;
        for (auto &kv : obj)
            if (kv.first == key) return &kv.second;
        return nullptr;
    }
};

class JsonReader {
public:
    explicit JsonReader(const std::string &text) : s_(text) {}
    J parse() {
        J v = value();
        ws();
        if (p_ != s_.size()) fail("trailing text");
        return v;
    }
private:
    const std::string &s_;
    size_t p_ = 0;

    [[noreturn]] void fail(const std::string &m) {
        throw std::runtime_error(m + " at byte " + std::to_string(p_));
    }
    void ws() {
        while (p_ < s_.size() && (s_[p_] == ' ' || s_[p_] == '\t' || s_[p_] == '\r' || s_[p_] == '\n')) ++p_;
    }
    bool consume(char c) {
        ws();
        if (p_ < s_.size() && s_[p_] == c) { ++p_; return true; }
        return false;
    }
    static void utf8Append(std::string &out, unsigned cp) {
        if (cp <= 0x7f) out += static_cast<char>(cp);
        else if (cp <= 0x7ff) {
            out += static_cast<char>(0xc0 | (cp >> 6));
            out += static_cast<char>(0x80 | (cp & 0x3f));
        } else {
            out += static_cast<char>(0xe0 | (cp >> 12));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3f));
            out += static_cast<char>(0x80 | (cp & 0x3f));
        }
    }
    int hexDigit(char c) {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    }
    std::string stringBody() {
        if (p_ >= s_.size() || s_[p_] != '"') fail("expected string");
        ++p_;
        std::string out;
        while (p_ < s_.size()) {
            unsigned char c = static_cast<unsigned char>(s_[p_++]);
            if (c == '"') return out;
            if (c != '\\') { out += static_cast<char>(c); continue; }
            if (p_ >= s_.size()) fail("bad escape");
            char e = s_[p_++];
            switch (e) {
            case '"': out += '"'; break;
            case '\\': out += '\\'; break;
            case '/': out += '/'; break;
            case 'b': out += '\b'; break;
            case 'f': out += '\f'; break;
            case 'n': out += '\n'; break;
            case 'r': out += '\r'; break;
            case 't': out += '\t'; break;
            case 'u': {
                unsigned cp = 0;
                for (int k = 0; k < 4; ++k) {
                    if (p_ >= s_.size()) fail("bad unicode escape");
                    int h = hexDigit(s_[p_++]);
                    if (h < 0) fail("bad unicode escape");
                    cp = (cp << 4) | static_cast<unsigned>(h);
                }
                utf8Append(out, cp);
                break;
            }
            default: fail("bad escape");
            }
        }
        fail("unterminated string");
    }
    J value() {
        ws();
        if (p_ >= s_.size()) fail("unexpected end");
        char c = s_[p_];
        J v;
        if (c == '{') {
            ++p_;
            v.type = J::OBJ;
            ws();
            if (consume('}')) return v;
            while (true) {
                ws();
                std::string key = stringBody();
                if (!consume(':')) fail("expected ':'");
                J val = value();
                v.obj.emplace_back(std::move(key), std::move(val));
                if (consume('}')) break;
                if (!consume(',')) fail("expected ',' or '}'");
            }
            return v;
        }
        if (c == '[') {
            ++p_;
            v.type = J::ARR;
            ws();
            if (consume(']')) return v;
            while (true) {
                v.arr.push_back(value());
                if (consume(']')) break;
                if (!consume(',')) fail("expected ',' or ']'");
            }
            return v;
        }
        if (c == '"') {
            v.type = J::STR;
            v.s = stringBody();
            return v;
        }
        if (s_.compare(p_, 4, "true") == 0) { p_ += 4; v.type = J::BOOL; v.b = true; return v; }
        if (s_.compare(p_, 5, "false") == 0) { p_ += 5; v.type = J::BOOL; v.b = false; return v; }
        if (s_.compare(p_, 4, "null") == 0) { p_ += 4; v.type = J::NUL; return v; }
        size_t start = p_;
        if (s_[p_] == '-') ++p_;
        while (p_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[p_]))) ++p_;
        bool isFloat = false;
        if (p_ < s_.size() && s_[p_] == '.') {
            isFloat = true;
            ++p_;
            while (p_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[p_]))) ++p_;
        }
        if (p_ < s_.size() && (s_[p_] == 'e' || s_[p_] == 'E')) {
            isFloat = true;
            ++p_;
            if (p_ < s_.size() && (s_[p_] == '+' || s_[p_] == '-')) ++p_;
            while (p_ < s_.size() && std::isdigit(static_cast<unsigned char>(s_[p_]))) ++p_;
        }
        if (p_ == start) fail("unexpected value");
        std::string num = s_.substr(start, p_ - start);
        v.type = J::NUM;
        v.isInt = !isFloat;
        if (isFloat) v.dnum = std::strtod(num.c_str(), nullptr);
        else {
            v.inum = std::strtoll(num.c_str(), nullptr, 10);
            v.dnum = static_cast<double>(v.inum);
        }
        return v;
    }
};

static J parseJsonLine(const std::string &line) {
    JsonReader r(line);
    return r.parse();
}

static long long jInt(const J *v, long long def = 0) {
    if (!v) return def;
    if (v->type == J::NUM) return v->isInt ? v->inum : static_cast<long long>(v->dnum);
    if (v->type == J::BOOL) return v->b ? 1 : 0;
    return def;
}

static std::string jStr(const J *v, const std::string &def = "") {
    if (!v || v->type != J::STR) return def;
    return v->s;
}

static std::string dumpJ(const J &v, size_t maxLen = 160) {
    std::string out;
    switch (v.type) {
    case J::NUL: out = "null"; break;
    case J::BOOL: out = v.b ? "true" : "false"; break;
    case J::NUM:
        if (v.isInt) out = std::to_string(v.inum);
        else {
            char buf[64];
            std::snprintf(buf, sizeof buf, "%.15g", v.dnum);
            out = buf;
        }
        break;
    case J::STR: out = jsonQuote(v.s); break;
    case J::ARR: {
        out = "[";
        for (size_t i = 0; i < v.arr.size(); ++i) {
            if (i) out += ",";
            out += dumpJ(v.arr[i], maxLen);
            if (maxLen && out.size() > maxLen * 2) { out += "..."; break; }
        }
        out += "]";
        break;
    }
    case J::OBJ: {
        out = "{";
        for (size_t i = 0; i < v.obj.size(); ++i) {
            if (i) out += ",";
            out += jsonQuote(v.obj[i].first) + ":" + dumpJ(v.obj[i].second, maxLen);
        }
        out += "}";
        break;
    }
    }
    if (maxLen && out.size() > maxLen) {
        out.resize(maxLen);
        out += "...";
    }
    return out;
}

// Canonical JSON text for comparing event parameters: object keys are sorted
// and integer-valued floating numbers use the same text as integers, so the
// Ruby tracer and Whiteout can describe the same object in either form.
static std::string dumpJCanonical(const J &v, int depth = 0) {
    if (depth > 64) return "\"...\"";
    std::string out;
    switch (v.type) {
    case J::NUL: out = "null"; break;
    case J::BOOL: out = v.b ? "true" : "false"; break;
    case J::NUM:
        if (v.isInt) {
            out = std::to_string(v.inum);
        } else if (std::isfinite(v.dnum) && std::trunc(v.dnum) == v.dnum &&
                   std::fabs(v.dnum) <= 9.0e15) {
            out = std::to_string(static_cast<long long>(v.dnum));
        } else {
            char buf[64];
            std::snprintf(buf, sizeof buf, "%.15g", v.dnum);
            out = buf;
        }
        break;
    case J::STR: out = jsonQuote(v.s); break;
    case J::ARR: {
        out = "[";
        for (size_t i = 0; i < v.arr.size(); ++i) {
            if (i) out += ",";
            out += dumpJCanonical(v.arr[i], depth + 1);
        }
        out += "]";
        break;
    }
    case J::OBJ: {
        std::vector<std::pair<std::string, const J *>> entries;
        entries.reserve(v.obj.size());
        for (const auto &kv : v.obj) entries.emplace_back(kv.first, &kv.second);
        std::sort(entries.begin(), entries.end(),
                  [](const std::pair<std::string, const J *> &a,
                     const std::pair<std::string, const J *> &b) { return a.first < b.first; });
        out = "{";
        for (size_t i = 0; i < entries.size(); ++i) {
            if (i) out += ",";
            out += jsonQuote(entries[i].first) + ":" + dumpJCanonical(*entries[i].second, depth + 1);
        }
        out += "}";
        break;
    }
    }
    return out;
}

// ---------------------------------------------------------------------------
// Trace loading and comparison
// ---------------------------------------------------------------------------
struct TraceData {
    std::map<std::string, J> snapshots;
    std::vector<J> events;
    std::vector<std::string> errors;
    int badLines = 0;
};

static bool loadTrace(const fs::path &path, TraceData &td, std::string &error) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        error = "cannot read trace " + path.string();
        return false;
    }
    std::string line;
    int lineNo = 0;
    while (std::getline(in, line)) {
        ++lineNo;
        while (!line.empty() && line.back() == '\r') line.pop_back();
        if (trimText(line).empty()) continue;
        try {
            J v = parseJsonLine(line);
            const J *tp = v.get("type");
            std::string type = jStr(tp);
            if (type == "snapshot") {
                std::string phase = jStr(v.get("phase"));
                td.snapshots[phase] = std::move(v);
            } else if (type == "error") {
                td.errors.push_back(line);
            } else if (type == "state") {
                // The existing rmvx state line is not used by the parity tool.
            } else if (!type.empty()) {
                td.events.push_back(std::move(v));
            }
        } catch (const std::exception &e) {
            ++td.badLines;
            if (td.errors.size() < 5)
                td.errors.push_back("line " + std::to_string(lineNo) + ": " + e.what());
        }
    }
    return true;
}

static std::string traceKey(const J &v) {
    std::string type = jStr(v.get("type"));
    std::string mapPart = " map=" + std::to_string(jInt(v.get("map")));
    if (type == "cmd") {
        std::string s = "cmd" + mapPart + " " + std::to_string(jInt(v.get("code"))) + " indent=" +
                        std::to_string(jInt(v.get("indent"))) + " event=" +
                        std::to_string(jInt(v.get("event"))) + " depth=" +
                        std::to_string(jInt(v.get("depth")));
        if (const J *params = v.get("params")) s += " params=" + dumpJCanonical(*params);
        return s;
    }
    if (type == "text") return "text" + mapPart + " " + jsonQuote(jStr(v.get("text")));
    if (type == "choice") {
        std::string s = "choice" + mapPart + " [";
        const J *opts = v.get("options");
        if (opts && opts->type == J::ARR) {
            for (size_t i = 0; i < opts->arr.size(); ++i) {
                if (i) s += ",";
                s += jStr(&opts->arr[i]);
            }
        }
        s += "] answer=" + std::to_string(jInt(v.get("answer")));
        return s;
    }
    if (type == "script") return "script" + mapPart + " " + jsonQuote(jStr(v.get("code")));
    if (type == "map") {
        return "map" + mapPart + " name=" + jsonQuote(jStr(v.get("name"))) +
               " size=" + std::to_string(jInt(v.get("width"))) + "x" +
               std::to_string(jInt(v.get("height")));
    }
    return "";
}

static std::string clip(const std::string &s, size_t maxLen = 200) {
    if (s.size() <= maxLen) return s;
    return s.substr(0, maxLen) + "...";
}

struct SnapshotDiff {
    int total = 0;
    std::vector<std::string> lines;
    void add(const std::string &line, size_t maxLines = 60) {
        ++total;
        if (lines.size() < maxLines) lines.push_back(line);
    }
};

static void canonicalizeSnapshot(J &v) {
    auto sortArrayByFirstNumber = [](J *arr) {
        if (!arr || arr->type != J::ARR) return;
        std::stable_sort(arr->arr.begin(), arr->arr.end(), [](const J &a, const J &b) {
            const J *fa = (a.type == J::ARR && !a.arr.empty()) ? &a.arr[0] : &a;
            const J *fb = (b.type == J::ARR && !b.arr.empty()) ? &b.arr[0] : &b;
            return jInt(fa) < jInt(fb);
        });
    };
    auto sortPrimitive = [](J *arr) {
        if (!arr || arr->type != J::ARR) return;
        std::stable_sort(arr->arr.begin(), arr->arr.end(), [](const J &a, const J &b) {
            if (a.type == J::NUM && b.type == J::NUM) return a.inum < b.inum;
            if (a.type == J::STR && b.type == J::STR) return a.s < b.s;
            return dumpJ(a) < dumpJ(b);
        });
    };
    sortPrimitive(v.get("switches"));
    sortArrayByFirstNumber(v.get("variables"));
    {
        J *ss = v.get("self_switches");
        if (ss && ss->type == J::ARR) {
            std::stable_sort(ss->arr.begin(), ss->arr.end(), [](const J &a, const J &b) {
                return jStr(&a) < jStr(&b);
            });
        }
    }
    J *interp = v.get("interp");
    if (interp && interp->type == J::OBJ) sortArrayByFirstNumber(interp->get("branch"));
    J *events = v.get("events");
    if (events && events->type == J::ARR) {
        std::stable_sort(events->arr.begin(), events->arr.end(), [](const J &a, const J &b) {
            return jInt(a.get("id")) < jInt(b.get("id"));
        });
    }
}

static void diffJson(const J &a, const J &b, const std::string &path, SnapshotDiff &out,
                     size_t maxLines = 60) {
    if (a.type != b.type) {
        out.add(path + ": original=" + dumpJ(a) + " whiteout=" + dumpJ(b), maxLines);
        return;
    }
    switch (a.type) {
    case J::NUL:
        return;
    case J::BOOL:
        if (a.b != b.b) out.add(path + ": original=" + dumpJ(a) + " whiteout=" + dumpJ(b), maxLines);
        return;
    case J::NUM:
        if ((a.isInt && b.isInt && a.inum != b.inum) || (!(a.isInt && b.isInt) && a.dnum != b.dnum))
            out.add(path + ": original=" + dumpJ(a) + " whiteout=" + dumpJ(b), maxLines);
        return;
    case J::STR:
        if (a.s != b.s) out.add(path + ": original=" + dumpJ(a) + " whiteout=" + dumpJ(b), maxLines);
        return;
    case J::ARR: {
        if (a.arr.size() != b.arr.size())
            out.add(path + ".length: original=" + std::to_string(a.arr.size()) +
                        " whiteout=" + std::to_string(b.arr.size()), maxLines);
        size_t n = std::min(a.arr.size(), b.arr.size());
        for (size_t i = 0; i < n; ++i)
            diffJson(a.arr[i], b.arr[i], path + "[" + std::to_string(i) + "]", out, maxLines);
        return;
    }
    case J::OBJ: {
        std::set<std::string> keys;
        for (const auto &kv : a.obj) keys.insert(kv.first);
        for (const auto &kv : b.obj) keys.insert(kv.first);
        for (const std::string &k : keys) {
            std::string sub = path.empty() ? k : path + "." + k;
            const J *av = a.get(k);
            const J *bv = b.get(k);
            if (!av) {
                out.add(sub + ": missing in original (whiteout=" + dumpJ(*bv) + ")", maxLines);
            } else if (!bv) {
                out.add(sub + ": missing in whiteout (original=" + dumpJ(*av) + ")", maxLines);
            } else {
                diffJson(*av, *bv, sub, out, maxLines);
            }
        }
        return;
    }
    }
}

static void compareSnapshots(const TraceData &orig, const TraceData &white, SnapshotDiff &out,
                             std::vector<std::string> &notes, bool &haveStart, bool &haveEnd) {
    haveStart = false;
    haveEnd = false;
    std::set<std::string> phases;
    for (const auto &kv : orig.snapshots) phases.insert(kv.first);
    for (const auto &kv : white.snapshots) phases.insert(kv.first);
    for (const std::string &phase : phases) {
        auto oit = orig.snapshots.find(phase);
        auto wit = white.snapshots.find(phase);
        if (phase == "load" || phase == "start") {
            if (oit != orig.snapshots.end() || wit != white.snapshots.end()) haveStart = true;
        }
        if (phase == "end") {
            if (oit != orig.snapshots.end() || wit != white.snapshots.end()) haveEnd = true;
        }
        if (oit == orig.snapshots.end()) {
            out.add("snapshot " + phase + ": missing in original trace", 80);
            continue;
        }
        if (wit == white.snapshots.end()) {
            out.add("snapshot " + phase + ": missing in whiteout trace", 80);
            continue;
        }
        J a = oit->second;
        J b = wit->second;
        canonicalizeSnapshot(a);
        canonicalizeSnapshot(b);
        // Frame numbers include the original's title/fade/transition ticks,
        // so they are diagnostic only; state fields are compared below.
        long long fa = jInt(a.get("frame")), fb = jInt(b.get("frame"));
        if (fa != fb) {
            notes.push_back("snapshot " + phase + ": frame original=" + std::to_string(fa) +
                            " whiteout=" + std::to_string(fb) + " (timing note, not compared)");
        }
        // Top-level fields except type/frame/events are compared generically.
        J aEvents, bEvents;
        bool hasAEvents = false, hasBEvents = false;
        if (const J *p = a.get("events")) { aEvents = *p; hasAEvents = true; }
        if (const J *p = b.get("events")) { bEvents = *p; hasBEvents = true; }
        a.obj.erase(std::remove_if(a.obj.begin(), a.obj.end(), [](const std::pair<std::string, J> &kv) {
            return kv.first == "type" || kv.first == "phase" || kv.first == "frame" || kv.first == "events";
        }), a.obj.end());
        b.obj.erase(std::remove_if(b.obj.begin(), b.obj.end(), [](const std::pair<std::string, J> &kv) {
            return kv.first == "type" || kv.first == "phase" || kv.first == "frame" || kv.first == "events";
        }), b.obj.end());
        std::string prefix = "snapshot " + phase + ": ";
        SnapshotDiff sub;
        diffJson(a, b, "", sub, 80);
        out.total += sub.total;
        for (const std::string &line : sub.lines) {
            if (out.lines.size() < 100) out.lines.push_back(prefix + line);
        }
        // events by id
        std::map<long long, J> am, bm;
        if (hasAEvents && aEvents.type == J::ARR)
            for (const J &e : aEvents.arr)
                if (e.type == J::OBJ) am[jInt(e.get("id"))] = e;
        if (hasBEvents && bEvents.type == J::ARR)
            for (const J &e : bEvents.arr)
                if (e.type == J::OBJ) bm[jInt(e.get("id"))] = e;
        std::set<long long> ids;
        for (const auto &kv : am) ids.insert(kv.first);
        for (const auto &kv : bm) ids.insert(kv.first);
        for (long long id : ids) {
            auto ai = am.find(id), bi = bm.find(id);
            std::string ep = prefix + "events[id=" + std::to_string(id) + "]";
            if (ai == am.end()) {
                out.add(ep + ": missing in original", 100);
                continue;
            }
            if (bi == bm.end()) {
                out.add(ep + ": missing in whiteout", 100);
                continue;
            }
            SnapshotDiff ev;
            diffJson(ai->second, bi->second, "", ev, 50);
            out.total += ev.total;
            for (const std::string &line : ev.lines) {
                if (out.lines.size() < 100) out.lines.push_back(ep + "." + line);
            }
        }
    }
}

static void compareEventSequences(const std::vector<std::string> &a,
                                  const std::vector<std::string> &b,
                                  SnapshotDiff &out, size_t maxLines = 12) {
    size_t i = 0, j = 0;
    const size_t W = 40;
    auto addLine = [&](const std::string &line) {
        out.total++;
        if (out.lines.size() < maxLines) out.lines.push_back(line);
    };
    while (i < a.size() && j < b.size()) {
        if (a[i] == b[j]) { ++i; ++j; continue; }
        int bestDa = -1, bestDb = -1, bestCost = 1000000;
        for (int da = 0; da <= static_cast<int>(W) && i + static_cast<size_t>(da) < a.size(); ++da) {
            for (int db = 0; db <= static_cast<int>(W) && j + static_cast<size_t>(db) < b.size(); ++db) {
                if (da == 0 && db == 0) continue;
                if (da + db >= bestCost) continue;
                if (a[i + static_cast<size_t>(da)] == b[j + static_cast<size_t>(db)]) {
                    bestCost = da + db;
                    bestDa = da;
                    bestDb = db;
                }
            }
        }
        if (bestDa >= 0) {
            for (int k = 0; k < bestDa; ++k)
                addLine("original only: " + clip(a[i + static_cast<size_t>(k)]));
            for (int k = 0; k < bestDb; ++k)
                addLine("whiteout only: " + clip(b[j + static_cast<size_t>(k)]));
            i += static_cast<size_t>(bestDa);
            j += static_cast<size_t>(bestDb);
            ++i;
            ++j;
        } else {
            addLine("original: " + clip(a[i]) + "\n      whiteout: " + clip(b[j]));
            ++i;
            ++j;
        }
    }
    while (i < a.size()) {
        addLine("original only: " + clip(a[i]));
        ++i;
    }
    while (j < b.size()) {
        addLine("whiteout only: " + clip(b[j]));
        ++j;
    }
}

struct CompareResult {
    bool loadedOrig = false, loadedWhite = false;
    bool haveStart = false, haveEnd = false;
    SnapshotDiff snapshots;
    SnapshotDiff events;
    std::vector<std::string> notes;
    int origEventCount = 0, whiteEventCount = 0;
    int badLines = 0;
    std::vector<std::string> origErrors, whiteErrors;

    bool identical() const {
        return loadedOrig && loadedWhite && haveStart && haveEnd && badLines == 0 &&
               snapshots.total == 0 && events.total == 0 && origErrors.empty() &&
               whiteErrors.empty();
    }
};

static bool compareTraceFiles(const fs::path &origPath, const fs::path &whitePath,
                              CompareResult &res, std::string &ioError) {
    TraceData orig, white;
    std::string err;
    if (!loadTrace(origPath, orig, err)) {
        ioError = err;
        return false;
    }
    res.loadedOrig = true;
    if (!loadTrace(whitePath, white, err)) {
        ioError = err;
        return false;
    }
    res.loadedWhite = true;
    res.origErrors = orig.errors;
    res.whiteErrors = white.errors;
    res.badLines = orig.badLines + white.badLines;
    if (orig.badLines) res.notes.push_back("original trace had " + std::to_string(orig.badLines) + " unreadable line(s)");
    if (white.badLines) res.notes.push_back("whiteout trace had " + std::to_string(white.badLines) + " unreadable line(s)");
    compareSnapshots(orig, white, res.snapshots, res.notes, res.haveStart, res.haveEnd);

    std::vector<std::string> oa, wa;
    for (const J &v : orig.events) {
        std::string k = traceKey(v);
        if (!k.empty()) oa.push_back(k);
    }
    for (const J &v : white.events) {
        std::string k = traceKey(v);
        if (!k.empty()) wa.push_back(k);
    }
    res.origEventCount = static_cast<int>(oa.size());
    res.whiteEventCount = static_cast<int>(wa.size());
    compareEventSequences(oa, wa, res.events);
    return true;
}

static void writeCompareReport(std::ostream &out, const CompareResult &res, const std::string &indent,
                               bool verbose = true) {
    if (res.snapshots.total == 0 && res.events.total == 0 && res.badLines == 0 &&
        res.origErrors.empty() && res.whiteErrors.empty()) {
        if (!res.haveStart || !res.haveEnd) {
            out << indent << "no differences in the data present, but a required snapshot is missing\n";
        } else {
            out << indent << "no differences found\n";
        }
    } else if (res.snapshots.total == 0 && res.events.total == 0 && res.badLines > 0) {
        out << indent << "trace contains unreadable JSON lines; result cannot be trusted\n";
    }
    for (const std::string &n : res.notes) out << indent << "note: " << n << "\n";
    for (const std::string &e : res.origErrors)
        out << indent << "original trace error: " << clip(e, 500) << "\n";
    for (const std::string &e : res.whiteErrors)
        out << indent << "whiteout trace error: " << clip(e, 500) << "\n";
    if (res.snapshots.total > 0) {
        out << indent << "snapshot differences: " << res.snapshots.total << "\n";
        for (const std::string &l : res.snapshots.lines)
            out << indent << "  " << l << "\n";
        if (res.snapshots.total > static_cast<int>(res.snapshots.lines.size()))
            out << indent << "  ... and " << (res.snapshots.total - res.snapshots.lines.size())
                << " more snapshot difference(s)\n";
    }
    if (res.events.total > 0) {
        out << indent << "event trace differences: " << res.events.total << " (original "
            << res.origEventCount << " events, whiteout " << res.whiteEventCount << " events)\n";
        if (verbose) {
            for (const std::string &l : res.events.lines)
                out << indent << "  " << l << "\n";
            if (res.events.total > static_cast<int>(res.events.lines.size()))
                out << indent << "  ... and " << (res.events.total - res.events.lines.size())
                    << " more event difference(s)\n";
        }
    }
}

// ---------------------------------------------------------------------------
// Whiteout-side capture
// ---------------------------------------------------------------------------
static std::string whiteoutPlayerJson(const game::Game &g) {
    std::string out = "{";
    bool first = true;
    auto key = [&](const char *k) {
        if (!first) out += ',';
        first = false;
        out += jsonQuote(k);
        out += ':';
    };
    key("x"); out += std::to_string(g.playerX);
    key("y"); out += std::to_string(g.playerY);
    key("dir"); out += std::to_string(g.playerDir);
    key("real_x"); out += std::to_string(g.playerMv.realX);
    key("real_y"); out += std::to_string(g.playerMv.realY);
    key("pattern"); out += std::to_string(g.playerMv.pattern);
    key("move_speed"); out += std::to_string(g.playerMv.moveSpeed);
    key("move_frequency"); out += std::to_string(g.playerMv.moveFrequency);
    key("through"); out += g.playerThrough ? "true" : "false";
    key("direction_fix"); out += g.playerMv.directionFix ? "true" : "false";
    std::string sheet;
    int sheetIndex = 0;
    if (g.playerMv.hasGraphic) {
        sheet = g.playerMv.graphicName;
        sheetIndex = g.playerMv.graphicIndex;
    } else if (!g.party.empty()) {
        if (const rpg::Actor *a = g.db.actor(g.party[0])) {
            sheet = a->characterName;
            sheetIndex = a->characterIndex;
        }
    }
    key("character_name"); out += jsonQuote(sheet);
    key("character_index"); out += std::to_string(sheetIndex);
    key("transparent"); out += g.playerMv.transparent ? "true" : "false";
    key("opacity"); out += std::to_string(g.playerMv.opacity);
    key("priority_type"); out += "1";
    key("tile_id"); out += "0";
    out += '}';
    return out;
}

static std::string whiteoutEventJson(const game::RuntimeEvent &ev) {
    std::string out = "{";
    bool first = true;
    auto key = [&](const char *k) {
        if (!first) out += ',';
        first = false;
        out += jsonQuote(k);
        out += ':';
    };
    int id = ev.data ? ev.data->id : 0;
    std::string sheet;
    int sheetIndex = 0;
    if (ev.mv.hasGraphic) {
        sheet = ev.mv.graphicName;
        sheetIndex = ev.mv.graphicIndex;
    } else if (ev.page) {
        sheet = ev.page->characterName;
        sheetIndex = ev.page->characterIndex;
    }
    key("id"); out += std::to_string(id);
    key("x"); out += std::to_string(ev.x);
    key("y"); out += std::to_string(ev.y);
    key("dir"); out += std::to_string(ev.dir);
    key("real_x"); out += std::to_string(ev.mv.realX);
    key("real_y"); out += std::to_string(ev.mv.realY);
    key("pattern"); out += std::to_string(ev.mv.pattern);
    key("move_speed"); out += std::to_string(ev.mv.moveSpeed);
    key("move_frequency"); out += std::to_string(ev.mv.moveFrequency);
    key("move_type"); out += std::to_string(ev.mv.moveType);
    key("page"); out += std::to_string(ev.pageIndex);
    key("trigger"); out += std::to_string(ev.trigger);
    key("locked"); out += ev.locked ? "true" : "false";
    key("erased"); out += ev.erased ? "true" : "false";
    key("through"); out += ev.through ? "true" : "false";
    key("direction_fix"); out += ev.mv.directionFix ? "true" : "false";
    key("priority_type"); out += std::to_string(ev.priorityType);
    key("tile_id"); out += std::to_string(ev.tileId);
    key("character_name"); out += jsonQuote(sheet);
    key("character_index"); out += std::to_string(sheetIndex);
    key("transparent"); out += ev.mv.transparent ? "true" : "false";
    key("opacity"); out += std::to_string(ev.mv.opacity);
    out += '}';
    return out;
}

static int savedVersionId(const fs::path &saveFile, int fallback) {
    try {
        std::vector<VPtr> parts = marshalLoadFileMany(saveFile.string());
        if (parts.size() > 4 && parts[4] && parts[4]->type == Value::OBJECT) {
            for (const auto &iv : parts[4]->ivars) {
                if (iv.first == "@version_id" && iv.second && iv.second->type == Value::INT)
                    return static_cast<int>(iv.second->i);
            }
        }
    } catch (...) {
    }
    return fallback;
}

static void writeWhiteoutSnapshot(game::Game &g, const std::string &phase, int versionId) {
    if (!g.traceOut) return;
    std::string line = "{\"type\":\"snapshot\",\"phase\":" + jsonQuote(phase);
    line += ",\"frame\":" + std::to_string(g.frameCount);
    line += ",\"map\":" + std::to_string(g.mapId);
    std::string mapName = g.map ? g.map->displayName : "";
    if (mapName.empty()) {
        auto it = g.db.mapInfos.find(g.mapId);
        if (it != g.db.mapInfos.end()) mapName = it->second.name;
    }
    line += ",\"map_name\":" + jsonQuote(mapName);
    line += ",\"width\":" + std::to_string(g.map ? g.map->width : 0);
    line += ",\"height\":" + std::to_string(g.map ? g.map->height : 0);
    line += ",\"display_x\":" + std::to_string(g.displayX);
    line += ",\"display_y\":" + std::to_string(g.displayY);
    line += ",\"player\":" + whiteoutPlayerJson(g);
    line += ",\"party\":[";
    for (size_t i = 0; i < g.party.size(); ++i) {
        if (i) line += ',';
        line += std::to_string(g.party[i]);
    }
    line += "]";
    line += ",\"gold\":" + std::to_string(g.gold);
    line += ",\"steps\":" + std::to_string(g.steps);
    line += ",\"save_count\":" + std::to_string(g.saveCount);
    line += ",\"version_id\":" + std::to_string(versionId);
    line += ",\"switches\":[";
    bool first = true;
    for (size_t i = 1; i < g.switches.size(); ++i) {
        if (!g.switches[i]) continue;
        if (!first) line += ',';
        first = false;
        line += std::to_string(i);
    }
    line += "]";
    line += ",\"variables\":[";
    first = true;
    for (size_t i = 1; i < g.variables.size(); ++i) {
        if (g.variables[i] == 0) continue;
        if (!first) line += ',';
        first = false;
        line += "[" + std::to_string(i) + "," + std::to_string(g.variables[i]) + "]";
    }
    line += "]";
    line += ",\"self_switches\":[";
    first = true;
    for (const auto &kv : g.selfSwitches) {
        if (!kv.second) continue;
        if (!first) line += ',';
        first = false;
        line += jsonQuote(kv.first);
    }
    line += "]";
    line += ",\"bgm\":{\"name\":" + jsonQuote(g.currentBgm) +
            ",\"volume\":" + std::to_string(g.bgmVolume) +
            ",\"pitch\":" + std::to_string(g.bgmPitch) + "}";
    line += ",\"bgs\":{\"name\":" + jsonQuote(g.currentBgs) +
            ",\"volume\":" + std::to_string(g.bgsVolume) +
            ",\"pitch\":" + std::to_string(g.bgsPitch) + "}";
    const game::Interpreter &ip = g.mapInterp;
    line += ",\"interp\":{\"running\":";
    line += ip.running ? "true" : "false";
    line += ",\"map_id\":" + std::to_string(ip.mapId);
    line += ",\"event_id\":" + std::to_string(ip.eventId);
    line += ",\"original_event_id\":" + std::to_string(ip.originalEventId);
    line += ",\"index\":" + std::to_string(ip.index);
    line += ",\"wait_count\":" + std::to_string(ip.waitCount);
    line += ",\"list_size\":" + std::to_string(ip.list.size());
    line += ",\"depth\":" + std::to_string(ip.depth);
    line += ",\"message_waiting\":";
    line += ip.messageWaiting ? "true" : "false";
    line += ",\"branch\":[";
    first = true;
    for (const auto &kv : ip.branch) {
        if (!first) line += ',';
        first = false;
        line += "[" + std::to_string(kv.first) + "," + std::to_string(kv.second) + "]";
    }
    line += "]}";
    std::vector<const game::RuntimeEvent *> sorted;
    for (const game::RuntimeEvent &ev : g.events) sorted.push_back(&ev);
    std::stable_sort(sorted.begin(), sorted.end(), [](const game::RuntimeEvent *a, const game::RuntimeEvent *b) {
        return (a->data ? a->data->id : 0) < (b->data ? b->data->id : 0);
    });
    line += ",\"events\":[";
    first = true;
    for (const game::RuntimeEvent *ev : sorted) {
        if (!first) line += ',';
        first = false;
        line += whiteoutEventJson(*ev);
    }
    line += "]}";
    *g.traceOut << line << "\n";
    g.traceOut->flush();
}

static bool captureWhiteout(const fs::path &gameDir, const std::string &mode,
                            const fs::path &saveFile, int frames, const fs::path &outPath,
                            TempDir &work, std::string &error) {
    fs::path dataDir = gameDir;
    if (!isRegular(dataDir / "System.rvdata")) {
        if (isRegular(gameDir / "Data" / "System.rvdata")) dataDir = gameDir / "Data";
        else {
            error = "System.rvdata not found in " + gameDir.string();
            return false;
        }
    }
    fs::path saveDir = work.path / "whiteout_saves";
    std::error_code ec;
    fs::remove_all(saveDir, ec);
    fs::create_directories(saveDir, ec);
    if (ec) {
        error = "cannot create temporary save folder";
        return false;
    }
    if (mode == "load") {
        if (!copyFileSimple(saveFile, saveDir / "Save1.rvdata", error)) return false;
    }
    if (!outPath.parent_path().empty()) fs::create_directories(outPath.parent_path(), ec);

    game::Game g;
    g.saveDir = saveDir.string();
    g.assetDir = gameDir.string();
    g.quiet = true;
    g.interactive = false;
    g.randomSeed = 12345;
    g.defaultChoice = 0;
    // Parity compares text and event state with the original game, which has
    // no Whiteout translation option. Always trace the source game text.
    g.useTranslations = false;
    if (!g.load(dataDir.string(), error)) return false;
    if (!g.beginTrace(outPath.string(), error)) return false;
    // Every scenario starts from the same PRNG state, so slot order does not
    // change the result of saves that use random values or random movement.
    game::seedRubyRandom(g.randomSeed);
    int versionId = mode == "new" ? 0 : savedVersionId(saveFile, g.db.system.versionId);
    if (mode == "new") {
        g.newGame();
        writeWhiteoutSnapshot(g, "start", versionId);
    } else {
        if (!g.loadRvdataSave(0, true, nullptr, error)) return false;
        writeWhiteoutSnapshot(g, "load", versionId);
    }
    for (int f = 0; f < frames && !g.quit; ++f) {
        g.update();
        if (g.pendingScene != game::Game::SceneRequest::None)
            g.pendingScene = game::Game::SceneRequest::None;
    }
    writeWhiteoutSnapshot(g, "end", versionId);
    g.traceOut->flush();
    return true;
}

// ---------------------------------------------------------------------------
// Original-game run
// ---------------------------------------------------------------------------
struct RunResult {
    bool launched = false;
    bool timedOut = false;
    int exitCode = 0;
    std::string message;
};

static RunResult runGameProcess(const fs::path &exe, const fs::path &cwd, int timeoutSeconds) {
    RunResult res;
#ifdef _WIN32
    std::wstring cmdline = L"\"" + exe.wstring() + L"\"";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> buf(cmdline.begin(), cmdline.end());
    buf.push_back(0);
    std::wstring cwdW = cwd.wstring();
    if (!CreateProcessW(exe.wstring().c_str(), buf.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, cwdW.c_str(), &si, &pi)) {
        res.message = "cannot start original Game.exe (Win32 error " + std::to_string(GetLastError()) + ")";
        return res;
    }
    res.launched = true;
    DWORD waitMs = static_cast<DWORD>(std::max(1, timeoutSeconds) * 1000);
    DWORD waited = WaitForSingleObject(pi.hProcess, waitMs);
    if (waited == WAIT_TIMEOUT) {
        res.timedOut = true;
        TerminateProcess(pi.hProcess, 124);
        WaitForSingleObject(pi.hProcess, 5000);
        res.message = "timed out after " + std::to_string(timeoutSeconds) + " seconds";
    } else if (waited == WAIT_FAILED) {
        res.message = "wait failed";
    } else {
        DWORD code = 0;
        GetExitCodeProcess(pi.hProcess, &code);
        res.exitCode = static_cast<int>(code);
        if (code != 0) res.message = "exit code " + std::to_string(code);
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
#else
    (void)exe;
    (void)cwd;
    (void)timeoutSeconds;
    res.message = "the original Game.exe is a Windows program; run parity.exe on Windows "
                  "(or use --whiteout-only here)";
#endif
    return res;
}

static bool runOriginalScenario(const fs::path &harnessDir, const std::string &mode,
                                const fs::path &saveFile, int frames, int timeoutSeconds,
                                const fs::path &traceOut, const fs::path &logOut,
                                RunResult &result, std::string &error) {
    std::error_code ec;
    fs::path traceDir = harnessDir / "whiteout_trace";
    fs::path savesDir = harnessDir / "Saves";
    fs::remove_all(savesDir, ec);
    fs::create_directories(savesDir, ec);
    fs::create_directories(traceDir, ec);
    if (ec) {
        error = "cannot prepare harness folders";
        return false;
    }
    fs::remove(traceDir / "original_trace.jsonl", ec);
    if (mode == "load") {
        if (!copyFileSimple(saveFile, savesDir / "Save1.rvdata", error)) return false;
    }
    std::string request = "mode=" + mode + "\nframes=" + std::to_string(frames) + "\n";
    if (!writeBytes(traceDir / "request.txt", request.data(), request.size(), error)) return false;

    fs::path exe = findGameExe(harnessDir);
    if (exe.empty()) {
        error = "Game.exe not found in the harness copy";
        return false;
    }
    RunResult rr = runGameProcess(exe, harnessDir, timeoutSeconds);
    result = rr;
    std::ostringstream log;
    log << "original: " << exe.string() << "\n";
    log << "mode: " << mode << " frames: " << frames << "\n";
    log << "launched: " << (rr.launched ? "yes" : "no") << "\n";
    log << "timed_out: " << (rr.timedOut ? "yes" : "no") << "\n";
    log << "exit_code: " << rr.exitCode << "\n";
    if (!rr.message.empty()) log << "message: " << rr.message << "\n";
    fs::path produced = traceDir / "original_trace.jsonl";
    if (isRegular(produced)) {
        std::vector<uint8_t> data;
        std::string readError;
        if (readBytes(produced, data, readError)) {
            if (!traceOut.parent_path().empty()) fs::create_directories(traceOut.parent_path(), ec);
            fs::copy_file(produced, traceOut, fs::copy_options::overwrite_existing, ec);
            log << "trace_bytes: " << data.size() << "\n";
        }
    } else {
        log << "trace_bytes: 0 (no trace file was written)\n";
    }
    if (!writeBytes(logOut, log.str().data(), log.str().size(), error)) return false;
    if (!rr.launched) {
        error = rr.message;
        return false;
    }
    if (rr.timedOut) {
        error = "timed out after " + std::to_string(timeoutSeconds) +
                " seconds (use a larger --timeout; a partial trace may be in traces/)";
        return false;
    }
    if (!isRegular(traceOut)) {
        error = "original game wrote no trace (it may have failed before the title screen)";
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// CLI commands
// ---------------------------------------------------------------------------
static void usage(const char *prog) {
    std::printf(
        "usage: %s <command> [options]\n"
        "\n"
        "  %s run <game-dir> --out DIR [options]\n"
        "      Run the original game (native Windows) and Whiteout on your saves and\n"
        "      compare them. Writes report.txt, traces/ and logs/ into DIR.\n"
        "      The game copy and saves are never changed. Graphics/ and Audio/ are\n"
        "      linked, not copied, into a temporary trace harness.\n"
        "      --saves DIR        save folder (default: <game-dir>/Saves)\n"
        "      --slots 1,2,10     only these SaveN.rvdata slots (default: all)\n"
        "      --frames N         map updates after load (default: 60)\n"
        "      --new-game         also compare a new game from the title screen\n"
        "      --timeout SEC      seconds to wait for each original launch (default: 30)\n"
        "      --whiteout-only    only write Whiteout traces (no original Game.exe)\n"
        "      --keep-harness     keep the temporary harness folder and print its path\n"
        "\n"
        "  %s prepare <game-dir> <harness-dir>\n"
        "      Only build the trace harness copy (for checking or manual runs).\n"
        "\n"
        "  %s whiteout <game-dir> --out FILE (--save FILE | --new-game)\n"
        "      [--frames N]\n"
        "      Only run Whiteout on one save (or a new game) and write its trace.\n"
        "\n"
        "  %s compare <original.jsonl> <whiteout.jsonl> [--out FILE]\n"
        "      Compare two trace files and print a report.\n"
        "\n"
        "  %s --help\n"
        "\n"
        "Outputs contain only text state and traces, not game data, graphics or audio.\n",
        prog, prog, prog, prog, prog, prog);
}

static bool parseFramesArg(const char *arg, int &frames, std::string &error) {
    char *end = nullptr;
    long v = std::strtol(arg, &end, 10);
    if (!end || *end != 0 || v < 0 || v > 100000) {
        error = "invalid --frames value";
        return false;
    }
    frames = static_cast<int>(v);
    return true;
}

static std::vector<int> parseSlots(const std::string &text, std::string &error) {
    std::vector<int> slots;
    size_t p = 0;
    while (p <= text.size()) {
        size_t q = text.find(',', p);
        if (q == std::string::npos) q = text.size();
        std::string part = trimText(text.substr(p, q - p));
        if (!part.empty()) {
            char *end = nullptr;
            long v = std::strtol(part.c_str(), &end, 10);
            if (!end || *end != 0 || v < 1 || v > 200) {
                error = "invalid slot number: " + part;
                return {};
            }
            slots.push_back(static_cast<int>(v));
        }
        if (q == text.size()) break;
        p = q + 1;
    }
    return slots;
}

static int cmdPrepare(const std::vector<std::string> &args) {
    if (args.size() != 2) {
        std::fprintf(stderr, "usage: parity prepare <game-dir> <harness-dir>\n");
        return 2;
    }
    std::string error;
    if (!prepareHarness(args[0], args[1], error)) {
        std::fprintf(stderr, "parity: %s\n", error.c_str());
        return 1;
    }
    std::printf("trace harness ready: %s\n", args[1].c_str());
    std::printf("The original game copy was not changed.\n");
    return 0;
}

static int cmdWhiteout(const std::vector<std::string> &args) {
    if (args.empty()) {
        std::fprintf(stderr, "usage: parity whiteout <game-dir> --out FILE (--save FILE | --new-game) [--frames N]\n");
        return 2;
    }
    fs::path gameDir = args[0];
    fs::path saveFile, outPath;
    std::string mode, error;
    int frames = 60;
    for (size_t i = 1; i < args.size(); ++i) {
        const std::string &a = args[i];
        auto next = [&]() -> std::string {
            if (i + 1 >= args.size()) return "";
            return args[++i];
        };
        if (a == "--save") {
            saveFile = next();
            mode = "load";
        } else if (a == "--new-game") {
            mode = "new";
        } else if (a == "--out") {
            outPath = next();
        } else if (a == "--frames") {
            if (!parseFramesArg(next().c_str(), frames, error)) {
                std::fprintf(stderr, "parity: %s\n", error.c_str());
                return 2;
            }
        } else {
            std::fprintf(stderr, "parity: unknown whiteout option %s\n", a.c_str());
            return 2;
        }
    }
    if (outPath.empty()) {
        std::fprintf(stderr, "parity: --out FILE is required\n");
        return 2;
    }
    if (mode.empty()) {
        std::fprintf(stderr, "parity: give --save FILE or --new-game\n");
        return 2;
    }
    if (mode == "load" && !isRegular(saveFile)) {
        std::fprintf(stderr, "parity: save file not found: %s\n", saveFile.string().c_str());
        return 1;
    }
    TempDir work;
    if (!makeTempDir("whiteout", work, false, error)) {
        std::fprintf(stderr, "parity: %s\n", error.c_str());
        return 1;
    }
    if (!captureWhiteout(gameDir, mode, saveFile, frames, outPath, work, error)) {
        std::fprintf(stderr, "parity: %s\n", error.c_str());
        return 1;
    }
    std::printf("wrote %s (%d map update%s)\n", outPath.string().c_str(), frames, frames == 1 ? "" : "s");
    return 0;
}

static int cmdCompare(const std::vector<std::string> &args) {
    if (args.size() < 2) {
        std::fprintf(stderr, "usage: parity compare <original.jsonl> <whiteout.jsonl> [--out FILE]\n");
        return 2;
    }
    fs::path orig = args[0], white = args[1], outFile;
    for (size_t i = 2; i < args.size(); ++i) {
        if (args[i] == "--out" && i + 1 < args.size()) outFile = args[++i];
        else {
            std::fprintf(stderr, "parity: unknown compare option %s\n", args[i].c_str());
            return 2;
        }
    }
    CompareResult res;
    std::string error;
    if (!compareTraceFiles(orig, white, res, error)) {
        std::fprintf(stderr, "parity: %s\n", error.c_str());
        return 2;
    }
    std::ostringstream text;
    text << "original: " << orig.string() << "\n";
    text << "whiteout: " << white.string() << "\n";
    text << "original events: " << res.origEventCount << ", whiteout events: " << res.whiteEventCount << "\n";
    text << "start snapshot: " << (res.haveStart ? "yes" : "no")
         << ", end snapshot: " << (res.haveEnd ? "yes" : "no") << "\n";
    writeCompareReport(text, res, "");
    if (!outFile.empty()) {
        if (!writeBytes(outFile, text.str().data(), text.str().size(), error)) {
            std::fprintf(stderr, "parity: %s\n", error.c_str());
            return 2;
        }
        std::printf("wrote %s\n", outFile.string().c_str());
    } else {
        std::fputs(text.str().c_str(), stdout);
    }
    return res.identical() ? 0 : 1;
}

static int cmdRun(const std::vector<std::string> &args) {
    if (args.empty()) {
        std::fprintf(stderr, "usage: parity run <game-dir> --out DIR [options]\n");
        return 2;
    }
    fs::path gameDir = args[0];
    fs::path outDir, savesDir;
    std::string slotsText, error;
    int frames = 60;
    int timeoutSeconds = 30;
    bool newGame = false, whiteoutOnly = false, keepHarness = false;
    for (size_t i = 1; i < args.size(); ++i) {
        const std::string &a = args[i];
        auto next = [&]() -> std::string {
            if (i + 1 >= args.size()) return "";
            return args[++i];
        };
        auto missing = [&](const std::string &opt) {
            if (i + 1 < args.size()) return false;
            std::fprintf(stderr, "parity: missing value for %s\n", opt.c_str());
            return true;
        };
        if (a == "--out") {
            if (missing(a)) return 2;
            outDir = next();
        } else if (a == "--saves") {
            if (missing(a)) return 2;
            savesDir = next();
        } else if (a == "--slots") {
            if (missing(a)) return 2;
            slotsText = next();
        } else if (a == "--frames") {
            if (missing(a)) return 2;
            if (!parseFramesArg(next().c_str(), frames, error)) {
                std::fprintf(stderr, "parity: %s\n", error.c_str());
                return 2;
            }
        } else if (a == "--timeout") {
            if (missing(a)) return 2;
            char *end = nullptr;
            long v = std::strtol(next().c_str(), &end, 10);
            if (!end || *end != 0 || v < 1 || v > 3600) {
                std::fprintf(stderr, "parity: invalid --timeout value\n");
                return 2;
            }
            timeoutSeconds = static_cast<int>(v);
        } else if (a == "--new-game") newGame = true;
        else if (a == "--whiteout-only") whiteoutOnly = true;
        else if (a == "--keep-harness") keepHarness = true;
        else {
            std::fprintf(stderr, "parity: unknown run option %s\n", a.c_str());
            return 2;
        }
    }
    if (frames < 1) frames = 1;
    if (outDir.empty()) outDir = fs::current_path() / "parity_report";
    if (!isDirectory(gameDir)) {
        std::fprintf(stderr, "parity: game folder not found: %s\n", gameDir.string().c_str());
        return 1;
    }
    if (savesDir.empty()) savesDir = gameDir / "Saves";
    std::error_code ec;
    if (fs::exists(outDir, ec)) {
        bool empty = isDirectory(outDir) && fs::is_empty(outDir, ec);
        if (!empty) {
            std::fprintf(stderr, "parity: output folder already exists and is not empty: %s\n",
                         outDir.string().c_str());
            std::fprintf(stderr, "Choose a new --out folder or remove the old one first.\n");
            return 1;
        }
    }
    std::vector<int> wantedSlots;
    if (!slotsText.empty()) {
        wantedSlots = parseSlots(slotsText, error);
        if (!error.empty()) {
            std::fprintf(stderr, "parity: %s\n", error.c_str());
            return 2;
        }
    }
    std::vector<int> slots;
    bool anyRvdata = false;
    for (int n = 1; n <= game::Game::kSaveSlots; ++n) {
        fs::path p = savesDir / ("Save" + std::to_string(n) + ".rvdata");
        if (isRegular(p)) anyRvdata = true;
        else continue;
        if (!wantedSlots.empty() &&
            std::find(wantedSlots.begin(), wantedSlots.end(), n) == wantedSlots.end())
            continue;
        slots.push_back(n);
    }
    if (!wantedSlots.empty()) {
        for (int n : wantedSlots) {
            if (std::find(slots.begin(), slots.end(), n) == slots.end())
                std::fprintf(stderr, "parity: warning: Save%d.rvdata not found in %s\n", n,
                             savesDir.string().c_str());
        }
    }
    if (slots.empty() && !newGame) {
        std::fprintf(stderr, "parity: no SaveN.rvdata files found in %s\n", savesDir.string().c_str());
        if (!anyRvdata)
            std::fprintf(stderr, "The original game reads .rvdata saves; point --saves at the "
                                 "folder with your original saves.\n");
        std::fprintf(stderr, "Add --new-game to compare a new game without saves.\n");
        return 1;
    }

    TempDir harness;
    if (!whiteoutOnly) {
        if (!makeTempDir("harness", harness, keepHarness, error)) {
            std::fprintf(stderr, "parity: %s\n", error.c_str());
            return 1;
        }
        if (!prepareHarness(gameDir, harness.path, error)) {
            std::fprintf(stderr, "parity: %s\n", error.c_str());
            return 1;
        }
    }

    fs::create_directories(outDir / "traces", ec);
    fs::create_directories(outDir / "logs", ec);
    if (ec) {
        std::fprintf(stderr, "parity: cannot create output folder: %s\n", ec.message().c_str());
        return 1;
    }

    struct Scenario {
        std::string id;
        std::string mode;
        fs::path save;
        int slot = 0;
    };
    std::vector<Scenario> scenarios;
    for (int n : slots) {
        Scenario s;
        s.id = "Save" + std::to_string(n);
        s.mode = "load";
        s.save = savesDir / ("Save" + std::to_string(n) + ".rvdata");
        s.slot = n;
        scenarios.push_back(s);
    }
    if (newGame) scenarios.push_back({"NewGame", "new", {}, 0});

    struct Row {
        std::string id, status;
        int slot = 0;
        std::string mapInfo;
        CompareResult cmp;
        std::string origNote, whiteNote, logPath;
    };
    std::vector<Row> rows;
    int okCount = 0, diffCount = 0, origFail = 0, whiteFail = 0, onlyCount = 0;

    for (size_t idx = 0; idx < scenarios.size(); ++idx) {
        const Scenario &sc = scenarios[idx];
        std::printf("[%zu/%zu] %s ... ", idx + 1, scenarios.size(), sc.id.c_str());
        std::fflush(stdout);
        Row row;
        row.id = sc.id;
        row.slot = sc.slot;
        row.logPath = "logs/" + sc.id + ".log";
        fs::path origTrace = outDir / "traces" / (sc.id + ".original.jsonl");
        fs::path whiteTrace = outDir / "traces" / (sc.id + ".whiteout.jsonl");
        fs::path logPath = outDir / "logs" / (sc.id + ".log");

        TempDir whiteWork;
        std::string whiteError;
        bool whiteOk = makeTempDir("white_work", whiteWork, false, whiteError) &&
                       captureWhiteout(gameDir, sc.mode, sc.save, frames, whiteTrace, whiteWork, whiteError);
        if (!whiteOk) row.whiteNote = whiteError;

        RunResult rr;
        std::string origError;
        bool origOk = false;
        if (!whiteoutOnly) {
            origOk = runOriginalScenario(harness.path, sc.mode, sc.save, frames, timeoutSeconds,
                                         origTrace, logPath, rr, origError);
            if (!origOk) {
                row.origNote = origError;
                if (rr.timedOut) row.origNote = "timeout: " + origError;
            }
        }
        if (whiteOk) {
            TraceData td;
            std::string ignored;
            if (loadTrace(whiteTrace, td, ignored)) {
                for (const char *ph : {"load", "start", "end"}) {
                    auto sit = td.snapshots.find(ph);
                    if (sit != td.snapshots.end()) {
                        row.mapInfo = "map " + std::to_string(jInt(sit->second.get("map"))) +
                                      " frame " + std::to_string(jInt(sit->second.get("frame")));
                        break;
                    }
                }
            }
        }
        if (whiteoutOnly) {
            if (whiteOk) {
                row.status = "WHITEOUT ONLY";
                ++onlyCount;
            } else {
                row.status = "WHITEOUT ERROR";
                ++whiteFail;
            }
        } else if (whiteOk && origOk) {
            CompareResult cmp;
            std::string cmpError;
            if (!compareTraceFiles(origTrace, whiteTrace, cmp, cmpError)) {
                row.status = "COMPARE ERROR";
                row.whiteNote = cmpError;
                ++diffCount;
            } else {
                row.cmp = cmp;
                if (cmp.identical()) {
                    row.status = "OK";
                    ++okCount;
                } else {
                    row.status = "DIFF";
                    ++diffCount;
                }
            }
        } else if (!whiteOk) {
            row.status = "WHITEOUT ERROR";
            ++whiteFail;
        } else {
            row.status = rr.timedOut ? "ORIGINAL TIMEOUT" : "ORIGINAL ERROR";
            ++origFail;
        }
        std::printf("%s\n", row.status.c_str());
        std::fflush(stdout);
        rows.push_back(std::move(row));
    }

    std::ostringstream report;
    report << "Whiteout parity report\n";
    report << "======================\n";
    report << "game folder: " << absolutePath(gameDir).string() << "\n";
    report << "saves folder: " << absolutePath(savesDir).string() << "\n";
    report << "frames per run: " << frames << "\n";
    report << "mode: " << (whiteoutOnly ? "whiteout-only (original not run)" : "original + whiteout") << "\n";
    if (whiteoutOnly) {
        report << "results: " << onlyCount << " whiteout trace(s) written, "
               << whiteFail << " whiteout failed\n";
    } else {
        report << "results: " << okCount << " match, " << diffCount << " differ, "
               << origFail << " original failed, " << whiteFail << " whiteout failed\n";
    }
    report << "Legend: OK = no snapshot or trace differences; DIFF = differences below.\n";
    report << "Each trace file has the full state snapshots and event sequence. Frame numbers\n";
    report << "in snapshots are timing notes, not compared (the original's title, fade and\n";
    report << "transition ticks differ from the headless run).\n";
    report << "Random values use Ruby's random generator with the same fixed seed on both\n";
    report << "sides. Transfer Player uses the original fade-out (30 frames), wait (15) and\n";
    report << "fade-in (30) in Whiteout, while the original finishes the whole transfer\n";
    report << "inside one outer map update; frame numbers after a transfer can differ, so\n";
    report << "compare state after the transfer. The game copy and its saves were not changed.\n\n";
    for (const Row &row : rows) {
        report << "[" << row.status << "] " << row.id;
        if (!row.mapInfo.empty()) report << " (" << row.mapInfo << ")";
        report << "\n";
        if (row.status == "ORIGINAL ERROR" || row.status == "ORIGINAL TIMEOUT") {
            report << "  " << row.origNote << "\n";
            report << "  log: " << row.logPath << "\n";
        } else if (row.status == "WHITEOUT ERROR" || row.status == "COMPARE ERROR") {
            report << "  " << row.whiteNote << "\n";
        } else if (row.status == "WHITEOUT ONLY") {
            report << "  trace: traces/" << row.id << ".whiteout.jsonl\n";
        } else {
            writeCompareReport(report, row.cmp, "  ", true);
            report << "  traces: traces/" << row.id << ".original.jsonl, traces/" << row.id << ".whiteout.jsonl\n";
            if (!row.logPath.empty()) report << "  log: " << row.logPath << "\n";
        }
        report << "\n";
    }
    if (whiteoutOnly) {
        report << "Note: original side was skipped (--whiteout-only); these are Whiteout traces only.\n";
    }
    if (keepHarness && !whiteoutOnly)
        report << "Temporary harness kept at: " << harness.path.string() << "\n";
    fs::path reportPath = outDir / "report.txt";
    if (!writeBytes(reportPath, report.str().data(), report.str().size(), error)) {
        std::fprintf(stderr, "parity: %s\n", error.c_str());
        return 1;
    }
    std::printf("report: %s\n", reportPath.string().c_str());
    if (whiteoutOnly) {
        std::printf("results: %d whiteout trace(s) written, %d whiteout failed\n",
                    onlyCount, whiteFail);
    } else {
        std::printf("results: %d match, %d differ, %d original failed, %d whiteout failed\n",
                    okCount, diffCount, origFail, whiteFail);
    }
    if (keepHarness && !whiteoutOnly)
        std::printf("harness kept at: %s\n", harness.path.string().c_str());
    if (origFail > 0 || whiteFail > 0) return 1;
    if (whiteoutOnly) return 0;
    return diffCount > 0 ? 1 : 0;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        usage(argv[0]);
        return 2;
    }
    std::string cmd = argv[1];
    std::vector<std::string> args;
    for (int i = 2; i < argc; ++i) args.emplace_back(argv[i]);
    if (cmd == "--help" || cmd == "-h" || cmd == "help") {
        usage(argv[0]);
        return 0;
    }
    if (cmd == "prepare") return cmdPrepare(args);
    if (cmd == "whiteout") return cmdWhiteout(args);
    if (cmd == "compare") return cmdCompare(args);
    if (cmd == "run") return cmdRun(args);
    std::fprintf(stderr, "parity: unknown command %s\n", cmd.c_str());
    usage(argv[0]);
    return 2;
}
