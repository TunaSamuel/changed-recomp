// Synthetic tests for map cache eviction, the event index and shared command
// lists. They use tests/fixture, so they need no game data. Run them with
// `make test` or `./build/game_tests tests/fixture`.
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "game/game.h"
#include "rpg/rpg.h"

namespace fs = std::filesystem;

namespace {

int g_failures = 0;

void check(bool okay, const std::string &what) {
    if (okay) return;
    std::cerr << "FAIL: " << what << "\n";
    ++g_failures;
}

bool startGame(game::Game &g, const std::string &fixture, std::string &error) {
    g.saveDir = fixture + "/Saves";   // these tests never write saves
    if (!g.load(fixture, error)) return false;
    g.newGame();
    return true;
}

VPtr intParam(long long value) {
    auto v = std::make_shared<Value>();
    v->type = Value::INT;
    v->i = value;
    return v;
}

VPtr strParam(const std::string &value) {
    auto v = std::make_shared<Value>();
    v->type = Value::STR;
    v->s = value;
    return v;
}

VPtr arrayParam(std::vector<VPtr> items) {
    auto v = std::make_shared<Value>();
    v->type = Value::ARRAY;
    v->items = std::move(items);
    return v;
}

void testMapEviction(const std::string &fixture) {
    int before = g_failures;
    std::string error;
    game::Game g;
    check(startGame(g, fixture, error), "map eviction: load fixture: " + error);
    check(g.mapId == 9 && g.db.isMapCached(9), "map eviction: start map is cached");
    check(!g.db.isMapCached(10), "map eviction: unvisited map is not cached");

    check(g.db.map(10) != nullptr && g.db.isMapCached(10), "map eviction: map() loads on demand");
    check(g.db.isMapCached(9), "map eviction: plain map() keeps the other map cached");
    g.setupMap(10);
    check(g.mapId == 10 && g.db.isMapCached(10), "map eviction: setupMap loads the new map");
    check(!g.db.isMapCached(9), "map eviction: setupMap frees the old map");

    g.setupMap(9);
    check(g.mapId == 9 && g.db.isMapCached(9), "map eviction: returning map is loaded");
    check(!g.db.isMapCached(10), "map eviction: previous map is freed on return");

    check(g.db.map(10) != nullptr, "map eviction: load a second map again");
    g.db.releaseMapsExcept(9);
    check(g.db.isMapCached(9) && !g.db.isMapCached(10),
          "map eviction: releaseMapsExcept keeps only the requested map");

    // A missing target map still frees the old map and its event index,
    // and retrying the same missing map still returns no map.
    g.quiet = true;
    g.setupMap(999);
    check(g.map == nullptr && g.mapId == 999, "map eviction: missing map is not loaded");
    check(!g.db.isMapCached(9), "map eviction: missing map still frees the old map");
    check(g.events.empty() && g.eventAt(4, 5, 0) == nullptr,
          "map eviction: missing map clears events and the event index");
    check(g.db.map(999) == nullptr && g.db.map(999) == nullptr,
          "map eviction: missing map stays null when loaded again");
    g.setupMap(999);
    check(g.map == nullptr && g.events.empty(),
          "map eviction: repeated missing map stays empty");
    if (g_failures == before) std::cout << "ok   map eviction\n";
}

size_t linearEventAt(const game::Game &g, int x, int y, int minPriority) {
    for (size_t i = 0; i < g.events.size(); ++i) {
        const game::RuntimeEvent &ev = g.events[i];
        if (ev.x == x && ev.y == y && ev.priorityType >= minPriority) return i;
    }
    return g.events.size();
}

size_t linearEventById(const game::Game &g, int id) {
    for (size_t i = 0; i < g.events.size(); ++i)
        if (g.events[i].data && g.events[i].data->id == id) return i;
    return g.events.size();
}

bool linearPassable(game::Game &g, const game::RuntimeEvent *self, int x, int y) {
    if (!g.map || x < 0 || y < 0 || x >= g.map->width || y >= g.map->height) return false;
    if (self ? self->through : g.playerThrough) return true;
    if (!self) {
        for (const game::RuntimeEvent &ev : g.events) {
            if (ev.erased || !ev.page || ev.through) continue;
            if (ev.x == x && ev.y == y && ev.priorityType >= 1) return false;
        }
        return g.passable(x, y, 1);
    }
    if (!g.passable(x, y, 1)) return false;
    for (const game::RuntimeEvent &ev : g.events) {
        if (&ev == self || ev.erased || !ev.page || ev.through) continue;
        if (ev.x == x && ev.y == y) return false;
    }
    if (self->priorityType == 1 && !g.playerMv.transparent && g.playerX == x && g.playerY == y)
        return false;
    return true;
}

void checkEventIndex(game::Game &g, const std::string &where) {
    const int width = g.map ? g.map->width : 0;
    const int height = g.map ? g.map->height : 0;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            for (int priority = 0; priority <= 2; ++priority) {
                const size_t want = linearEventAt(g, x, y, priority);
                const game::RuntimeEvent *expected =
                    want < g.events.size() ? &g.events[want] : nullptr;
                if (g.eventAt(x, y, priority) != expected) {
                    check(false, "event index: eventAt " + where + " at " +
                                     std::to_string(x) + "," + std::to_string(y) +
                                     " priority " + std::to_string(priority));
                    return;
                }
            }
            if (g.characterPassable(nullptr, x, y) != linearPassable(g, nullptr, x, y)) {
                check(false, "event index: player passable " + where + " at " +
                                 std::to_string(x) + "," + std::to_string(y));
                return;
            }
            for (const game::RuntimeEvent &ev : g.events) {
                if (g.characterPassable(&ev, x, y) != linearPassable(g, &ev, x, y)) {
                    check(false, "event index: event passable " + where + " at " +
                                     std::to_string(x) + "," + std::to_string(y));
                    return;
                }
            }
        }
    }
    for (int id = 1; id <= 4; ++id) {
        const size_t want = linearEventById(g, id);
        const game::RuntimeEvent *expected = want < g.events.size() ? &g.events[want] : nullptr;
        if (g.eventById(id) != expected) {
            check(false, "event index: eventById " + where + " id " + std::to_string(id));
            return;
        }
    }
    check(g.eventById(99) == nullptr, "event index: missing id " + where);
}

