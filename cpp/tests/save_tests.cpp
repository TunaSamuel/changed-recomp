// Synthetic tests for saves, backups and atomic side files.
//
// These tests use tests/fixture, so they need no game data. Run them with
// `make test` or `./build/save_tests tests/fixture`.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <iterator>
#include <map>
#include <random>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#include "asset/asset.h"
#include "asset/png_write.h"
#include "game/game.h"
#include "platform/paths.h"
#include "rpg/rpg.h"
#include "tools/translation.h"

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
        fs::path dir = base / ("whiteout-save-tests-" + std::to_string(random()) + "-" +
                               std::to_string(attempt));
        if (fs::create_directories(dir, ec) && !ec) return dir;
    }
    return fs::path();
}

bool readBytes(const std::string &path, std::string &out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return true;
}

bool writeBytes(const std::string &path, const std::string &data) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out.write(data.data(), static_cast<std::streamsize>(data.size()));
    return static_cast<bool>(out);
}

std::string makeWav(int frames) {
    const uint32_t dataBytes = static_cast<uint32_t>(frames) * 2;
    std::string wav(44 + dataBytes, '\0');
    auto put16 = [&](size_t off, uint16_t value) {
        wav[off] = static_cast<char>(value & 0xff);
        wav[off + 1] = static_cast<char>((value >> 8) & 0xff);
    };
    auto put32 = [&](size_t off, uint32_t value) {
        for (int k = 0; k < 4; ++k) wav[off + k] = static_cast<char>((value >> (8 * k)) & 0xff);
    };
    wav.replace(0, 4, "RIFF");
    put32(4, 36 + dataBytes);
    wav.replace(8, 4, "WAVE");
    wav.replace(12, 4, "fmt ");
    put32(16, 16);
    put16(20, 1);        // PCM
    put16(22, 1);        // mono
    put32(24, 22050);
    put32(28, 44100);
    put16(32, 2);
    put16(34, 16);
    wav.replace(36, 4, "data");
    put32(40, dataBytes);
    for (int i = 0; i < frames; ++i) put16(44 + static_cast<size_t>(i) * 2, static_cast<uint16_t>(1000 * (i + 1)));
    return wav;
}

bool hasTempFile(const fs::path &dir) {
    if (!fs::is_directory(dir)) return false;
    for (const fs::directory_entry &entry : fs::recursive_directory_iterator(dir)) {
        if (entry.path().filename().string().find(".tmp.") != std::string::npos) return true;
    }
    return false;
}

bool startGame(game::Game &g, const std::string &fixture, const std::string &saveDir,
               std::string &error) {
    g.saveDir = saveDir;
    if (!g.load(fixture, error)) return false;
    g.newGame();
    return true;
}

void setState(game::Game &g, int gold, int steps, int x, int y, int variable, bool sw) {
    g.placePlayer(x, y, 4);
    g.gold = gold;
    g.steps = steps;
    g.variables[7] = variable;
    g.switches[5] = sw;
    g.selfSwitches[g.selfKeyOn(9, 3, 'A')] = true;
    g.playerThrough = true;
    g.frameCount = 600 + gold;
}

asset::Image makeImage(int width, int height, uint8_t seed) {
    asset::Image image;
    image.width = width;
    image.height = height;
    for (int i = 0; i < width * height; ++i) {
        image.rgba.push_back(static_cast<uint8_t>(seed + i * 17));
        image.rgba.push_back(static_cast<uint8_t>(seed + i * 31 + 3));
        image.rgba.push_back(static_cast<uint8_t>(seed + i * 47 + 7));
        image.rgba.push_back(255);
    }
    return image;
}

// Ruby Marshal writer pieces for synthetic original (.rvdata) saves.
std::string marshalFixnum(long long n) {
    if (n == 0) return std::string(1, '\0');
    if (n > 0 && n < 123) return std::string(1, static_cast<char>(n + 5));
    if (n < 0 && n >= -123) return std::string(1, static_cast<char>((n - 5) & 0xff));
    for (int len = 1; len <= 8; ++len) {
        const long long limit = 1LL << (8 * len - 1);
        if (n < -limit || n >= limit) continue;
        std::string out(1, static_cast<char>(n < 0 ? 256 - len : len));
        const unsigned long long bits = static_cast<unsigned long long>(n);
        for (int k = 0; k < len; ++k)
            out.push_back(static_cast<char>((bits >> (8 * k)) & 0xff));
        return out;
    }
    return std::string(1, '\0');
}

std::string marshalSym(const std::string &name) {
    return ":" + marshalFixnum(static_cast<long long>(name.size())) + name;
}

std::string marshalStr(const std::string &value) {
    return "\"" + marshalFixnum(static_cast<long long>(value.size())) + value;
}

std::string marshalInt(long long value) { return "i" + marshalFixnum(value); }

std::string marshalArray(const std::vector<std::string> &items) {
    std::string out = "[" + marshalFixnum(static_cast<long long>(items.size()));
    for (const std::string &item : items) out += item;
    return out;
}

std::string marshalObject(const std::string &cls,
                          const std::vector<std::pair<std::string, std::string>> &ivars) {
    std::string out = "o" + marshalSym(cls) + marshalFixnum(static_cast<long long>(ivars.size()));
    for (const auto &ivar : ivars) out += marshalSym("@" + ivar.first) + ivar.second;
    return out;
}

std::string marshalStream(const std::string &value) {
    return std::string("\x04\x08", 2) + value;
}

// Zlib stream with stored blocks; enough to imitate RGSS Bitmap#_dump data.
std::string zlibStored(const std::string &raw) {
    std::string out;
    out.push_back(static_cast<char>(0x78));
    out.push_back(static_cast<char>(0x01));
    size_t pos = 0;
    do {
        const size_t count = std::min<size_t>(65535, raw.size() - pos);
        const bool last = pos + count == raw.size();
        out.push_back(static_cast<char>(last ? 1 : 0));
        out.push_back(static_cast<char>(count & 0xff));
        out.push_back(static_cast<char>((count >> 8) & 0xff));
        out.push_back(static_cast<char>(~count & 0xff));
        out.push_back(static_cast<char>((~count >> 8) & 0xff));
        out.append(raw, pos, count);
        pos += count;
    } while (pos < raw.size());
    uint32_t a = 1, b = 0;
    for (unsigned char c : raw) {
        a = (a + c) % 65521;
        b = (b + a) % 65521;
    }
    out.push_back(static_cast<char>(b >> 8));
    out.push_back(static_cast<char>(b & 0xff));
    out.push_back(static_cast<char>(a >> 8));
    out.push_back(static_cast<char>(a & 0xff));
    return out;
}

// Builds an original .rvdata save on map 9 (fixture "Test Room") with an
// embedded bottom-up BGRA screenshot.
std::string makeOriginalSave(int frameCount, int gold, const asset::Image &shot) {
    std::string raw;
    for (int y = shot.height - 1; y >= 0; --y) {
        for (int x = 0; x < shot.width; ++x) {
            const uint8_t *p = &shot.rgba[(static_cast<size_t>(y) * shot.width + x) * 4];
            raw.push_back(static_cast<char>(p[2]));
            raw.push_back(static_cast<char>(p[1]));
            raw.push_back(static_cast<char>(p[0]));
            raw.push_back(static_cast<char>(p[3]));
        }
    }
    std::string bitmap;
    for (unsigned value : {static_cast<unsigned>(shot.width), static_cast<unsigned>(shot.height)})
        for (int k = 0; k < 4; ++k) bitmap.push_back(static_cast<char>((value >> (8 * k)) & 0xff));
    bitmap += zlibStored(raw);
    std::vector<std::string> parts(16, marshalStream("0"));
    parts[0] = marshalStream(marshalArray({marshalArray({marshalStr("01"), marshalInt(0)})}));
    parts[1] = marshalStream(marshalInt(frameCount));
    parts[4] = marshalStream(marshalObject("Game_System", {{"version_id", marshalInt(1)},
                                                          {"save_count", marshalInt(1)}}));
    parts[10] = marshalStream(marshalObject(
        "Game_Party", {{"actors", marshalArray({marshalInt(1)})}, {"gold", marshalInt(gold)}, {"steps", marshalInt(5)}}));
    parts[12] = marshalStream(marshalObject("Game_Map", {{"map_id", marshalInt(9)},
                                                         {"events", "{" + marshalFixnum(0)}}));
    parts[14] = marshalStream("u" + marshalSym("Bitmap") +
                              marshalFixnum(static_cast<long long>(bitmap.size())) + bitmap);
    std::string out;
    for (const std::string &part : parts) out += part;
    return out;
}

