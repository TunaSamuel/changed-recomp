// Synthetic tests for player dash input and map rules.
//
// These tests use tests/fixture, so they need no game data. Run them with
// `make test` or `./build/dash_tests tests/fixture`.
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <string>

#include "game/game.h"

namespace fs = std::filesystem;

namespace {

int g_failures = 0;

void check(bool okay, const std::string &what) {
    if (okay) return;
    std::cerr << "FAIL: " << what << "\n";
    ++g_failures;
}

constexpr uint32_t kButtonA = 1u << game::Game::kVxButtonA;

bool startGame(game::Game &g, const std::string &fixture, std::string &error) {
    g.saveDir = fixture + "/Saves";   // these tests never write saves
    if (!g.load(fixture, error)) return false;
    g.newGame();
    return true;
}

void testDash(const std::string &fixture) {
    int before = g_failures;
    std::string error;
    game::Game g;
    check(startGame(g, fixture, error), "dash: load fixture: " + error);
    check(g.map && !g.map->disableDashing, "dash: test room allows dashing");

    // Walking one tile takes 16 ticks at move speed 4 (16 units per tick).
    g.placePlayer(4, 10, 6);
    g.movePlayer(6);
    for (int i = 0; i < 15; ++i) g.updatePlayer();
    check(g.playerMoving(), "walk: still moving after 15 ticks");
    g.updatePlayer();
    check(!g.playerMoving() && g.playerX == 5, "walk: one tile takes 16 ticks");

    // Holding VX button A runs: 32 units per tick, so 8 ticks per tile.
    g.placePlayer(4, 10, 6);
    g.heldButtons = kButtonA;
    check(g.playerDashing(), "dash: button A held on a normal map");
    g.movePlayer(6);
    for (int i = 0; i < 7; ++i) g.updatePlayer();
    check(g.playerMoving(), "dash: still moving after 7 ticks");
    g.updatePlayer();
    check(!g.playerMoving() && g.playerX == 5, "dash: one tile takes 8 ticks");

    // The walk animation also runs one speed level faster: the pattern
    // changes on tick 6 instead of tick 7.
    g.placePlayer(4, 10, 6);
    g.heldButtons = 0;
    g.movePlayer(6);
    for (int i = 0; i < 6; ++i) g.updatePlayer();
    check(g.playerMv.pattern == 1, "walk: pattern holds for 6 ticks");
    g.updatePlayer();
    check(g.playerMv.pattern == 2, "walk: pattern advances on tick 7");

    g.placePlayer(4, 10, 6);
    g.heldButtons = kButtonA;
    g.movePlayer(6);
    for (int i = 0; i < 5; ++i) g.updatePlayer();
    check(g.playerMv.pattern == 1, "dash: pattern holds for 5 ticks");
    g.updatePlayer();
    check(g.playerMv.pattern == 2, "dash: pattern advances on tick 6");

    // Dash is checked every tick: releasing A mid-step keeps the distance
    // already covered and finishes the step at walking speed.
    g.placePlayer(4, 10, 6);
    g.heldButtons = kButtonA;
    g.movePlayer(6);
    for (int i = 0; i < 4; ++i) g.updatePlayer();   // 4 * 32 = 128 units
    g.heldButtons = 0;
    for (int i = 0; i < 7; ++i) g.updatePlayer();   // 128 + 7 * 16 = 240
    check(g.playerMoving(), "dash release: still moving after 240 units");
    g.updatePlayer();                               // 240 + 16 = 256
    check(!g.playerMoving() && g.playerX == 5,
          "dash release: step finishes on tick 12");

    // A forced move route keeps the normal speed even while A is held.
    g.placePlayer(4, 10, 6);
    rpg::MoveRoute route;
    rpg::MoveCommand stepRight;
    stepRight.code = 3;   // Move Right
    route.list.push_back(stepRight);
    g.forceMoveRoute(-1, 0, route);
    check(g.playerMv.routeForcing && g.playerX == 5, "dash: forced route starts");
    g.heldButtons = kButtonA;
    check(!g.playerDashing(), "dash: forced move route disables dashing");
    for (int i = 0; i < 15; ++i) g.updatePlayer();
    check(g.playerMoving(), "forced route: still moving after 15 ticks");
    g.updatePlayer();
    check(!g.playerMoving() && g.playerX == 5 && !g.playerMv.routeForcing,
          "forced route: one tile takes 16 ticks");
    g.heldButtons = 0;

    // Map 10 has "Disable Dashing" set, as some maps in the game do.
    g.setupMap(10);
    g.placePlayer(4, 10, 6);
    g.heldButtons = kButtonA;
    check(g.map && g.map->disableDashing, "dash: disable-dashing map flag is read");
    check(!g.playerDashing(), "dash: disabled map ignores button A");
    g.movePlayer(6);
    for (int i = 0; i < 15; ++i) g.updatePlayer();
    check(g.playerMoving(), "disable-dashing map: still moving after 15 ticks");
    g.updatePlayer();
    check(!g.playerMoving() && g.playerX == 5,
          "disable-dashing map: one tile takes 16 ticks");

    if (g_failures == before) std::cout << "ok   player dash\n";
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
    testDash(fixture);
    if (g_failures != 0) {
        std::cerr << "dash tests: " << g_failures << " failed\n";
        return 1;
    }
    std::cout << "dash tests: all passed\n";
    return 0;
}