void testEventIndex(const std::string &fixture) {
    int before = g_failures;
    std::string error;
    game::Game g;
    check(startGame(g, fixture, error), "event index: load fixture: " + error);
    g.setupMap(9);

    // Synthetic events on the fixture's 17x13 map. Event 1 and 2 share a tile
    // to check the lowest-index tie break; event 4 lets characters pass through.
    std::vector<rpg::EventData> data(4);
    g.events.resize(4);
    const int xs[4] = {5, 5, 6, 7};
    const int ys[4] = {5, 5, 5, 5};
    const int priorities[4] = {1, 2, 1, 1};
    for (int i = 0; i < 4; ++i) {
        data[i].id = i + 1;
        data[i].pages.emplace_back();
        game::RuntimeEvent &ev = g.events[i];
        ev.data = &data[i];
        ev.page = &data[i].pages[0];
        ev.x = xs[i];
        ev.y = ys[i];
        ev.mv.realX = ev.x * 256;
        ev.mv.realY = ev.y * 256;
        ev.priorityType = priorities[i];
        ev.through = (i == 3);
        ev.erased = false;
        ev.tileId = 0;
    }
    g.rebuildEventIndex();
    checkEventIndex(g, "initial");

    // Player and events use the tile buckets: both events on a tile block,
    // a through event does not, and a character ignores its own tile.
    check(!g.characterPassable(nullptr, 5, 5), "event index: player blocked by event tile");
    check(g.characterPassable(nullptr, 4, 5), "event index: player passes empty tile");
    check(!g.characterPassable(&g.events[0], 5, 5), "event index: self blocked by another event");
    check(!g.characterPassable(&g.events[0], 6, 5), "event index: event blocked by other event");
    check(g.characterPassable(&g.events[0], 4, 5), "event index: event passes empty tile");
    check(g.characterPassable(&g.events[0], 7, 5), "event index: through event does not block");

    // A blocked step leaves the event in place; a free step moves its bucket.
    game::RuntimeEvent *e1 = g.eventById(1);
    check(e1 != nullptr, "event index: find event 1");
    if (e1) {
        g.moveDirection(e1->mv, e1->x, e1->y, e1->dir, e1, 6, true);
        check(e1->x == 5 && e1->y == 5, "event index: blocked move keeps position");
        g.moveDirection(e1->mv, e1->x, e1->y, e1->dir, e1, 8, true);
        check(e1->x == 5 && e1->y == 4, "event index: free move changes position");
        check(g.eventAt(5, 5, 1) == &g.events[1], "event index: tie break picks index 1");
        check(g.eventAt(5, 4, 1) == e1, "event index: moved event is at its new tile");
        checkEventIndex(g, "after walk");
    }

    // Jumping moves the event even when the step would be blocked.
    game::RuntimeEvent *e3 = g.eventById(3);
    check(e3 != nullptr, "event index: find event 3");
    if (e3) {
        g.jumpCharacter(e3->mv, e3->x, e3->y, e3->dir, e3, 3, 2);
        check(e3->x == 9 && e3->y == 7, "event index: jump changes position");
        check(g.eventAt(6, 5, 0) == nullptr, "event index: jump clears the old tile");
        check(g.eventAt(9, 7, 0) == e3, "event index: jump fills the new tile");
        checkEventIndex(g, "after jump");
    }

    // Set Event Location (command 203) rebuilds the index after moving an event.
    game::RuntimeEvent *e2 = g.eventById(2);
    check(e2 != nullptr, "event index: find event 2");
    std::vector<rpg::EventCommand> commands(1);
    commands[0].code = 203;
    commands[0].parameters = {intParam(0), intParam(0), intParam(10), intParam(8), intParam(2)};
    game::Interpreter interpreter;
    interpreter.g = &g;
    interpreter.setup(std::move(commands), 2, 0);
    check(interpreter.execute(), "event index: Set Event Location runs");
    check(e2 && e2->x == 10 && e2->y == 8, "event index: Set Event Location moves event 2");
    check(g.eventAt(5, 5, 1) == nullptr, "event index: Set Event Location clears the old tile");
    check(e2 && g.eventAt(10, 8, 2) == e2, "event index: Set Event Location fills the new tile");
    checkEventIndex(g, "after Set Event Location");

    // A jump outside the map has no bucket; the out-of-bounds fallback still works.
    if (e3) {
        g.jumpCharacter(e3->mv, e3->x, e3->y, e3->dir, e3, -10, -8);
        check(e3->x == -1 && e3->y == -1, "event index: jump outside the map");
        check(g.eventAt(-1, -1, 0) == e3, "event index: outside tile still finds the event");
        check(g.eventById(3) == e3, "event index: outside jump keeps the id entry");
        g.jumpCharacter(e3->mv, e3->x, e3->y, e3->dir, e3, 10, 8);
        check(e3->x == 9 && e3->y == 7, "event index: jump back inside the map");
        checkEventIndex(g, "after outside jump");
    }

    // Set Event Location swap moves the event to the player and the player to
    // the event's old tile, then rebuilds the index for both.
    if (e2) {
        const int playerOldX = g.playerX, playerOldY = g.playerY;
        std::vector<rpg::EventCommand> swapCommands(1);
        swapCommands[0].code = 203;
        swapCommands[0].parameters = {intParam(2), intParam(2), intParam(-1), intParam(0),
                                      intParam(2)};
        game::Interpreter swapInterp;
        swapInterp.g = &g;
        swapInterp.setup(std::move(swapCommands), 2, 0);
        check(swapInterp.execute(), "event index: Set Event Location swap runs");
        check(e2->x == playerOldX && e2->y == playerOldY,
              "event index: swap moves event to the player tile");
        check(g.playerX == 10 && g.playerY == 8,
              "event index: swap moves the player to the event tile");
        check(g.eventAt(10, 8, 2) == nullptr, "event index: swap clears the old event tile");
        check(g.eventAt(playerOldX, playerOldY, 2) == e2,
              "event index: swap fills the new event tile");
        checkEventIndex(g, "after swap");
    }

    // A diagonal move route updates the bucket from the old tile to the new one.
    if (e1) {
        e1->mv.realX = e1->x * 256;
        e1->mv.realY = e1->y * 256;
        rpg::MoveRoute route;
        rpg::MoveCommand diagonal;
        diagonal.code = 6;   // lower right
        route.list.push_back(diagonal);
        g.forceMoveRoute(1, 0, route);
        check(e1->x == 6 && e1->y == 5, "event index: diagonal route changes position");
        check(g.eventAt(5, 4, 1) == nullptr, "event index: diagonal route clears the old tile");
        check(g.eventAt(6, 5, 1) == e1, "event index: diagonal route fills the new tile");
        checkEventIndex(g, "after diagonal route");
    }
    if (g_failures == before) std::cout << "ok   event index\n";
}