void testRoundTrip(const std::string &fixture, const fs::path &tmp) {
    int before = g_failures;
    std::string saveDir = (tmp / "roundtrip").string();
    std::string error;
    game::Game g;
    check(startGame(g, fixture, saveDir, error), "round-trip: load fixture: " + error);
    g.setPlayerName("Tester");
    setState(g, 1234, 42, 6, 8, 99, true);
    // RGSS2 audio state: fade and empty-name play clear the saved track name.
    g.playSound("BGS", rpg::AudioRef{"River", 80, 50}, true);
    check(g.currentBgs == "River", "audio: BGS play stores the track name");
    g.fadeSound("BGS", 1000);
    check(g.currentBgs.empty(), "audio: BGS fade clears the saved track");
    g.playSound("BGS", rpg::AudioRef{"Wind", 50, 100}, true);
    g.playSound("BGS", rpg::AudioRef{}, true);
    check(g.currentBgs.empty(), "audio: empty-name BGS play clears the track");
    g.frameCount = 720;
    g.saveCount = 4;

    std::error_code dirEc;
    fs::create_directories(saveDir, dirEc);
    asset::Image thumb = makeImage(2, 2, 40);
    std::string pngError;
    check(asset::writePng(g.screenshotPath(0), thumb, pngError),
          "round-trip: write thumbnail: " + pngError);
    error.clear();
    check(g.saveGame(0, error), "round-trip: saveGame: " + error);
    check(g.saveCount == 5, "round-trip: saveGame increments save count");
    check(fs::is_regular_file(g.savePath(0)), "round-trip: Save1.csave exists");
    check(!hasTempFile(saveDir), "round-trip: no temporary file remains");
    std::string raw;
    check(readBytes(g.savePath(0), raw), "round-trip: read save bytes");
    check(raw.find("CHANGED_SAVE 1\nformat 3\n") == 0, "round-trip: new save header");
    check(raw.size() >= 10 && raw.compare(raw.size() - 10, 10, "-- end --\n") == 0,
          "round-trip: save ends with trailer");

    game::Game::SaveSlotInfo info;
    check(g.readSaveInfo(0, info), "round-trip: readSaveInfo");
    check(info.exists && info.gold == 1234 && info.playtimeSec == 12 &&
              info.mapName == "Test Room",
          "round-trip: save metadata");
    check(info.screenshot == g.screenshotPath(0), "round-trip: save metadata lists thumbnail");

    game::Game loaded;
    check(startGame(loaded, fixture, saveDir, error), "round-trip: load fixture again: " + error);
    loaded.gold = 7;
    error.clear();
    check(loaded.loadGame(0, error), "round-trip: loadGame: " + error);
    check(error.empty(), "round-trip: loadGame clears error on success");
    check(loaded.mapId == 9, "round-trip: map restored");
    check(loaded.playerX == 6 && loaded.playerY == 8 && loaded.playerDir == 4,
          "round-trip: player position and direction restored");
    check(loaded.gold == 1234 && loaded.steps == 42 && loaded.frameCount == 720,
          "round-trip: counters restored");
    check(loaded.switches[5], "round-trip: switch restored");
    check(loaded.variables[7] == 99, "round-trip: variable restored");
    check(loaded.selfSwitches[loaded.selfKeyOn(9, 3, 'A')], "round-trip: self switch restored");
    check(loaded.playerThrough, "round-trip: player through restored");
    check(loaded.playerName == "Tester", "round-trip: player name restored from save");
    check(loaded.saveCount == 5, "round-trip: save count restored");
    if (g_failures == before) std::cout << "ok   save round-trip\n";
}

struct RecordingSink : game::SoundSink {
    std::vector<std::string> log;
    bool mePlaying = false, bgmPlaying = false, bgsPlaying = false;
    void play(const std::string &folder, const rpg::AudioRef &ref, bool loop) override {
        (void)loop;
        log.push_back("play " + folder + " " + ref.name);
        if (folder == "ME") mePlaying = true;
        if (folder == "BGM") bgmPlaying = true;
        if (folder == "BGS") bgsPlaying = true;
    }
    void stop(const std::string &folder) override {
        log.push_back("stop " + folder);
        if (folder == "ME") mePlaying = false;
        if (folder == "BGM") bgmPlaying = false;
        if (folder == "BGS") bgsPlaying = false;
    }
    void setPaused(const std::string &folder, bool paused) override {
        log.push_back(folder + (paused ? " pause" : " resume"));
    }
    bool playing(const std::string &folder) const override {
        if (folder == "ME") return mePlaying;
        if (folder == "BGM") return bgmPlaying;
        if (folder == "BGS") return bgsPlaying;
        return false;
    }
    void setVolume(const std::string &folder, float volume) override {
        (void)folder;
        (void)volume;
    }
};

bool logHas(const RecordingSink &sink, const std::string &entry) {
    for (const std::string &line : sink.log)
        if (line == entry) return true;
    return false;
}

uint64_t testChecksum(const std::string &data) {
    uint64_t hash = 14695981039346656037ull;
    for (unsigned char c : data) {
        hash ^= c;
        hash *= 1099511628211ull;
    }
    return hash;
}

