// Tests for the playtest recorder/replay parser, bug report writer and the
// transfer timing state machine. They use the synthetic fixture and need no
// game data or display. Run with `make test` or
// `./build/playtest_tests tests/fixture`.
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <sstream>
#include <string>

#include "app/playtest.h"
#include "game/game.h"

namespace fs = std::filesystem;

namespace {

int g_failures = 0;

void check(bool okay, const std::string &what) {
    if (okay) return;
    std::cerr << "FAIL: " << what << "\n";
    ++g_failures;
}

fs::path makeTempDir() {
    std::error_code ec;
    fs::path base = fs::temp_directory_path(ec);
    if (base.empty()) base = ".";
    std::random_device random;
    for (int attempt = 0; attempt < 100; ++attempt) {
        fs::path dir = base / ("whiteout-playtest-tests-" + std::to_string(random()) + "-" +
                               std::to_string(attempt));
        if (fs::create_directories(dir, ec) && !ec) return dir;
    }
    return fs::path();
}

std::string readText(const fs::path &path) {
    std::ifstream in(path, std::ios::binary);
    std::ostringstream out;
    out << in.rdbuf();
    return out.str();
}

bool writeText(const fs::path &path, const std::string &text) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
    return static_cast<bool>(out);
}

// Gameplay action indices in platform::Action order (Up..ButtonR).
uint32_t bit(int action) {
    return 1u << action;
}
constexpr int kUp = 0, kDown = 1, kRight = 3;
constexpr int kOk = 4, kShift = 6;

} // namespace