void testListSharing(const std::string &fixture) {
    int before = g_failures;
    std::string error;
    game::Game g;
    check(startGame(g, fixture, error), "list sharing: load fixture: " + error);
    g.setupMap(9);

    std::vector<rpg::EventCommand> commands(3);
    commands[0].code = 101;
    commands[1].code = 401;
    commands[2].code = 0;
    game::Interpreter shared;
    shared.g = &g;
    shared.setup(commands, 7, 0);
    check(shared.running && shared.list.size() == 3, "list sharing: shared setup size");
    check(static_cast<const std::vector<rpg::EventCommand> &>(shared.list).data() ==
              commands.data(),
          "list sharing: lvalue setup views the source list");
    commands[1].code = 999;
    check(shared.list[1].code == 999, "list sharing: view sees source changes");

    std::vector<rpg::EventCommand> temporary(2);
    temporary[0].code = 355;
    temporary[1].code = 0;
    const rpg::EventCommand *buffer = temporary.data();
    game::Interpreter owned;
    owned.g = &g;
    owned.setup(std::move(temporary), 3, 0);
    check(owned.running && owned.list.size() == 2, "list sharing: rvalue setup size");
    check(static_cast<const std::vector<rpg::EventCommand> &>(owned.list).data() == buffer,
          "list sharing: rvalue setup takes ownership without a copy");

    // A transfer copies the running list before setupMap frees the old map.
    std::vector<rpg::EventCommand> pageCommands(2);
    pageCommands[0].code = 201;
    pageCommands[1].code = 0;
    g.mapInterp.g = &g;
    g.mapInterp.setup(pageCommands, 5, 0);
    check(static_cast<const std::vector<rpg::EventCommand> &>(g.mapInterp.list).data() ==
              pageCommands.data(),
          "list sharing: map interpreter initially views the list");
    g.transferMap = 10;
    g.transferX = 4;
    g.transferY = 10;
    g.transferDir = 2;
    g.applyTransfer();
    check(g.mapId == 10 && g.db.isMapCached(10), "list sharing: transfer loads the new map");
    check(!g.db.isMapCached(9), "list sharing: transfer frees the old map");
    check(g.mapInterp.running && g.mapInterp.list.size() == 2,
          "list sharing: transfer keeps the running interpreter");
    check(static_cast<const std::vector<rpg::EventCommand> &>(g.mapInterp.list).data() !=
              pageCommands.data(),
          "list sharing: transfer detaches the list from old storage");
    pageCommands.clear();
    check(g.mapInterp.list[0].code == 201 && g.mapInterp.list[1].code == 0,
          "list sharing: detached list keeps its commands");
    if (g_failures == before) std::cout << "ok   list sharing\n";
}