void testAudioState(const std::string &fixture, const fs::path &tmp) {
    int before = g_failures;
    const std::string saveDir = (tmp / "audio").string();
    std::string error;
    game::Game g;
    check(startGame(g, fixture, saveDir, error), "audio: load fixture: " + error);
    g.quiet = true;
    RecordingSink sink;
    g.soundSink = &sink;
    check(g.currentBgs.empty() && g.currentBgm.empty(), "audio: new game starts silent");

    // Wind BGS, then a map with autoplay_bgs on and an empty BGS name (fixture
    // map 10): the empty-name autoplay play stops the loop, as in RGSS2.
    g.playSound("BGS", rpg::AudioRef{"Wind", 50, 100}, true);
    check(g.currentBgs == "Wind" && logHas(sink, "play BGS Wind"), "audio: BGS play starts Wind");
    sink.log.clear();
    g.setupMap(10);
    check(g.currentBgs.empty(), "audio: empty-name autoplay BGS clears the name");
    check(logHas(sink, "stop BGS"), "audio: empty-name autoplay BGS stops the channel");

    // Fade clears the saved name at once and stops the channel when done.
    g.playSound("BGS", rpg::AudioRef{"River", 80, 50}, true);
    sink.log.clear();
    g.fadeSound("BGS", 1000);   // 60 frames
    check(g.currentBgs.empty(), "audio: BGS fade clears the saved name");
    for (int i = 0; i < 59; ++i) g.updateSoundFades();
    check(!logHas(sink, "stop BGS"), "audio: BGS fade keeps playing while fading");
    g.updateSoundFades();
    check(logHas(sink, "stop BGS"), "audio: BGS fade stops the channel at the end");
    g.updateSoundFades();

    // Explicit stop and empty-name play also clear the saved track.
    g.playSound("BGM", rpg::AudioRef{"Theme", 100, 100}, true);
    g.stopSound("BGM");
    check(g.currentBgm.empty(), "audio: BGM stop clears the saved name");
    g.playSound("BGS", rpg::AudioRef{"Sea", 80, 100}, true);
    sink.log.clear();
    g.playSound("BGS", rpg::AudioRef{}, true);
    check(g.currentBgs.empty() && logHas(sink, "stop BGS"),
          "audio: empty-name BGS play stops the loop");

    // A ME pauses the BGM; the BGM resumes when the ME ends.
    g.playSound("BGM", rpg::AudioRef{"Theme", 100, 100}, true);
    sink.log.clear();
    g.playSound("ME", rpg::AudioRef{"Jingle", 100, 100}, false);
    check(logHas(sink, "BGM pause"), "audio: ME pauses the BGM");
    sink.mePlaying = false;
    g.updateSounds();
    check(logHas(sink, "BGM resume"), "audio: BGM resumes after the ME");

    // RGSS2: playing the track that is already playing does not restart it.
    // Game_Map#autoplay calls play on every transfer, so maps that share a
    // track keep it running; a new volume or pitch adjusts it in place.
    sink.log.clear();
    g.playSound("BGM", rpg::AudioRef{"Theme", 100, 100}, true);
    check(!logHas(sink, "play BGM Theme") && sink.bgmPlaying && g.currentBgm == "Theme",
          "audio: playing the same BGM continues it");
    g.playSound("BGM", rpg::AudioRef{"Theme", 60, 80}, true);
    check(!logHas(sink, "play BGM Theme") && g.bgmVolume == 60 && g.bgmPitch == 80,
          "audio: same BGM with new volume and pitch adjusts it");
    g.playSound("BGS", rpg::AudioRef{"Sea", 70, 100}, true);
    sink.log.clear();
    g.playSound("BGS", rpg::AudioRef{"Sea", 70, 100}, true);
    check(!logHas(sink, "play BGS Sea") && sink.bgsPlaying, "audio: same BGS continues it");
    // A fade clears the track, so playing it again starts from the beginning.
    g.fadeSound("BGM", 1000);
    sink.bgmPlaying = false;
    g.updateSoundFades();
    sink.log.clear();
    g.playSound("BGM", rpg::AudioRef{"Theme", 100, 100}, true);
    check(logHas(sink, "play BGM Theme"), "audio: BGM plays again after its fade cleared it");
    g.stopSound("BGM");
    sink.log.clear();
    g.playSound("BGM", rpg::AudioRef{"Theme", 100, 100}, true);
    check(logHas(sink, "play BGM Theme"), "audio: BGM plays again after stop");
    g.stopSound("BGS");

    // Play BGM/BGS event commands (241/245) must switch to another track.
    // Only the same name continues; playSound owns currentBgm/currentBgs.
    auto audioValue = [](const std::string &name) {
        auto v = std::make_shared<Value>();
        v->type = Value::OBJECT;
        auto str = std::make_shared<Value>();
        str->type = Value::STR;
        str->s = name;
        v->ivars.emplace_back("@name", str);
        auto vol = std::make_shared<Value>();
        vol->type = Value::INT;
        vol->i = 100;
        v->ivars.emplace_back("@volume", vol);
        auto pitch = std::make_shared<Value>();
        pitch->type = Value::INT;
        pitch->i = 100;
        v->ivars.emplace_back("@pitch", pitch);
        return v;
    };
    g.playSound("BGM", rpg::AudioRef{"Theme", 100, 100}, true);
    g.playSound("BGS", rpg::AudioRef{"Sea", 70, 100}, true);
    sink.log.clear();
    std::vector<rpg::EventCommand> audioCmds(3);
    audioCmds[0].code = 241;
    audioCmds[0].parameters.push_back(audioValue("Other Theme"));
    audioCmds[1].code = 245;
    audioCmds[1].parameters.push_back(audioValue("Other Sea"));
    game::Interpreter audioInterp;
    audioInterp.g = &g;
    audioInterp.setup(audioCmds);
    audioInterp.update();
    check(logHas(sink, "play BGM Other Theme") && g.currentBgm == "Other Theme",
          "audio: Play BGM command switches to another track");
    check(logHas(sink, "play BGS Other Sea") && g.currentBgs == "Other Sea",
          "audio: Play BGS command switches to another track");
    g.stopSound("BGM");
    g.stopSound("BGS");

    // A format 2 save from the starting map with the stale river BGS name
    // loads in silence and keeps the saved actor 1 name.
    g.setupMap(9);
    g.stopSound("BGM");
    g.stopSound("BGS");
    g.setPlayerName("Alex");
    error.clear();
    check(g.saveGame(0, error), "audio: save for format 2 test: " + error);
    std::string raw;
    check(readBytes(g.savePath(0), raw), "audio: read format 3 save");
    size_t formatPos = raw.find("format 3");
    size_t bgsPos = raw.find("\nbgs \n");
    check(formatPos != std::string::npos && bgsPos != std::string::npos,
          "audio: find format and bgs lines");
    if (formatPos != std::string::npos && bgsPos != std::string::npos) {
        raw.replace(formatPos, 8, "format 2");
        raw.replace(bgsPos + 1, 5, "bgs River\n");
        size_t checksumPos = raw.rfind("checksum ");
        if (checksumPos != std::string::npos) {
            char buf[32];
            std::snprintf(buf, sizeof buf, "%016llx",
                          static_cast<unsigned long long>(testChecksum(raw.substr(0, checksumPos))));
            raw = raw.substr(0, checksumPos) + "checksum " + buf + "\n-- end --\n";
        }
        check(writeBytes(g.savePath(4), raw), "audio: write format 2 save");
        game::Game legacy;
        check(startGame(legacy, fixture, saveDir, error), "audio: load fixture for format 2: " + error);
        RecordingSink legacySink;
        legacy.soundSink = &legacySink;
        legacy.quiet = true;
        legacy.setPlayerName("Other");
        error.clear();
        check(legacy.loadGame(4, error), "audio: load format 2 save: " + error);
        check(legacy.currentBgs.empty() && !logHas(legacySink, "play BGS River"),
              "audio: format 2 start-room save clears the stale river BGS");
        check(legacy.playerName == "Alex", "audio: format 2 save restores actor 1 name");
    }
    if (g_failures == before) std::cout << "ok   audio state and format 2 cleanup\n";
}

