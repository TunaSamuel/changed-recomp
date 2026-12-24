// rmvx: headless player for a decompiled RPG Maker VX game.
//
//   rmvx <game-dir>                 interactive text mode
//   rmvx <game-dir> --frames 300    run frames without input (for testing)
//   rmvx <game-dir> --info          print the decoded database
//   rmvx <game-dir> --events        list events on a map
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iostream>
#include <set>
#include <string>
#include <unistd.h>
#include <vector>

#include "asset/asset.h"
#include "check.h"
#include "dump.h"
#include "game/game.h"
#include "sweep.h"
#include "translation.h"

// Headless runs have no Save screen: close the request so it does not hold
// the event interpreter forever.
static void settleScenes(game::Game &g) {
    if (g.pendingScene != game::Game::SceneRequest::None) g.pendingScene = game::Game::SceneRequest::None;
}

static void usage(const char *prog) {
    std::printf(
        "usage: %s <game-dir> [options]\n"
        "  --map N          start on map N\n"
        "  --x X --y Y      start position\n"
        "  --frames N       run N frames with no input, then stop\n"
        "  --keys wwaddee    scripted keys (w/a/s/d move, e action)\n"
        "  --trace          print every executed event command\n"
        "  --choices a,b,c  answers for the next choices (0-based; 4 = Cancel)\n"
        "  --info           print database summary and exit\n"
        "  --events         list events on the current map and exit\n"
        "  --view           print the map view\n"
        "  --assets         read every referenced graphic and sound, then report\n"
        "  --assets-dir DIR read Graphics/ and Audio/ from DIR (a full game copy)\n"
        "  --probe FILE     decode one graphic or sound file and print what it is\n"
        "  --check          decode every data file and check every command code\n"
        "  --sweep          run every event page and common event in a clean state\n"
        "  --sweep-frames N frames each swept page may run (default 120)\n"
        "  --dump FILE      write maps, events, pages and commands as JSON ('-' = stdout)\n"
        "  --translation-json FILE\n"
        "                   list all game text in order and write/update a translation JSON\n"
        "  --no-translation ignore [Whiteout] Language and use the source text\n"
        "  --trace-json FILE  write a stable JSON-lines trace ('-' = stdout)\n"
        "  --save-dir DIR   folder holding Saves/ files (default: Saves/ next to the data)\n"
        "  --convert-saves  convert every SaveN.rvdata (with no .csave) to .csave and exit\n"
        "  --seed N         random seed (default 12345, makes runs repeatable)\n"
        "  --frames 0       only start the map\n"
        "Interactive keys: w/a/s/d move, e action, l status, m map, q quit\n",
        prog);
}

static void printInfo(game::Game &g) {
    rpg::Database &db = g.db;

    std::printf("title: %s\n", db.system.gameTitle.c_str());
    std::printf("start: map %d (%d,%d)\n", db.system.startMapId, db.system.startX, db.system.startY);
    std::printf("actors: %zu  common events: %zu  animations: %zu  maps: %zu  switches: %zu  variables: %zu\n",
                db.actors.size() - 1, db.commonEvents.size() - 1, db.animations.size() - 1,
                db.mapInfos.size(), db.system.switchNames.size(), db.system.variableNames.size());
    int events = 0, commands = 0;
    for (auto &kv : db.mapInfos) {
        const rpg::MapData *m = db.map(kv.first);
        if (!m) {
            db.releaseMapsExcept(0);
            continue;
        }
        for (auto &e : m->events) {
            ++events;
            for (auto &p : e.second.pages) commands += static_cast<int>(p.list.size());
        }
        db.releaseMapsExcept(0);
    }
    std::printf("map events: %d  event commands: %d\n", events, commands);
    std::printf("translation: %s\n", g.translationStatus().c_str());
    std::printf("party:");
    for (int id : g.party) {
        const rpg::Actor *a = db.actor(id);
        std::printf(" %d(%s)", id, a ? a->name.c_str() : "?");
    }
    std::printf("\n");
}

static void printEvents(game::Game &g) {
    if (!g.map) {
        std::printf("no map loaded\n");
        return;
    }
    std::printf("map %d \"%s\" %dx%d, %zu events\n", g.map->id, g.map->displayName.c_str(),
                g.map->width, g.map->height, g.map->events.size());
    for (auto &kv : g.map->events) {
        const rpg::EventData &e = kv.second;
        std::printf("  event %d \"%s\" at (%d,%d) pages=%zu", e.id, e.name.c_str(), e.x, e.y, e.pages.size());
        if (!e.pages.empty()) {
            const rpg::EventPage &p = e.pages.front();
            std::printf(" trigger=%d", p.trigger);
        }
        std::printf("\n");
        for (size_t i = 0; i < e.pages.size(); ++i) {
            const rpg::EventPage &p = e.pages[i];
            std::printf("    page %zu: trigger %d priority %d, %zu commands\n", i + 1, p.trigger,
                        p.priorityType, p.list.size());
        }
    }
}

