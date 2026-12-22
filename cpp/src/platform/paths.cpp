#include "paths.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <sys/stat.h>
#include <vector>

#include <SDL.h>

namespace platform {
namespace {

bool isDir(const std::string &path) {
    struct stat st;
    return ::stat(path.c_str(), &st) == 0 && (st.st_mode & S_IFDIR);
}

bool isFile(const std::string &path) {
    struct stat st;
    return ::stat(path.c_str(), &st) == 0 && (st.st_mode & S_IFREG);
}

} // namespace

std::string executableDir() {
    char *base = SDL_GetBasePath();
    if (!base) return "";
    std::string dir = base;
    SDL_free(base);
    while (dir.size() > 1 && (dir.back() == '/' || dir.back() == '\\')) dir.pop_back();
    return dir;
}

std::string configDir() {
#if defined(_WIN32)
    const char *appData = std::getenv("APPDATA");
    std::string home = appData ? appData : ".";
    return home + "/ChangedNative";
#else
    const char *xdg = std::getenv("XDG_CONFIG_HOME");
    if (xdg && *xdg) return std::string(xdg) + "/changed";
    const char *home = std::getenv("HOME");
    return std::string(home ? home : ".") + "/.config/changed";
#endif
}

std::string absolutePath(const std::string &path) {
    if (path.empty()) return path;
    char resolved[4096];
#if defined(_WIN32)
    if (_fullpath(resolved, path.c_str(), sizeof resolved)) return resolved;
#else
    if (::realpath(path.c_str(), resolved)) return resolved;
#endif
    return path;
}

bool isGameDataDir(const std::string &dir) {
    return !dir.empty() &&
           (isFile(dir + "/System.rvdata") || isFile(dir + "/Data/System.rvdata"));
}

std::string resolveGameDataDir(const std::string &dir) {
    if (dir.empty()) return "";
    std::string abs = absolutePath(dir);
    if (isFile(abs + "/System.rvdata")) return abs;
    if (isFile(abs + "/Data/System.rvdata")) return absolutePath(abs + "/Data");
    return "";
}

bool hasGraphicsAndAudio(const std::string &dir) {
    return !dir.empty() && isDir(dir + "/Graphics") && isDir(dir + "/Audio");
}

std::string findAssetsDir(const std::string &dataDir, const std::string &explicitDir) {
    if (!explicitDir.empty()) return absolutePath(explicitDir);
    std::vector<std::string> candidates;
    if (!dataDir.empty()) {
        candidates.push_back(dataDir);
        size_t slash = dataDir.find_last_of("/\\");
        std::string base = slash == std::string::npos ? dataDir : dataDir.substr(slash + 1);
        std::string lower = base;
        for (char &ch : lower) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        if (lower == "data" && slash != std::string::npos) candidates.push_back(dataDir.substr(0, slash));
    }
    std::string exe = executableDir();
    if (!exe.empty()) {
        candidates.push_back(exe);
        candidates.push_back(exe + "/..");
    }
    std::vector<std::string> seen;
    for (const std::string &candidate : candidates) {
        std::string abs = absolutePath(candidate);
        if (abs.empty() || std::find(seen.begin(), seen.end(), abs) != seen.end()) continue;
        seen.push_back(abs);
        if (hasGraphicsAndAudio(abs)) return abs;
    }
    return "";
}

std::string findGameData(const std::string &explicitDir,
                         const std::map<std::string, std::string> &config) {
    if (!explicitDir.empty()) return resolveGameDataDir(explicitDir);
    std::vector<std::string> candidates;
    auto it = config.find("data");
    if (it != config.end() && !it->second.empty()) candidates.push_back(it->second);
    if (const char *env = std::getenv("CHANGED_DATA")) {
        if (*env) candidates.push_back(env);
    }
    candidates.push_back(".");
    candidates.push_back("..");
    candidates.push_back("../..");
    std::string exe = executableDir();
    if (!exe.empty()) {
        candidates.push_back(exe);
        candidates.push_back(exe + "/..");
        candidates.push_back(exe + "/../..");
    }
    std::vector<std::string> seen;
    for (const std::string &candidate : candidates) {
        std::string abs = absolutePath(candidate);
        if (std::find(seen.begin(), seen.end(), abs) != seen.end()) continue;
        seen.push_back(abs);
        std::string found = resolveGameDataDir(abs);
        if (!found.empty()) return found;
    }
    return "";
}

} // namespace platform