void testBackupsAndCorruption(const std::string &fixture, const fs::path &tmp) {
    int before = g_failures;
    std::string saveDir = (tmp / "backups").string();
    std::string error;
    game::Game g;
    check(startGame(g, fixture, saveDir, error), "backups: load fixture: " + error);

    setState(g, 100, 10, 2, 2, 1, true);
    error.clear();
    check(g.saveGame(1, error), "backups: save A: " + error);
    std::string contentA;
    check(readBytes(g.savePath(1), contentA), "backups: read A");
    check(!fs::exists(g.savePath(1) + ".bak1"), "backups: first save has no .bak1");

    setState(g, 200, 20, 3, 3, 2, true);
    error.clear();
    check(g.saveGame(1, error), "backups: save B: " + error);
    std::string contentB;
    check(readBytes(g.savePath(1), contentB), "backups: read B");
    std::string backup1;
    check(readBytes(g.savePath(1) + ".bak1", backup1), "backups: read .bak1 after B");
    check(backup1 == contentA, "backups: .bak1 holds A after B");

    setState(g, 300, 30, 4, 4, 3, true);
    error.clear();
    check(g.saveGame(1, error), "backups: save C: " + error);
    std::string contentC;
    check(readBytes(g.savePath(1), contentC), "backups: read C");
    check(readBytes(g.savePath(1) + ".bak1", backup1) && backup1 == contentB,
          "backups: .bak1 holds B after C");
    std::string backup2;
    check(readBytes(g.savePath(1) + ".bak2", backup2) && backup2 == contentA,
          "backups: .bak2 holds A after C");

    setState(g, 400, 40, 5, 5, 4, true);
    error.clear();
    check(g.saveGame(1, error), "backups: save D: " + error);
    std::string contentD;
    check(readBytes(g.savePath(1), contentD), "backups: read D");
    check(readBytes(g.savePath(1) + ".bak1", backup1) && backup1 == contentC,
          "backups: .bak1 holds C after D");
    check(readBytes(g.savePath(1) + ".bak2", backup2) && backup2 == contentB,
          "backups: .bak2 holds B after D");
    std::string backup3;
    check(readBytes(g.savePath(1) + ".bak3", backup3) && backup3 == contentA,
          "backups: .bak3 holds A after D");
    check(!hasTempFile(saveDir), "backups: no temporary file remains");

    // Change one byte in the primary save. The header, state and end marker
    // still look valid, so only the checksum can catch this corruption.
    std::string corrupt = contentD;
    size_t statePos = corrupt.find("variable 7 4");
    check(statePos != std::string::npos, "corruption: find variable line in primary");
    if (statePos != std::string::npos) corrupt[statePos + 11] = '9';
    check(writeBytes(g.savePath(1), corrupt), "corruption: damage primary save");

    game::Game loaded;
    check(startGame(loaded, fixture, saveDir, error), "corruption: load fixture: " + error);
    error.clear();
    check(loaded.loadGame(1, error), "corruption: loadGame uses .bak1: " + error);
    check(error.empty(), "corruption: recovery load clears error");
    check(loaded.gold == 300 && loaded.steps == 30, "corruption: recovered counters are from C");
    check(loaded.playerX == 4 && loaded.playerY == 4, "corruption: recovered position is from C");
    check(loaded.variables[7] == 3, "corruption: recovered variable is from C");
    check(loaded.saveCount == 3, "corruption: recovered save count is from C");
    game::Game::SaveSlotInfo info;
    check(loaded.readSaveInfo(1, info), "corruption: readSaveInfo reads backup");
    check(info.exists && info.gold == 300, "corruption: readSaveInfo metadata is from C");

    // Saving over a corrupt primary must keep the good .bak1, not rotate the
    // corrupt file over it.
    setState(loaded, 500, 50, 6, 6, 5, true);
    error.clear();
    check(loaded.saveGame(1, error), "corruption: save over corrupt primary: " + error);
    check(readBytes(loaded.savePath(1) + ".bak1", backup1) && backup1 == contentC,
          "corruption: good .bak1 is kept when primary was corrupt");
    check(loaded.saveCount == 4, "corruption: save count after recovery save");
    game::Game after;
    check(startGame(after, fixture, saveDir, error), "corruption: load fixture after save: " + error);
    error.clear();
    check(after.loadGame(1, error), "corruption: load new primary: " + error);
    check(after.gold == 500 && after.variables[7] == 5, "corruption: new primary loads");

    // A damaged format line must not make a new save look like a legacy save.
    std::string damagedFormat;
    check(readBytes(after.savePath(1), damagedFormat), "corruption: read new primary");
    size_t formatPos = damagedFormat.find("format 3");
    check(formatPos != std::string::npos, "corruption: find format line");
    if (formatPos != std::string::npos) damagedFormat.replace(formatPos, 8, "format 9");
    size_t valuePos = damagedFormat.find("variable 7 5");
    check(valuePos != std::string::npos, "corruption: find variable line in new primary");
    if (valuePos != std::string::npos) damagedFormat[valuePos + 11] = '9';
    check(writeBytes(after.savePath(1), damagedFormat), "corruption: damage format line");
    game::Game damaged;
    check(startGame(damaged, fixture, saveDir, error), "corruption: load fixture for format test: " + error);
    error.clear();
    check(damaged.loadGame(1, error), "corruption: damaged format line uses .bak1: " + error);
    check(damaged.gold == 300 && damaged.variables[7] == 3,
          "corruption: damaged format line recovers backup state");
    error.clear();
    check(damaged.copySaveSlot(1, 6, false, error),
          "corruption: copy slot uses .bak1: " + error);
    game::Game copied;
    check(startGame(copied, fixture, saveDir, error), "corruption: load fixture for copy: " + error);
    error.clear();
    check(copied.loadGame(6, error), "corruption: copied save loads: " + error);
    check(copied.gold == 300 && copied.variables[7] == 3,
          "corruption: copied save has backup state");

    // A legacy save cut after bgs, with no party line, must also use .bak1.
    setState(after, 610, 61, 2, 5, 11, true);
    error.clear();
    check(after.saveGame(3, error), "corruption: save legacy fallback state A: " + error);
    setState(after, 620, 62, 3, 6, 12, true);
    error.clear();
    check(after.saveGame(3, error), "corruption: save legacy fallback state B: " + error);
    const std::string truncatedLegacy =
        "CHANGED_SAVE 1\n"
        "map_id 9\n"
        "map_name Test Room\n"
        "playtime 10\n"
        "gold 610\n"
        "screenshot 0\n"
        "-- state --\n"
        "player 9 2 5 4\n"
        "graphic 0 0 \n"
        "player_through 0\n"
        "steps 61\n"
        "frame_count 1210\n"
        "gold 610\n"
        "bgm \n"
        "bgs \n";
    check(writeBytes(after.savePath(3), truncatedLegacy),
          "corruption: write truncated legacy primary");
    game::Game legacyFallback;
    check(startGame(legacyFallback, fixture, saveDir, error),
          "corruption: load fixture for legacy fallback: " + error);
    error.clear();
    check(legacyFallback.loadGame(3, error),
          "corruption: truncated legacy primary uses .bak1: " + error);
    check(legacyFallback.gold == 610 && legacyFallback.variables[7] == 11 &&
              legacyFallback.playerX == 2 && legacyFallback.playerY == 5,
          "corruption: truncated legacy primary recovers backup state");

    // A save from the first .csave version has no format line or checksum,
    // and ends after the party line when there are no optional changes.
    const std::string legacySave =
        "CHANGED_SAVE 1\n"
        "map_id 10\n"
        "map_name Test Room\n"
        "playtime 12\n"
        "gold 321\n"
        "party_char Tester 0\n"
        "screenshot 0\n"
        "-- state --\n"
        "actor_name 1 Tester\n"
        "actor_graphic 1 Tester 0\n"
        "player 10 3 4 6\n"
        "graphic 0 0 \n"
        "player_through 0\n"
        "steps 21\n"
        "frame_count 720\n"
        "gold 321\n"
        "bgm \n"
        "bgs \n"
        "party 1\n";
    check(writeBytes(after.savePath(4), legacySave), "legacy: write old-format save");
    game::Game legacy;
    check(startGame(legacy, fixture, saveDir, error), "legacy: load fixture: " + error);
    error.clear();
    check(legacy.loadGame(4, error), "legacy: loadGame accepts old save: " + error);
    check(legacy.gold == 321 && legacy.steps == 21 && legacy.frameCount == 720 &&
              legacy.mapId == 10 && legacy.playerX == 3 && legacy.playerY == 4 &&
              legacy.playerDir == 6,
          "legacy: old save state restored, including the map");
    check(!legacy.switches[5] && legacy.variables[7] == 0 &&
              !legacy.selfSwitches[legacy.selfKeyOn(9, 3, 'A')],
          "legacy: absent optional state stays empty");
    game::Game::SaveSlotInfo legacyInfo;
    check(legacy.readSaveInfo(4, legacyInfo) && legacyInfo.exists && legacyInfo.gold == 321 &&
              legacyInfo.playtimeSec == 12 && legacyInfo.mapName == "Test Room",
          "legacy: readSaveInfo accepts old save");

    // With both the primary and .bak1 corrupt, loading fails without changing
    // the current game state.
    setState(after, 700, 70, 1, 1, 7, true);
    error.clear();
    check(after.saveGame(2, error), "corruption: save slot 3: " + error);
    check(writeBytes(after.savePath(2), "CHANGED_SAVE 1\nformat 2\ntruncated\n"),
          "corruption: truncate slot 3 primary");
    check(writeBytes(after.savePath(2) + ".bak1", "garbage\n"),
          "corruption: damage slot 3 backup");
    after.gold = 777;
    after.steps = 77;
    after.variables[7] = 77;
    int oldX = after.playerX;
    error.clear();
    check(!after.loadGame(2, error), "corruption: corrupt primary and backup fail");
    check(!error.empty(), "corruption: failed load gives an error");
    check(after.gold == 777 && after.steps == 77 && after.variables[7] == 77 &&
              after.playerX == oldX,
          "corruption: failed load keeps current state");
    check(!after.readSaveInfo(2, info), "corruption: readSaveInfo rejects corrupt pair");

    // Deleting a slot removes its backups, and a new save in an empty slot
    // clears any stale backup so it cannot revive an older save.
    setState(after, 800, 80, 2, 2, 8, true);
    error.clear();
    check(after.saveGame(5, error), "backups: save slot 6 A: " + error);
    setState(after, 810, 81, 2, 2, 8, true);
    error.clear();
    check(after.saveGame(5, error), "backups: save slot 6 B: " + error);
    check(fs::exists(after.savePath(5) + ".bak1"), "backups: slot 6 has a backup before delete");
    error.clear();
    check(after.deleteSaveSlot(5, error), "backups: delete slot 6: " + error);
    check(!fs::exists(after.savePath(5)) && !fs::exists(after.savePath(5) + ".bak1") &&
              !fs::exists(after.savePath(5) + ".bak2"),
          "backups: delete removes primary and backups");
    check(writeBytes(after.savePath(5) + ".bak1", "stale\n"),
          "backups: plant stale backup in empty slot");
    setState(after, 820, 82, 2, 2, 8, true);
    error.clear();
    check(after.saveGame(5, error), "backups: new save in empty slot: " + error);
    check(!fs::exists(after.savePath(5) + ".bak1"),
          "backups: new save clears stale backup without a primary");

    // If the primary cannot be removed, keep its backups.
    setState(after, 830, 83, 2, 2, 8, true);
    error.clear();
    check(after.saveGame(7, error), "backups: save slot 8 A: " + error);
    setState(after, 840, 84, 2, 2, 8, true);
    error.clear();
    check(after.saveGame(7, error), "backups: save slot 8 B: " + error);
    std::error_code ec;
    fs::remove(after.savePath(7), ec);
    fs::create_directories(after.savePath(7), ec);
    check(writeBytes((fs::path(after.savePath(7)) / "keep").string(), "x"),
          "backups: block primary deletion with a non-empty folder");
    error.clear();
    check(!after.deleteSaveSlot(7, error), "backups: failed primary removal reports error");
    check(!error.empty() && fs::exists(after.savePath(7) + ".bak1"),
          "backups: failed primary removal keeps backups");
    if (g_failures == before) std::cout << "ok   save corruption and backups\n";
}

