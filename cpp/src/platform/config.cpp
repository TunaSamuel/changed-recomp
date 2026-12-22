// Reading and writing the player's settings file.
//
// Settings live outside the game copy. Writes go through a temporary file and
// rename, so a crash cannot leave a half-written config.ini.
#include "paths.h"

#include <cstdio>
#include <filesystem>
#include <string>

#include "platform/atomic_file.h"

namespace platform {
namespace {

std::string trim(const std::string &s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return "";
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

} // namespace

bool readConfig(const std::string &path, std::map<std::string, std::string> &values) {
    std::FILE *f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    char line[4096];
    while (std::fgets(line, sizeof line, f)) {
        std::string text = trim(line);
        if (text.empty() || text[0] == '#' || text[0] == ';') continue;
        size_t eq = text.find('=');
        if (eq == std::string::npos) continue;
        values[trim(text.substr(0, eq))] = trim(text.substr(eq + 1));
    }
    std::fclose(f);
    return true;
}

bool writeConfig(const std::string &path, const std::map<std::string, std::string> &values) {
    std::filesystem::path parent = std::filesystem::path(path).parent_path();
    if (!parent.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(parent, ec);
    }
    std::string data;
    data += "# Changed native port settings\n";
    data += "# data = folder of your own full game copy\n";
    for (const auto &kv : values) {
        if (kv.second.empty()) continue;
        data += kv.first;
        data += '=';
        data += kv.second;
        data += '\n';
    }
    std::string error;
    return writeFileAtomic(path, data, error);
}

} // namespace platform
