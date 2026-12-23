#include "sweep.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "game/game.h"

#if defined(_WIN32)
#include <io.h>
#else
#include <unistd.h>
#endif

namespace tools {
namespace {

bool isTty(FILE *file) {
#if defined(_WIN32)
    return _isatty(_fileno(file)) != 0;
#else
    return isatty(fileno(file)) != 0;
#endif
}

// Checks the graphics and audio the swept pages refer to, once per file, and
// keeps memory low by dropping the decoded copy after each probe. A folder
// that is not in the game copy is skipped: the sweep works on trimmed copies
// too, and `rmvx <game> --assets` reports whole missing folders.
class AssetChecker {
public:
    explicit AssetChecker(game::Game &g) : g_(g) {}

    const std::map<std::string, std::string> &missing() const { return missing_; }

    std::string describe() const {
        auto join = [](const std::set<std::string> &names) {
            std::string out;
            for (const std::string &name : names) {
                if (!out.empty()) out += ", ";
                out += name;
            }
            return out;
        };
        if (checked_.empty()) {
            if (skipped_.empty()) return "skipped (no referenced asset folders)";
            return "skipped (not in the game copy: " + join(skipped_) + ")";
        }
        std::string out = std::to_string(checked_.size()) +
                          (checked_.size() == 1 ? " folder checked" : " folders checked");
        if (!skipped_.empty()) out += "; not in the game copy: " + join(skipped_);
        return out;
    }

    void graphic(const std::string &folder, const std::string &name, const std::string &context) {
        if (name.empty()) return;
        std::string base = "Graphics/" + folder;
        if (!folderExists(base)) {
            skipped_.insert(base);
            return;
        }
        checked_.insert(base);
        std::string key = base + "/" + name;
        if (!seen_.insert(key).second) return;
        asset::AssetEntry entry = g_.assets.probeGraphic(folder, name);
        g_.assets.forgetImage(folder, name);
        if (!entry.okay)
            missing_[entry.display] = context + ": missing " + entry.display + " (" + entry.error + ")";
    }

    void sound(const std::string &folder, const std::string &name, const std::string &context) {
        if (name.empty()) return;
        std::string base = "Audio/" + folder;
        if (!folderExists(base)) {
            skipped_.insert(base);
            return;
        }
        checked_.insert(base);
        std::string key = base + "/" + name;
        if (!seen_.insert(key).second) return;
        asset::AssetEntry entry = g_.assets.probeAudio(folder, name);
        g_.assets.forgetSound(folder, name);
        if (!entry.okay)
            missing_[entry.display] = context + ": missing " + entry.display + " (" + entry.error + ")";
    }

private:
    bool folderExists(const std::string &relative) {
        auto it = present_.find(relative);
        if (it != present_.end()) return it->second;
        std::error_code ec;
        bool present = std::filesystem::is_directory(
            std::filesystem::path(g_.assets.assetDir()) / relative, ec);
        present_[relative] = present;
        return present;
    }