void testSaveInfoCache(const std::string &fixture, const fs::path &tmp) {
    int before = g_failures;
    std::string saveDir = (tmp / "info-cache").string();
    std::string error;
    game::Game g;
    check(startGame(g, fixture, saveDir, error), "info cache: load fixture: " + error);
    std::error_code ec;
    fs::create_directories(saveDir, ec);
    asset::Image thumb = makeImage(3, 2, 7);
    check(asset::writePng(g.screenshotPath(0), thumb, error), "info cache: write thumbnail: " + error);
    g.gold = 111;
    g.frameCount = 600;
    check(g.saveGame(0, error), "info cache: save slot 1: " + error);

    game::Game::SaveSlotInfo info;
    check(g.readSaveInfo(0, info), "info cache: first read");
    check(info.exists && info.gold == 111 && info.playtimeSec == 10 &&
              info.screenshot == g.screenshotPath(0),
          "info cache: first read values");

    // Saving the same slot again must drop the cached header.
    g.gold = 222;
    g.frameCount = 1200;
    check(g.saveGame(0, error), "info cache: overwrite slot 1: " + error);
    check(g.readSaveInfo(0, info), "info cache: read after save");
    check(info.exists && info.gold == 222 && info.playtimeSec == 20 &&
              info.screenshot == g.screenshotPath(0),
          "info cache: saveGame refreshes the slot entry");

    // Copy and move refresh both slots; delete removes the entry.
    check(g.copySaveSlot(0, 1, false, error), "info cache: copy slot 1 to 2: " + error);
    game::Game::SaveSlotInfo copied;
    check(g.readSaveInfo(1, copied), "info cache: read copied slot");
    check(copied.exists && copied.gold == 222 && copied.screenshot == g.screenshotPath(1),
          "info cache: copied slot has its own thumbnail");
    check(g.copySaveSlot(1, 2, true, error), "info cache: move slot 2 to 3: " + error);
    game::Game::SaveSlotInfo moved;
    check(g.readSaveInfo(2, moved) && moved.exists && moved.gold == 222, "info cache: moved slot");
    check(!g.readSaveInfo(1, info), "info cache: moved source is gone");
    check(g.deleteSaveSlot(2, error), "info cache: delete slot 3: " + error);
    check(!g.readSaveInfo(2, info), "info cache: deleted slot is gone");

    // An external rewrite (another process or a restored backup) is seen
    // because the cache checks the file size and write time.
    game::Game other;
    other.saveDir = saveDir;
    check(other.load(fixture, error), "info cache: load second game: " + error);
    other.newGame();
    other.gold = 333;
    other.frameCount = 1800;
    check(asset::writePng(g.screenshotPath(0), thumb, error), "info cache: rewrite thumbnail: " + error);
    check(other.saveGame(0, error), "info cache: second game saves slot 1: " + error);
    fs::last_write_time(g.savePath(0), fs::last_write_time(g.savePath(0), ec) + std::chrono::seconds(2), ec);
    check(g.readSaveInfo(0, info) && info.exists && info.gold == 333,
          "info cache: external rewrite refreshes the entry");

    // A removed thumbnail is not reported from the cache.
    fs::remove(g.screenshotPath(0), ec);
    check(g.readSaveInfo(0, info) && info.screenshot.empty(),
          "info cache: missing thumbnail clears the cached path");

    // A thumbnail that appears later is seen when the save header wants one.
    check(asset::writePng(g.screenshotPath(0), thumb, error),
          "info cache: restore thumbnail: " + error);
    check(g.readSaveInfo(0, info) && info.screenshot == g.screenshotPath(0),
          "info cache: new thumbnail refreshes the cached empty path");
    if (g_failures == before) std::cout << "ok   save info cache\n";
}