struct AssetRef {
    bool audio = false;
    std::string folder, name;
};

// Every graphic and sound the data refers to, without duplicates.
static std::vector<AssetRef> collectAssetRefs(game::Game &g) {
    std::vector<AssetRef> refs;
    std::set<std::string> seen;
    auto add = [&](bool audio, const std::string &folder, const std::string &name) {
        if (name.empty()) return;
        std::string key = (audio ? "A:" : "G:") + folder + "/" + name;
        if (!seen.insert(key).second) return;
        refs.push_back({audio, folder, name});
    };
    auto graphic = [&](const std::string &folder, const std::string &name) { add(false, folder, name); };
    auto sound = [&](const std::string &folder, const std::string &name) { add(true, folder, name); };

    // System graphics used by the map, message and title screens.
    for (const char *tile : {"TileA1", "TileA2", "TileA3", "TileA4", "TileA5",
                            "TileB", "TileC", "TileD", "TileE"})
        graphic("System", tile);
    for (const char *name : {"Window", "Iconset", "Balloon", "Shadow", "Title", "GameOver",
                             "MessageBack", "BattleFloor", "BattleStart"})
        graphic("System", name);

    auto commands = [&](const std::vector<rpg::EventCommand> &list) {
        for (const rpg::EventCommand &c : list) {
            switch (c.code) {
            case 231: graphic("Pictures", c.s(1)); break;
            case 241: sound("BGM", c.audio(0).name); break;
            case 245: sound("BGS", c.audio(0).name); break;
            case 249: sound("ME", c.audio(0).name); break;
            case 250: sound("SE", c.audio(0).name); break;
            default: break;
            }
        }
    };

    for (auto &kv : g.db.mapInfos) {
        const rpg::MapData *m = g.db.map(kv.first);
        if (!m) {
            g.db.releaseMapsExcept(0);
            continue;
        }
        if (!m->parallaxName.empty()) graphic("Parallaxes", m->parallaxName);
        if (m->autoplayBgm) sound("BGM", m->bgm.name);
        if (m->autoplayBgs) sound("BGS", m->bgs.name);
        for (auto &event : m->events) {
            for (const rpg::EventPage &page : event.second.pages) {
                graphic("Characters", page.characterName);
                commands(page.list);
            }
        }
        g.db.releaseMapsExcept(0);
    }
    for (size_t i = 1; i < g.db.commonEvents.size(); ++i)
        commands(g.db.commonEvents[i].list);
    for (size_t i = 1; i < g.db.actors.size(); ++i) {
        graphic("Characters", g.db.actors[i].characterName);
        graphic("Faces", g.db.actors[i].faceName);
    }
    for (size_t i = 1; i < g.db.animations.size(); ++i) {
        graphic("Animations", g.db.animations[i].animation1Name);
        graphic("Animations", g.db.animations[i].animation2Name);
    }
    sound("BGM", g.db.system.titleBgm.name);

    std::sort(refs.begin(), refs.end(), [](const AssetRef &a, const AssetRef &b) {
        if (a.folder != b.folder) return a.folder < b.folder;
        if (a.name != b.name) return a.name < b.name;
        return a.audio < b.audio;
    });
    return refs;
}

static int reportAssets(game::Game &g) {
    std::vector<AssetRef> refs = collectAssetRefs(g);
    int found = 0, missing = 0;
    std::printf("assets from %s\n", g.assets.assetDir().c_str());
    for (const AssetRef &ref : refs) {
        asset::AssetEntry entry = ref.audio ? g.assets.probeAudio(ref.folder, ref.name)
                                            : g.assets.probeGraphic(ref.folder, ref.name);
        if (entry.okay) {
            ++found;
            std::printf("  ok      %-44s %s\n", entry.display.c_str(), entry.info.c_str());
        } else {
            ++missing;
            std::printf("  missing %-44s %s\n", entry.display.c_str(), entry.error.c_str());
        }
    }
    std::printf("assets: %zu referenced, %d found, %d missing\n", refs.size(), found, missing);
    return missing == 0 ? 0 : 1;
}