void testChoiceCancel(const std::string &fixture) {
    int before = g_failures;
    std::string error;
    game::Game g;
    check(startGame(g, fixture, error), "choice cancel: load fixture: " + error);
    g.quiet = true;
    g.interactive = true;

    int answer = -1;
    check(!g.choose({"Yes", "No"}, answer, 2), "choice cancel: cancel type 2 opens");
    g.cancelChoice();
    check(g.choose({"Yes", "No"}, answer, 2) && answer == 1,
          "choice cancel: cancel type 2 picks second choice (No)");

    answer = -1;
    check(!g.choose({"Get up"}, answer, 5), "choice cancel: cancel type 5 opens");
    g.cancelChoice();
    check(g.choose({"Get up"}, answer, 5) && answer == 4,
          "choice cancel: cancel type 5 gives the When Cancel branch value 4");

    answer = -1;
    check(!g.choose({"Yes", "No"}, answer, 0), "choice cancel: cancel-disabled opens");
    g.cancelChoice();
    check(!g.choose({"Yes", "No"}, answer, 0),
          "choice cancel: Cancel is ignored when cancel is disallowed");
    g.moveChoice(1);
    g.acceptChoice();
    check(g.choose({"Yes", "No"}, answer, 0) && answer == 1,
          "choice cancel: Ok after ignored Cancel picks the cursor");

    // The interpreter passes Show Choices parameter 1 to the branch: scripted
    // answer 4 must reach the 403 body only when a cancel type is set.
    auto runPage = [&](int cancelType, int scripted, const std::string &want,
                       const std::string &what) {
        g.interactive = false;
        g.choiceQueue = {scripted};
        g.transcript.clear();
        std::vector<rpg::EventCommand> cmds;
        auto add = [&](int code, int indent, std::vector<VPtr> params) {
            rpg::EventCommand c;
            c.code = code;
            c.indent = indent;
            c.parameters = std::move(params);
            cmds.push_back(std::move(c));
        };
        add(102, 0, {arrayParam({strParam("Yes"), strParam("No")}), intParam(cancelType)});
        add(402, 0, {intParam(0), strParam("Yes")});
        add(101, 1, {strParam(""), intParam(0), intParam(0), intParam(2)});
        add(401, 1, {strParam("Yes branch")});
        add(0, 1, {});
        add(402, 0, {intParam(1), strParam("No")});
        add(101, 1, {strParam(""), intParam(0), intParam(0), intParam(2)});
        add(401, 1, {strParam("No branch")});
        add(0, 1, {});
        add(403, 0, {});
        add(101, 1, {strParam(""), intParam(0), intParam(0), intParam(2)});
        add(401, 1, {strParam("Cancel branch")});
        add(0, 1, {});
        add(404, 0, {});
        add(0, 0, {});
        game::Interpreter interp;
        interp.g = &g;
        interp.setup(std::move(cmds), 0, 0);
        for (int i = 0; i < 200 && interp.running; ++i) interp.update();
        bool found = false;
        for (const std::string &line : g.transcript)
            if (line == want) found = true;
        check(found && !interp.running, what);
        check(g.choiceQueue.empty(), what + " (answer used once)");
    };
    runPage(5, 4, "Cancel branch", "choice cancel: when cancel runs the 403 branch");
    runPage(5, 1, "No branch", "choice cancel: answer 1 runs the second 402 branch");
    runPage(2, 4, "No branch", "choice cancel: scripted cancel maps to cancel type 2");
    runPage(0, 0, "Yes branch", "choice cancel: answer 0 still runs the first 402 branch");
    g.interactive = false;
    if (g_failures == before) std::cout << "ok   choice cancel\n";
}

fs::path makeTempDir() {
    std::error_code ec;
    fs::path base = fs::temp_directory_path(ec);
    if (base.empty()) base = ".";
    std::random_device random;
    for (int attempt = 0; attempt < 100; ++attempt) {
        fs::path dir = base / ("whiteout-game-tests-" + std::to_string(random()) + "-" +
                               std::to_string(attempt));
        if (fs::create_directories(dir, ec) && !ec) return dir;
    }
    return fs::path();
}

bool writeTextFile(const fs::path &path, const std::string &text) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
    return out.good();
}

