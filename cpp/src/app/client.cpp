// changed: the windowed native client. It draws the map with keyboard and
// controller input, a fixed 60 Hz loop and aspect-preserving window scaling.
// The game data, art and sound always come from the player's own game copy.
#include <algorithm>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "app/playtest.h"
#include "app/save_prefetch.h"
#include "asset/png_write.h"
#include "game/game.h"
#include "platform/audio.h"
#include "platform/crash.h"
#include "platform/input.h"
#include "platform/loop.h"
#include "platform/paths.h"
#include "platform/window.h"
#include "render/render.h"

namespace {

// Whiteout's Game.ini override file (IniUtil.write and [Whiteout] Language)
// goes next to config.ini, never into the player's game copy.
std::string gameSettingsPath(const std::string &configPath) {
    std::filesystem::path dir =
        std::filesystem::path(platform::absolutePath(configPath)).parent_path();
    if (dir.empty()) dir = ".";
    return (dir / "game_settings.ini").string();
}

void usage(const char *prog) {
    std::printf(
        "usage: %s [options]\n"
        "  --data DIR        folder of your own full game copy\n"
        "  --assets-dir DIR  take Graphics/ and Audio/ from DIR\n"
        "  --save-dir DIR    folder for save slots (default: Saves/ next to the data)\n"
        "  --config FILE     settings file (default: user config folder)\n"
        "  --no-save-config  do not remember the game folder\n"
        "  --map N           start on map N\n"
        "  --x X --y Y       start position\n"
        "  --seed N          random seed (default 12345)\n"
        "  --scale N         window size factor (0 = fit the desktop)\n"
        "  --fullscreen      start fullscreen\n"
        "  --frames N        run N game steps, then exit (for tests)\n"
        "  --fast            run at full speed, no 60 Hz pacing (with --frames: stop after N)\n"
        "  --debug           start with the debug overlay (same as F3)\n"
        "  --diagnose        print environment, paths, drivers and exit\n"
        "  --keys STRING     scripted keys for tests: w/a/s/d, e = action, x = cancel, c = Ctrl\n"
        "  --record FILE     record inputs, seed, save slots and state trace (JSONL)\n"
        "  --replay FILE     play back a --record file\n"
        "  --verify          with --replay: compare the result with the recording\n"
        "  --screenshot FILE save a frame as PNG\n"
        "  --audio-test      play a generated 2 s WAV tone on the SE channel\n"
        "  --sound FILE      play an audio file (WAV or OGG) on the SE channel\n"
        "  --crash-test      stop with a test crash (writes the crash log)\n"
        "  --assert-test     stop with a failed assertion (writes the crash log)\n"
        "  --help            show this text\n"
        "Keys: arrows move, Z/Enter/Space action, X/Esc cancel, Shift dash,\n"
        "      Ctrl skip text and cutscene waits, F8 bug report, F5/F11 fullscreen,\n"
        "      F12 screenshot, F1 settings (controls, controller map, guide, debug menu),\n"
        "      F3 debug overlay\n"
        "      WASD and Q stay free for the game's special-edition controls.\n"
        "      Controller: Start settings, Back screenshot, Y+LB guide, Y+RB grid,\n"
        "                  LT hold load latest, RT hold wild beat, A/B/X/Y action/cancel/skip/dash\n",
        prog);
}

#if defined(_WIN32)
// A bad write reaches the Windows crash handler as an access violation, just
// like a real hardware crash. The volatile load stops the compiler from
// folding the write away.
void triggerAccessViolation() {
    volatile int zero = 0;
    *reinterpret_cast<volatile int *>(static_cast<std::intptr_t>(zero)) = 1;
}
#endif

// A short test tone: 440 Hz, silence, 660 Hz, silence. It needs no game files
// and proves that the mixer and the audio device work.
asset::Sound makeTestTone() {
    constexpr double kPi = 3.14159265358979323846;
    asset::Sound sound;
    sound.format = "wav";
    sound.channels = 2;
    sound.sampleRate = 44100;
    sound.bitsPerSample = 16;
    const double segments[4][2] = {{440.0, 0.5}, {0.0, 0.5}, {660.0, 0.5}, {0.0, 0.5}};
    for (const auto &segment : segments) {
        int frames = static_cast<int>(segment[1] * sound.sampleRate);
        for (int i = 0; i < frames; ++i) {
            double t = static_cast<double>(i) / sound.sampleRate;
            double fade = std::min(1.0, std::min(t / 0.01, (segment[1] - t) / 0.01));
            double value = segment[0] > 0 ? std::sin(2.0 * kPi * segment[0] * t) * 0.3 * fade : 0.0;
            int16_t sample = static_cast<int16_t>(value * 32767.0);
            sound.samples.push_back(sample);
            sound.samples.push_back(sample);
        }
    }
    sound.seconds = 2.0;
    return sound;
}

// Shows a channel lamp, a marker that moves with the game clock and a progress
// bar for the mixed audio.
void drawAudioTest(platform::Window &window, const platform::Audio &audio,
                   unsigned long long step) {
    SDL_Renderer *r = window.renderer();
    if (!r) return;
    for (int i = 0; i < static_cast<int>(platform::AudioChannel::Count); ++i) {
        bool on = audio.playing(static_cast<platform::AudioChannel>(i));
        SDL_Rect box{12 + i * 26, 12, 18, 18};
        SDL_SetRenderDrawColor(r, on ? 90 : 40, on ? 210 : 40, on ? 120 : 40, 255);
        SDL_RenderFillRect(r, &box);
    }
    int markerX = static_cast<int>((step * 4) % (platform::kCanvasWidth - 24));
    SDL_Rect marker{markerX, 44, 24, 8};
    SDL_SetRenderDrawColor(r, 230, 230, 240, 255);
    SDL_RenderFillRect(r, &marker);
    double seconds = audio.sampleRate() > 0
                         ? static_cast<double>(audio.mixedFrames()) / audio.sampleRate()
                         : 0.0;
    int width = static_cast<int>(std::fmod(seconds, 2.0) / 2.0 * (platform::kCanvasWidth - 24));
    SDL_Rect progress{12, 70, std::max(1, width), 4};
    SDL_SetRenderDrawColor(r, 90, 200, 230, 255);
    SDL_RenderFillRect(r, &progress);
}

// Saves the logical 544x416 frame, not the scaled window, so the image matches
// the game canvas.
bool shot(platform::Window &window, const std::string &path) {
    std::string error;
    if (!window.endCapture(path, error)) {
        std::fprintf(stderr, "screenshot failed: %s\n", error.c_str());
        return false;
    }
    std::printf("screenshot: %s\n", path.c_str());
    return true;
}

// Prints the details useful in a bug report. It never opens a window or
// changes the game folder, saves or settings.
int runDiagnose(const std::string &dataArg, const std::string &assetsArg,
                const std::string &saveDirArg, const std::string &configPath,
                const std::string &crashPath,
                const std::map<std::string, std::string> &config) {
    auto regularFile = [](const std::string &path) {
        std::error_code ec;
        return std::filesystem::is_regular_file(path, ec);
    };
    std::printf("Whiteout diagnostics\n");
#if defined(_WIN32)
    std::printf("platform: Windows\n");
#elif defined(__linux__)
    std::printf("platform: Linux\n");
#elif defined(__APPLE__)
    std::printf("platform: macOS\n");
#else
    std::printf("platform: other\n");
#endif
    std::printf("config: %s (%s)\n", platform::absolutePath(configPath).c_str(),
                regularFile(configPath) ? "present" : "not found");
    std::printf("crash log: %s (%s)\n", platform::absolutePath(crashPath).c_str(),
                regularFile(crashPath) ? "present" : "not found");

    const bool badDataArg = !dataArg.empty() && !platform::isGameDataDir(dataArg);
    const std::string gameDir = badDataArg ? "" : platform::findGameData(dataArg, config);
    if (!gameDir.empty()) {
        std::printf("data: %s\n", gameDir.c_str());
    } else if (badDataArg) {
        std::printf("data: NOT FOUND (--data is not a game folder)\n");
    } else {
        std::printf("data: NOT FOUND\n");
    }
    if (gameDir.empty()) {
        std::printf("game: not loaded\n");
    } else {
        std::string assetArg = assetsArg;
        if (assetArg.empty()) {
            auto it = config.find("assets");
            if (it != config.end()) assetArg = it->second;
        }
        const std::string assetRoot = platform::findAssetsDir(gameDir, assetArg);
        const std::string assetsShown = assetRoot.empty() ? gameDir : assetRoot;
        std::printf("assets: %s (%s)\n", assetsShown.c_str(),
                    platform::hasGraphicsAndAudio(assetsShown) ? "Graphics and Audio found"
                                                               : "Graphics or Audio missing");
        const std::string fontPath = render::Renderer::findFont(assetsShown);
        std::printf("font: %s\n", fontPath.empty() ? "Unifont.ttf NOT FOUND" : fontPath.c_str());

        game::Game g;
        g.assetDir = assetRoot;
        if (!saveDirArg.empty()) g.saveDir = platform::absolutePath(saveDirArg);
        g.iniStorePath = gameSettingsPath(configPath);
        std::string loadError;
        if (g.load(gameDir, loadError)) {
            std::printf("game: loaded (version %d)\n", g.db.system.versionId);
            std::printf("translation: %s\n", g.translationStatus().c_str());
            const int saves = g.countSaves();
            std::printf("saves: %s (%d save%s", g.saveDir.c_str(), saves, saves == 1 ? "" : "s");
            if (saves > 0) {
                const int latest = g.latestSaveSlot(false);
                if (latest >= 0) std::printf(", latest slot %d", latest + 1);
            }
            std::printf(")\n");
        } else {
            std::printf("game: load failed: %s\n", loadError.c_str());
            std::printf("saves: %s\n", g.saveDir.empty() ? "(unknown)" : g.saveDir.c_str());
        }
    }

    platform::Audio audio;
    std::string audioError;
    if (audio.init(audioError)) {
        std::printf("audio: %d Hz, %d ch, driver %s\n", audio.sampleRate(),
                    audio.deviceChannels(), audio.driver());
        audio.shutdown();
    } else {
        std::printf("audio: unavailable (%s)\n", audioError.c_str());
    }
    if (SDL_InitSubSystem(SDL_INIT_VIDEO) == 0) {
        const char *driver = SDL_GetCurrentVideoDriver();
        std::printf("video: driver %s\n", driver ? driver : "?");
        SDL_QuitSubSystem(SDL_INIT_VIDEO);
    } else {
        std::printf("video: unavailable (%s)\n", SDL_GetError());
        SDL_ClearError();
    }
    platform::allowSteamVirtualGamepad();
    if (SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER) == 0) {
        int pads = 0;
        std::string names;
        const int count = SDL_NumJoysticks();
        for (int i = 0; i < count; ++i) {
            if (!SDL_IsGameController(i)) continue;
            ++pads;
            const char *name = SDL_GameControllerNameForIndex(i);
            if (name && *name) {
                if (!names.empty()) names += ", ";
                names += name;
            }
        }
        std::printf("controllers: %d%s%s%s\n", pads, names.empty() ? "" : " (", names.c_str(),
                    names.empty() ? "" : ")");
        SDL_QuitSubSystem(SDL_INIT_GAMECONTROLLER);
    } else {
        std::printf("controllers: unavailable (%s)\n", SDL_GetError());
        SDL_ClearError();
    }
    return 0;
}