void testSaveCountCache(const std::string &fixture, const fs::path &tmp) {
    int before = g_failures;
    std::string saveDir = (tmp / "count-cache").string();
    std::string error;
    game::Game g;
    check(startGame(g, fixture, saveDir, error), "count cache: load fixture: " + error);
    check(g.countSaves() == 0, "count cache: missing folder has zero saves");

    std::error_code ec;
    fs::create_directories(saveDir, ec);
    check(g.countSaves() == 0, "count cache: new empty folder has zero saves");
    check(g.saveGame(0, error), "count cache: save slot 1: " + error);
    check(g.countSaves() == 1, "count cache: one save");
    check(g.saveGame(4, error), "count cache: save slot 5: " + error);
    check(g.countSaves() == 2 && g.countSaves() == 2, "count cache: cached count matches");

    // External file changes update the folder time, so the cached count refreshes.
    check(writeBytes(g.savePath(1), "external"), "count cache: add external save");
    auto bump = [&]() {
#ifdef _WIN32
        // std::filesystem cannot write a folder time on Windows, and folder
        // times can have one-second resolution, so move it with Win32. Each
        // call uses a new future time so the seconds always differ, even when
        // both calls fall in the same second.
        static unsigned steps = 0;
        const std::wstring wide(saveDir.begin(), saveDir.end());
        HANDLE dir = CreateFileW(wide.c_str(), FILE_WRITE_ATTRIBUTES,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                 nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (dir == INVALID_HANDLE_VALUE) return;
        FILETIME nowFt;
        GetSystemTimeAsFileTime(&nowFt);
        ULARGE_INTEGER ticks;
        ticks.LowPart = nowFt.dwLowDateTime;
        ticks.HighPart = nowFt.dwHighDateTime;
        ticks.QuadPart += (10ULL + 10ULL * steps++) * 10000000ULL;
        FILETIME ft;
        ft.dwLowDateTime = ticks.LowPart;
        ft.dwHighDateTime = ticks.HighPart;
        SetFileTime(dir, nullptr, nullptr, &ft);
        CloseHandle(dir);
#else
        std::error_code timeEc;
        auto t = fs::last_write_time(saveDir, timeEc);
        if (!timeEc) fs::last_write_time(saveDir, t + std::chrono::seconds(2), timeEc);
#endif
    };
    bump();
    check(g.countSaves() == 3, "count cache: external save is counted");
    fs::remove(g.savePath(1), ec);
    bump();
    check(g.countSaves() == 2, "count cache: external removal is counted");

    // Internal copy, move and delete clear the cache themselves.
    check(g.copySaveSlot(0, 2, false, error), "count cache: copy slot 1 to 3: " + error);
    check(g.countSaves() == 3, "count cache: copy increments count");
    check(g.copySaveSlot(2, 3, true, error), "count cache: move slot 3 to 4: " + error);
    check(g.countSaves() == 3, "count cache: move keeps count");
    check(g.deleteSaveSlot(3, error), "count cache: delete slot 4: " + error);
    check(g.countSaves() == 2, "count cache: delete decrements count");
    check(g.deleteSaveSlot(0, error), "count cache: delete slot 1: " + error);
    check(g.deleteSaveSlot(4, error), "count cache: delete slot 5: " + error);
    check(g.countSaves() == 0, "count cache: no saves remain");
    if (g_failures == before) std::cout << "ok   save count cache\n";
}

void testAssetReload(const fs::path &tmp) {
    int before = g_failures;
    fs::path assets = tmp / "asset-reload";
    std::error_code ec;
    fs::create_directories(assets / "Graphics" / "System", ec);
    fs::create_directories(assets / "Audio" / "SE", ec);
    asset::Loader loader;
    loader.setDirs(assets.string(), assets.string());

    std::string error;
    asset::Image image = makeImage(2, 3, 41);
    check(asset::writePng((assets / "Graphics" / "System" / "Window.png").string(), image,
                          error),
          "asset reload: write PNG: " + error);
    check(writeBytes((assets / "Audio" / "SE" / "Blip.wav").string(), makeWav(2)),
          "asset reload: write WAV");

    std::string imgError;
    const asset::Image *first = loader.image("System", "Window", &imgError);
    check(first && first->width == 2 && first->height == 3 && imgError.empty(),
          "asset reload: first image load");
    imgError.clear();
    check(loader.image("System", "Window", &imgError) == first && imgError.empty(),
          "asset reload: image cache hit has no error");
    check(loader.imageErrors().empty(), "asset reload: image cache hit adds no error entry");
    loader.forgetImage("System", "Window");
    asset::Image replacement = makeImage(4, 1, 77);
    check(asset::writePng((assets / "Graphics" / "System" / "Window.png").string(),
                          replacement, error),
          "asset reload: replace PNG: " + error);
    imgError.clear();
    const asset::Image *second = loader.image("System", "Window", &imgError);
    check(second && second->width == 4 && second->height == 1 && imgError.empty(),
          "asset reload: image loads again after forget");
    check(loader.imageErrors().empty(), "asset reload: image reload adds no error entry");

    std::string soundError;
    std::shared_ptr<const asset::Sound> firstSound =
        loader.soundShared("SE", "Blip", &soundError);
    check(firstSound && firstSound->samples.size() == 2 && firstSound->channels == 1 &&
              soundError.empty(),
          "asset reload: first sound load");
    std::weak_ptr<const asset::Sound> weakSound = firstSound;
    soundError.clear();
    std::shared_ptr<const asset::Sound> cachedSound =
        loader.soundShared("SE", "Blip", &soundError);
    check(cachedSound == firstSound && soundError.empty(),
          "asset reload: sound cache hit has no error");
    check(loader.soundErrors().empty(), "asset reload: sound cache hit adds no error entry");
    cachedSound.reset();
    loader.forgetSound("SE", "Blip");
    check(!weakSound.expired(), "asset reload: forgotten sound stays alive while playing");
    firstSound.reset();
    check(weakSound.expired(), "asset reload: forgotten sound is freed after playback");
    check(writeBytes((assets / "Audio" / "SE" / "Blip.wav").string(), makeWav(4)),
          "asset reload: replace WAV");
    soundError.clear();
    const std::shared_ptr<const asset::Sound> reloadedSound =
        loader.soundShared("SE", "Blip", &soundError);
    check(reloadedSound && reloadedSound->samples.size() == 4 && soundError.empty(),
          "asset reload: sound loads again after forget");
    check(loader.soundErrors().empty(), "asset reload: sound reload adds no error entry");
    if (g_failures == before) std::cout << "ok   asset reload\n";
}

void testAtomicSideFiles(const std::string &fixture, const fs::path &tmp) {
    int before = g_failures;
    std::string error;

    // Screenshots and save thumbnails use writePng.
    fs::path shotDir = tmp / "shots";
    std::error_code ec;
    fs::create_directories(shotDir, ec);
    std::string pngPath = (shotDir / "shot.png").string();
    asset::Image image = makeImage(3, 2, 10);
    check(asset::writePng(pngPath, image, error), "screenshots: writePng: " + error);
    check(!hasTempFile(shotDir), "screenshots: no temporary file remains after write");
    std::vector<uint8_t> bytes;
    check(asset::readFile(pngPath, bytes, error), "screenshots: read PNG: " + error);
    asset::Image decoded;
    check(asset::decodePng(bytes, decoded, error), "screenshots: decode PNG: " + error);
    check(decoded.width == 3 && decoded.height == 2 && decoded.rgba == image.rgba,
          "screenshots: PNG round-trip");
    asset::Image invalid;
    check(!asset::writePng(pngPath, invalid, error), "screenshots: reject empty image");
    std::vector<uint8_t> afterFailure;
    check(asset::readFile(pngPath, afterFailure, error), "screenshots: read after failure");
    check(afterFailure == bytes, "screenshots: failed write keeps old file");
    asset::Image replacement = makeImage(1, 1, 99);
    check(asset::writePng(pngPath, replacement, error), "screenshots: overwrite PNG");
    check(asset::readFile(pngPath, bytes, error) && asset::decodePng(bytes, decoded, error) &&
              decoded.width == 1 && decoded.height == 1,
          "screenshots: overwritten PNG is valid");
    check(!hasTempFile(shotDir), "screenshots: no temporary file remains after overwrite");
    fs::path blockedPng = shotDir / "blocked.png";
    fs::create_directories(blockedPng, ec);
    error.clear();
    check(!asset::writePng(blockedPng.string(), replacement, error),
          "screenshots: failed write reports error");
    check(fs::is_directory(blockedPng, ec) && !hasTempFile(shotDir),
          "screenshots: failed write keeps old path and removes temp file");

    // A failed save must keep the old target and restore the save count.
    fs::path failedSaveDir = tmp / "failed_save";
    fs::create_directories(failedSaveDir, ec);
    game::Game failing;
    check(startGame(failing, fixture, failedSaveDir.string(), error),
          "save failure: load fixture: " + error);
    fs::create_directories(failing.savePath(0), ec);
    failing.gold = 42;
    failing.saveCount = 12;
    error.clear();
    check(!failing.saveGame(0, error), "save failure: saveGame reports error");
    check(!error.empty(), "save failure: error text is set");
    check(failing.saveCount == 12, "save failure: save count is restored");
    check(fs::is_directory(failing.savePath(0), ec),
          "save failure: old target is kept");
    check(!hasTempFile(failedSaveDir), "save failure: temporary file is removed");

    // Achievements use saveDir/achievements.txt.
    std::string achievementDir = (tmp / "achievements").string();
    game::Game g;
    g.saveDir = achievementDir;
    check(g.load(fixture, error), "achievements: load fixture: " + error);
    g.newGame();
    check(g.unlockAchievement("1/0"), "achievements: unlock 1/0");
    check(g.unlockAchievement("1/2"), "achievements: unlock 1/2");
    check(!g.unlockAchievement("1/0"), "achievements: duplicate unlock is ignored");
    std::string achievementText;
    check(readBytes(g.achievementsPath(), achievementText), "achievements: read file");
    check(achievementText == "1/0\n1/2\n", "achievements: file contents");
    check(!hasTempFile(achievementDir), "achievements: no temporary file remains");
    game::Game loadedAchievements;
    loadedAchievements.saveDir = achievementDir;
    check(loadedAchievements.load(fixture, error), "achievements: reload fixture: " + error);
    check(loadedAchievements.achievementUnlocked("1/0") &&
              loadedAchievements.achievementUnlocked("1/2"),
          "achievements: unlocks survive reload");

    // A blocked achievements path must not crash or leave a temporary file.
    fs::path failedAchievementDir = tmp / "failed_achievements";
    fs::create_directories(failedAchievementDir / "achievements.txt", ec);
    game::Game failingAchievements;
    failingAchievements.saveDir = failedAchievementDir.string();
    check(failingAchievements.load(fixture, error),
          "achievements: load fixture with blocked path: " + error);
    failingAchievements.newGame();
    check(failingAchievements.unlockAchievement("1/0"),
          "achievements: unlock updates memory with blocked path");
    check(fs::is_directory(failedAchievementDir / "achievements.txt", ec),
          "achievements: failed write keeps old path");
    check(!hasTempFile(failedAchievementDir),
          "achievements: failed write removes temporary file");

    // Settings use the key=value config file.
    fs::path configDir = tmp / "settings";
    std::string configPath = (configDir / "nested" / "config.ini").string();
    std::map<std::string, std::string> config;
    config["data"] = "/games/changed";
    config["fullscreen"] = "1";
    config["scale"] = "2";
    check(platform::writeConfig(configPath, config), "settings: writeConfig");
    check(!hasTempFile(configDir), "settings: no temporary file remains after write");
    std::map<std::string, std::string> loadedConfig;
    check(platform::readConfig(configPath, loadedConfig), "settings: readConfig");
    check(loadedConfig == config, "settings: values round-trip");
    config["scale"] = "3";
    config["player_name"] = "Alex";
    check(platform::writeConfig(configPath, config), "settings: overwrite config");
    loadedConfig.clear();
    check(platform::readConfig(configPath, loadedConfig) && loadedConfig == config,
          "settings: overwritten values round-trip");
    check(!hasTempFile(configDir), "settings: no temporary file remains after overwrite");
    fs::path blockedConfig = configDir / "blocked.ini";
    fs::create_directories(blockedConfig, ec);
    check(!platform::writeConfig(blockedConfig.string(), config),
          "settings: failed write reports error");
    check(fs::is_directory(blockedConfig, ec),
          "settings: failed write keeps old path");
    check(!hasTempFile(configDir), "settings: failed write removes temporary file");

    if (g_failures == before) std::cout << "ok   atomic screenshots, achievements and settings\n";
}

void testOriginalSaveThumbnails(const std::string &fixture, const fs::path &tmp) {
    int before = g_failures;
    const std::string saveDir = (tmp / "rvdata-thumbs").string();
    std::error_code ec;
    fs::create_directories(saveDir, ec);
    std::string error;
    asset::Image shot = makeImage(4, 3, 21);
    asset::Image png;
    std::vector<uint8_t> pngBytes;
    auto pngShows = [&](const std::string &path) {
        pngBytes.clear();
        png = asset::Image{};
        return asset::readFile(path, pngBytes, error) && asset::decodePng(pngBytes, png, error) &&
               png.width == shot.width && png.height == shot.height && png.rgba == shot.rgba;
    };

    game::Game g;
    check(startGame(g, fixture, saveDir, error), "rvdata thumbnail: load fixture: " + error);
    check(writeBytes(g.rvdataPath(0), makeOriginalSave(1800, 123, shot)),
          "rvdata thumbnail: write original save");
    game::Game::SaveSlotInfo info;
    check(g.readSaveInfo(0, info), "rvdata thumbnail: read original save info");
    check(info.exists && info.gold == 123 && info.playtimeSec == 30 && info.mapName == "Test Room",
          "rvdata thumbnail: metadata from the original save");
    check(info.screenshot == g.screenshotPath(0) && pngShows(g.screenshotPath(0)),
          "rvdata thumbnail: PNG is created from the embedded bitmap");

    // A PNG that already matches the bitmap is kept, not rewritten.
    fs::last_write_time(g.screenshotPath(0),
                        fs::last_write_time(g.screenshotPath(0), ec) - std::chrono::hours(1), ec);
    const fs::file_time_type keptTime = fs::last_write_time(g.screenshotPath(0), ec);
    game::Game again;
    again.saveDir = saveDir;
    check(again.load(fixture, error), "rvdata thumbnail: second game: " + error);
    check(again.readSaveInfo(0, info) && info.gold == 123 &&
              info.screenshot == again.screenshotPath(0),
          "rvdata thumbnail: second game reads the slot");
    check(fs::last_write_time(again.screenshotPath(0), ec) == keptTime,
          "rvdata thumbnail: matching PNG is not rewritten");

    // A stale PNG, even a newer valid one, must not hide the bitmap.
    asset::Image other = makeImage(4, 3, 99);
    check(asset::writePng(again.screenshotPath(0), other, error),
          "rvdata thumbnail: write stale PNG: " + error);
    game::Game third;
    third.saveDir = saveDir;
    check(third.load(fixture, error), "rvdata thumbnail: third game: " + error);
    check(third.readSaveInfo(0, info) && info.gold == 123, "rvdata thumbnail: read with stale PNG");
    check(pngShows(third.screenshotPath(0)), "rvdata thumbnail: stale PNG is replaced from the bitmap");

    // The cached info notices a damaged sidecar even on the same Game.
    check(writeBytes(third.screenshotPath(0), "not a png"), "rvdata thumbnail: damage PNG");
    check(third.readSaveInfo(0, info) && info.gold == 123,
          "rvdata thumbnail: read with damaged PNG on the same game");
    check(pngShows(third.screenshotPath(0)),
          "rvdata thumbnail: cached info rebuilds a damaged PNG");

    // A damaged PNG is replaced on a fresh load too.
    check(writeBytes(third.screenshotPath(0), "not a png"), "rvdata thumbnail: damage PNG again");
    game::Game fourth;
    fourth.saveDir = saveDir;
    check(fourth.load(fixture, error), "rvdata thumbnail: fourth game: " + error);
    check(fourth.readSaveInfo(0, info) && info.gold == 123,
          "rvdata thumbnail: read with damaged PNG");
    check(pngShows(fourth.screenshotPath(0)), "rvdata thumbnail: damaged PNG is rebuilt from the bitmap");
    if (g_failures == before) std::cout << "ok   original save thumbnails\n";
}

} // namespace