int main(int argc, char **argv) {
    const std::string fixture = argc > 1 ? argv[1] : "tests/fixture";
    fs::path dir = makeTempDir();
    if (dir.empty()) {
        std::cerr << "error: cannot create a temporary folder\n";
        return 2;
    }

    // Recorder -> ReplayData round trip, including JSON escaping and ignored
    // trace lines.
    {
        int before = g_failures;
        fs::path path = dir / "record.jsonl";
        playtest::Recorder recorder;
        std::string error;
        check(recorder.open(path.string(), error), "recorder: open: " + error);
        playtest::RecordHeader header;
        header.seed = 777;
        header.directStart = true;
        header.mapId = 9;
        header.x = 4;
        header.y = 10;
        header.saveSlot = 2;
        header.saveCount = 3;
        header.saveDir = "/tmp/save dir";
        header.playerName = "Col\"in\\";
        header.guideMode = 2;
        recorder.writeHeader(header);
        playtest::InputMasks m1;
        m1.down = bit(kRight) | bit(kShift);
        m1.pressed = bit(kRight);
        recorder.writeInput(0, 0, m1);
        recorder.writeInput(1, 1, playtest::InputMasks{});
        recorder.writeScene(2, 2, "save", 1);
        recorder.writeEnd(10, 11);
        recorder.close();

        std::string text = readText(path);
        check(text.find("\"type\":\"record\",\"version\":1,\"seed\":777") != std::string::npos,
              "recorder: header");
        check(text.find("\"save_slot\":2,\"save_count\":3") != std::string::npos,
              "recorder: save slot in header");
        check(text.find("\"down\":[\"Right\",\"Shift\"],\"pressed\":[\"Right\"]") !=
                  std::string::npos,
              "recorder: input masks");
        check(text.find("\"action\":\"save\",\"slot\":1") != std::string::npos,
              "recorder: scene line");
        check(text.find("\"type\":\"recording_end\",\"steps\":10,\"frames\":11") !=
                  std::string::npos,
              "recorder: end line");

        playtest::ReplayData replay;
        check(playtest::loadReplay(path.string(), replay, error),
              "replay: load recorded file: " + error);
        check(replay.header.version == 1 && replay.header.seed == 777,
              "replay: header seed/version");
        check(replay.header.directStart && !replay.header.titleStart &&
                  replay.header.mapId == 9 && replay.header.x == 4 && replay.header.y == 10,
              "replay: header start position");
        check(replay.header.saveSlot == 2 && replay.header.saveDir == "/tmp/save dir" &&
                  replay.header.playerName == "Col\"in\\" && replay.header.guideMode == 2,
              "replay: header save slot, path, name and guide mode");
        check(replay.inputs.size() == 1, "replay: empty input line is not stored");
        playtest::InputMasks got = replay.at(0);
        check(got.down == m1.down && got.pressed == m1.pressed, "replay: masks at step 0");
        check(!replay.at(1).any() && !replay.at(99).any(), "replay: missing steps are empty");
        check(replay.endSteps == 10 && replay.endFrames == 11, "replay: end line");
        if (g_failures == before) std::cout << "ok   recorder and replay round-trip\n";
    }

    // Trace lines are kept for --verify; malformed inputs and bad headers are rejected.
    {
        int before = g_failures;
        fs::path path = dir / "trace.jsonl";
        check(writeText(path,
                        "{\"type\":\"map\",\"frame\":0,\"map\":9}\n"
                        "{\"type\":\"record\",\"version\":1,\"seed\":55,\"start\":\"title\","
                        "\"map\":-1,\"x\":0,\"y\":0,\"save_slot\":-1,\"save_dir\":\"\","
                        "\"player_name\":\"\",\"guide_mode\":0}\n"
                        "{\"type\":\"cmd\",\"frame\":1,\"code\":201}\n"
                        "{\"type\":\"text\",\"frame\":1,\"text\":\"hi\"}\n"
                        "{\"type\":\"state\",\"phase\":\"start\",\"frame\":0}\n"
                        "{\"type\":\"scene\",\"step\":4,\"frame\":4,\"action\":\"load\",\"slot\":0}\n"
                        "{\"type\":\"input\",\"step\":4,\"frame\":4,"
                        "\"down\":[\"Up\",\"Ok\"],\"pressed\":[\"Ok\"]}\n"),
              "replay parser: write trace file");
        playtest::ReplayData replay;
        std::string error;
        check(playtest::loadReplay(path.string(), replay, error),
              "replay parser: trace lines accepted: " + error);
        check(replay.header.titleStart && !replay.header.directStart &&
                  replay.header.seed == 55 && replay.header.guideMode == 0,
              "replay parser: title header");
        check(replay.traceLines.size() == 5 &&
                  replay.traceLines[0] == "{\"type\":\"map\",\"frame\":0,\"map\":9}" &&
                  replay.traceLines[4].find("\"type\":\"scene\"") != std::string::npos,
              "replay parser: trace and scene lines kept in order");
        check(playtest::sceneLine(4, 5, "save", 1) ==
                  "{\"type\":\"scene\",\"step\":4,\"frame\":5,\"action\":\"save\",\"slot\":1}",
              "replay parser: scene line format");
        check(replay.at(4).down == (bit(kUp) | bit(kOk)) &&
                  replay.at(4).pressed == bit(kOk),
              "replay parser: input line after trace lines");

        fs::path badAction = dir / "bad-action.jsonl";
        check(writeText(badAction,
                        "{\"type\":\"record\",\"version\":1,\"seed\":1,\"start\":\"title\"}\n"
                        "{\"type\":\"input\",\"step\":0,\"frame\":0,"
                        "\"down\":[\"Jump\"],\"pressed\":[]}\n"),
              "replay parser: write bad action file");
        error.clear();
        check(!playtest::loadReplay(badAction.string(), replay, error) &&
                  error.find("unknown action") != std::string::npos,
              "replay parser: unknown action is an error");

        fs::path badVersion = dir / "bad-version.jsonl";
        check(writeText(badVersion,
                        "{\"type\":\"record\",\"version\":2,\"seed\":1,\"start\":\"title\"}\n"),
              "replay parser: write bad version file");
        error.clear();
        check(!playtest::loadReplay(badVersion.string(), replay, error) &&
                  error.find("version") != std::string::npos,
              "replay parser: unsupported version is an error");

        fs::path noHeader = dir / "no-header.jsonl";
        check(writeText(noHeader, "{\"type\":\"state\",\"phase\":\"start\"}\n"),
              "replay parser: write no-header file");
        error.clear();
        check(!playtest::loadReplay(noHeader.string(), replay, error) &&
                  error.find("no record header") != std::string::npos,
              "replay parser: missing header is an error");

        fs::path noStart = dir / "no-start.jsonl";
        check(writeText(noStart, "{\"type\":\"record\",\"version\":1,\"seed\":1}\n"),
              "replay parser: write no-start file");
        error.clear();
        check(!playtest::loadReplay(noStart.string(), replay, error) &&
                  error.find("missing start mode") != std::string::npos,
              "replay parser: missing start mode is an error");

        fs::path duplicateHeader = dir / "duplicate-header.jsonl";
        check(writeText(duplicateHeader,
                        "{\"type\":\"record\",\"version\":1,\"seed\":1,\"start\":\"title\"}\n"
                        "{\"type\":\"record\",\"version\":1,\"seed\":2,\"start\":\"title\"}\n"),
              "replay parser: write duplicate-header file");
        error.clear();
        check(!playtest::loadReplay(duplicateHeader.string(), replay, error) &&
                  error.find("duplicate record header") != std::string::npos,
              "replay parser: duplicate header is an error");

        fs::path directNoPos = dir / "direct-no-pos.jsonl";
        check(writeText(directNoPos,
                        "{\"type\":\"record\",\"version\":1,\"seed\":1,\"start\":\"direct\","
                        "\"map\":9}\n"),
              "replay parser: write direct-no-pos file");
        error.clear();
        check(!playtest::loadReplay(directNoPos.string(), replay, error) &&
                  error.find("needs x and y") != std::string::npos,
              "replay parser: direct header without position is an error");

        fs::path missingPressed = dir / "missing-pressed.jsonl";
        check(writeText(missingPressed,
                        "{\"type\":\"record\",\"version\":1,\"seed\":1,\"start\":\"title\"}\n"
                        "{\"type\":\"input\",\"step\":0,\"frame\":0,\"down\":[\"Ok\"]}\n"),
              "replay parser: write missing-pressed file");
        error.clear();
        check(!playtest::loadReplay(missingPressed.string(), replay, error) &&
                  error.find("missing array for pressed") != std::string::npos,
              "replay parser: missing pressed array is an error");

        error.clear();
        check(!playtest::loadReplay((dir / "missing.jsonl").string(), replay, error) &&
                  !error.empty(),
              "replay parser: missing file is an error");
        if (g_failures == before) std::cout << "ok   replay parser errors and trace lines\n";
    }

    // Replay verification: matching lines and end counts pass; a changed line,
    // an early end, an extra line and a step or frame count mismatch report the
    // first difference.
    {
        int before = g_failures;
        playtest::ReplayData rec;
        rec.traceLines = {"{\"type\":\"map\",\"frame\":0,\"map\":9}",
                          "{\"type\":\"state\",\"phase\":\"start\",\"frame\":0}",
                          "{\"type\":\"scene\",\"step\":4,\"frame\":4,\"action\":\"save\",\"slot\":1}",
                          "{\"type\":\"state\",\"phase\":\"end\",\"frame\":4}"};
        rec.endSteps = 5;
        rec.endFrames = 6;
        std::string actual = rec.traceLines[0] + "\n" + rec.traceLines[1] + "\n" +
                             rec.traceLines[2] + "\n" + rec.traceLines[3] + "\n";
        playtest::ReplayVerifyResult ok = playtest::verifyReplayTrace(rec, actual, 5, 6);
        check(ok.ok && ok.matched == 4, "verify: matching trace and end counts");
        check(ok.report.find("4 trace lines") != std::string::npos, "verify: success report");

        std::string changed = actual;
        size_t pos = changed.find("\"slot\":1");
        changed.replace(pos, 8, "\"slot\":2");
        playtest::ReplayVerifyResult bad = playtest::verifyReplayTrace(rec, changed, 5, 6);
        check(!bad.ok && bad.matched == 2 &&
                  bad.report.find("line 3 differs") != std::string::npos &&
                  bad.report.find("recorded:") != std::string::npos &&
                  bad.report.find("replay:") != std::string::npos,
              "verify: first changed line is reported");

        std::string shortTrace = rec.traceLines[0] + "\n" + rec.traceLines[1] + "\n";
        playtest::ReplayVerifyResult early = playtest::verifyReplayTrace(rec, shortTrace, 5, 6);
        check(!early.ok && early.matched == 2 &&
                  early.report.find("line 3: replay ended early") != std::string::npos,
              "verify: replay that ended early is reported");

        std::string extraTrace = actual + rec.traceLines[0] + "\n";
        playtest::ReplayVerifyResult extra = playtest::verifyReplayTrace(rec, extraTrace, 5, 6);
        check(!extra.ok && extra.matched == 4 &&
                  extra.report.find("line 5: replay has an extra line") != std::string::npos,
              "verify: extra replay line is reported");

        playtest::ReplayVerifyResult stepMismatch = playtest::verifyReplayTrace(rec, actual, 4, 6);
        check(!stepMismatch.ok && stepMismatch.report.find("step count differs") != std::string::npos,
              "verify: step count mismatch is reported");
        playtest::ReplayVerifyResult frameMismatch = playtest::verifyReplayTrace(rec, actual, 5, 7);
        check(!frameMismatch.ok && frameMismatch.report.find("frame count differs") != std::string::npos,
              "verify: frame count mismatch is reported");
        // A recording without a recording_end line checks the trace only.
        playtest::ReplayData noEnd = rec;
        noEnd.endSteps = -1;
        noEnd.endFrames = -1;
        check(playtest::verifyReplayTrace(noEnd, actual, 99, 99).ok,
              "verify: no end line still checks the trace");
        if (g_failures == before) std::cout << "ok   replay verification\n";
    }

    // Mask text and input history cap.
    {
        int before = g_failures;
        check(playtest::maskText(0) == "-", "mask text: empty");
        check(playtest::maskText(bit(kUp) | bit(kOk)) ==
                  "Up,Ok",
              "mask text: names in action order");
        playtest::InputHistory history;
        playtest::InputMasks m;
        m.down = bit(kDown);
        for (int i = 0; i < 100; ++i) history.add(i, i, m);
        history.add(101, 101, playtest::InputMasks{});
        check(history.entries().size() == 80, "input history: capped at 80 nonzero entries");
        check(history.entries().front().step == 20 && history.entries().back().step == 99,
              "input history: keeps the newest entries");
        if (g_failures == before) std::cout << "ok   mask text and input history\n";
    }

    // Bug report: state, switches, variables, asset warnings and recent input.
    {
        int before = g_failures;
        game::Game g;
        g.assetDir = fixture;
        g.randomSeed = 4242;
        std::string error;
        check(g.load(fixture, error), "report: load fixture: " + error);
        g.newGame();
        g.setupMap(9);
        g.placePlayer(4, 10);
        g.switches[5] = true;
        g.variables[3] = 42;
        g.selfSwitches["1,2,A"] = true;
        g.fade = 128.0;
        g.graphicsBrightness = 64.0;
        g.transferPhase = 3;
        g.transferTimer = 7;
        g.transferFadeIn = true;
        g.transferNeedsSwitch = true;
        g.queuedTransfer = true;
        g.assets.image("Characters", "NoSuchSheet");
        g.assets.sound("BGM", "NoSuchSong");
        playtest::InputHistory history;
        playtest::InputMasks m;
        m.down = bit(kUp) | bit(kOk);
        m.pressed = bit(kOk);
        history.add(3, 4, m);

        playtest::ReportContext ctx;
        ctx.dataDir = fixture;
        ctx.assetDir = fixture;
        ctx.saveDir = "/tmp/report-saves";
        ctx.configPath = "/tmp/report.ini";
        ctx.screen = "map";
        ctx.recordPath = "/tmp/record.jsonl";
        ctx.replayPath = "/tmp/replay.jsonl";
        ctx.step = 9;
        ctx.uiFrame = 12;
        fs::path reportPath = dir / "report.txt";
        check(playtest::writeBugReport(reportPath.string(), g, ctx, history, error),
              "report: write: " + error);
        std::string text = readText(reportPath);
        auto has = [&](const std::string &needle) {
            check(text.find(needle) != std::string::npos, "report contains " + needle);
        };
        has("Whiteout bug report");
        has("seed: 4242");
        has("screen: map");
        has("frame: ");
        has("step: 9");
        has("recording: /tmp/record.jsonl");
        has("replay: /tmp/replay.jsonl");
        has("map: 9");
        has("Test Room");
        has("player: x=4 y=10");
        has("fade=128 graphics_brightness=64");
        has("transfer: phase=3 timer=7 fade_in=1 needs_switch=1 queued=1");
        has("switches on (1): 5");
        has("variables nonzero (1): 3=42");
        has("self switches on (1): 1,2,A");
        has("asset warnings: 2");
        has("image Characters/NoSuchSheet:");
        has("sound BGM/NoSuchSong:");
        has("recent input (1 nonzero step(s), newest last):");
        has("step 3 frame 4 down=Up,Ok pressed=Ok");
        if (g_failures == before) std::cout << "ok   bug report contents and asset warnings\n";
    }

    // Transfer Player: 30 frame fadeout on the old map, map switch, one map
    // update, 15 wait frames with no map update, then 30 fadein frames on the
    // new map and full brightness on the next normal frame.
    {
        int before = g_failures;
        game::Game g;
        g.assetDir = fixture;
        std::string error;
        check(g.load(fixture, error), "transfer: load fixture: " + error);
        g.newGame();
        g.setupMap(9);
        g.placePlayer(4, 10);
        g.startScroll(6, 100, 4);   // 25600 units, 16 units per map update
        g.transferMap = 10;
        g.transferX = 5;
        g.transferY = 6;
        g.transferDir = 6;
        g.graphicsBrightness = 255.0;
        g.beginTransfer();
        check(g.transferPhase == 1 && g.transferTimer == 30 && g.transferFadeIn,
              "transfer: starts fadeout even when Game_Screen fade is independent");
        for (int i = 0; i < 30; ++i) g.update();
        check(g.mapId == 9 && g.transferPhase == 2 && g.transferTimer == 15,
              "transfer: old map for 30 fadeout frames");
        check(static_cast<int>(g.graphicsBrightness) == 9 && g.scrollRest == 25120,
              "transfer: fadeout brightness and old map updates");
        g.update();
        check(g.mapId == 10 && g.transferPhase == 2 && g.transferTimer == 14,
              "transfer: map switches on the first wait frame");
        check(g.graphicsBrightness == 0.0, "transfer: wait frame stays black");
        // Start a scroll on the new map to see which frames update the map.
        g.startScroll(6, 100, 4);
        for (int i = 0; i < 14; ++i) g.update();
        check(g.transferPhase == 3 && g.transferTimer == 30 && g.scrollRest == 25600,
              "transfer: 15 wait frames pause map updates");
        g.update();
        check(g.transferPhase == 3 && g.transferTimer == 29 && g.graphicsBrightness == 0.0 &&
                  g.scrollRest == 25584,
              "transfer: fadein starts on the new map");
        for (int i = 0; i < 29; ++i) g.update();
        check(g.transferPhase == 0 && g.transferTimer == 0,
              "transfer: fadein ends after 30 frames");
        check(static_cast<int>(g.graphicsBrightness) == 246 && g.scrollRest == 25120,
              "transfer: fadein brightness ends at 246 and new map updates resume");
        g.update();
        check(g.graphicsBrightness == 255.0, "transfer: next normal frame restores brightness");

        // Game_Screen fade must not suppress the Graphics.brightness fade, and
        // Graphics.brightness 0 skips the fadeout/fadein as in Scene_Map.
        game::Game h;
        h.assetDir = fixture;
        check(h.load(fixture, error), "transfer2: load fixture: " + error);
        h.newGame();
        h.setupMap(9);
        h.placePlayer(4, 10);
        h.fade = 0.0;
        h.graphicsBrightness = 255.0;
        h.transferMap = 10;
        h.transferX = 5;
        h.transferY = 6;
        h.beginTransfer();
        check(h.transferFadeIn && h.transferPhase == 1,
              "transfer: Game_Screen black does not suppress transfer fade");
        game::Game k;
        k.assetDir = fixture;
        check(k.load(fixture, error), "transfer3: load fixture: " + error);
        k.newGame();
        k.setupMap(9);
        k.placePlayer(4, 10);
        k.graphicsBrightness = 0.0;
        k.transferMap = 10;
        k.transferX = 5;
        k.transferY = 6;
        k.beginTransfer();
        check(!k.transferFadeIn && k.transferPhase == 2 && k.transferTimer == 15,
              "transfer: Graphics.brightness 0 skips the fade");
        k.update();
        check(k.mapId == 10 && k.transferTimer == 14 && k.graphicsBrightness == 0.0,
              "transfer: no-fade path switches on the first frame");
        for (int i = 0; i < 14; ++i) k.update();
        check(k.transferPhase == 0 && k.transferTimer == 0,
              "transfer: no-fade path waits 15 frames then ends");

        // A transfer queued during fadein ends the current transfer, then
        // waits through one normal outer frame before the next fadeout starts.
        game::Game q;
        q.assetDir = fixture;
        check(q.load(fixture, error), "transfer4: load fixture: " + error);
        q.newGame();
        q.setupMap(9);
        q.placePlayer(4, 10);
        q.graphicsBrightness = 255.0;
        q.transferPhase = 3;
        q.transferTimer = 1;
        q.transferFadeIn = true;
        q.transferNeedsSwitch = false;
        q.queuedTransfer = true;
        q.startScroll(6, 100, 4);
        q.update();
        check(!q.transferActive() && q.queuedTransfer && q.transferPhase == 0,
              "transfer: queued transfer leaves one normal frame");
        check(q.scrollRest == 25584, "transfer: fadein frame updates the map");
        q.update();
        check(q.transferPhase == 1 && q.transferTimer == 30 && !q.queuedTransfer,
              "transfer: queued transfer starts after the normal frame");
        check(q.scrollRest == 25568 && q.graphicsBrightness == 255.0,
              "transfer: normal frame updates the map before queued fadeout");

        // The display easing flag samples the slowdown ratio before
        // updateSpeedControl changes it (Timing $gg86_ease).
        game::Game e;
        e.assetDir = fixture;
        check(e.load(fixture, error), "ease: load fixture: " + error);
        e.newGame();
        e.setupMap(9);
        e.placePlayer(4, 10);
        e.update();
        check(!e.spriteEaseActive && e.speedRatioActual == 0,
              "ease: normal frame has easing off");
        e.isSpeeded = true;
        e.update();
        check(!e.spriteEaseActive && e.speedRatioActual < 0,
              "ease: activation frame uses the previous ratio");
        e.update();
        check(e.spriteEaseActive && e.speedRatioActual < 0,
              "ease: flag turns on one frame after slowdown starts");
        e.isSpeeded = false;
        e.update();
        check(e.spriteEaseActive && e.speedRatioActual == 0,
              "ease: first normal frame still eases");
        e.update();
        check(!e.spriteEaseActive && e.speedRatioActual == 0,
              "ease: flag turns off on the next frame");
        if (g_failures == before) std::cout << "ok   Transfer Player timing and map update pause\n";
    }

    std::error_code ec;
    fs::remove_all(dir, ec);
    if (g_failures != 0) {
        std::cerr << "playtest tests: " << g_failures << " failed\n";
        return 1;
    }
    std::cout << "playtest tests: all passed\n";
    return 0;
}