platform::AudioChannel channelForFolder(const std::string &folder) {
    if (folder == "BGS") return platform::AudioChannel::Bgs;
    if (folder == "ME") return platform::AudioChannel::Me;
    if (folder == "SE") return platform::AudioChannel::Se;
    return platform::AudioChannel::Bgm;
}

// Sends the game's sound commands to the SDL2 mixer. The game resolves nothing
// itself; this adapter reads the file from the player's copy through the same
// asset cache and starts it on the matching channel.
class GameSound : public game::SoundSink {
public:
    GameSound(game::Game &game, platform::Audio &audio) : game_(game), audio_(audio) {}

    void play(const std::string &folder, const rpg::AudioRef &ref, bool loop) override {
        platform::AudioChannel channel = channelForFolder(folder);
        std::string error;
        std::shared_ptr<const asset::Sound> sound = game_.assets.soundShared(folder, ref.name, &error);
        if (!sound) {
            std::fprintf(stderr, "sound: %s/%s: %s\n", folder.c_str(), ref.name.c_str(),
                         error.c_str());
            return;
        }
        float volume = std::max(0, std::min(ref.volume, 100)) / 100.0f;
        // The game's pitch is 50 to 150; 100 plays at the recorded speed.
        float rate = std::max(50, std::min(ref.pitch, 150)) / 100.0f;
        bool started = audio_.play(channel, sound, loop, volume, rate, &error);
        float seconds = sound->seconds;
        // The mixer shares the decoded clip and keeps it alive while it plays.
        // Drop the loader's reference so replaced tracks do not pile up.
        game_.assets.forgetSound(folder, ref.name);
        if (!started) {
            std::fprintf(stderr, "sound: %s/%s: %s\n", folder.c_str(), ref.name.c_str(),
                         error.c_str());
            return;
        }
        std::printf("sound: %s %s (%.2f s, volume %d, pitch %d)\n",
                    platform::audioChannelName(channel), ref.name.c_str(), seconds,
                    ref.volume, ref.pitch);
    }

    void stop(const std::string &folder) override { audio_.stop(channelForFolder(folder)); }

    void setPaused(const std::string &folder, bool paused) override {
        audio_.setPaused(channelForFolder(folder), paused);
        std::printf("sound: %s %s\n", platform::audioChannelName(channelForFolder(folder)),
                    paused ? "paused" : "resumed");
    }

    bool playing(const std::string &folder) const override {
        return audio_.playing(channelForFolder(folder));
    }

    void setVolume(const std::string &folder, float volume) override {
        audio_.setVolume(channelForFolder(folder), volume);
    }

    void setPitch(const std::string &folder, float rate) override {
        audio_.setRate(channelForFolder(folder), rate);
    }

private:
    game::Game &game_;
    platform::Audio &audio_;
};

// ---------------------------------------------------------------------------
// Phase 4 scene state
// ---------------------------------------------------------------------------
struct SaveSceneState {
    bool saving = true;
    int returnTo = 0;          // 0 map (event), 1 menu, 2 title
    int cursor = 0, top = 0;
    save_prefetch::State prefetch;
    // Save+ manager phase: 0 normal, 1 menu, 10 copy, 20 move, 11/21
    // overwrite prompt, 30 delete prompt.
    int phase = 0, menuCursor = 0, promptCursor = 0, source = 0;
    game::Game::SaveSlotInfo info;
};

} // namespace