void testTranslationJson(const std::string &fixture, const fs::path &tmp) {
    int before = g_failures;
    rpg::Database db;
    std::string error;
    check(db.load(fixture, error), "translation: load fixture: " + error);
    const std::string path = (tmp / "translations.json").string();
    std::error_code ec;
    fs::remove(path, ec);

    tools::TranslationReport report;
    check(tools::writeTranslationJson(db, path, report, error, false),
          "translation: write fixture JSON: " + error);
    check(report.total == 7 && report.added == 7 && report.translated == 0 &&
              report.obsolete == 0,
          "translation: fixture has three title strings and four event strings");
    std::string raw;
    check(readBytes(path, raw), "translation: read written JSON");
    check(raw.find("\"game\": \"Synthetic Smoke Fixture\"") != std::string::npos,
          "translation: JSON has the game title");
    check(raw.find("\"where\": \"title: continue\"") != std::string::npos &&
              raw.find("\"source\": \"Continue\"") != std::string::npos &&
              raw.find("\"source\": \"Quit\"") != std::string::npos &&
              raw.find("\"where\": \"map 11 event 2 page 1\"") != std::string::npos &&
              raw.find("\"source\": \"You chose yes.\"") != std::string::npos,
          "translation: JSON lists the title labels and events in order");

    // An existing file keeps its translation and order, marks old rows that
    // the game no longer has, and gets new strings appended.
    const std::string old =
        "{\"format\":1,\"strings\":["
        "{\"source\":\"Continue\",\"translation\":\"Weiter\"},"
        "{\"source\":\"Old line\",\"translation\":\"Alt\"}]}";
    check(writeBytes(path, old), "translation: write old JSON");
    tools::TranslationReport merged;
    error.clear();
    check(tools::writeTranslationJson(db, path, merged, error, false),
          "translation: merge old JSON: " + error);
    check(merged.total == 8 && merged.added == 6 && merged.translated == 2 &&
              merged.obsolete == 1,
          "translation: merge counts new, translated and obsolete rows");
    std::string mergedRaw;
    check(readBytes(path, mergedRaw), "translation: read merged JSON");
    size_t posContinue = mergedRaw.find("\"source\": \"Continue\"");
    size_t posOld = mergedRaw.find("\"source\": \"Old line\"");
    size_t posNew = mergedRaw.find("\"source\": \"New Game\"");
    check(posContinue != std::string::npos && posOld != std::string::npos &&
              posNew != std::string::npos && posContinue < posOld && posOld < posNew,
          "translation: merge keeps old order and appends new strings");
    check(mergedRaw.find("\"translation\": \"Weiter\"") != std::string::npos &&
              mergedRaw.find("\"translation\": \"Alt\"") != std::string::npos &&
              mergedRaw.find("\"obsolete\": true") != std::string::npos,
          "translation: merge keeps translations and marks obsolete rows");

    // A row written with the visible text (no padding or message codes) finds
    // its game string on a merge, so its translation is kept and moved to the
    // exact source the game uses.
    const std::string visible =
        "{\"format\":1,\"strings\":["
        "{\"source\":\"  Synthetic sweep text.\",\"translation\":\"Sichtbar\"},"
        "{\"source\":\"Continue\",\"translation\":\"Weiter\"}]}";
    check(writeBytes(path, visible), "translation: write visible-text JSON");
    tools::TranslationReport visibleReport;
    error.clear();
    check(tools::writeTranslationJson(db, path, visibleReport, error, false),
          "translation: merge visible-text JSON: " + error);
    std::string visibleRaw;
    check(readBytes(path, visibleRaw), "translation: read visible-text merge");
    check(visibleRaw.find("\"source\": \"Synthetic sweep text.\"") != std::string::npos &&
              visibleRaw.find("\"source\": \"  Synthetic sweep text.\"") == std::string::npos &&
              visibleRaw.find("\"translation\": \"Sichtbar\"") != std::string::npos &&
              visibleRaw.find("\"where\": \"map 11 event 1 page 1\"") != std::string::npos,
          "translation: visible-text row moves to the game source and keeps its translation");
    check(visibleReport.total == 7 && visibleReport.added == 5 &&
              visibleReport.translated == 2 && visibleReport.obsolete == 0,
          "translation: visible-text row is not obsolete or new");

    // Surrogate pairs become UTF-8, and a duplicate row with an empty
    // translation takes the text from the later row instead of losing it.
    const std::string surrogate =
        "{\"format\":1,\"strings\":["
        "{\"source\":\"Continue\",\"translation\":\"\"},"
        "{\"source\":\"Continue\",\"translation\":\"Weiter\"},"
        "{\"source\":\"Old line\",\"translation\":\"\\ud83d\\ude00\"}]}";
    check(writeBytes(path, surrogate), "translation: write JSON with escapes");
    tools::TranslationReport escaped;
    error.clear();
    check(tools::writeTranslationJson(db, path, escaped, error, false),
          "translation: merge JSON with escapes: " + error);
    std::string escapedRaw;
    check(readBytes(path, escapedRaw), "translation: read escaped JSON");
    check(escapedRaw.find("\"translation\": \"Weiter\"") != std::string::npos &&
              escapedRaw.find("\xF0\x9F\x98\x80") != std::string::npos,
          "translation: surrogate pair and duplicate row keep their text");
    check(escaped.total == 8 && escaped.obsolete == 1,
          "translation: duplicate row is stored once");

    // UTF-8 with a byte order mark (Notepad "UTF-8 with BOM") is accepted
    // and written back without the mark.
    const std::string bom =
        "\xEF\xBB\xBF{\"format\":1,\"strings\":["
        "{\"source\":\"Continue\",\"translation\":\"Weiter\"}]}";
    check(writeBytes(path, bom), "translation: write BOM JSON");
    tools::TranslationReport bomReport;
    error.clear();
    check(tools::writeTranslationJson(db, path, bomReport, error, false),
          "translation: merge BOM JSON: " + error);
    std::string bomRaw;
    check(readBytes(path, bomRaw) && !bomRaw.empty() && bomRaw[0] == '{' &&
              bomRaw.find("\"translation\": \"Weiter\"") != std::string::npos &&
              bomReport.total == 7 && bomReport.added == 6 && bomReport.translated == 1,
          "translation: BOM JSON keeps its translation and drops the mark");

    // Missing output folders are created for the generator command.
    const fs::path nested = tmp / "new" / "folder" / "translations.json";
    tools::TranslationReport nestedReport;
    error.clear();
    check(tools::writeTranslationJson(db, nested.string(), nestedReport, error, false) &&
              fs::is_regular_file(nested) && nestedReport.total == 7,
          "translation: generator creates missing output folders: " + error);

    // A broken file is reported and left untouched.
    check(writeBytes(path, "{not json"), "translation: write broken JSON");
    tools::TranslationReport broken;
    error.clear();
    check(!tools::writeTranslationJson(db, path, broken, error, false),
          "translation: malformed JSON is rejected");
    std::string after;
    check(readBytes(path, after) && after == "{not json",
          "translation: malformed JSON is not overwritten");
    const std::string badNumber = "{\"format\":1,\"strings\":[],\"n\":01}";
    check(writeBytes(path, badNumber), "translation: write JSON with bad number");
    error.clear();
    check(!tools::writeTranslationJson(db, path, broken, error, false),
          "translation: bad JSON number is rejected");
    const std::string loneSurrogate =
        "{\"format\":1,\"strings\":[{\"source\":\"A\",\"translation\":\"\\ud83d\"}]}";
    check(writeBytes(path, loneSurrogate), "translation: write JSON with lone surrogate");
    error.clear();
    check(!tools::writeTranslationJson(db, path, broken, error, false),
          "translation: lone surrogate is rejected");
    if (g_failures == before) std::cout << "ok   translation JSON generator\n";
}

