#include "check.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <exception>
#include <map>
#include <string>
#include <sys/stat.h>
#include <vector>

#include "game/game.h"

namespace tools {
namespace {

bool endsWith(const std::string &s, const char *suffix) {
    size_t n = std::strlen(suffix);
    return s.size() >= n && s.compare(s.size() - n, n, suffix) == 0;
}

} // namespace

bool checkData(game::Game &g, const std::string &dir, std::string &error) {
    std::vector<std::string> failures;
    auto fail = [&](const std::string &what) {
        if (failures.size() < 20) failures.push_back(what);
        else if (failures.size() == 20) failures.push_back("(more failures not shown)");
    };

    // --- every .rvdata file decodes ---------------------------------------
    std::vector<std::string> files;
    DIR *d = opendir(dir.c_str());
    if (!d) {
        error = "cannot open data folder " + dir;
        return false;
    }
    while (dirent *e = readdir(d)) {
        std::string name = e->d_name;
        if (endsWith(name, ".rvdata")) files.push_back(name);
    }
    closedir(d);
    std::sort(files.begin(), files.end());

    long long totalBytes = 0;
    int decoded = 0;
    for (const std::string &name : files) {
        std::string path = dir + "/" + name;
        struct stat st;
        if (::stat(path.c_str(), &st) == 0) totalBytes += st.st_size;
        try {
            marshalLoadFile(path);
            ++decoded;
        } catch (const std::exception &e) {
            fail(name + ": " + e.what());
        }
    }
    std::printf("  files: %d/%zu decode (%.1f MB)\n", decoded, files.size(),
                static_cast<double>(totalBytes) / (1024.0 * 1024.0));
    if (decoded != static_cast<int>(files.size())) fail("some data files do not decode");

    // --- every map in MapInfos loads --------------------------------------
    int mapsLoaded = 0, events = 0, pages = 0;
    long long commands = 0;
    std::map<int, long long> codeCount;
    for (const auto &kv : g.db.mapInfos) {
        int id = kv.first;
        const rpg::MapData *m = g.db.map(id);
        if (!m) {
            fail("map " + std::to_string(id) + " does not load");
            g.db.releaseMapsExcept(0);
            continue;
        }
        ++mapsLoaded;
        if (m->id != id) fail("map " + std::to_string(id) + " has id " + std::to_string(m->id));
        if (m->width <= 0 || m->height <= 0) {
            fail("map " + std::to_string(id) + " has no size");
            g.db.releaseMapsExcept(0);
            continue;
        }
        if (m->data.dim != 3 || m->data.xsize != m->width || m->data.ysize != m->height ||
            m->data.zsize < 1 ||
            static_cast<long long>(m->data.data.size()) !=
                1LL * m->width * m->height * m->data.zsize)
            fail("map " + std::to_string(id) + " has a bad tile table");
        for (const auto &ev : m->events) {
            ++events;
            for (size_t p = 0; p < ev.second.pages.size(); ++p) {
                const rpg::EventPage &page = ev.second.pages[p];
                ++pages;
                commands += static_cast<long long>(page.list.size());
                for (const rpg::EventCommand &c : page.list) ++codeCount[c.code];
                // VX command lists always end with End (code 0).
                if (!page.list.empty() && page.list.back().code != 0)
                    fail("map " + std::to_string(id) + " event " + std::to_string(ev.first) +
                         " page " + std::to_string(p + 1) + " has no End command");
            }
        }
        g.db.releaseMapsExcept(0);
    }
    std::printf("  maps: %d/%zu load, %d events, %d pages, %lld commands\n", mapsLoaded,
                g.db.mapInfos.size(), events, pages, commands);

    // --- every command code is known --------------------------------------
    int unknown = 0;
    std::string used;
    for (const auto &kv : codeCount) {
        if (!used.empty()) used += ' ';
        used += std::to_string(kv.first);
        if (std::string(game::commandName(kv.first)) == "?") {
            ++unknown;
            fail("unknown command code " + std::to_string(kv.first) + " (" +
                 std::to_string(kv.second) + " uses)");
        }
    }
    std::printf("  codes: %zu used, %d unknown\n", codeCount.size(), unknown);
    std::printf("    %s\n", used.c_str());

    if (!failures.empty()) {
        for (const std::string &f : failures) std::printf("  FAIL %s\n", f.c_str());
        std::printf("check failed: %zu problems\n", failures.size());
        return false;
    }
    std::printf("ok: every data file decodes and every command code is known\n");
    return true;
}

} // namespace tools