int main(int argc, char **argv) {
    SDL_SetMainReady();
    std::string dataDir, assetsDir, saveDirArg, configPath = platform::configDir() + "/config.ini";
    std::string screenshot, wavPath;
    bool saveConfig = true, fullscreen = false, fullscreenSet = false, vsync = true;
    bool audioTest = false, crashTest = false, assertTest = false, fast = false, startDebug = false;
    bool diagnose = false, verifyReplay = false;
    bool scaleSet = false;
    int scale = 2, mapId = -1, startX = -1, startY = -1, frames = -1;
    unsigned seed = 12345;
    std::string keys, recordPath, replayPath;

    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&]() -> const char * { return i + 1 < argc ? argv[++i] : ""; };
        if (a == "--data") dataDir = next();
        else if (a == "--assets-dir") assetsDir = next();
        else if (a == "--save-dir") saveDirArg = next();
        else if (a == "--config") configPath = next();
        else if (a == "--no-save-config") saveConfig = false;
        else if (a == "--map") mapId = std::atoi(next());
        else if (a == "--x") startX = std::atoi(next());
        else if (a == "--y") startY = std::atoi(next());
        else if (a == "--seed") seed = static_cast<unsigned>(std::strtoul(next(), nullptr, 10));
        else if (a == "--scale") { scale = std::atoi(next()); scaleSet = true; }
        else if (a == "--fullscreen") { fullscreen = true; fullscreenSet = true; }
        else if (a == "--frames") frames = std::atoi(next());
        else if (a == "--fast") fast = true;
        else if (a == "--debug") startDebug = true;
        else if (a == "--diagnose") diagnose = true;
        else if (a == "--keys") keys = next();
        else if (a == "--record") recordPath = next();
        else if (a == "--replay") replayPath = next();
        else if (a == "--verify") verifyReplay = true;
        else if (a == "--screenshot") screenshot = next();
        else if (a == "--audio-test") audioTest = true;
        else if (a == "--wav" || a == "--sound") wavPath = next();
        else if (a == "--crash-test") crashTest = true;
        else if (a == "--assert-test") assertTest = true;
        else if (a == "--help" || a == "-h") {
            usage(argv[0]);
            return 0;
        } else {
            std::fprintf(stderr, "changed: unknown option %s\n", a.c_str());
            usage(argv[0]);
            return 2;
        }
    }
    if (!recordPath.empty() && !replayPath.empty()) {
        std::fprintf(stderr, "changed: --record and --replay cannot be used together\n");
        return 2;
    }
    if (!replayPath.empty() && !keys.empty()) {
        std::fprintf(stderr, "changed: --replay cannot be combined with --keys\n");
        return 2;
    }
    if (verifyReplay && replayPath.empty()) {
        std::fprintf(stderr, "changed: --verify needs --replay FILE\n");
        return 2;
    }

    // The crash log sits next to the settings file, so it is easy to find.
    std::string crashPath = "crash.log";
    size_t slash = configPath.find_last_of('/');
    if (slash != std::string::npos) crashPath = configPath.substr(0, slash) + "/crash.log";
    std::map<std::string, std::string> config;
    platform::readConfig(configPath, config);
    // Action guide behaviour while CE15's overlay is open (switch 325):
    // 0 original, 1 lock the player while it is open, 2 Shift turns pages.
    int guideMode = 1;
    if (auto it = config.find("guide_mode"); it != config.end()) {
        int saved = std::atoi(it->second.c_str());
        if (saved >= 0 && saved <= 2) guideMode = saved;
    }
    playtest::ReplayData replay;
    const bool replayActive = !replayPath.empty();
    const bool verifying = replayActive && verifyReplay;
    std::ostringstream verifyTrace;
    if (replayActive) {
        std::string replayError;
        if (!playtest::loadReplay(replayPath, replay, replayError)) {
            std::fprintf(stderr, "changed: %s\n", replayError.c_str());
            return 2;
        }
        seed = replay.header.seed;
        if (replay.header.guideMode >= 0 && replay.header.guideMode <= 2)
            guideMode = replay.header.guideMode;
    }
    if (diagnose)
        return runDiagnose(dataDir, assetsDir, saveDirArg, configPath, crashPath, config);

    platform::crash::install(crashPath);
    if (crashTest) {
#if defined(_WIN32)
        platform::crash::log("crash test: writing through a null pointer");
        triggerAccessViolation();
#else
        platform::crash::log("crash test: raising SIGSEGV");
        std::raise(SIGSEGV);
#endif
    }
    if (assertTest) PORT_CHECK(false);
    if (!scaleSet && config.count("scale")) {
        int saved = std::atoi(config["scale"].c_str());
        if (saved >= 1 && saved <= 6) scale = saved;
    }
    if (!fullscreenSet && config.count("fullscreen")) fullscreen = config["fullscreen"] == "1";
    if (config.count("reduce_flicker")) vsync = config["reduce_flicker"] != "0";

    const bool badDataArg = !dataDir.empty() && !platform::isGameDataDir(dataDir);
    if (badDataArg) {
        std::fprintf(stderr, "changed: %s is not a game folder (no System.rvdata or Data/System.rvdata)\n",
                     dataDir.c_str());
        return 2;
    }
    std::string gameDir = platform::findGameData(dataDir, config);
    if (gameDir.empty()) {
        std::fprintf(stderr,
                     "changed: no game data found.\n\n"
                     "This port does not contain the game. It plays your own full copy.\n"
                     "Give its folder on the command line, or set CHANGED_DATA:\n\n"
                     "  %s --data \"/path/to/Changed-special\"\n\n"
                     "The port reads the maps, graphics and audio from that folder, so a\n"
                     "game update is used without a new build.\n",
                     argv[0]);
        return 2;
    }
    if (assetsDir.empty() && config.count("assets")) assetsDir = config["assets"];
    std::string assetRoot = platform::findAssetsDir(gameDir, assetsDir);
    std::string assetsShown = assetRoot.empty() ? gameDir : assetRoot;

    platform::crash::log("started: data=" + gameDir);
    std::printf("changed - native port, phase 2 renderer\ndata: %s\n", gameDir.c_str());
    std::printf("crash log: %s\n", platform::crash::logPath().c_str());
    std::printf("assets: %s\n", assetsShown.c_str());
    if (!platform::hasGraphicsAndAudio(assetsShown)) {
        std::printf("note: no Graphics/ and Audio/ folder found. Art and sound come from your\n"
                    "      full game copy; this debug view needs neither.\n");
    }

    game::Game g;
    g.assetDir = assetRoot;
    g.randomSeed = seed;
    std::string error;
    // Set before load so [Whiteout] Language is read at startup.
    g.iniStorePath = gameSettingsPath(configPath);
    if (!g.load(gameDir, error)) {
        std::fprintf(stderr, "changed: cannot load game: %s\n", error.c_str());
        return 1;
    }
    if (!saveDirArg.empty()) {
        g.saveDir = platform::absolutePath(saveDirArg);
        g.loadAchievements();
    }
    if (config.count("player_name")) g.setPlayerName(config["player_name"]);
    if (replayActive && !replay.header.playerName.empty())
        g.setPlayerName(replay.header.playerName);
    if (!g.translationError.empty())
        std::fprintf(stderr, "changed: translation: %s\n", g.translationError.c_str());
    else if (!g.translation.path.empty())
        std::printf("translation: %s\n", g.translationStatus().c_str());
    platform::Audio audio;
    bool audioOpen = audio.init(error);
    if (!audioOpen) std::fprintf(stderr, "changed: no sound: %s\n", error.c_str());
    GameSound gameSound(g, audio);
    if (audioOpen) g.soundSink = &gameSound;

    g.quiet = true;   // the window draws text; keep the terminal clean
    g.interactive = true;   // messages and choices wait for the player

    // The game opens with Scene_Title (System/Title.png and its three command
    // rows). A debug start with --map or --x/--y skips the title and the intro.
    bool directStart = mapId > 0 || startX >= 0 || startY >= 0;
    if (replayActive) {
        if (replay.header.directStart) {
            directStart = true;
            mapId = replay.header.mapId;
            startX = replay.header.x;
            startY = replay.header.y;
        } else {
            directStart = false;
            mapId = -1;
            startX = -1;
            startY = -1;
        }
    }
    playtest::Recorder recorder;
    bool recording = false;
    if (!recordPath.empty()) {
        std::string recError;
        if (!recorder.open(recordPath, recError)) {
            std::fprintf(stderr, "changed: %s\n", recError.c_str());
            return 2;
        }
        recording = true;
    }
    if (directStart) {
        g.newGame();
        // The intro gives the leader the real "01" sheet with command 322.
        // Direct map starts skip it, so use that sheet here.
        if (!g.party.empty()) {
            int leaderId = g.party.front();
            if (leaderId > 0 && leaderId < static_cast<int>(g.db.actors.size())) {
                rpg::Actor &leader = g.db.actors[leaderId];
                if (leader.characterName.empty()) {
                    leader.characterName = "01";
                    leader.characterIndex = 0;
                }
            }
        }
        if (mapId > 0) g.setupMap(mapId);
        g.placePlayer(startX >= 0 ? startX : g.playerX, startY >= 0 ? startY : g.playerY);
    }
    if (recording || verifying) {
        if (recording) {
            playtest::RecordHeader header;
            header.seed = g.randomSeed;
            header.directStart = directStart;
            header.mapId = directStart ? g.mapId : 0;
            header.x = directStart ? g.playerX : 0;
            header.y = directStart ? g.playerY : 0;
            header.saveSlot = g.latestSaveSlot(false);
            header.saveCount = g.countSaves();
            header.saveDir = g.saveDir;
            header.playerName = g.playerName;
            header.guideMode = guideMode;
            recorder.writeHeader(header);
            g.traceOut = &recorder.stream();
        } else {
            g.traceOut = &verifyTrace;
        }
        g.traceJson = true;
        if (directStart) g.traceMap();
    }

    if (saveConfig) {
        std::map<std::string, std::string> updated = config;
        updated["data"] = gameDir;
        if (platform::writeConfig(configPath, updated))
            std::printf("config: %s\n", configPath.c_str());
    }

    platform::WindowConfig windowConfig;
    windowConfig.title = "Changed - native port";
    windowConfig.scale = scale;
    windowConfig.fullscreen = fullscreen;
    windowConfig.vsync = vsync;
    // With no saved or given window mode or size, a display that cannot hold
    // the default 2x window (a Steam Deck, a 1366x768 laptop) starts
    // fullscreen at its own size, and Steam's Game Mode fills the screen at
    // any size. The choice is made again on each start.
    const bool windowChosen = scaleSet || fullscreenSet || config.count("scale") || config.count("fullscreen");
    windowConfig.autoFullscreen = !windowChosen;
    auto envIsOne = [](const char *name) {
        const char *value = std::getenv(name);
        return value && std::strcmp(value, "1") == 0;
    };
    windowConfig.steamGameMode = envIsOne("SteamGamepadUI") || envIsOne("SteamOS");
    platform::Window window;
    if (!window.init(windowConfig, error)) {
        std::fprintf(stderr, "changed: %s\n", error.c_str());
        if (recording) {
            recorder.writeEnd(0, g.frameCount);
            recorder.close();
        }
        return 1;
    }

    render::Renderer scene;
    scene.init(window.renderer(), &g.assets, assetsShown);
    g.measureText = [&scene](const std::string &text) { return scene.textWidth(text); };

    platform::Input input;
    if (!input.init(error)) std::fprintf(stderr, "changed: keyboard only: %s\n", error.c_str());
    // Keyboard bindings from the original VX button layout (F1 -> Controls).
    auto loadKey = [&](const char *configKey, platform::Action action) {
        auto it = config.find(configKey);
        if (it == config.end()) return;
        SDL_Scancode sc = SDL_GetScancodeFromName(it->second.c_str());
        if (sc != SDL_SCANCODE_UNKNOWN) input.setBinding(action, sc);
    };
    loadKey("key_up", platform::Action::Up);
    loadKey("key_down", platform::Action::Down);
    loadKey("key_left", platform::Action::Left);
    loadKey("key_right", platform::Action::Right);
    loadKey("key_a", platform::Action::Shift);
    loadKey("key_b", platform::Action::Cancel);
    loadKey("key_c", platform::Action::Ok);
    loadKey("key_x", platform::Action::ButtonX);
    loadKey("key_y", platform::Action::ButtonY);
    loadKey("key_z", platform::Action::ButtonZ);
    loadKey("key_l", platform::Action::ButtonL);
    loadKey("key_r", platform::Action::ButtonR);
    std::printf("window: %dx%d canvas, base scale %d, %s, %s\n", platform::kCanvasWidth,
                platform::kCanvasHeight, window.scale(),
                windowConfig.vsync ? "vsync" : "no vsync",
                window.fullscreen() ? "fullscreen" : "windowed");
    if (audioOpen) {
        std::printf("audio: %d Hz, %d ch, driver %s\n", audio.sampleRate(),
                    audio.deviceChannels(), audio.driver());
    } else {
        std::printf("audio: disabled\n");
    }
    std::printf("input: keyboard, %d controller(s)\n", input.controllerCount());
    std::printf("keys: arrows move, Z/Enter action, X/Esc cancel, F1 settings (controls, controller map, "
                "debug menu), F5/F11 fullscreen, F3 debug, F8 report\n");

    // Scripted keys: lowercase move, e action, x cancel, c Ctrl. An uppercase
    // move key (W/A/S/D) also holds Shift, so a test can script a dash.
    struct ScriptedKey {
        platform::Action action;
        bool shift = false;
    };
    std::vector<ScriptedKey> scripted;
    for (char k : keys) {
        bool upper = k >= 'A' && k <= 'Z';
        char lower = upper ? static_cast<char>(k - 'A' + 'a') : k;
        platform::Action action = platform::Action::Count;
        switch (lower) {
        case 'w': action = platform::Action::Up; break;
        case 'a': action = platform::Action::Left; break;
        case 's': action = platform::Action::Down; break;
        case 'd': action = platform::Action::Right; break;
        case 'e': action = platform::Action::Ok; break;
        case 'x': action = platform::Action::Cancel; break;
        case 'c': action = platform::Action::Ctrl; break;   // hold Ctrl (text skip)
        default: continue;
        }
        bool move = action == platform::Action::Up || action == platform::Action::Left ||
                    action == platform::Action::Down || action == platform::Action::Right;
        scripted.push_back({action, upper && move});
    }
    size_t scriptPos = 0;

    enum class Screen { Title, Map, Save };
    Screen screen = directStart ? Screen::Map : Screen::Title;
    int titleCursor = 0, titleOpen = 0;
    SaveSceneState saveScene;
    std::vector<unsigned char> mapSnapshot;
    int mapShotW = 0, mapShotH = 0;
    bool pendingMapCapture = false;
    // Scene transitions that block input: fade to title (60 frames from
    // command 354, 30 from load_game(-1)), new game (close 16 + fadeout 60 +
    // wait 40, then fadein 30) and load (60 fadeout + 40 wait + fadein 30).
    enum class TransitionKind { None, ToTitle, Load, NewGame };
    TransitionKind transition = TransitionKind::None;
    int transitionTimer = 0, transitionTotal = 0, transitionSlot = -1;

    long long stepCounter = 0;
    long long currentRecordStep = 0;
    auto recordScene = [&](const std::string &action, int slot) {
        if (recording) recorder.writeScene(currentRecordStep, g.frameCount, action, slot);
        else if (verifying)
            verifyTrace << playtest::sceneLine(currentRecordStep, g.frameCount, action, slot) << '\n';
    };
    auto enterTitle = [&]() {
        mapSnapshot.clear();
        mapShotW = mapShotH = 0;
        pendingMapCapture = false;
        g.stopSound("BGM");
        g.stopSound("BGS");
        g.stopSound("ME");
        g.stopSound("SE");
        g.bgmPausedForMe = false;
        g.pictures.clear();
        g.messageBox = game::Game::MessageState{};
        g.choiceBox = game::Game::ChoiceState{};
        g.numberInput = game::Game::NumberInputState{};
        g.animations.clear();
        g.playerAnimationId = 0;
        g.tone = game::Game::ScreenTone{};
        g.toneFrames = 0;
        g.flashA = 0;
        g.flashFrames = 0;
        g.shake = 0.0;
        g.shakeFrames = 0;
        g.weatherType = 0;
        g.weatherPower = 0;
        g.weatherTypeTarget = 0;
        g.weatherDuration = 0;
        g.weatherMax = 0.0;
        g.weatherMaxTarget = 0.0;
        g.resetWeatherSprites();
        g.playerBalloonId = 0;
        g.playerBalloonTimer = 0;
        g.transferPhase = 0;
        g.transferTimer = 0;
        g.transferNeedsSwitch = false;
        g.queuedTransfer = false;
        g.graphicsBrightness = 255.0;
        g.pendingScene = game::Game::SceneRequest::None;
        g.mapInterp.clear();
        g.parallelCommon.clear();
        g.resetTimingState();
        g.noTitleEasterEgg = false;
        g.quit = false;
        g.returnedToTitle = false;
        g.frameCount = 0;
        g.fade = 0.0;
        g.startFade(255.0, 20);   // Scene_Title#perform_transition: transition(20)
        // Scene_Title#create_command_window selects Resume when saves exist.
        titleCursor = g.countSaves() > 0 ? 1 : 0;
        titleOpen = 0;
        const rpg::AudioRef &titleBgm = g.db.system.titleBgm;
        if (!titleBgm.name.empty()) g.playSound("BGM", titleBgm, true);
        screen = Screen::Title;
    };
    auto startTitleTransition = [&](int frames) {
        recordScene("title", -1);
        transition = TransitionKind::ToTitle;
        transitionTimer = 0;
        transitionTotal = frames;
        transitionSlot = -1;
    };
    auto startLoadTransition = [&](int slot) {
        recordScene("load", slot);
        transition = TransitionKind::Load;
        transitionTimer = 0;
        transitionTotal = 100;   // Graphics.fadeout(60) + Graphics.wait(40)
        transitionSlot = slot;
        g.fadeSound("BGM", 1500);   // RPG::BGM.fade(1500)
    };
    auto startNewGameTransition = [&]() {
        recordScene("new", -1);
        transition = TransitionKind::NewGame;
        transitionTimer = 0;
        transitionTotal = 116;   // close window ~16 + fadeout 60 + wait 40
        transitionSlot = -1;
        g.fadeSound("BGM", 1500);   // Scene_Title#command_new_game
    };
    // Debug menu state. `debugList` holds the current page's rows, rebuilt
    // only when the page changes; the long labels are cut by the renderer.
    enum class DebugPage { Closed, Root, WarpMaps, SceneMaps, SceneEvents };
    DebugPage debugPage = DebugPage::Closed;
    int debugCursor = 0, debugMapCursor = 0, debugEventMap = 0;
    std::vector<int> debugMapIds, debugEventIds;
    std::vector<std::string> debugList;
    auto debugMapLabel = [&](int id) {
        char buf[16];
        std::snprintf(buf, sizeof buf, "%03d ", id);
        std::string name;
        auto it = g.db.mapInfos.find(id);
        if (it != g.db.mapInfos.end()) name = it->second.name;
        if (name.empty()) name = "(unnamed)";
        return std::string(buf) + name;
    };
    auto debugShowRoot = [&]() {
        debugPage = DebugPage::Root;
        debugCursor = 0;
        debugList = {"Teleport to a map...", "Play an event / cutscene...", "Close"};
    };
    auto debugShowMaps = [&]() {
        debugList.clear();
        for (int id : debugMapIds) debugList.push_back(debugMapLabel(id));
    };
    auto debugFillMaps = [&]() {
        debugMapIds.clear();
        for (const auto &kv : g.db.mapInfos) {
            if (kv.first <= 0) continue;
            std::error_code ec;
            if (!std::filesystem::is_regular_file(g.db.mapFileName(kv.first), ec)) continue;
            debugMapIds.push_back(kv.first);
        }
        debugShowMaps();
    };
    auto debugEventLabel = [&](const rpg::EventData &ed) {
        char buf[16];
        std::snprintf(buf, sizeof buf, "%03d ", ed.id);
        std::string label = buf;
        if (!ed.name.empty()) label += ed.name + " ";
        std::string preview = g.debugEventPreview(ed);
        if (!preview.empty()) label += "- " + preview;
        return label;
    };
    auto debugFillEvents = [&]() {
        debugEventIds.clear();
        debugList.clear();
        const int keepMap = g.map ? g.mapId : 0;
        const rpg::MapData *m = g.db.map(debugEventMap);
        if (!m) {
            g.db.releaseMapsExcept(keepMap);
            return;
        }
        for (const auto &kv : m->events) {
            debugEventIds.push_back(kv.first);
            debugList.push_back(debugEventLabel(kv.second));
        }
        g.db.releaseMapsExcept(keepMap);
    };
    auto enterDebugMap = [&]() {
        transition = TransitionKind::None;
        if (screen == Screen::Map) return;
        // Opened from the title or the save screen: start the game first so
        // the debug action has a map and a player to work with.
        g.stopSound("BGM");
        g.stopSound("BGS");
        g.stopSound("ME");
        g.stopSound("SE");
        g.newGame();
        g.fade = 0.0;
        g.startFade(255.0, 20);
        g.pendingScene = game::Game::SceneRequest::None;
        saveScene = SaveSceneState{};
        mapSnapshot.clear();
        mapShotW = mapShotH = 0;
        screen = Screen::Map;
    };
    if (screen == Screen::Title) enterTitle();
    if (recording || verifying) g.traceState("start");

    // The test tone starts after the title setup: enterTitle() (setting up
    // the title screen) stops every channel, which used to cut off the
    // --audio-test and --sound tone before it could be heard.
    if (audioOpen && audioTest) {
        auto tone = std::make_shared<asset::Sound>(makeTestTone());
        std::string playError;
        if (audio.play(platform::AudioChannel::Se, tone, false, 0.9f, 1.0f, &playError)) {
            std::printf("wav test: generated 2.00 s tone on the SE channel\n");
        } else {
            std::fprintf(stderr, "changed: audio test failed: %s\n", playError.c_str());
        }
    }
    if (audioOpen && !wavPath.empty()) {
        std::string playError;
        if (audio.playFile(platform::AudioChannel::Se, wavPath, false, playError)) {
            std::printf("sound: %s on the SE channel\n", wavPath.c_str());
        } else {
            std::fprintf(stderr, "changed: cannot play %s: %s\n", wavPath.c_str(),
                         playError.c_str());
        }
    }

    platform::FixedStep clock(60.0);
    int shots = 0;
    int reports = 0;
    bool pendingReport = false;
    playtest::InputHistory inputHistory;
    std::string pendingShot = screenshot;
    bool running = true;
    bool showDebug = startDebug;
    bool settingsOpen = false;
    int settingsCursor = 0;
    bool controlsOpen = false;
    bool controllerMapOpen = false;
    int controlsCursor = 0;
    int rebindAction = -1;      // Action index while waiting for a key, else -1
    bool rebindCaptured = false;
    bool naming = false;
    bool namingAccept = false, namingCancel = false;
    std::string nameEdit;
    int windowScale = std::max(1, std::min(window.scale(), 6));
    unsigned long long fastSteps = 0;
    auto stepsDone = [&]() -> unsigned long long { return fast ? fastSteps : clock.steps(); };
    // Render frames since start: drives the cursor pulse in menus and on the
    // Save/Load screen, which do not step the game clock.
    int uiFrame = 0;
    Uint64 perfFreq = SDL_GetPerformanceFrequency();
    Uint64 lastCounter = SDL_GetPerformanceCounter();
    double workMs = 0.0, maxWorkMs = 0.0, workSumMs = 0.0, fps = 60.0;
    unsigned long long workFrames = 0;

    auto refreshSaveInfo = [&]() {
        if (!g.readSaveInfo(saveScene.cursor, saveScene.info))
            saveScene.info = game::Game::SaveSlotInfo{};
        saveScene.info.slot = saveScene.cursor;
    };
    // While the save list is open, load one thumbnail ahead of the cursor per
    // frame: first the rows in the scroll direction, then the other side.
    // Each PNG decode (and, for an original .rvdata save, the first copy of
    // its bitmap) then happens before its row is selected. The selected row
    // is never prefetched here: when it is not loaded yet, drawing it on this
    // frame must be the only image decoded on this frame.
    auto prefetchSaveImage = [&]() {
        if (!saveScene.info.screenshot.empty() && !scene.hasFileImage(saveScene.info.screenshot))
            return;
        const std::string path = saveScene.prefetch.next(
            saveScene.cursor, game::Game::kSaveSlots, game::Game::kSaveRows,
            scene.fileImageGeneration(), [&](int slot) {
                game::Game::SaveSlotInfo next;
                if (!g.readSaveInfo(slot, next) || next.screenshot.empty() ||
                    scene.hasFileImage(next.screenshot))
                    return std::string();
                return next.screenshot;
            });
        if (!path.empty()) scene.prefetchFileImage(path);
    };
    auto setSaveTop = [&]() {
        const int rows = game::Game::kSaveRows;
        if (saveScene.cursor < saveScene.top) saveScene.top = saveScene.cursor;
        if (saveScene.cursor >= saveScene.top + rows) saveScene.top = saveScene.cursor - rows + 1;
        saveScene.top = std::max(0, std::min(saveScene.top, game::Game::kSaveSlots - rows));
    };
    // The only place that moves the save-list cursor. `delta` is the scroll
    // direction (-1 up, +1 down), or 0 to keep the previous direction.
    auto selectSaveSlot = [&](int slot, int delta) {
        saveScene.cursor = (slot % game::Game::kSaveSlots + game::Game::kSaveSlots) %
                           game::Game::kSaveSlots;
        saveScene.prefetch.cursorMoved(delta);
        setSaveTop();
        refreshSaveInfo();
    };
    auto enterSave = [&](bool saving, int returnTo) {
        g.pendingScene = game::Game::SceneRequest::None;
        scene.clearFileImages();
        SaveSceneState fresh;
        saveScene = fresh;
        saveScene.saving = saving;
        saveScene.returnTo = returnTo;
        selectSaveSlot(g.latestSaveSlot(saving), 0);
        if (screen == Screen::Map) pendingMapCapture = true;
        if (screen == Screen::Title) {
            // The title screen is already visible behind the save menu.
            g.fade = 255.0;
            g.fadeInFrames = g.fadeOutFrames = 0;
            titleOpen = 255;
        }
        screen = Screen::Save;
    };
    auto writeSaveThumbnail = [&](int slot) -> bool {
        if (mapSnapshot.empty() || mapShotW <= 0 || mapShotH <= 0) return false;
        const int tw = 326, th = 249;
        asset::Image img;
        img.width = tw;
        img.height = th;
        img.rgba.resize(static_cast<size_t>(tw) * th * 4);
        for (int y = 0; y < th; ++y) {
            int sy = std::min(mapShotH - 1, y * mapShotH / th);
            for (int x = 0; x < tw; ++x) {
                int sx = std::min(mapShotW - 1, x * mapShotW / tw);
                const unsigned char *src = &mapSnapshot[(static_cast<size_t>(sy) * mapShotW + sx) * 4];
                unsigned char *dst = &img.rgba[(static_cast<size_t>(y) * tw + x) * 4];
                dst[0] = src[0]; dst[1] = src[1]; dst[2] = src[2]; dst[3] = 255;
            }
        }
        std::string err;
        return asset::writePng(g.screenshotPath(slot), img, err);
    };

    auto saveSettings = [&]() {
        std::map<std::string, std::string> updated = config;
        updated["data"] = gameDir;
        updated["fullscreen"] = window.fullscreen() ? "1" : "0";
        updated["reduce_flicker"] = window.vsync() ? "1" : "0";
        updated["scale"] = std::to_string(windowScale);
        updated["player_name"] = g.playerName;
        updated["guide_mode"] = std::to_string(guideMode);
        auto saveKey = [&](const char *configKey, platform::Action action) {
            const char *name = SDL_GetScancodeName(input.binding(action));
            updated[configKey] = name ? name : "";
        };
        saveKey("key_up", platform::Action::Up);
        saveKey("key_down", platform::Action::Down);
        saveKey("key_left", platform::Action::Left);
        saveKey("key_right", platform::Action::Right);
        saveKey("key_a", platform::Action::Shift);
        saveKey("key_b", platform::Action::Cancel);
        saveKey("key_c", platform::Action::Ok);
        saveKey("key_x", platform::Action::ButtonX);
        saveKey("key_y", platform::Action::ButtonY);
        saveKey("key_z", platform::Action::ButtonZ);
        saveKey("key_l", platform::Action::ButtonL);
        saveKey("key_r", platform::Action::ButtonR);
        config = updated;
        if (saveConfig) platform::writeConfig(configPath, updated);
    };

    // F1 -> Reduce Screen Flickering toggles VSync. Some SDL renderers cannot
    // change it on a live renderer, so replace the renderer and its textures.
    auto applyVsync = [&](bool on) {
        if (window.vsync() == on) return;
        if (!window.trySetVsync(on)) {
            std::string vsError;
            scene.shutdown();
            const bool ok = window.recreateRenderer(on, vsError);
            if (!ok) std::fprintf(stderr, "changed: vsync switch failed: %s\n", vsError.c_str());
            SDL_Renderer *renderer = window.renderer();
            if (!renderer) {
                std::fprintf(stderr, "changed: no renderer after vsync switch\n");
                running = false;
                return;
            }
            scene.init(renderer, &g.assets, assetsShown);
            if (!ok) return;   // Keep the old setting when the switch failed.
        }
        if (on && !window.vsync()) {
            std::printf("window: reduce screen flickering on is not available on this renderer\n");
        } else {
            std::printf("window: reduce screen flickering %s\n", on ? "on (vsync)" : "off");
        }
        saveSettings();   // Stores the setting the renderer can actually use.
    };

    while (running) {
        Uint64 frameStart = SDL_GetPerformanceCounter();
        rebindCaptured = false;
        SDL_Event event;
        while (SDL_PollEvent(&event)) {
            if (!naming && rebindAction >= 0 && event.type == SDL_KEYDOWN) {
                // F1 -> Controls: the next key press becomes this button's key.
                // Escape cancels; the fixed system keys are ignored.
                SDL_Keycode key = event.key.keysym.sym;
                SDL_Scancode sc = event.key.keysym.scancode;
                platform::Action target = static_cast<platform::Action>(rebindAction);
                if (key == SDLK_ESCAPE) {
                    rebindAction = -1;
                    rebindCaptured = true;
                } else if (sc != SDL_SCANCODE_UNKNOWN && sc != SDL_SCANCODE_F1 &&
                           sc != SDL_SCANCODE_F3 && sc != SDL_SCANCODE_F5 &&
                           sc != SDL_SCANCODE_F8 && sc != SDL_SCANCODE_F11 &&
                           sc != SDL_SCANCODE_F12) {
                    if (sc == SDL_SCANCODE_RSHIFT) sc = SDL_SCANCODE_LSHIFT;
                    for (int i = 0; i < static_cast<int>(platform::Action::Count); ++i) {
                        platform::Action other = static_cast<platform::Action>(i);
                        if (other != target && platform::Input::remappable(other) &&
                            input.binding(other) == sc) {
                            SDL_Scancode old = input.binding(target);
                            input.setBinding(other, old);
                            break;
                        }
                    }
                    input.setBinding(target, sc);
                    rebindAction = -1;
                    rebindCaptured = true;
                    saveSettings();
                }
            }
            if (!naming && rebindAction >= 0 && event.type == SDL_CONTROLLERBUTTONDOWN &&
                event.cbutton.button == SDL_CONTROLLER_BUTTON_B) {
                // Controller B cancels a pending key rebind, like Escape.
                rebindAction = -1;
                rebindCaptured = true;
            }
            if (naming) {
                if (event.type == SDL_TEXTINPUT) {
                    std::string add = event.text.text;
                    // Keep the name short: at most 16 UTF-8 code points.
                    int count = 0;
                    for (unsigned char c : nameEdit) if ((c & 0xC0) != 0x80) ++count;
                    for (unsigned char c : add) if ((c & 0xC0) != 0x80) ++count;
                    if (count <= 16) nameEdit += add;
                } else if (event.type == SDL_KEYDOWN) {
                    SDL_Keycode key = event.key.keysym.sym;
                    if (key == SDLK_BACKSPACE) {
                        while (!nameEdit.empty() && (static_cast<unsigned char>(nameEdit.back()) & 0xC0) == 0x80)
                            nameEdit.pop_back();
                        if (!nameEdit.empty()) nameEdit.pop_back();
                    } else if (key == SDLK_RETURN || key == SDLK_KP_ENTER) {
                        namingAccept = true;
                    } else if (key == SDLK_ESCAPE) {
                        namingCancel = true;
                    }
                } else if (event.type == SDL_CONTROLLERBUTTONDOWN) {
                    if (event.cbutton.button == SDL_CONTROLLER_BUTTON_A) namingAccept = true;
                    else if (event.cbutton.button == SDL_CONTROLLER_BUTTON_B) namingCancel = true;
                }
            }
            input.handleEvent(event);
        }
        if (input.quitRequested()) break;

        input.newFrame();
        ++uiFrame;
        bool namingFrame = naming;
        if (naming) {
            if (namingAccept) {
                g.setPlayerName(nameEdit);
                saveSettings();
                naming = false;
                namingAccept = false;
                SDL_StopTextInput();
            } else if (namingCancel) {
                naming = false;
                namingCancel = false;
                SDL_StopTextInput();
            }
        } else {
            if (input.pressed(platform::Action::Debug)) showDebug = !showDebug;
            if (input.pressed(platform::Action::Settings)) {
                if (debugPage != DebugPage::Closed) {
                    debugPage = DebugPage::Closed;
                } else {
                    settingsOpen = !settingsOpen;
                    if (!settingsOpen) {
                        controlsOpen = false;
                        controllerMapOpen = false;
                        rebindAction = -1;
                    }
                }
            }
            if (input.pressed(platform::Action::Fullscreen) && !window.toggleFullscreen()) {
                std::fprintf(stderr, "changed: fullscreen switch failed: %s\n", SDL_GetError());
            }
            if (input.pressed(platform::Action::Screenshot) && pendingShot.empty())
                pendingShot = "screenshot-" + std::to_string(shots++) + ".png";
            if (input.pressed(platform::Action::Report)) pendingReport = true;
        }

        if (debugPage != DebugPage::Closed && !naming && !namingFrame) {
            // Debug menu: choose a map or an event to jump to.
            const int count = static_cast<int>(debugList.size());
            if (count > 0) debugCursor = std::max(0, std::min(debugCursor, count - 1));
            if (input.pressed(platform::Action::Up) && count > 0)
                debugCursor = (debugCursor + count - 1) % count;
            if (input.pressed(platform::Action::Down) && count > 0)
                debugCursor = (debugCursor + 1) % count;
            if (input.pressed(platform::Action::Cancel)) {
                if (debugPage == DebugPage::Root) {
                    debugPage = DebugPage::Closed;
                } else if (debugPage == DebugPage::WarpMaps) {
                    debugShowRoot();
                } else if (debugPage == DebugPage::SceneEvents) {
                    debugShowMaps();
                    debugPage = DebugPage::SceneMaps;
                    debugCursor = debugMapCursor;
                } else {
                    debugShowRoot();
                    debugCursor = 1;
                }
            } else if (input.pressed(platform::Action::Ok)) {
                if (debugPage == DebugPage::Root) {
                    if (debugCursor == 0) {
                        debugFillMaps();
                        debugPage = DebugPage::WarpMaps;
                        debugCursor = 0;
                    } else if (debugCursor == 1) {
                        debugFillMaps();
                        debugPage = DebugPage::SceneMaps;
                        debugCursor = 0;
                    } else {
                        debugPage = DebugPage::Closed;
                    }
                } else if (debugPage == DebugPage::WarpMaps) {
                    if (debugCursor < static_cast<int>(debugMapIds.size())) {
                        int id = debugMapIds[debugCursor];
                        enterDebugMap();
                        if (!g.debugWarp(id))
                            std::fprintf(stderr, "changed: debug warp to map %d failed\n", id);
                        debugPage = DebugPage::Closed;
                    }
                } else if (debugPage == DebugPage::SceneMaps) {
                    if (debugCursor < static_cast<int>(debugMapIds.size())) {
                        debugEventMap = debugMapIds[debugCursor];
                        debugMapCursor = debugCursor;
                        debugFillEvents();
                        debugPage = DebugPage::SceneEvents;
                        debugCursor = 0;
                    }
                } else if (debugPage == DebugPage::SceneEvents) {
                    if (debugCursor < static_cast<int>(debugEventIds.size())) {
                        int id = debugEventIds[debugCursor];
                        enterDebugMap();
                        bool ok = g.debugPlayEvent(debugEventMap, id);
                        std::printf("debug: play map %d event %d%s\n", debugEventMap, id,
                                    ok ? "" : " (no commands)");
                        debugPage = DebugPage::Closed;
                    }
                }
            }
        }
        if (settingsOpen && debugPage == DebugPage::Closed && !naming && !namingFrame) {
            // F1 settings menu: the game waits while the menu is open.
            bool dirty = false;
            auto changeSetting = [&](int delta) {
                if (settingsCursor == 0) {
                    window.toggleFullscreen();
                    dirty = true;
                } else if (settingsCursor == 1) {
                    if (!window.fullscreen()) {
                        windowScale = ((windowScale - 1 + delta + 4) % 4) + 1;
                        window.setScale(windowScale);
                        dirty = true;
                    }
                } else if (settingsCursor == 2) {
                    applyVsync(!window.vsync());
                } else if (settingsCursor == 3) {
                    showDebug = !showDebug;
                } else if (settingsCursor == 4) {
                    guideMode = (guideMode + delta + 3) % 3;
                    dirty = true;
                }
            };
            if (rebindAction >= 0) {
                // Waiting for a key; the SDL_KEYDOWN handler above captures it.
            } else if (controlsOpen) {
                if (!rebindCaptured) {
                    const int rows = 14;
                    if (input.pressed(platform::Action::Up))
                        controlsCursor = (controlsCursor + rows - 1) % rows;
                    if (input.pressed(platform::Action::Down))
                        controlsCursor = (controlsCursor + 1) % rows;
                    if (input.pressed(platform::Action::Cancel) ||
                        (input.pressed(platform::Action::Ok) && controlsCursor == 13)) {
                        controlsOpen = false;
                    } else if (input.pressed(platform::Action::Ok)) {
                        if (controlsCursor == 12) {
                            input.resetBindings();
                            saveSettings();
                        } else {
                            static const platform::Action rowAction[12] = {
                                platform::Action::Up, platform::Action::Down,
                                platform::Action::Left, platform::Action::Right,
                                platform::Action::Shift, platform::Action::Cancel,
                                platform::Action::Ok, platform::Action::ButtonX,
                                platform::Action::ButtonY, platform::Action::ButtonZ,
                                platform::Action::ButtonL, platform::Action::ButtonR};
                            rebindAction = static_cast<int>(rowAction[controlsCursor]);
                        }
                    }
                }
            } else if (controllerMapOpen) {
                if (input.pressed(platform::Action::Cancel) || input.pressed(platform::Action::Ok))
                    controllerMapOpen = false;
            } else {
                if (input.pressed(platform::Action::Up))
                    settingsCursor = (settingsCursor + 9) % 10;
                if (input.pressed(platform::Action::Down)) settingsCursor = (settingsCursor + 1) % 10;
                if (input.pressed(platform::Action::Left)) changeSetting(-1);
                if (input.pressed(platform::Action::Right)) changeSetting(1);
                if (input.pressed(platform::Action::Ok)) {
                    if (settingsCursor == 5) {
                        controlsOpen = true;
                        controlsCursor = 0;
                    } else if (settingsCursor == 6) {
                        controllerMapOpen = true;
                    } else if (settingsCursor == 7) {
                        debugShowRoot();
                        settingsOpen = false;
                    } else if (settingsCursor == 8) {
                        naming = true;
                        nameEdit = g.playerName;
                        SDL_StartTextInput();
                    } else if (settingsCursor == 9) {
                        settingsOpen = false;
                    } else {
                        changeSetting(1);
                    }
                }
                if (input.pressed(platform::Action::Cancel)) settingsOpen = false;
            }
            if (dirty) saveSettings();
        }

        int steps = 0;
        if (!settingsOpen && debugPage == DebugPage::Closed && !naming && !namingFrame) {
            if (fast) {
                // Full speed: one step per loop, up to --frames when given. A
                // replay without --frames still ends at the recorded end step.
                steps = (frames < 0 || fastSteps < static_cast<unsigned long long>(frames)) ? 1 : 0;
            } else {
                steps = clock.advance();
            }
            if (frames >= 0) {
                unsigned long long done = stepsDone();
                unsigned long long left = done < static_cast<unsigned long long>(frames)
                                              ? static_cast<unsigned long long>(frames) - done
                                              : 0;
                steps = std::min<int>(steps, static_cast<int>(left));
            }
        }
        if (replayActive && replay.endSteps >= 0) {
            long long remain = replay.endSteps - stepCounter;
            if (remain <= 0) break;
            if (steps > remain) steps = static_cast<int>(remain);
        }
        for (int s = 0; s < steps; ++s) {
            const long long currentStepNow = stepCounter++;
            currentRecordStep = currentStepNow;
            platform::Action scriptedNow = platform::Action::Count;
            bool scriptedShift = false;
            if (!replayActive && scriptPos < scripted.size()) {
                scriptedNow = scripted[scriptPos].action;
                scriptedShift = scripted[scriptPos].shift;
            }
            playtest::InputMasks masks;
            if (replayActive) {
                masks = replay.at(currentStepNow);
            } else {
                for (int i = 0; i < playtest::kGameplayActionCount; ++i) {
                    platform::Action action = static_cast<platform::Action>(i);
                    if (input.down(action)) masks.down |= (1u << i);
                    if (input.pressed(action)) masks.pressed |= (1u << i);
                }
                if (scriptedNow != platform::Action::Count) {
                    int id = static_cast<int>(scriptedNow);
                    if (id >= 0 && id < playtest::kGameplayActionCount) {
                        masks.down |= (1u << id);
                        masks.pressed |= (1u << id);
                    }
                    if (scriptedShift)
                        masks.down |= (1u << static_cast<int>(platform::Action::Shift));
                }
            }
            if (recording) recorder.writeInput(currentStepNow, g.frameCount, masks);
            inputHistory.add(currentStepNow, g.frameCount, masks);
            auto maskBit = [](uint32_t mask, platform::Action action) {
                int id = static_cast<int>(action);
                return id >= 0 && id < playtest::kGameplayActionCount &&
                       (mask & (1u << id)) != 0;
            };
            auto isPressed = [&](platform::Action action) {
                return maskBit(masks.pressed, action);
            };
            auto isDown = [&](platform::Action action) {
                return maskBit(masks.down, action);
            };
            g.skipHeld = maskBit(masks.down, platform::Action::Ctrl);
            if (transition != TransitionKind::None) {
                ++transitionTimer;
                g.updateSounds();
                if (transition == TransitionKind::ToTitle && transitionTimer < transitionTotal)
                    g.updateMapOnly();   // Scene_Map#fadeout keeps updating the map
                if (transition == TransitionKind::NewGame && titleOpen > 0)
                    titleOpen = std::max(0, titleOpen - 16);   // close_command_window
                if (transitionTimer >= transitionTotal) {
                    TransitionKind kind = transition;
                    transition = TransitionKind::None;
                    if (kind == TransitionKind::ToTitle) {
                        enterTitle();
                    } else if (kind == TransitionKind::NewGame) {
                        // Graphics.fadeout(60), wait(40), RPG::BGM.stop, autoplay;
                        // Scene_Map#perform_transition then fades in over 30.
                        g.stopSound("BGM");
                        g.newGame();
                        g.fade = 0.0;
                        g.startFade(255.0, 30);
                        mapSnapshot.clear();
                        mapShotW = mapShotH = 0;
                        screen = Screen::Map;
                    } else {
                        std::string err;
                        if (g.loadGame(transitionSlot, err)) {
                            scene.clearFileImages();
                            mapSnapshot.clear();
                            mapShotW = mapShotH = 0;
                            g.stopSound("ME");
                            screen = Screen::Map;
                        } else {
                            std::fprintf(stderr, "changed: load failed: %s\n", err.c_str());
                            g.fade = 255.0;
                            g.fadeInFrames = g.fadeOutFrames = 0;
                        }
                    }
                }
                if (fast) ++fastSteps;
                if (!running) break;
                break;
            }
            // The action guide (Shift+A instructions overlay, CE15) sets
            // switch 325 while it is open; Left/Right turn its pages.
            //   guide_mode 0: original (the player can still walk and dash)
            //   guide_mode 1: movement lock (Left/Right only turn pages)
            //   guide_mode 2: Shift held locks movement and turns pages;
            //                 Shift up moves the player without turning pages
            const bool guideOpen = g.switches.size() > 325 && g.switches[325];
            const bool guideShift = isDown(platform::Action::Shift);
            const bool guideMoveLocked =
                guideOpen && (guideMode == 1 || (guideMode == 2 && guideShift));
            // VX Input.press? state for conditional branch type 11. The button
            // IDs are the VX constants used by the game's common events.
            {
                uint32_t mask = 0;
                auto hold = [&](platform::Action action, int vxButton) {
                    if (maskBit(masks.down, action)) mask |= (1u << vxButton);
                };
                hold(platform::Action::Down, 2);
                hold(platform::Action::Left, 4);
                hold(platform::Action::Right, 6);
                hold(platform::Action::Up, 8);
                hold(platform::Action::Shift, game::Game::kVxButtonA);
                hold(platform::Action::Cancel, 12);
                hold(platform::Action::Ok, 13);
                hold(platform::Action::ButtonX, 14);
                hold(platform::Action::ButtonY, 15);
                hold(platform::Action::ButtonZ, 16);
                hold(platform::Action::ButtonL, 17);
                hold(platform::Action::ButtonR, 18);
                hold(platform::Action::Ctrl, 22);
                // Mode 2: with Shift up, Left/Right must not reach CE15, so
                // walking sideways does not flip the page.
                if (guideOpen && guideMode == 2 && !guideShift) mask &= ~((1u << 4) | (1u << 6));
                g.heldButtons = mask;
            }
            bool usedScript = false;
            if (screen == Screen::Title) {
                // Title scene: one title step per game step.
                g.updateScreenEffects();
                ++g.frameCount;
                if (titleOpen < 255) titleOpen = std::min(255, titleOpen + 16);
                if (isPressed(platform::Action::Up) || isPressed(platform::Action::Down) ||
                    isPressed(platform::Action::Ok)) {
                    if (isPressed(platform::Action::Up)) titleCursor = (titleCursor + 2) % 3;
                    if (isPressed(platform::Action::Down)) titleCursor = (titleCursor + 1) % 3;
                    if (isPressed(platform::Action::Ok)) {
                        if (titleCursor == 0) {          // Begin Adventure
                            startNewGameTransition();
                        } else if (titleCursor == 1) {   // Resume Adventure
                            if (g.countSaves() > 0) enterSave(false, 2);
                        } else {                         // End Adventure
                            running = false;
                        }
                    }
                }
                if (scriptedNow != platform::Action::Count) usedScript = true;
                if (usedScript && scriptPos < scripted.size()) ++scriptPos;
                if (fast) ++fastSteps;
                if (!running) break;
                // Do not pass the same Ok press to the next screen in this frame.
                if (screen != Screen::Title) break;
                continue;
            }
            if (screen == Screen::Save) {
                auto moveSlot = [&](int delta) {
                    selectSaveSlot(saveScene.cursor + delta, delta);
                };
                auto performCopyMove = [&](bool move) {
                    std::string err;
                    if (!g.copySaveSlot(saveScene.source, saveScene.cursor, move, err)) {
                        std::fprintf(stderr, "changed: save operation failed: %s\n", err.c_str());
                    } else {
                        recordScene(move ? "move" : "copy", saveScene.cursor);
                        scene.clearFileImages();
                        refreshSaveInfo();
                    }
                };
                if (saveScene.phase == 0) {
                    if (isPressed(platform::Action::Up)) moveSlot(-1);
                    if (isPressed(platform::Action::Down)) moveSlot(1);
                    if (isPressed(platform::Action::Right) && saveScene.info.exists) {
                        saveScene.phase = 1;
                        saveScene.menuCursor = 0;
                    }
                    if (isPressed(platform::Action::Cancel)) {
                        scene.clearFileImages();
                        if (saveScene.returnTo == 2) {
                            recordScene("title", -1);
                            enterTitle();   // new Scene_Title (cursor on Resume)
                        } else {
                            screen = Screen::Map;
                        }
                    } else if (isPressed(platform::Action::Ok)) {
                        if (saveScene.saving) {
                            {
                                std::error_code dirEc;
                                std::filesystem::create_directories(g.saveDir, dirEc);
                            }
                            writeSaveThumbnail(saveScene.cursor);
                            // The PNG changed; saveGame records it in the save
                            // header and drops the cached save info for the slot.
                            scene.clearFileImages();
                            std::string err;
                            if (g.saveGame(saveScene.cursor, err)) {
                                recordScene("save", saveScene.cursor);
                                refreshSaveInfo();
                                screen = saveScene.returnTo == 2 ? Screen::Title : Screen::Map;
                            } else {
                                std::fprintf(stderr, "changed: save failed: %s\n", err.c_str());
                            }
                        } else if (saveScene.info.exists) {
                            g.stopSound("ME");
                            startLoadTransition(saveScene.cursor);
                        }
                    }
                } else if (saveScene.phase == 1) {
                    if (isPressed(platform::Action::Up))
                        saveScene.menuCursor = (saveScene.menuCursor + 3) % 4;
                    if (isPressed(platform::Action::Down))
                        saveScene.menuCursor = (saveScene.menuCursor + 1) % 4;
                    if (isPressed(platform::Action::Cancel) || isPressed(platform::Action::Left)) {
                        saveScene.phase = 0;
                    } else if (isPressed(platform::Action::Ok)) {
                        if (saveScene.menuCursor == 0 || saveScene.menuCursor == 1) {
                            saveScene.source = saveScene.cursor;
                            saveScene.phase = saveScene.menuCursor == 0 ? 10 : 20;
                        } else if (saveScene.menuCursor == 2) {
                            saveScene.phase = 30;
                            saveScene.promptCursor = 0;
                        } else {
                            saveScene.phase = 0;
                        }
                    }
                } else if (saveScene.phase == 10 || saveScene.phase == 20) {
                    if (isPressed(platform::Action::Up)) moveSlot(-1);
                    if (isPressed(platform::Action::Down)) moveSlot(1);
                    if (isPressed(platform::Action::Cancel)) {
                        selectSaveSlot(saveScene.source, 0);
                        saveScene.phase = 1;
                        saveScene.menuCursor = 0;
                    } else if (isPressed(platform::Action::Ok)) {
                        if (saveScene.info.exists) {
                            saveScene.phase = saveScene.phase == 10 ? 11 : 21;
                            saveScene.promptCursor = 0;
                        } else {
                            performCopyMove(saveScene.phase == 20);
                            saveScene.phase = 0;
                        }
                    }
                } else if (saveScene.phase == 11 || saveScene.phase == 21) {
                    if (isPressed(platform::Action::Up) || isPressed(platform::Action::Down))
                        saveScene.promptCursor = (saveScene.promptCursor + 1) % 2;
                    if (isPressed(platform::Action::Cancel)) {
                        saveScene.phase = saveScene.phase == 11 ? 10 : 20;
                        saveScene.promptCursor = 0;
                    } else if (isPressed(platform::Action::Ok)) {
                        if (saveScene.promptCursor == 0) {
                            performCopyMove(saveScene.phase == 21);
                            saveScene.phase = 0;
                        } else {
                            saveScene.phase = saveScene.phase == 11 ? 10 : 20;
                            saveScene.promptCursor = 0;
                        }
                    }
                } else if (saveScene.phase == 30) {
                    if (isPressed(platform::Action::Up) || isPressed(platform::Action::Down))
                        saveScene.promptCursor = (saveScene.promptCursor + 1) % 2;
                    if (isPressed(platform::Action::Cancel)) {
                        saveScene.phase = 1;
                        saveScene.menuCursor = 0;
                        saveScene.promptCursor = 0;
                    } else if (isPressed(platform::Action::Ok)) {
                        if (saveScene.promptCursor == 0) {
                            std::string err;
                            if (!g.deleteSaveSlot(saveScene.cursor, err)) {
                                std::fprintf(stderr, "changed: delete failed: %s\n", err.c_str());
                            } else {
                                recordScene("delete", saveScene.cursor);
                            }
                            scene.clearFileImages();
                            refreshSaveInfo();
                            saveScene.phase = 0;
                        } else {
                            saveScene.phase = 1;
                            saveScene.menuCursor = 0;
                            saveScene.promptCursor = 0;
                        }
                    }
                }
                if (scriptedNow != platform::Action::Count) usedScript = true;
                if (usedScript && scriptPos < scripted.size()) ++scriptPos;
                if (fast) ++fastSteps;
                if (!running) break;
                if (screen != Screen::Save) break;
                continue;
            }
            if (g.messageOpen()) {
                // The message and choice window takes the input first.
                if (g.numberInput.active) {
                    // Window_NumberInput: Up/Down change the digit, Left/Right
                    // move the cursor, Ok confirms.
                    if (isPressed(platform::Action::Up)) g.numberInputDigit(1);
                    if (isPressed(platform::Action::Down)) g.numberInputDigit(-1);
                    if (isPressed(platform::Action::Left)) g.numberInputCursor(-1);
                    if (isPressed(platform::Action::Right)) g.numberInputCursor(1);
                    if (isPressed(platform::Action::Ok)) g.acceptNumberInput();
                } else if (g.choiceBox.active) {
                    if (isPressed(platform::Action::Up)) g.moveChoice(-1);
                    if (isPressed(platform::Action::Down)) g.moveChoice(1);
                    // Window_Message#input_choice checks Cancel before Ok.
                    if (isPressed(platform::Action::Cancel)) g.cancelChoice();
                    else if (isPressed(platform::Action::Ok)) g.acceptChoice();
                } else if (isPressed(platform::Action::Ok)) {
                    g.acceptMessage();
                }
                if (scriptedNow != platform::Action::Count) usedScript = true;
            } else if (!g.mapInterp.running && !g.transferActive()) {
                // Game_Player#move_by_input: a held direction starts the next
                // tile as soon as the last step ends. A scripted key waits for
                // the current step instead of being used up early.
                bool canPress = g.playerMovable();
                if (scriptedNow == platform::Action::Count || canPress) {
                    // The guide lock stops walking only; the action button still
                    // works while the guide is open.
                    if (!guideMoveLocked) {
                        int dir = 0;
                        if (isDown(platform::Action::Up)) dir = 8;
                        else if (isDown(platform::Action::Down)) dir = 2;
                        else if (isDown(platform::Action::Left)) dir = 4;
                        else if (isDown(platform::Action::Right)) dir = 6;
                        if (dir) g.movePlayer(dir);
                    }
                    if (isPressed(platform::Action::Ok)) g.checkAction();
                    if (scriptedNow != platform::Action::Count) usedScript = true;
                }
            }
            if (usedScript && scriptPos < scripted.size()) ++scriptPos;
            g.update();
            // Timing's script call load_game(latest_file_index) (CE17 auto-load)
            // changes the scene itself, like the original command.
            if (g.pendingLoadSlot != -2 && !g.transferActive()) {
                int slot = g.pendingLoadSlot;
                g.pendingLoadSlot = -2;
                if (slot < 0) {
                    startTitleTransition(30);
                } else {
                    startLoadTransition(slot);
                }
            }
            // Scene_Map#update_scene_change: open the Save screen an event
            // queued (command 352) as soon as the player is standing still.
            if (g.pendingScene == game::Game::SceneRequest::Save && !g.playerMoving() &&
                !g.transferActive())
                enterSave(true, 0);
            if (fast) ++fastSteps;
            if (g.quit) {
                if (g.returnedToTitle)
                    startTitleTransition(60);
                else
                    running = false;
                // Stop stepping this frame: otherwise a second catch-up step
                // would reuse the same Ok press on the new title screen and
                // start a new game (the old post-transfur intro bug).
                break;
            }
        }
        if (pendingReport) {
            pendingReport = false;
            if (recording) recorder.flush();
            std::string reportError;
            std::string reportOut;
            std::error_code ec;
            do {
                reportOut = "report-" + std::to_string(reports++) + ".txt";
            } while (std::filesystem::exists(reportOut, ec));
            playtest::ReportContext ctx;
            ctx.dataDir = gameDir;
            ctx.assetDir = assetsShown;
            ctx.saveDir = g.saveDir;
            ctx.configPath = configPath;
            ctx.screen = screen == Screen::Title ? "title"
                          : (screen == Screen::Map ? "map" : "save");
            ctx.recordPath = recordPath;
            ctx.replayPath = replayPath;
            ctx.step = stepCounter;
            ctx.uiFrame = uiFrame;
            if (playtest::writeBugReport(reportOut, g, ctx, inputHistory, reportError))
                std::printf("report: %s\n", reportOut.c_str());
            else
                std::fprintf(stderr, "changed: report failed: %s\n", reportError.c_str());
        }

        auto drawScene = [&]() {
            scene.beginFrame();
            if (screen == Screen::Title) {
                scene.drawTitle(g, titleCursor, g.countSaves() > 0, titleOpen);
                scene.drawScreen(g);
            } else if (screen == Screen::Map) {
                scene.drawMap(g);
                // VX fades the map and pictures below the message window, so
                // "Fadeout Screen" followed by Show Text (the first transfur
                // in room 1) shows the text on black instead of a black screen.
                scene.drawScreen(g);
                scene.drawMessage(g);
            } else if (screen == Screen::Save) {
                prefetchSaveImage();
                if (saveScene.returnTo == 2)
                    scene.drawTitle(g, titleCursor, true, 255);
                else
                    scene.drawMap(g);
                scene.drawSaveScene(saveScene.saving, saveScene.cursor, saveScene.top, saveScene.info,
                                    saveScene.phase, saveScene.menuCursor, saveScene.promptCursor,
                                    uiFrame);
                scene.drawScreen(g);
            }
            if (transition != TransitionKind::None) {
                int alpha = 255;
                if (transition == TransitionKind::ToTitle) {
                    alpha = transitionTotal > 0
                                ? 255 * std::min(transitionTimer, transitionTotal) / transitionTotal
                                : 255;
                } else if (transition == TransitionKind::NewGame) {
                    int elapsed = transitionTimer - 16;
                    alpha = elapsed <= 0 ? 0
                                         : (elapsed >= 60 ? 255 : 255 * elapsed / 60);
                } else {
                    const int fadeOut = 60;
                    alpha = transitionTimer >= fadeOut
                                ? 255
                                : (fadeOut > 0 ? 255 * transitionTimer / fadeOut : 255);
                }
                scene.drawMenuBackdrop(alpha);
            }
            if (audioTest || !wavPath.empty()) drawAudioTest(window, audio, clock.steps());
        };
        auto drawOverlays = [&]() {
            if (showDebug) {
                render::Renderer::DebugInfo info;
                info.fps = fps;
                info.frameMs = workMs;
                info.maxFrameMs = maxWorkMs;
                info.steps = stepsDone();
                info.fastForward = fast;
                scene.drawDebug(g, info);
            }
            if (settingsOpen) {
                if (controlsOpen) {
                    static const platform::Action rows[12] = {
                        platform::Action::Up, platform::Action::Down,
                        platform::Action::Left, platform::Action::Right,
                        platform::Action::Shift, platform::Action::Cancel,
                        platform::Action::Ok, platform::Action::ButtonX,
                        platform::Action::ButtonY, platform::Action::ButtonZ,
                        platform::Action::ButtonL, platform::Action::ButtonR};
                    auto keyName = [&](platform::Action a) {
                        const char *n = SDL_GetScancodeName(input.binding(a));
                        return std::string(n && *n ? n : "?");
                    };
                    std::vector<std::string> items;
                    for (platform::Action a : rows)
                        items.push_back(std::string(platform::Input::actionLabel(a)) + ": " + keyName(a));
                    items.push_back("Reset defaults");
                    items.push_back("Back");
                    std::string footer;
                    if (rebindAction >= 0) {
                        footer = std::string("Press a key for ") +
                                 platform::Input::actionLabel(static_cast<platform::Action>(rebindAction)) +
                                 "  (Esc or B cancels)";
                    } else {
                        footer = "Up/Down select  Enter rebind  Esc back";
                    }
                    scene.drawMenu("Controls - Key Bindings", items, controlsCursor, footer, uiFrame);
                } else if (controllerMapOpen) {
                    std::vector<std::string> items = {
                        "Move: D-pad or left stick",
                        "Action / Cancel: A / B",
                        "Dash / Skip: Y / X",
                        "Guide book: Y + LB (Shift + Button X)",
                        "Square grid: Y + RB (Shift + Button Y)",
                        "Wild beat (hold): RT",
                        "Load latest (hold): LT",
                        "Return to title (hold): B",
                        "Settings: Start",
                        "Screenshot: Back",
                        "Close"};
                    scene.drawMenu("Controls - Controller", items, 10,
                                   "Enter/Esc or Start close", uiFrame);
                } else {
                    static const char *guideNames[3] = {"Original", "Lock movement",
                                                         "Shift turns pages"};
                    std::vector<std::string> items;
                    items.push_back(std::string("Fullscreen: ") + (window.fullscreen() ? "On" : "Off"));
                    char buf[64];
                    if (window.fullscreen())
                        std::snprintf(buf, sizeof buf, "Window size: %dx (windowed)", windowScale);
                    else
                        std::snprintf(buf, sizeof buf, "Window size: %dx  (%dx%d)", windowScale,
                                      platform::kCanvasWidth * windowScale,
                                      platform::kCanvasHeight * windowScale);
                    items.push_back(buf);
                    items.push_back(std::string("Reduce Screen Flickering: ") +
                                    (window.vsync() ? "On" : "Off"));
                    items.push_back(std::string("Debug overlay: ") + (showDebug ? "On" : "Off"));
                    items.push_back(std::string("Action guide: ") +
                                     guideNames[std::max(0, std::min(guideMode, 2))]);
                    items.push_back("Controls (key bindings)...");
                    items.push_back("Controller map...");
                    items.push_back("Debug menu...");
                    if (naming) items.push_back("Player name: " + nameEdit + "_");
                    else items.push_back("Player name: " + g.playerName);
                    items.push_back("Close");
                    scene.drawMenu(naming ? "Settings - Player name" : "Settings", items, settingsCursor,
                                   naming ? "Type a name  Enter/A confirm  Esc/B cancel"
                                          : "Up/Down select  Left/Right/Enter change  F1/Esc close",
                                   uiFrame);
                }
            }
            if (debugPage != DebugPage::Closed) {
                std::string title, footer;
                if (debugPage == DebugPage::Root) {
                    title = "Debug menu";
                    footer = "Up/Down select  Enter choose  Esc/F1 close";
                } else if (debugPage == DebugPage::WarpMaps) {
                    title = "Debug - Teleport to map";
                    footer = "Up/Down select  Enter warp  Esc back";
                } else if (debugPage == DebugPage::SceneMaps) {
                    title = "Debug - Choose a map";
                    footer = "Up/Down select  Enter list events  Esc back";
                } else {
                    title = "Debug - Events on " + debugMapLabel(debugEventMap);
                    footer = "Up/Down select  Enter play  Esc back";
                }
                std::vector<std::string> items = debugList;
                if (items.empty()) items.push_back("(nothing here)");
                debugCursor = std::max(0, std::min(debugCursor, static_cast<int>(items.size()) - 1));
                scene.drawMenu(title, items, debugCursor, footer, uiFrame);
            }
        };

        window.beginFrame();
        // Scene_Map#terminate snapshots the map for the next menu background
        // and for save-slot thumbnails. Capture it before the scene draws.
        if (pendingMapCapture) {
            pendingMapCapture = false;
            if (window.beginCapture(error)) {
                scene.drawMap(g);
                if (!window.endCapturePixels(mapSnapshot, mapShotW, mapShotH, error)) {
                    mapSnapshot.clear();
                    mapShotW = mapShotH = 0;
                }
            } else {
                std::fprintf(stderr, "changed: snapshot failed: %s\n", error.c_str());
            }
            window.beginFrame();
        }
        // With --frames, take the screenshot after the requested steps, not
        // on the first (empty) loop iteration.
        bool captureNow = !pendingShot.empty() &&
                          (frames < 0 || stepsDone() >= static_cast<unsigned long long>(frames));
        if (captureNow) {
            // Draw once into the capture texture, then draw to the window as
            // usual, so taking a screenshot does not flash a blank frame.
            if (window.beginCapture(error)) {
                drawScene();
                drawOverlays();
                shot(window, pendingShot);
            } else {
                std::fprintf(stderr, "changed: %s\n", error.c_str());
            }
            // One attempt per request, so a broken path cannot spam errors.
            pendingShot.clear();
            window.beginFrame();
        }
        drawScene();
        drawOverlays();
        window.endFrame();

        Uint64 now = SDL_GetPerformanceCounter();
        double elapsed = static_cast<double>(now - frameStart) * 1000.0 / static_cast<double>(perfFreq);
        double interval = static_cast<double>(now - lastCounter) / static_cast<double>(perfFreq);
        lastCounter = now;
        workMs = workMs * 0.9 + elapsed * 0.1;
        if (elapsed > maxWorkMs) maxWorkMs = elapsed;
        workSumMs += elapsed;
        ++workFrames;
        if (!fast && interval > 0.0005) {
            double instant = 1.0 / interval;
            if (instant > 240.0) instant = 240.0;
            fps = fps * 0.9 + instant * 0.1;
        }

        if (replayActive && replay.endSteps >= 0 && stepCounter >= replay.endSteps) break;
        if (frames >= 0 && stepsDone() >= static_cast<unsigned long long>(frames)) break;
    }

    if (recording) {
        g.traceState("end");
        recorder.writeEnd(stepCounter, g.frameCount);
        recorder.close();
        g.traceOut = nullptr;
        g.traceJson = false;
        std::printf("record: %s (%lld steps, %d frames)\n", recordPath.c_str(), stepCounter,
                    g.frameCount);
    }
    if (replayActive) {
        std::printf("replay: %s (seed %u, start %s, save slot %d, played %lld steps)\n",
                    replayPath.c_str(), replay.header.seed,
                    replay.header.directStart ? "direct" : "title", replay.header.saveSlot,
                    stepCounter);
    }
    int exitCode = 0;
    if (verifying) {
        g.traceState("end");
        g.traceOut = nullptr;
        g.traceJson = false;
        playtest::ReplayVerifyResult check =
            playtest::verifyReplayTrace(replay, verifyTrace.str(), stepCounter, g.frameCount);
        if (check.ok) {
            std::printf("replay verify: ok (%s)\n", check.report.c_str());
        } else {
            std::fprintf(stderr, "replay verify: FAILED\n%s\n", check.report.c_str());
            exitCode = 1;
        }
    }
    std::printf("player: map %d (%d,%d)\n", g.mapId, g.playerX, g.playerY);
    if (audioOpen) std::printf("audio: mixed %llu frames\n", audio.mixedFrames());
    std::printf("ran %llu steps\n", stepsDone());
    if (workFrames > 0)
        std::printf("frame work: avg %.2f ms, max %.2f ms\n", workSumMs / workFrames, maxWorkMs);
    std::printf("textures: %d (%.1f MB, dynamic %.1f MB), loads %llu, evictions %llu, glyphs %d\n",
                static_cast<int>(scene.textureCount()), scene.textureBytes() / 1048576.0,
                scene.dynamicBytes() / 1048576.0, scene.textureLoads(), scene.textureEvictions(),
                static_cast<int>(scene.glyphCount()));
    return exitCode;
}