void testBadInputs(const std::string &fixture, const fs::path &tmp) {
    int before = g_failures;
    asset::Image image;
    asset::Sound sound;
    std::string error;

    std::vector<uint8_t> junk = {'n', 'o', 't', ' ', 'a', 'n', ' ', 'i', 'm', 'a', 'g', 'e'};
    check(!asset::decodePng(junk, image, error), "bad assets: junk PNG is rejected");
    check(!error.empty(), "bad assets: junk PNG gives an error");
    error.clear();
    check(!asset::decodeSound(junk, sound, error), "bad assets: junk audio is rejected");
    check(!error.empty(), "bad assets: junk audio gives an error");

    // A PNG header with huge dimensions must fail before any size multiplication
    // or allocation can overflow. The CRC is not checked by the decoder.
    auto be32 = [](std::vector<uint8_t> &out, uint32_t value) {
        out.push_back(static_cast<uint8_t>(value >> 24));
        out.push_back(static_cast<uint8_t>(value >> 16));
        out.push_back(static_cast<uint8_t>(value >> 8));
        out.push_back(static_cast<uint8_t>(value));
    };
    auto pngChunk = [&](std::vector<uint8_t> &png, const char *type, const std::vector<uint8_t> &body) {
        be32(png, static_cast<uint32_t>(body.size()));
        png.insert(png.end(), type, type + 4);
        png.insert(png.end(), body.begin(), body.end());
        png.insert(png.end(), {0, 0, 0, 0});
    };
    std::vector<uint8_t> huge = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
    std::vector<uint8_t> ihdr;
    be32(ihdr, 0x7fffffffu);
    be32(ihdr, 0x7fffffffu);
    ihdr.insert(ihdr.end(), {8, 6, 0, 0, 0});
    pngChunk(huge, "IHDR", ihdr);
    pngChunk(huge, "IDAT", {0});
    pngChunk(huge, "IEND", {});
    error.clear();
    check(!asset::decodePng(huge, image, error), "bad assets: huge PNG dimensions are rejected");
    check(error.find("too large") != std::string::npos,
          "bad assets: huge PNG reports the size limit");

    std::string tinyPath = (tmp / "tiny-bad.png").string();
    error.clear();
    check(asset::writePng(tinyPath, makeImage(2, 2, 3), error), "bad assets: make tiny PNG: " + error);
    std::vector<uint8_t> pngBytes;
    check(asset::readFile(tinyPath, pngBytes, error), "bad assets: read tiny PNG: " + error);
    std::vector<uint8_t> cut(pngBytes.begin(), pngBytes.begin() +
                             static_cast<long>(std::min<size_t>(pngBytes.size(), 24)));
    error.clear();
    check(!asset::decodePng(cut, image, error), "bad assets: truncated PNG is rejected");

    // A float WAV with a NaN sample must not reach lround with a non-finite value.
    auto le16 = [](std::vector<uint8_t> &out, uint16_t value) {
        out.push_back(static_cast<uint8_t>(value));
        out.push_back(static_cast<uint8_t>(value >> 8));
    };
    auto le32 = [](std::vector<uint8_t> &out, uint32_t value) {
        out.push_back(static_cast<uint8_t>(value));
        out.push_back(static_cast<uint8_t>(value >> 8));
        out.push_back(static_cast<uint8_t>(value >> 16));
        out.push_back(static_cast<uint8_t>(value >> 24));
    };
    auto appendAscii = [](std::vector<uint8_t> &out, const char *text) {
        out.insert(out.end(), text, text + 4);
    };
    std::vector<uint8_t> nanWav;
    appendAscii(nanWav, "RIFF");
    le32(nanWav, 40);
    appendAscii(nanWav, "WAVE");
    appendAscii(nanWav, "fmt ");
    le32(nanWav, 16);
    le16(nanWav, 3);        // IEEE float
    le16(nanWav, 1);        // mono
    le32(nanWav, 44100);
    le32(nanWav, 176400);
    le16(nanWav, 4);        // block align
    le16(nanWav, 32);       // bits
    appendAscii(nanWav, "data");
    le32(nanWav, 4);
    le32(nanWav, 0x7fc00000u);   // quiet NaN
    sound = asset::Sound{};
    error.clear();
    check(asset::decodeSound(nanWav, sound, error), "bad assets: NaN float WAV decodes: " + error);
    check(sound.samples.size() == 1 && sound.samples[0] == 0,
          "bad assets: NaN float sample becomes silence");

    std::vector<uint8_t> fakeOgg = {'O', 'g', 'g', 'S', 0, 0, 0, 0, 0, 0, 0, 0};
    error.clear();
    check(!asset::decodeSound(fakeOgg, sound, error), "bad assets: truncated OGG is rejected");

    // A damaged data file fails with an error instead of crashing or loading half a game.
    fs::path badFixture = tmp / "bad-fixture";
    std::error_code ec;
    fs::create_directories(badFixture, ec);
    if (!ec) fs::copy(fixture, badFixture, fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
    check(!ec, "bad data: copy fixture");
    if (!ec) {
        check(writeBytes((badFixture / "System.rvdata").string(), "bad"),
              "bad data: truncate System.rvdata");
        game::Game g;
        std::string loadError;
        check(!g.load(badFixture.string(), loadError), "bad data: truncated System.rvdata is rejected");
        check(!loadError.empty(), "bad data: truncated System.rvdata gives an error");
    }
    if (g_failures == before) std::cout << "ok   bad asset and data handling\n";
}

int main(int argc, char **argv) {
    std::string fixture = argc > 1 ? argv[1] : "tests/fixture";
    std::error_code ec;
    fixture = fs::absolute(fixture, ec).string();
    if (!fs::is_regular_file(fs::path(fixture) / "System.rvdata")) {
        std::cerr << "error: missing synthetic fixture: " << fixture << "\n";
        return 2;
    }
    fs::path tmp = makeTempDir();
    if (tmp.empty()) {
        std::cerr << "error: cannot create a temporary folder\n";
        return 2;
    }
    testRoundTrip(fixture, tmp);
    testSaveInfoCache(fixture, tmp);
    testSaveCountCache(fixture, tmp);
    testAssetReload(tmp);
    testOriginalSaveThumbnails(fixture, tmp);
    testAudioState(fixture, tmp);
    testBackupsAndCorruption(fixture, tmp);
    testAtomicSideFiles(fixture, tmp);
    testTranslationJson(fixture, tmp);
    testBadInputs(fixture, tmp);
    fs::remove_all(tmp, ec);

    if (g_failures != 0) {
        std::cerr << "save tests: " << g_failures << " failed\n";
        return 1;
    }
    std::cout << "save tests: all passed\n";
    return 0;
}