void testTranslation(const std::string &fixture) {
    int before = g_failures;
    fs::path tmp = makeTempDir();
    check(!tmp.empty(), "translation: create temporary folder");
    if (tmp.empty()) return;
    std::error_code ec;
    const fs::path gameRoot = tmp / "game";
    const fs::path dataDir = gameRoot / "Data";
    const fs::path translations = gameRoot / "Translations";
    const fs::path settingsDir = tmp / "settings";
    fs::create_directories(dataDir, ec);
    fs::create_directories(translations, ec);
    fs::create_directories(settingsDir, ec);

    // File lookup for the Game.ini language option.
    check(writeTextFile(translations / "german.json", "{}"),
          "translation: write lookup file");
    check(game::translationDisabled("") && game::translationDisabled("off") &&
              game::translationDisabled("NONE") && game::translationDisabled("Original") &&
              !game::translationDisabled("german"),
          "translation: off, none, original and empty disable translation");
    check(game::findTranslationFile("german", dataDir.string(), settingsDir.string()) ==
              (translations / "german.json").string(),
          "translation: language name finds Translations/NAME.json next to Data");
    check(game::findTranslationFile("Translations/german.json", dataDir.string(), "") ==
              (translations / "german.json").string(),
          "translation: relative path resolves from the game folder");
    check(game::findTranslationFile((translations / "german.json").string(), "", "") ==
              (translations / "german.json").string(),
          "translation: absolute path is used as it is");
    check(writeTextFile(settingsDir / "french.json", "{}"),
          "translation: write settings-folder file");
    check(game::findTranslationFile("french", dataDir.string(), settingsDir.string()) ==
              (settingsDir / "french.json").string(),
          "translation: language file can sit next to game_settings.ini");
    check(game::findTranslationFile("missing", dataDir.string(), settingsDir.string()).empty(),
          "translation: unknown language finds no file");
    check(game::findTranslationFile("off", dataDir.string(), settingsDir.string()).empty(),
          "translation: off language finds no file");

    const std::string longLine =
        "This is a long translated line that must wrap inside the message window because it "
        "is much wider than the text area of the box.";
    const std::string longPage(300, 'a');
    const std::string fullPage(256, 'a');
    const fs::path jsonPath = translations / "german.json";
    std::string json = "{\n  \"format\": 1,\n  \"game\": \"Synthetic Smoke Fixture\",\n  \"strings\": [\n";
    json += "    {\"source\":\"New Game\",\"translation\":\"Neues Spiel\"},\n";
    json += "    {\"source\":\"Continue\",\"translation\":\"Weiter\"},\n";
    json += "    {\"source\":\"Quit\",\"translation\":\"\"},\n";
    json += "    {\"source\":\"Quit\",\"translation\":\"Beenden\"},\n";
    json += "    {\"source\":\"You chose yes.\",\"translation\":\"" + longLine + "\"},\n";
    json += "    {\"source\":\"Yes\",\"translation\":\"Ja\"},\n";
    json += "    {\"source\":\"No\",\"translation\":\"Nein\"},\n";
    json += "    {\"source\":\"    Centred line\",\"translation\":\"Centred line\"},\n";
    json += "    {\"source\":\"Two lines\",\"translation\":\"First\\nSecond\"},\n";
    json += "    {\"source\":\"Long page\",\"translation\":\"" + longPage + "\"},\n";
    json += "    {\"source\":\"Full page\",\"translation\":\"" + fullPage + "\"},\n";
    json += "    {\"source\":\"Old line\",\"translation\":\"Alt\",\"obsolete\":true},\n";
    json += "    {\"source\":\"Empty line\",\"translation\":\"\"},\n";
    json += "    {\"source\":\"Padded line\",\"translation\":\"Mit Rand\"},\n";
    json += "    {\"source\":\"Press OK to go on.\",\"translation\":\"Weiter mit OK.\"},\n";
    json += "    {\"source\":\"  Exact wins\",\"translation\":\"Genau\"},\n";
    json += "    {\"source\":\"Exact wins\",\"translation\":\"Falsch\"}\n  ]\n}\n";
    check(writeTextFile(jsonPath, json), "translation: write translation JSON");

    const fs::path iniPath = settingsDir / "game_settings.ini";
    check(writeTextFile(iniPath, "[Whiteout]\nLanguage=" + jsonPath.string() + "\n"),
          "translation: write Game.ini language option");

    game::Game g;
    g.iniStorePath = iniPath.string();
    g.saveDir = (tmp / "Saves").string();
    std::string error;
    check(g.load(fixture, error), "translation: load fixture with Game.ini language: " + error);
    check(g.language == jsonPath.string(), "translation: language value is kept");
    check(g.translationError.empty(), "translation: no load error: " + g.translationError);
    check(g.translation.path == jsonPath.string(), "translation: JSON file path is loaded");
    check(g.translation.strings == 14,
          "translation: usable translated string count: " + std::to_string(g.translation.strings));
    check(g.translation.active(), "translation: table is active");
    check(g.localizeText("New Game") == "Neues Spiel" &&
              g.localizeText("You chose yes.") == longLine && g.localizeText("Quit") == "Beenden",
          "translation: source strings resolve to their translations");
    check(g.localizeText("Old line") == "Old line" &&
              g.localizeText("Empty line") == "Empty line" &&
              g.localizeText("Not in file") == "Not in file",
          "translation: obsolete, empty and unknown rows keep the source text");
    check(game::translationVisibleKey("  \\|\\>\\C[7]    Two   spaces ") == "Two spaces" &&
              game::translationVisibleKey("\\V[5] gold") == "gold" &&
              game::translationVisibleKey("First\\nSecond") == "First Second" &&
              game::translationVisibleKey("   ") == "",
          "translation: visible key drops message codes and extra spaces");
    check(g.localizeText("    Padded line") == "Mit Rand" &&
              g.localizeText("\\|\\>\\C[7]         Press OK to go on.") == "Weiter mit OK.",
          "translation: a row written with the visible text matches coded lines");
    check(g.localizeText("  Exact wins") == "Genau" && g.localizeText("Exact wins") == "Falsch",
          "translation: an exact row wins over a visible-text row");

    // Dialogue wrapping and paging: the window text area is 512 px wide, or
    // 400 px with a face. The default Unifont width is 8 px for Latin text.
    g.quiet = true;
    g.interactive = true;
    check(g.showMessage({"You chose yes."}), "translation: show translated message");
    check(g.messageBox.active && g.messageBox.lines.size() >= 2,
          "translation: long translated line wraps to several lines");
    bool fits = true, clean = true;
    for (const std::string &line : g.messageBox.lines) {
        if (line.size() > 64) fits = false;
        if (!line.empty() && (line.front() == ' ' || line.back() == ' ')) clean = false;
    }
    check(fits && clean, "translation: wrapped lines fit the window and have no edge spaces");
    std::string joined;
    for (const std::string &line : g.messageBox.lines) joined += line;
    check(joined.find("long translated line") != std::string::npos &&
              joined.find("because it is much wider") != std::string::npos,
          "translation: wrapped lines keep the full text");

    g.showMessage({"You chose yes."}, "pics", 0);
    bool faceFits = true;
    for (const std::string &line : g.messageBox.lines)
        if (line.size() > 50) faceFits = false;
    check(g.messageBox.faceName == "pics" && g.messageBox.lines.size() >= 2 && faceFits,
          "translation: a face narrows the wrap width to 400 px");

    g.showMessage({"    Centred line"});
    check(g.messageBox.lines.size() == 1 && g.messageBox.lines[0] == "Centred line" &&
              g.messageBox.centerLine[0] == 1,
          "translation: a translated centred line stays centred");

    g.showMessage({"Two lines"});
    check(g.messageBox.lines.size() == 2 && g.messageBox.lines[0] == "First" &&
              g.messageBox.lines[1] == "Second" && g.messageBox.centerLine[1] == 0,
          "translation: an explicit newline in a translation starts a new line");

    g.showMessage({"    Padded line"});
    check(g.messageBox.lines.size() == 1 && g.messageBox.lines[0] == "Mit Rand" &&
              g.messageBox.centerLine[0] == 1,
          "translation: a visible-text match keeps a padded line centred");

    g.showMessage({"\\|\\>\\C[7]         Press OK to go on."});
    check(g.messageBox.lines.size() == 1 && g.messageBox.lines[0] == "Weiter mit OK." &&
              g.messageBox.centerLine[0] == 1,
          "translation: a visible-text match works for a coded centred line");

    // With a translation JSON active, the whole message uses the wrapped
    // layout, also for lines that have no row in the file.
    const std::string originalLong(300, 'b');
    g.showMessage({originalLong});
    check(g.messageBox.lines.size() == 5,
          "translation: untranslated lines wrap while a translation is active");
    std::string originalJoined;
    for (const std::string &line : g.messageBox.lines) originalJoined += line;
    check(originalJoined == originalLong,
          "translation: wrapping an untranslated line keeps its full text");

    // Five wrapped lines scroll to a second page (four lines per page).
    g.showMessage({"Long page"});
    check(g.messageBox.lines.size() == 5 && g.messageBox.page == 0,
          "translation: long text wraps to five lines on the first page");
    g.acceptMessage();   // finish typing the first page
    check(g.messageBox.done && g.messageBox.page == 0,
          "translation: first accept finishes typing the page");
    g.acceptMessage();   // go to the next page
    check(g.messageBox.active && g.messageBox.page == 4 && !g.messageBox.done,
          "translation: next accept scrolls to the remaining line");
    g.acceptMessage();   // finish typing the remaining line
    g.acceptMessage();   // close the window
    check(!g.messageBox.active, "translation: a page after the last wrapped line closes the message");

    // Show Text followed by Input Number: a long translation that wraps past
    // four lines must show its later pages before the number window opens.
    g.messageBox = {};
    g.numberInput = {};
    {
        std::vector<rpg::EventCommand> cmds;
        auto add = [&](int code, std::vector<VPtr> params) {
            rpg::EventCommand c;
            c.code = code;
            c.parameters = std::move(params);
            cmds.push_back(std::move(c));
        };
        add(101, {strParam(""), intParam(0), intParam(0), intParam(2)});
        add(401, {strParam("Long page")});
        add(103, {intParam(5), intParam(2)});
        add(0, {});
        game::Interpreter interp;
        interp.g = &g;
        interp.setup(std::move(cmds), 0, 0);
        interp.update();
        check(g.messageBox.active && g.messageBox.numberPending &&
                  g.messageBox.lines.size() == 5,
              "translation: Show Text + Input Number waits on wrapped pages");
        for (int i = 0; i < 400 && !g.messageBox.done; ++i) g.updateMessage();
        g.updateMessage();
        check(g.messageBox.done && g.messageBox.page == 0 && !g.numberInput.active,
              "translation: wrapped Show Text does not open Input Number on page 1");
        g.acceptMessage();
        check(g.messageBox.page == 4 && !g.numberInput.active,
              "translation: Show Text + Input Number scrolls to the next page");
        for (int i = 0; i < 400 && !g.messageBox.done; ++i) g.updateMessage();
        g.updateMessage();
        check(g.numberInput.active && g.numberInput.variableId == 5 &&
                  g.numberInput.digits == 2 && !g.messageBox.numberPending,
              "translation: Input Number opens after the last wrapped page");
        g.numberInput.number = 42;
        g.acceptNumberInput();
        check(!g.numberInput.active && !g.messageBox.active,
              "translation: confirming the number closes the message");
        check(g.variables[5] == 42, "translation: Input Number writes its variable");
        interp.update();
        check(!interp.running, "translation: the event finishes after the number input");
    }

    // A translation that fills the last page with four lines leaves no row
    // for Input Number; the number window gets its own page instead.
    g.messageBox = {};
    g.numberInput = {};
    {
        std::vector<rpg::EventCommand> cmds;
        auto add = [&](int code, std::vector<VPtr> params) {
            rpg::EventCommand c;
            c.code = code;
            c.parameters = std::move(params);
            cmds.push_back(std::move(c));
        };
        add(101, {strParam(""), intParam(0), intParam(0), intParam(2)});
        add(401, {strParam("Full page")});
        add(103, {intParam(5), intParam(2)});
        add(0, {});
        game::Interpreter interp;
        interp.g = &g;
        interp.setup(std::move(cmds), 0, 0);
        interp.update();
        check(g.messageBox.active && g.messageBox.numberPending &&
                  g.messageBox.lines.size() == 4,
              "translation: full-page Show Text + Input Number has four wrapped lines");
        for (int i = 0; i < 400 && !g.messageBox.done; ++i) g.updateMessage();
        g.updateMessage();
        check(g.messageBox.done && g.messageBox.page == 0 && !g.numberInput.active,
              "translation: a full last page waits for input before the number window");
        g.acceptMessage();
        check(g.messageBox.active && g.messageBox.page == 4 &&
                  g.messageBox.lines.size() == 4 && !g.numberInput.active,
              "translation: Input Number gets its own page after a full last page");
        g.updateMessage();
        check(g.numberInput.active && g.numberInput.variableId == 5 &&
                  g.numberInput.digits == 2 &&
                  g.messageBox.page == static_cast<int>(g.messageBox.lines.size()),
              "translation: the number row opens on the empty page");
        g.numberInput.number = 7;
        g.acceptNumberInput();
        check(!g.numberInput.active && !g.messageBox.active,
              "translation: confirming the number closes the full-page message");
        check(g.variables[5] == 7, "translation: full-page Input Number writes its variable");
        interp.update();
        check(!interp.running, "translation: the event finishes after the full-page number input");
    }

    // Show Text followed by Show Choices: a long translation shows all its
    // wrapped pages before the choice window opens.
    g.messageBox = {};
    g.choiceBox = {};
    g.numberInput = {};
    {
        std::vector<rpg::EventCommand> cmds;
        auto add = [&](int code, std::vector<VPtr> params) {
            rpg::EventCommand c;
            c.code = code;
            c.parameters = std::move(params);
            cmds.push_back(std::move(c));
        };
        add(101, {strParam(""), intParam(0), intParam(0), intParam(2)});
        add(401, {strParam("Long page")});
        add(102, {arrayParam({strParam("Yes"), strParam("No")}), intParam(0)});
        add(402, {intParam(0), strParam("Yes")});
        add(0, {});
        add(402, {intParam(1), strParam("No")});
        add(0, {});
        add(404, {});
        add(0, {});
        game::Interpreter interp;
        interp.g = &g;
        interp.setup(std::move(cmds), 0, 0);
        interp.update();
        check(g.messageBox.active && !g.choiceBox.active &&
                  g.messageBox.lines.size() == 5,
              "translation: Show Text + Show Choices opens the pages first");
        interp.update();
        check(!g.choiceBox.active, "translation: choices wait while the message is open");
        g.acceptMessage();   // finish typing the first page
        g.acceptMessage();   // scroll to the second page
        check(g.messageBox.active && g.messageBox.page == 4 && !g.choiceBox.active,
              "translation: choices wait for the second wrapped page");
        interp.update();
        check(!g.choiceBox.active, "translation: choices stay closed during page 2");
        g.acceptMessage();   // finish typing the remaining line
        g.acceptMessage();   // close the message
        check(!g.messageBox.active, "translation: the last wrapped page closes the message");
        interp.update();
        check(g.choiceBox.active && g.choiceBox.options.size() == 2 &&
                  g.choiceBox.options[0] == "Ja" && g.choiceBox.options[1] == "Nein",
              "translation: choices open after the last wrapped page");
        g.acceptChoice();
        interp.update();
        check(!interp.running && !g.choiceBox.active,
              "translation: the choice answer ends the event");
    }

    // The client sets measureText to the renderer's real font width.
    g.measureText = [](const std::string &text) { return static_cast<int>(text.size()) * 40; };
    g.showMessage({"You chose yes."});
    check(g.messageBox.lines.size() >= 2 && g.messageBox.lines[0].size() <= 12,
          "translation: measureText controls the wrap width");
    g.measureText = nullptr;

    int answer = -1;
    check(!g.choose({"Yes", "No"}, answer, 0), "translation: choice opens");
    check(g.choiceBox.options.size() == 2 && g.choiceBox.options[0] == "Ja" &&
              g.choiceBox.options[1] == "Nein",
          "translation: choice labels are translated");
    g.acceptChoice();
    check(g.choose({"Yes", "No"}, answer, 0) && answer == 0,
          "translation: choice answer still uses the list index");
    check(!g.choose({"    Yes", "No"}, answer, 0), "translation: padded choice opens");
    check(g.choiceBox.options.size() == 2 && g.choiceBox.options[0] == "Ja" &&
              g.choiceBox.options[1] == "Nein",
          "translation: choice labels match their visible text too");
    g.acceptChoice();
    check(g.choose({"    Yes", "No"}, answer, 0) && answer == 0,
          "translation: padded choice answer still uses the list index");

    // [Game] Language works as a fallback, and off turns translation off.
    check(writeTextFile(iniPath, "[Game]\nLanguage=" + jsonPath.string() + "\n"),
          "translation: write [Game] language option");
    game::Game fallback;
    fallback.iniStorePath = iniPath.string();
    fallback.saveDir = (tmp / "Saves").string();
    error.clear();
    check(fallback.load(fixture, error) && fallback.translation.active() &&
              fallback.localizeText("Continue") == "Weiter",
          "translation: [Game] Language also selects a translation");

    check(writeTextFile(iniPath, "[Whiteout]\nLanguage=off\n"),
          "translation: write off language option");
    game::Game off;
    off.iniStorePath = iniPath.string();
    off.saveDir = (tmp / "Saves").string();
    error.clear();
    check(off.load(fixture, error) && off.language.empty() && off.translation.path.empty() &&
              off.translationError.empty() && off.localizeText("Continue") == "Continue",
          "translation: Language=off keeps the original text");
    // Without an active translation JSON the original dialogue layout stays:
    // a long line keeps one row and padded lines keep their centring flag.
    off.quiet = true;
    off.interactive = true;
    const std::string offLong(300, 'd');
    off.showMessage({offLong});
    check(off.messageBox.lines.size() == 1 && off.messageBox.lines[0] == offLong,
          "translation: no translation keeps the original one-row dialogue layout");
    off.showMessage({"    Centred line"});
    check(off.messageBox.lines.size() == 1 && off.messageBox.lines[0] == "Centred line" &&
              off.messageBox.centerLine[0] == 1,
          "translation: no translation keeps the original centring");

    // A missing or malformed file never stops the game.
    check(writeTextFile(iniPath, "[Whiteout]\nLanguage=missing-language\n"),
          "translation: write missing language option");
    game::Game missing;
    missing.iniStorePath = iniPath.string();
    missing.saveDir = (tmp / "Saves").string();
    error.clear();
    check(missing.load(fixture, error) && !missing.translationError.empty() &&
              missing.translation.path.empty() && !missing.translation.active() &&
              missing.localizeText("Continue") == "Continue",
          "translation: a missing file warns and keeps the original text");

    const fs::path brokenPath = translations / "broken.json";
    check(writeTextFile(brokenPath, "{not json"), "translation: write broken JSON");
    check(writeTextFile(iniPath, "[Whiteout]\nLanguage=" + brokenPath.string() + "\n"),
          "translation: write broken language option");
    game::Game broken;
    broken.iniStorePath = iniPath.string();
    broken.saveDir = (tmp / "Saves").string();
    error.clear();
    check(broken.load(fixture, error) && !broken.translationError.empty() &&
              !broken.translation.active() && broken.localizeText("Continue") == "Continue",
          "translation: malformed JSON warns and keeps the original text");

    // UTF-8 byte order mark files (Notepad "UTF-8 with BOM") load too.
    const fs::path bomPath = translations / "bom.json";
    check(writeTextFile(bomPath, std::string("\xEF\xBB\xBF") +
                                     "{\"format\":1,\"strings\":[{\"source\":\"Continue\","
                                     "\"translation\":\"Weiter\"}]}"),
          "translation: write BOM JSON");
    check(writeTextFile(iniPath, "[Whiteout]\nLanguage=" + bomPath.string() + "\n"),
          "translation: write BOM language option");
    game::Game bom;
    bom.iniStorePath = iniPath.string();
    bom.saveDir = (tmp / "Saves").string();
    error.clear();
    check(bom.load(fixture, error) && bom.translationError.empty() &&
              bom.localizeText("Continue") == "Weiter",
          "translation: UTF-8 BOM JSON loads");

    fs::remove_all(tmp, ec);
    if (g_failures == before) std::cout << "ok   translation runtime\n";
}