    game::Game &g_;
    std::map<std::string, bool> present_;
    std::set<std::string> checked_, skipped_, seen_;
    std::map<std::string, std::string> missing_;
};

void checkCommandAssets(AssetChecker &assets, const std::vector<rpg::EventCommand> &list,
                        const std::string &context, const rpg::Database &db) {
    for (const rpg::EventCommand &c : list) {
        switch (c.code) {
        case 212: {
            if (const rpg::Animation *a = db.animation(c.i(1))) {
                assets.graphic("Animations", a->animation1Name, context);
                assets.graphic("Animations", a->animation2Name, context);
            }
            break;
        }
        case 231: assets.graphic("Pictures", c.s(1), context); break;
        case 241: assets.sound("BGM", c.audio(0).name, context); break;
        case 245: assets.sound("BGS", c.audio(0).name, context); break;
        case 249: assets.sound("ME", c.audio(0).name, context); break;
        case 250: assets.sound("SE", c.audio(0).name, context); break;
        case 322:
            assets.graphic("Characters", c.s(1), context);
            assets.graphic("Faces", c.s(3), context);
            break;
        default: break;
        }
    }
}

// Returns the first unknown command code in a list, or 0 when all are known.
int firstUnknownCode(const std::vector<rpg::EventCommand> &list) {
    for (const rpg::EventCommand &c : list)
        if (std::strcmp(game::commandName(c.code), "?") == 0) return c.code;
    return 0;
}

void showProgress(bool tty, int mapId, int eventId, int pageNumber, long long done,
                  long long total) {
    if (tty) {
        std::fprintf(stderr, "\r  page %lld/%lld: map %d event %d page %d   ", done, total,
                     mapId, eventId, pageNumber);
        std::fflush(stderr);
    } else {
        std::fprintf(stderr, "sweep: map %d event %d page %d\n", mapId, eventId, pageNumber);
        std::fflush(stderr);
    }
}

} // namespace

bool sweepEvents(game::Game &g, const SweepOptions &options, std::string &error) {
    const int frames = std::max(1, options.frames);
    std::vector<int> mapIds;
    std::vector<std::string> mapFileProblems;
    for (const auto &kv : g.db.mapInfos) {
        if (options.onlyMap >= 0 && kv.first != options.onlyMap) continue;
        std::error_code ec;
        if (!std::filesystem::is_regular_file(g.db.mapFileName(kv.first), ec)) {
            mapFileProblems.push_back("map " + std::to_string(kv.first) +
                                      ": data file not found");
            continue;
        }
        mapIds.push_back(kv.first);
    }
    if (mapIds.empty()) {
        error = options.onlyMap >= 0 ? "map " + std::to_string(options.onlyMap) + " not found"
                                    : "no maps found in MapInfos";
        return false;
    }

    g.quiet = true;
    g.interactive = false;
    g.trace = false;
    g.traceJson = false;
    g.traceOut = nullptr;
    g.choiceQueue.clear();
    g.defaultChoice = 0;
    g.commandCounts.clear();
    g.commandLimitHits = 0;
    g.sweepIsolated = true;

    // All known command codes that the interpreter executes as a list entry.
    // 401 (text line) and 655 (script line) are data lines consumed by their
    // 101/355 parent command and never run on their own.
    std::vector<int> knownCodes;
    for (int code = 0; code <= 999; ++code) {
        if (std::strcmp(game::commandName(code), "?") == 0) continue;
        if (code == 401 || code == 655) continue;
        knownCodes.push_back(code);
    }

    AssetChecker assets(g);
    std::vector<std::string> problems;
    size_t totalProblems = 0;
    auto addProblem = [&](const std::string &what) {
        ++totalProblems;
        if (problems.size() < 20) problems.push_back(what);
        else if (problems.size() == 20) problems.push_back("(more failures not shown)");
    };
    for (const std::string &p : mapFileProblems) addProblem(p);
    std::set<int> usedCodes;

    struct RunResult {
        bool stuck;
        bool stillRunning;
    };
    auto runInterpreter = [&]() {
        const int limitHitsBefore = g.commandLimitHits;
        for (int f = 0; f < frames; ++f) {
            g.update();
            // Headless runs have no Save screen: close the request so it
            // does not hold the event interpreter.
            if (g.pendingScene != game::Game::SceneRequest::None)
                g.pendingScene = game::Game::SceneRequest::None;
            if (g.quit) break;
            // The page finished and nothing is fading or waiting: stop
            // early instead of idling for the rest of the frame budget.
            if (!g.mapInterp.running && !g.transferActive() && !g.queuedTransfer) break;
        }
        return RunResult{g.commandLimitHits > limitHitsBefore, g.mapInterp.running};
    };

    const bool tty = isTty(stderr);
    long long totalPages = 0;
    for (int mapId : mapIds) {
        const rpg::MapData *m = g.db.map(mapId);
        if (!m) continue;
        for (const auto &ev : m->events)
            for (const rpg::EventPage &p : ev.second.pages)
                if (p.list.size() > 1) ++totalPages;
        g.db.releaseMapsExcept(0);
    }
    long long progressDone = 0;

    g.newGame();

    long long mapsSwept = 0, eventsSeen = 0, pagesRun = 0, pagesSkipped = 0;
    long long commonRun = 0, stillRunning = 0, stuckLoops = 0, unknownPages = 0;

    struct Target {
        int eventId;
        int pageIndex;
    };

    for (int mapId : mapIds) {
        g.setupMap(mapId);
        if (!g.map) {
            addProblem("map " + std::to_string(mapId) + " does not load");
            continue;
        }
        ++mapsSwept;
        const std::string mapContext = "map " + std::to_string(mapId);
        if (!g.map->parallaxName.empty())
            assets.graphic("Parallaxes", g.map->parallaxName, mapContext);
        if (g.map->autoplayBgm) assets.sound("BGM", g.map->bgm.name, mapContext);
        if (g.map->autoplayBgs) assets.sound("BGS", g.map->bgs.name, mapContext);

        std::vector<Target> targets;
        for (const auto &kv : g.map->events) {
            const rpg::EventData &ed = kv.second;
            ++eventsSeen;
            for (size_t pi = 0; pi < ed.pages.size(); ++pi) {
                const rpg::EventPage &page = ed.pages[pi];
                for (const rpg::EventCommand &c : page.list) usedCodes.insert(c.code);
                // Check the character sheet even when the page has no commands.
                assets.graphic("Characters", page.characterName,
                               "map " + std::to_string(mapId) + " event " +
                                   std::to_string(ed.id) + " page " + std::to_string(pi + 1));
                if (page.list.size() <= 1) {
                    ++pagesSkipped;
                    continue;
                }
                targets.push_back({ed.id, static_cast<int>(pi)});
            }
        }

        for (const Target &t : targets) {
            if (g.mapId != mapId || !g.map) {
                g.setupMap(mapId);
                if (!g.map) {
                    addProblem("map " + std::to_string(mapId) + " does not load");
                    break;
                }
            }
            auto evIt = g.map->events.find(t.eventId);
            if (evIt == g.map->events.end() ||
                t.pageIndex >= static_cast<int>(evIt->second.pages.size())) {
                continue;
            }
            const rpg::EventPage &page = evIt->second.pages[t.pageIndex];
            const std::string context = "map " + std::to_string(mapId) + " event " +
                                        std::to_string(t.eventId) + " page " +
                                        std::to_string(t.pageIndex + 1);

            int unknownCode = firstUnknownCode(page.list);
            if (unknownCode != 0) {
                ++unknownPages;
                addProblem(context + ": unknown command code " + std::to_string(unknownCode));
            }
            checkCommandAssets(assets, page.list, context, g.db);

            showProgress(tty, mapId, t.eventId, t.pageIndex + 1, ++progressDone, totalPages);
            g.sweepReset();
            if (!g.sweepStartPage(t.eventId, t.pageIndex)) {
                addProblem(context + ": page did not start");
                continue;
            }
            RunResult run = runInterpreter();
            ++pagesRun;
            if (run.stuck) {
                ++stuckLoops;
                addProblem(context + ": stuck loop (interpreter command limit reached)");
            }
            if (run.stillRunning) ++stillRunning;
            g.transcript.clear();
            g.choiceQueue.clear();
        }
    }

    // Common events use the same command lists and are not part of a map's
    // events, so run every one on the start map as well. Reload the start map
    // for each common event: an event can transfer the player elsewhere.
    const int startMapId = g.db.system.startMapId;
    g.setupMap(startMapId);
    if (!g.map)
        addProblem("start map " + std::to_string(startMapId) +
                   " does not load; common events skipped");
    for (size_t i = 1; g.map && i < g.db.commonEvents.size(); ++i) {
        const rpg::CommonEvent &ce = g.db.commonEvents[i];
        if (ce.list.size() <= 1) continue;
        for (const rpg::EventCommand &c : ce.list) usedCodes.insert(c.code);
        const std::string context = "common event " + std::to_string(i);
        int unknownCode = firstUnknownCode(ce.list);
        if (unknownCode != 0) {
            ++unknownPages;
            addProblem(context + ": unknown command code " + std::to_string(unknownCode));
        }
        checkCommandAssets(assets, ce.list, context, g.db);
        if (tty) {
            std::fprintf(stderr, "\r  common event %zu/%zu   ", i, g.db.commonEvents.size() - 1);
            std::fflush(stderr);
        } else {
            std::fprintf(stderr, "sweep: common event %zu\n", i);
            std::fflush(stderr);
        }
        if (g.mapId != startMapId || !g.map) g.setupMap(startMapId);
        if (!g.map) {
            addProblem(context + ": start map " + std::to_string(startMapId) +
                       " does not load");
            continue;
        }
        g.sweepReset();
        g.mapInterp.clear();
        g.mapInterp.g = &g;
        g.mapInterp.setup(ce.list, 0);
        RunResult run = runInterpreter();
        ++commonRun;
        if (run.stuck) {
            ++stuckLoops;
            addProblem(context + ": stuck loop (interpreter command limit reached)");
        }
        if (run.stillRunning) ++stillRunning;
        g.transcript.clear();
        g.choiceQueue.clear();
    }
    if (tty) std::fprintf(stderr, "\n");
    g.sweepIsolated = false;
    g.quiet = false;

    long long commandsRun = 0;
    for (const auto &kv : g.commandCounts) commandsRun += kv.second;
    // Command codes the game data uses, without the data-only lines that a
    // parent command consumes (401 text line, 655 script line).
    std::vector<int> dataCodes;
    for (int code : usedCodes) {
        if (code == 401 || code == 655) continue;
        if (std::strcmp(game::commandName(code), "?") == 0) continue;
        dataCodes.push_back(code);
    }
    int codesExecuted = 0;
    std::string missingCodes;
    for (int code : dataCodes) {
        if (g.commandCounts.count(code) != 0) {
            ++codesExecuted;
        } else {
            if (!missingCodes.empty()) missingCodes += ' ';
            missingCodes += std::to_string(code);
        }
    }

    for (const auto &kv : assets.missing()) addProblem(kv.second);

    std::printf("map sweep: %s\n", g.dataDir.c_str());
    if (options.onlyMap >= 0) std::printf("  only map: %d\n", options.onlyMap);
    std::printf("  maps: %lld, events: %lld, pages: %lld run (%lld empty pages skipped), %d frames each\n",
                mapsSwept, eventsSeen, pagesRun, pagesSkipped, frames);
    std::printf("  common events: %lld run\n", commonRun);
    std::printf("  commands: %lld executed, %d/%zu command codes in the game executed (%zu known)%s%s\n",
                commandsRun, codesExecuted, dataCodes.size(), knownCodes.size(),
                missingCodes.empty() ? "" : "; not executed: ", missingCodes.c_str());
    std::printf("  assets: %s\n", assets.describe().c_str());
    std::printf("  pages still running after %d frames: %lld\n", frames, stillRunning);

    if (totalProblems > 0) {
        for (const std::string &p : problems) std::printf("  FAIL %s\n", p.c_str());
        std::printf("sweep failed: %zu problems (%lld unknown-code pages, %lld stuck loops, %zu missing assets)\n",
                    totalProblems, unknownPages, stuckLoops, assets.missing().size());
        return false;
    }
    std::printf("ok: every event page ran without unknown codes, missing assets or stuck loops\n");
    return true;
}

} // namespace tools