static int probeFile(const std::string &path) {
    std::vector<uint8_t> data;
    std::string error;
    if (!asset::readFile(path, data, error)) {
        std::fprintf(stderr, "rmvx: %s\n", error.c_str());
        return 1;
    }
    asset::Image image;
    asset::Sound sound;
    std::string imageError, soundError;
    if (asset::decodePng(data, image, imageError)) {
        std::printf("%s: %s\n", path.c_str(), asset::describe(image).c_str());
        return 0;
    }
    if (asset::decodeSound(data, sound, soundError)) {
        std::printf("%s: %s\n", path.c_str(), asset::describe(sound).c_str());
        return 0;
    }
    std::fprintf(stderr, "rmvx: cannot read %s: %s; %s\n", path.c_str(), imageError.c_str(),
                 soundError.c_str());
    return 1;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        usage(argv[0]);
        return 2;
    }
    std::string dir = argv[1];
    auto fileExists = [](const std::string &path) {
        std::FILE *f = std::fopen(path.c_str(), "rb");
        if (!f) return false;
        std::fclose(f);
        return true;
    };
    if (!fileExists(dir + "/System.rvdata") && fileExists(dir + "/Data/System.rvdata")) dir += "/Data";
    int mapId = -1, startX = -1, startY = -1, frames = -1;
    bool trace = false, info = false, listEvents = false, view = false, assetReport = false;
    bool dataCheck = false, keysWait = false, convertSaves = false, sweep = false;
    bool noTranslation = false;
    int sweepFrames = 120;
    std::vector<int> choices;
    std::string keys;   // scripted key presses, for replays and tests
    std::string assetsDir, probe, dumpFile, tracePath, saveDirArg, translationFile;
    unsigned seed = 12345;

    for (int i = 2; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&]() -> const char * { return i + 1 < argc ? argv[++i] : ""; };
        if (a == "--map") mapId = std::atoi(next());
        else if (a == "--x") startX = std::atoi(next());
        else if (a == "--y") startY = std::atoi(next());
        else if (a == "--frames") frames = std::atoi(next());
        else if (a == "--keys") keys = next();
        else if (a == "--trace") trace = true;
        else if (a == "--info") info = true;
        else if (a == "--events") listEvents = true;
        else if (a == "--view") view = true;
        else if (a == "--assets") assetReport = true;
        else if (a == "--assets-dir") assetsDir = next();
        else if (a == "--probe") probe = next();
        else if (a == "--check") dataCheck = true;
        else if (a == "--sweep") sweep = true;
        else if (a == "--sweep-frames") sweepFrames = std::atoi(next());
        else if (a == "--no-translation") noTranslation = true;
        else if (a == "--keys-wait") keysWait = true;
        else if (a == "--dump") dumpFile = next();
        else if (a == "--translation-json") translationFile = next();
        else if (a == "--trace-json") tracePath = next();
        else if (a == "--save-dir") saveDirArg = next();
        else if (a == "--convert-saves") convertSaves = true;
        else if (a == "--seed") seed = static_cast<unsigned>(std::strtoul(next(), nullptr, 10));
        else if (a == "--choices") {
            std::string s = next();
            size_t p = 0;
            while (p <= s.size()) {
                size_t q = s.find(',', p);
                if (q == std::string::npos) q = s.size();
                if (q > p) choices.push_back(std::atoi(s.substr(p, q - p).c_str()));
                p = q + 1;
            }
        } else if (a == "--help" || a == "-h") {
            usage(argv[0]);
            return 0;
        } else {
            std::fprintf(stderr, "rmvx: unknown option %s\n", a.c_str());
            return 2;
        }
    }

    if (!probe.empty()) return probeFile(probe);

    game::Game g;
    g.trace = trace;
    g.choiceQueue = choices;
    g.assetDir = assetsDir;
    g.randomSeed = seed;
    // Sweeps and JSON generation compare the source game; only interactive
    // and trace runs apply the Game.ini language.
    if (noTranslation || sweep || !translationFile.empty()) g.useTranslations = false;
    std::string error;
    if (!g.load(dir, error)) {
        std::fprintf(stderr, "rmvx: cannot load game: %s\n", error.c_str());
        return 1;
    }
    if (!g.translationError.empty())
        std::fprintf(stderr, "rmvx: translation: %s\n", g.translationError.c_str());
    if (!saveDirArg.empty()) {
        g.saveDir = saveDirArg;
        g.loadAchievements();
    }
    if (!translationFile.empty()) {
        tools::TranslationReport report;
        if (!tools::writeTranslationJson(g.db, translationFile, report, error)) {
            std::fprintf(stderr, "rmvx: %s\n", error.c_str());
            return 1;
        }
        return 0;
    }
    if (convertSaves) {
        int converted = 0, failed = 0;
        for (int slot = 0; slot < game::Game::kSaveSlots; ++slot) {
            std::error_code ec;
            if (!std::filesystem::is_regular_file(g.rvdataPath(slot), ec)) continue;
            if (std::filesystem::is_regular_file(g.savePath(slot), ec)) continue;
            std::string convError;
            if (g.convertSaveSlot(slot, convError)) {
                std::printf("converted Save%d.rvdata -> Save%d.csave\n", slot + 1, slot + 1);
                ++converted;
            } else {
                std::fprintf(stderr, "rmvx: Save%d.rvdata: %s\n", slot + 1, convError.c_str());
                ++failed;
            }
        }
        std::printf("convert: %d converted, %d failed\n", converted, failed);
        return failed == 0 ? 0 : 1;
    }
    if (dataCheck) {
        std::printf("data check: %s\n", dir.c_str());
        return tools::checkData(g, dir, error) ? 0 : 1;
    }
    if (sweep) {
        tools::SweepOptions sweepOptions;
        sweepOptions.frames = sweepFrames;
        sweepOptions.onlyMap = mapId;
        if (!tools::sweepEvents(g, sweepOptions, error)) {
            if (!error.empty()) std::fprintf(stderr, "rmvx: %s\n", error.c_str());
            return 1;
        }
        return 0;
    }
    if (!dumpFile.empty()) {
        if (!tools::dumpDatabase(g.db, dumpFile, error)) {
            std::fprintf(stderr, "rmvx: %s\n", error.c_str());
            return 1;
        }
        return 0;
    }
    if (!tracePath.empty() && !g.beginTrace(tracePath, error)) {
        std::fprintf(stderr, "rmvx: %s\n", error.c_str());
        return 1;
    }
    g.newGame();

    if (mapId > 0) g.setupMap(mapId);
    if (startX >= 0 || startY >= 0)
        g.placePlayer(startX >= 0 ? startX : g.playerX, startY >= 0 ? startY : g.playerY);

    if (info) {
        printInfo(g);
        return 0;
    }
    if (assetReport) return reportAssets(g);

    if (g.traceJson) g.traceState("start");

    // Run the map once so that autorun events can show their text.
    g.update();

    if (listEvents) {
        printEvents(g);
        return 0;
    }
    if (view) g.printMapView();

    if (frames >= 0) {
        for (int f = 0; f < frames && !g.quit; ++f) { g.update(); settleScenes(g); }
        if (g.traceJson) g.traceState("end");
        if (!g.quiet) g.printStatus();
        return 0;
    }

    if (!g.quiet) {
        g.printStatus();
        g.printMapView();
    }
    if (!keys.empty()) {
        // Let the opening event finish first, so the keys apply to the map.
        // The longest opening event runs for about 800 frames.
        for (int f = 0; f < 3000 && g.mapInterp.running; ++f) { g.update(); settleScenes(g); }
        for (char k : keys) {
            if (g.quit) break;
            switch (k) {
            case 'w': g.movePlayer(8); break;
            case 'a': g.movePlayer(4); break;
            case 's': g.movePlayer(2); break;
            case 'd': g.movePlayer(6); break;
            case 'e': g.checkAction(); break;
            case 'l': g.printStatus(); break;
            case 'm': g.printMapView(); break;
            case 'q': g.quit = true; break;
            default: continue;
            }
            if (!g.quit) {
                g.update();
                settleScenes(g);
                bool movement = k == 'w' || k == 'a' || k == 's' || k == 'd';
                for (int f = 0; f < 480 && !g.quit &&
                                ((movement && g.playerMoving()) || g.transferActive() ||
                                 (keysWait && g.mapInterp.running));
                     ++f) {
                    g.update();
                    settleScenes(g);
                }
                g.update();
                settleScenes(g);
            }
        }
        if (g.traceJson) g.traceState("end");
        if (!g.quiet) {
            g.printStatus();
            g.printMapView();
        }
        return 0;
    }
    if (!isatty(0)) {
        // Piped input: run 60 frames, enough for autorun event chains.
        for (int f = 0; f < 60 && !g.quit; ++f) { g.update(); settleScenes(g); }
        if (g.traceJson) g.traceState("end");
        if (!g.quiet) g.printStatus();
        return 0;
    }
    std::string line;
    while (!g.quit) {
        std::printf("> ");
        std::fflush(stdout);
        if (!std::getline(std::cin, line)) break;
        if (line.empty()) continue;
        switch (line[0]) {
        case 'w': g.movePlayer(8); break;
        case 'a': g.movePlayer(4); break;
        case 's': g.movePlayer(2); break;
        case 'd': g.movePlayer(6); break;
        case 'e': g.checkAction(); break;
        case 'l': g.printStatus(); break;
        case 'm': g.printMapView(); break;
        case 'q': g.quit = true; break;
        default: std::printf("keys: w a s d e l m q\n"); break;
        }
        if (!g.quit) { g.update(); settleScenes(g); }
    }
    if (g.traceJson) g.traceState("end");
    return 0;
}