void testDebugWarpGraphic(const std::string &fixture) {
    int before = g_failures;
    std::string error;
    game::Game g;
    check(startGame(g, fixture, error), "debug warp graphic: load fixture: " + error);
    g.quiet = true;

    // A move route graphic (Change Graphic on the player) survives a warp.
    g.playerMv.hasGraphic = true;
    g.playerMv.graphicName = "hero";
    g.playerMv.graphicIndex = 3;
    check(g.debugWarp(10), "debug warp graphic: warp with move route sheet");
    check(g.playerMv.hasGraphic && g.playerMv.graphicName == "hero" &&
              g.playerMv.graphicIndex == 3,
          "debug warp graphic: player move route sheet is kept");

    // Without a move route sheet and with actor 1's empty sheet (the real
    // Actors.rvdata state), the leader falls back to the intro sheet "01".
    g.playerMv = game::MoveState{};
    const int leaderId = g.party.empty() ? 1 : g.party[0];
    check(leaderId > 0 && leaderId < static_cast<int>(g.db.actors.size()),
          "debug warp graphic: leader actor exists");
    if (leaderId > 0 && leaderId < static_cast<int>(g.db.actors.size())) {
        g.db.actors[leaderId].characterName.clear();
        g.db.actors[leaderId].characterIndex = 0;
    }
    check(g.debugWarp(9), "debug warp graphic: warp without a sheet");
    const rpg::Actor *leader = g.db.actor(leaderId);
    check(leader && leader->characterName == "01" && leader->characterIndex == 0,
          "debug warp graphic: empty leader sheet gets the fallback sheet 01");

    // An existing actor sheet is left alone.
    g.playerMv = game::MoveState{};
    if (leaderId > 0 && leaderId < static_cast<int>(g.db.actors.size())) {
        g.db.actors[leaderId].characterName = "13";
        g.db.actors[leaderId].characterIndex = 2;
    }
    check(g.debugWarp(10), "debug warp graphic: warp with actor sheet");
    leader = g.db.actor(leaderId);
    check(leader && leader->characterName == "13" && leader->characterIndex == 2,
          "debug warp graphic: actor sheet is kept");
    check(!g.playerMv.hasGraphic, "debug warp graphic: no override for an actor sheet");
    if (g_failures == before) std::cout << "ok   debug warp graphic\n";
}

} // namespace

int main(int argc, char **argv) {
    std::string fixture = argc > 1 ? argv[1] : "tests/fixture";
    std::error_code ec;
    fixture = fs::absolute(fixture, ec).string();
    if (!fs::is_regular_file(fs::path(fixture) / "System.rvdata")) {
        std::cerr << "error: missing synthetic fixture: " << fixture << "\n";
        return 2;
    }
    testMapEviction(fixture);
    testEventIndex(fixture);
    testListSharing(fixture);
    testChoiceCancel(fixture);
    testTranslation(fixture);
    testDebugWarpGraphic(fixture);
    if (g_failures != 0) {
        std::cerr << "game tests: " << g_failures << " failed\n";
        return 1;
    }
    std::cout << "game tests: all passed\n";
    return 0;
}
