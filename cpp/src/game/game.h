// RPG Maker VX (RGSS2) runtime: map, events, interpreter, state. Graphics and
// audio are read from the player's game copy. Nothing is drawn; sound goes to
// an optional SoundSink (the headless tools leave it null).
#pragma once

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "asset/asset.h"
#include "game/translation.h"
#include "rpg/rpg.h"

namespace game {

// Ruby 1.8.1's Kernel#rand, used by RGSS2: MT19937 tempered 32-bit word
// scaled by 1/2^32 and truncated to an integer for rand(max). The original
// game calls srand(12345) in the parity tracer, so matching its generator
// keeps random movement and random variable commands identical.
void seedRubyRandom(unsigned long seed);
int rubyRandInt(int max);

struct Game;

// Event command list held by an interpreter. Most lists belong to map pages or
// common events and are shared without a copy. A list restored from an old
// save, or detached during a map transfer, owns its commands instead. The game
// keeps map data alive while any view points into it.
struct CommandList {
private:
    std::vector<rpg::EventCommand> owned_;
    const std::vector<rpg::EventCommand> *view_ = nullptr;

public:
    const std::vector<rpg::EventCommand> &v() const { return view_ ? *view_ : owned_; }
    bool empty() const { return v().empty(); }
    size_t size() const { return v().size(); }
    const rpg::EventCommand &operator[](size_t i) const { return v()[i]; }
    void clear() {
        view_ = nullptr;
        owned_.clear();
    }
    // Copies a shared list into owned storage before its map can be freed.
    void detach() {
        if (view_) {
            owned_ = *view_;
            view_ = nullptr;
        }
    }
    operator const std::vector<rpg::EventCommand> &() const { return v(); }
    CommandList &operator=(const std::vector<rpg::EventCommand> &src) {
        view_ = &src;
        owned_.clear();
        return *this;
    }
    CommandList &operator=(std::vector<rpg::EventCommand> &&src) {
        view_ = nullptr;
        owned_ = std::move(src);
        return *this;
    }
    // Default copy and move are correct: a view has empty owned_, so a copy
    // shares the view and a move leaves the source view for its owner to clear.
    CommandList() = default;
    CommandList(const CommandList &) = default;
    CommandList(CommandList &&) noexcept = default;
    CommandList &operator=(const CommandList &) = default;
    CommandList &operator=(CommandList &&) noexcept = default;
};

struct Interpreter {
    Game *g = nullptr;
    CommandList list;
    size_t index = 0;
    int eventId = 0;
    int mapId = 0;      // map the list started on (RGSS @map_id)
    int originalEventId = 0;   // event that started the list (RGSS @original_event_id)
    int originalMapId = 0;     // map the list started on (kept across a transfer)
    int pageIndex = -1;        // active event page that supplied the list, -1 if none
    int depth = 0;
    int waitCount = 0;
    bool messageWaiting = false;
    bool running = false;
    int movingTarget = -2;   // wait until this character's move route ends
    int movingEventId = 0;
    // Timing patch v8.2: events that set @cantSpeedUp = 1 (the fast-forward
    // arrow) keep their own waits on the normal one-tick-per-frame speed while
    // Ctrl skips the rest of the map.
    bool cantSpeedUp = false;
    // Timing: @cantSpeedDown = 1 keeps the map interpreter's waits on the
    // normal one-tick-per-frame path while slow motion is on.
    bool cantSpeedDown = false;
    std::map<int, int> branch;          // indent -> condition / choice result

    // Shared overload: the list must outlive the interpreter while the
    // interpreter views it. Rvalue overload: the interpreter owns the list.
    void setup(const std::vector<rpg::EventCommand> &commands, int evId = 0, int depth = 0);
    void setup(std::vector<rpg::EventCommand> &&commands, int evId = 0, int depth = 0);
    void clear();
    void update(bool extraTick = false);
    bool execute();
    void end();
    void skip(int indent);
    void jumpToLabel(const std::string &label);
};

// Movement and animation state shared by events and the player. It follows
// Game_Character: realX/realY hold the drawn position in 1/256 tile units
// while x/y is the target tile. A step moves 2^moveSpeed units each frame.
struct MoveState {
    int realX = 0, realY = 0;
    int pattern = 1, originalPattern = 1;
    double animeCount = 0.0;
    int stopCount = 0, waitCount = 0;
    int jumpCount = 0, jumpPeak = 0;
    bool moveFailed = false;
    int moveSpeed = 4, moveFrequency = 6, moveType = 0;
    bool walkAnime = true, stepAnime = false, directionFix = false;
    bool transparent = false;
    int opacity = 255, blendType = 0;
    // Route command 41 (Change Graphic) overrides the page or actor graphic.
    bool hasGraphic = false;
    std::string graphicName;
    int graphicIndex = 0;
    rpg::MoveRoute route;
    int routeIndex = 0;
    bool routeForcing = false;
    rpg::MoveRoute savedRoute;
    int savedRouteIndex = 0;
    bool hasSavedRoute = false;
};

struct RuntimeEvent {
    const rpg::EventData *data = nullptr;
    int x = 0, y = 0, dir = 2, originalDir = 2;
    int pageIndex = -1;
    const rpg::EventPage *page = nullptr;
    bool erased = false, through = true;
    bool starting = false;   // Game_Event @starting: queued to run
    int tileId = 0, priorityType = 1, trigger = 0;
    MoveState mv;
    bool locked = false;
    int balloonId = 0, balloonTimer = 0;
    int animationId = 0;   // command 212; taken by the next animation update
    std::unique_ptr<Interpreter> parallel;
};

// Sound output. The headless tools leave this null; the windowed client points
// it at the SDL2 mixer.
struct SoundSink {
    virtual ~SoundSink() = default;
    virtual void play(const std::string &folder, const rpg::AudioRef &ref, bool loop) = 0;
    virtual void stop(const std::string &folder) = 0;
    virtual void setPaused(const std::string &folder, bool paused) = 0;
    virtual bool playing(const std::string &folder) const = 0;
    // Sets the channel volume as a 0..1 multiplier (used by sound fades and
    // when the same BGM/BGS is played again with another volume).
    virtual void setVolume(const std::string &folder, float volume) {
        (void)folder;
        (void)volume;
    }
    // Sets the playback speed (game pitch / 100) of a playing sound.
    virtual void setPitch(const std::string &folder, float rate) {
        (void)folder;
        (void)rate;
    }
};

struct Game {
    rpg::Database db;

    // Folders: `dataDir` holds System.rvdata; `saveDir` holds Saves/
    // (overridable with --save-dir). Save files use a versioned text format.
    std::string dataDir, saveDir;

    // Whiteout-owned file for Game.ini key overrides written by the game's
    // IniUtil.write scripts. The game copy's own Game.ini is only read (as
    // defaults), never modified. Empty: saveDir/game_settings.ini.
    std::string iniStorePath;

    // Graphics and audio are read from the player's own copy of the game.
    // `assetDir` may differ from the data folder; see rmvx --assets-dir.
    std::string assetDir;
    asset::Loader assets;
    std::string currentBgm, currentBgs;
    int bgmVolume = 100, bgmPitch = 100, bgsVolume = 100, bgsPitch = 100;
    bool bgmPausedForMe = false;   // a ME holds the BGM; resets when the ME ends
    int bgmFadeFrames = 0, bgmFadeTotal = 0;
    int bgsFadeFrames = 0, bgsFadeTotal = 0;

    SoundSink *soundSink = nullptr;
    void playSound(const std::string &folder, const rpg::AudioRef &ref, bool loop);
    void stopSound(const std::string &folder);
    void fadeSound(const std::string &folder, int ms);
    void updateSoundFades();
    void updateSounds();           // resumes the BGM after a ME

    // --- state -------------------------------------------------------------
    std::vector<bool> switches;
    std::vector<long long> variables;
    std::map<std::string, bool> selfSwitches;
    std::vector<int> party;
    int gold = 0, steps = 0;
    std::string actorName(int id) const;
    // Original actor records kept so a new game or load starts from the same
    // base data. Command 322 changes db.actors at run time.
    std::vector<rpg::Actor> defaultActors;
    // The player's chosen name; "Colin" is the default. It replaces the name
    // in dialogue and is the name of actor 1.
    std::string playerName = "Colin";
    void setPlayerName(const std::string &name);

    // --- save files (Phase 4) ----------------------------------------------
    // 200 slots in Saves/, like the game's save script. The newest slot is
    // highlighted when the Save/Load screen opens; saving suggests the next
    // empty slot after the newest one. The list shows kSaveRows rows per page.
    static constexpr int kSaveSlots = 200;
    static constexpr int kSaveRows = 13;
    struct SaveSlotInfo {
        int slot = 0;                 // 0-based
        bool exists = false;
        int playtimeSec = 0;
        std::string mapName;
        int gold = 0;
        std::vector<std::pair<std::string, int>> partyChars;   // sheet, index
        std::string screenshot;       // SaveN.png sidecar, empty if none
    };
    // readSaveInfo caches the header it parsed for a slot. The entry is used
    // again only while the save file and its thumbnail keep the same path,
    // size and write time, so a restored, replaced or changed file is seen at
    // once. saveGame, copy, move, delete and convert also drop the slot's
    // entry.
    struct SaveInfoCacheEntry {
        std::string source;
        std::uintmax_t size;
        std::filesystem::file_time_type mtime;
        std::uintmax_t screenshotSize;
        std::filesystem::file_time_type screenshotMtime;
        SaveSlotInfo info;
    };
    std::map<int, SaveInfoCacheEntry> saveInfoCache_;
    // countSaves is called every rendered frame by the title screen. Cache its
    // result while the save folder and its modified time stay the same; every
    // save operation also clears the cache.
    mutable bool saveCountCacheValid_ = false;
    mutable std::string saveCountDir_;
    mutable bool saveCountDirExists_ = false;
    mutable std::filesystem::file_time_type saveCountDirMtime_{};
    mutable int saveCountCached_ = 0;
    void invalidateSaveCount() const { saveCountCacheValid_ = false; }
    std::string savePath(int slot) const;
    std::string rvdataPath(int slot) const;
    std::string existingSavePath(int slot) const;
    std::string screenshotPath(int slot) const;
    bool slotExists(int slot) const;
    bool readSaveInfo(int slot, SaveSlotInfo &info);
    int latestSaveSlot(bool forSaving) const;
    int countSaves() const;
    bool saveGame(int slot, std::string &error);
    bool loadGame(int slot, std::string &error);
    // Save+ manager: copy or move a save between slots, delete a slot.
    bool copySaveSlot(int from, int to, bool moveSource, std::string &error);
    bool deleteSaveSlot(int slot, std::string &error);
    // Converts an original SaveN.rvdata in saveDir to SaveN.csave (keeps the
    // screenshot and the save count). This loads the save into the Game.
    bool convertSaveSlot(int slot, std::string &error);
    void backupSaveFile(const std::string &path);
    // Native achievement layer for the SteamUserStatsLite calls in CE1..CE7.
    std::map<std::string, bool> achievements;
    std::string achievementsPath() const;
    void loadAchievements();
    void saveAchievements();
    bool unlockAchievement(const std::string &id);
    bool achievementUnlocked(const std::string &id) const;
    // Original saves keep the running map interpreter in $game_map, so a save
    // made at the intro's save prompt resumes the event after loading instead
    // of starting its autorun page again. This resumes an event's active page.
    bool resumeEventInterpreter(int originalEventId, int originalMapId, int eventId, int savedIndex,
                                int savedWait, int savedPage = -1, int savedTrigger = -1);
    void applyMapAudio(const rpg::AudioRef &bgm, const rpg::AudioRef &bgs);
    bool loadRvdataSave(int slot, bool apply, SaveSlotInfo *info, std::string &error);
    void resetTransientState();
    void finishLoad();

    // Small Game.ini support used by the game's IniUtil.read/write scripts.
    // iniGet reads the override file first, then the game copy's Game.ini.
    // iniSet writes only to the override file.
    std::string iniPath() const;
    std::string iniGet(const std::string &section, const std::string &key) const;
    void iniSet(const std::string &section, const std::string &key, const std::string &value);

    // Translation JSON selected by [Whiteout] Language in Game.ini (with
    // [Game] Language as a fallback). An empty table or a value of off, none
    // or original shows the original text. A missing or malformed file never
    // stops the game: translationError says what happened and the original
    // text stays in use.
    TranslationTable translation;
    std::string language;          // configured language value; empty when off
    std::string translationError;  // non-empty when the selected file failed
    // Tools that compare against the original game (parity, sweep, golden
    // traces, the JSON generator) turn this off before load().
    bool useTranslations = true;
    bool loadTranslation();
    std::string localizeText(const std::string &text) const;
    // One-line status for startup logs, rmvx --info and --diagnose:
    // "off", the load error, or "<language> (<n> strings) from <path>".
    std::string translationStatus() const;

    // --- next scene request (Save screen, command 352) ----------------------
    // Scene_Map#update_scene_change consumes it, and the interpreter waits
    // until the client opens the Save screen and clears the request.
    enum class SceneRequest { None, Save };
    SceneRequest pendingScene = SceneRequest::None;

    bool playerMovable() const;
    // Game_Player#dash?: true while VX button A is held, unless a move route
    // forces movement or the map disables dashing.
    bool playerDashing() const;
    bool canWalk(int x, int y) const;
    // The original rolls a new encounter count on map refresh and command
    // 136. This game has no encounter lists, but the two rand() calls still
    // happen so later random events get the same numbers as the original.
    void consumeEncounterRng();

    int mapId = 0;
    // Camera: top-left corner of the 544x416 view in 1/256 tile units.
    int displayX = 0, displayY = 0;
    // Parallax scroll position (Game_Map @parallax_x/@parallax_y). It follows
    // the display position and drifts by parallaxSx/Sy on looping maps.
    int parallaxX = 0, parallaxY = 0;
    // Scroll Map (command 204): remaining distance in 1/256 tile units.
    int scrollDir = 0, scrollRest = 0, scrollSpeed = 0;
    bool scrolling() const { return scrollRest > 0; }
    void startScroll(int dir, int distance, int speed);
    void updateMapScroll();
    void centerCamera();
    int playerX = 0, playerY = 0, playerDir = 2;
    MoveState playerMv;
    bool playerThrough = false;
    const rpg::MapData *map = nullptr;
    // Increments when a new Spriteset_Map is created (map setup/transfer).
    // The renderer uses it to reset the slow-motion sprite easing state.
    unsigned spritesetGeneration = 0;
    std::vector<RuntimeEvent> events;
    // Tile buckets and event-ID lookup for eventAt, characterPassable and
    // eventById. Rebuilt on map setup and after a save restores positions;
    // moveDirection, jumpCharacter, diagonal routes and Set Event Location
    // update it when an event changes tile.
    std::vector<std::vector<int>> eventBuckets_;
    std::map<int, int> eventIndexById_;
    void rebuildEventIndex();
    void reindexEventPosition(RuntimeEvent *ev, int oldX, int oldY);
    std::vector<std::unique_ptr<Interpreter>> parallelCommon;
    // Game_CommonEvent @interpreter != nil state, refreshed only by
    // Game_Map#refresh (not by a live switch check every tick).
    std::vector<bool> commonEventActive;
    std::vector<int> commonEventOrder;

    Interpreter mapInterp;

    // Ctrl skip and W slow-motion state (custom Timing/Skip scripts). While
    // Ctrl is held during a message or another non-movable moment, the map
    // logic runs four ticks per frame and messages show fast. While W holds
    // $isSpeeded, the world runs at 1/4 speed and the player keeps its speed.
    bool skipHeld = false;            // set by the client from the Ctrl key
    bool isNotMovable = false;
    bool isSpeeded = false;
    int isAllRight = 0;
    int speedRatioSkipActual = 0;
    int speedRatioActual = 0;
    // Timing's $gg86_ease for the current rendered frame: the previous
    // frame's slowdown state, before updateSpeedControl changes it.
    bool spriteEaseActive = false;
    int speedRatioPlayerActual = 0;
    int fadeIOEventId = -1;
    int ggCntNpc = 0;                  // slow-motion render-frame counters
    int ggCntPl = 0;
    void updateSpeedControl();
    void updateSkipState();
    bool skipActive() const { return speedRatioSkipActual > 0; }

    // VX Input.press? state for conditional branch type 11 (Input.press?).
    // Bit n is set while vase button n is held (2 Down, 4 Left, 6 Right,
    // 8 Up, 11 A, 12 B, 13 C, 14 X, 15 Y, 16 Z, 17 L, 18 R, 22 Ctrl).
    static constexpr int kVxButtonA = 11;   // dash (Shift)
    uint32_t heldButtons = 0;
    bool buttonHeld(int vxButton) const {
        return vxButton > 0 && vxButton < 32 && (heldButtons & (1u << vxButton)) != 0;
    }

    // Timing script state: command 354's title easter egg guard, the save
    // counter shown by the Shift+A guide (CE15), and the script call
    // load_game(latest_file_index) (CE17). pendingLoadSlot is consumed by
    // the client after the frame: -2 none, -1 no save (title), >=0 slot.
    static constexpr int kTitleEggVariable = 304;
    static constexpr int kTitleEggSwitch = 326;
    bool noTitleEasterEgg = false;
    int saveCount = 0;
    int pendingLoadSlot = -2;
    void resetTimingState();
    bool screenFadeBusy() const;
    void topUpSlowWaits();
    static int timingTicks(int ratio, int &counter);
    // Timing patch v8.3: before switch 313 unlocks the helper UI, picture 10
    // ("771", the red fast-forward arrow) is driven directly. 0 off, 1 slide
    // in, 2 drift, 3 fade out moving, 4 gap, 5 fade out in place.
    int skipIconAnim = 0;
    int skipIconGap = 0;
    void updateSkipIcon();
    bool evalScriptCondition(const std::string &expr) const;
    bool mainInterpreterReady() const;

    bool needRefresh = false;
    // Transfer Player: fade out (30 frames), switch map, wait 15, fade in (30).
    int transferPhase = 0;   // 0 none, 1 fade out, 2 wait, 3 fade in
    int transferTimer = 0;
    bool transferFadeIn = false;
    bool transferNeedsSwitch = false;   // perform_transfer not run yet
    bool queuedTransfer = false;        // 201 queued during fade-in; starts after one normal frame
    int transferMap = 0, transferX = 0, transferY = 0, transferDir = 2;
    // Scene_Map#fadeout/fadein drive Graphics.brightness separately from
    // Game_Screen @brightness (command 221/222, kept in `fade`).
    double graphicsBrightness = 255.0;
    void beginTransfer();

    bool trace = false;          // human-readable command trace (--trace)
    bool traceJson = false;      // stable JSON-lines trace (--trace-json)
    // Sweep tool (rmvx --sweep): every executed event command counted by code,
    // and the number of interpreter runs stopped by the command limit guard
    // (a loop that never ends). While sweepIsolated is set, refreshEvents()
    // keeps the swept events in the clean state and does not start other
    // event pages when a switch or variable changes.
    std::map<int, long long> commandCounts;
    int commandLimitHits = 0;
    bool sweepIsolated = false;
    bool quiet = false;          // no console text (trace to stdout)
    unsigned randomSeed = 12345; // fixed seed keeps test runs repeatable
    std::ofstream traceFile;
    std::ostream *traceOut = nullptr;
    bool quit = false;
    bool returnedToTitle = false;
    int frameCount = 0;
    std::vector<std::string> transcript;

    // choices: a scripted answer list, used by replays and tests
    std::vector<int> choiceQueue;
    int defaultChoice = 0;

    // On-screen message and choice boxes for the windowed client. When
    // `interactive` is false (the headless tools), messages print and advance
    // at once, as before.
    bool interactive = false;
    // Pixel width of one line for dialogue wrapping. The windowed client
    // points it at the renderer's font; when empty (headless tools and
    // tests), the default matches Unifont's 8 px narrow and 16 px wide glyphs.
    std::function<int(const std::string &)> measureText;
    struct MessageState {
        bool active = false;
        // Visual lines of the current Show Text command. When a translation
        // JSON is active, every line wraps to the window width and four lines
        // fit on one page; further lines are shown on the next page, as in VX
        // Window_Message (MAX_LINE = 4). Without a translation each Show Text
        // line stays one row in the original layout.
        std::vector<std::string> lines;
        std::string faceName;
        int faceIndex = 0;
        int page = 0;          // first line shown; lines.size() = number page
        int charsShown = 0;    // typewriter position on this page
        int pageChars = 0;
        bool done = false;
        int background = 0;    // 0 window, 1 dim, 2 transparent
        int position = 2;      // 0 top, 1 middle, 2 bottom
        int pauseFrames = 0;   // frames since the page finished (pause sign)
        std::vector<unsigned char> centerLine;   // 1 = centre this line
        // A command 103 right after the text opens the number window when
        // the page finishes typing (VX setup_num_input).
        bool numberPending = false;
        int numberVarId = 0, numberDigits = 1;
    } messageBox;
    // Window_NumberInput: shown inside the message window; index 0 is the
    // leftmost (most significant) digit.
    struct NumberInputState {
        bool active = false;
        int variableId = 0, digits = 1, number = 0, index = 0;
    } numberInput;
    void startNumberInput(int variableId, int digits);
    void showNumberInput(int variableId, int digits);
    void numberInputDigit(int delta);
    void numberInputCursor(int delta);
    void acceptNumberInput();
    struct ChoiceState {
        bool active = false;
        std::vector<std::string> options;
        int cursor = 0;
        int result = -1;
        // Show Choices parameter 1: 0 = no cancel, 1..4 = that choice,
        // 5 = the When Cancel (403) branch (Window_Message passes 4).
        int cancelType = 0;
    } choiceBox;
    bool messageOpen() const { return messageBox.active || choiceBox.active; }
    bool showMessage(const std::vector<std::string> &lines, const std::string &face = "",
                     int faceIndex = 0, int background = 0, int position = 2);
    void updateMessage();
    void acceptMessage();
    void moveChoice(int delta);
    void acceptChoice();
    void cancelChoice();
    bool choose(const std::vector<std::string> &options, int &answer, int cancelType = 0);

    // Screen effects and pictures (commands 221-225, 231-236). They change
    // the state drawn by the client and advance each frame in update().
    // Like Game_Screen and Game_Picture, an update moves each value 1/d of
    // the way to its target while d counts down from the duration.
    struct ScreenTone { double r = 0, g = 0, b = 0, gray = 0; };
    struct PictureState {
        int number = 0;
        std::string name;
        int origin = 0;
        double x = 0, y = 0;
        double zoomX = 100, zoomY = 100, opacity = 255;
        int blend = 0;
        double angle = 0;
        int rotateSpeed = 0;
        ScreenTone tone, toneTarget;
        int toneFrames = 0;
        double targetX = 0, targetY = 0, targetZoomX = 100, targetZoomY = 100, targetOpacity = 255;
        int moveFrames = 0;
    };
    double fade = 255.0;
    int fadeOutFrames = 0, fadeInFrames = 0;
    ScreenTone tone, toneTarget;
    int toneFrames = 0;
    int flashR = 255, flashG = 255, flashB = 255, flashA = 0, flashFrames = 0;
    int shakePower = 0, shakeSpeed = 0, shakeFrames = 0, shakeDirection = 1;
    double shake = 0.0;
    int weatherType = 0, weatherPower = 0;
    // Game_Screen weather state (independent from the Spriteset_Weather
    // particle state that consumes Kernel#rand while weather is active).
    int weatherTypeTarget = 0, weatherDuration = 0;
    double weatherMax = 0.0, weatherMaxTarget = 0.0;
    int weatherSpriteType = 0, weatherSpriteOx = 0, weatherSpriteOy = 0;
    double weatherSpriteMax = 0.0;
    int weatherSpriteX[41] = {}, weatherSpriteY[41] = {}, weatherSpriteOpacity[41] = {};
    std::map<int, PictureState> pictures;
    int playerBalloonId = 0, playerBalloonTimer = 0;

    // Show Animation (command 212). A character can play one animation at a
    // time: target 0 is the player, a positive value is an event ID.
    struct ActiveAnimation {
        int animationId = 0;
        int target = 0;
        int duration = 0;    // counts down from frameMax * 4 + 1
        int frameIndex = -1;
    };
    std::vector<ActiveAnimation> animations;
    int playerAnimationId = 0;
    void updateAnimations();

    void updateScreenEffects();
    void screenWeather(int type, int power, int duration);
    void updateWeatherScreen();
    void resetWeatherSprites();
    void updateWeatherSprites();
    void startFade(double target, int frames);
    void startTint(const ScreenTone &target, int frames);
    void startFlash(int r, int g, int b, int a, int frames);
    void startShake(int power, int speed, int frames);

    bool load(const std::string &dir, std::string &error);
    void loadMapAssets(const rpg::MapData &data);
    void newGame();
    void setupMap(int id);
    void refreshEvents();
    void refreshCommonEvents();
    void updateMapStep(bool updateSprites);
    void update();                 // one frame (logic and presentation)
    void updateMapOnly();          // map tick during the fadeout to the title
    // One logic tick from Timing's tick plan: map events/common events on
    // map ticks, the map interpreter on interpreter ticks, extraTick marks
    // the 2nd..Nth tick of a Ctrl-skip render frame.
    void updateTick(bool doMap, bool doInterp, bool extraTick);
    void updateEvents(bool extraTick = false);
    void updatePlayer();
    void updateTransfer();
    void placePlayer(int x, int y, int dir = 0, bool rollEncounter = true);
    bool playerMoving() const;
    bool transferActive() const { return transferPhase != 0; }
    bool eventMoving(const RuntimeEvent &ev) const;
    bool routeForcingAt(int target, int callerEventId) const;
    void forceMoveRoute(int target, int callerEventId, const rpg::MoveRoute &route);
    void updateMoveState(MoveState &mv, int &x, int &y, int &dir, RuntimeEvent *ev);
    void processMoveRoute(MoveState &mv, int &x, int &y, int &dir, RuntimeEvent *ev);
    void moveDirection(MoveState &mv, int &x, int &y, int &dir, RuntimeEvent *ev, int d,
                       bool turnOk = true);
    void jumpCharacter(MoveState &mv, int &x, int &y, int &dir, RuntimeEvent *ev, int dx, int dy);
    bool characterPassable(const RuntimeEvent *self, int x, int y) const;
    void updateCommonEventSlot(size_t i, bool extraTick);
    void updateCommonEvents(bool extraTick = false);
    // Timing v8.6/v8.10: helper UI common events (CE10, CE12..CE17) run once
    // per rendered frame at the end of the frame, in any speed mode.
    void updateUiCommonEvents();

    // Stable trace used by the golden tests. One JSON object per line.
    bool beginTrace(const std::string &path, std::string &error);
    void traceState(const std::string &phase);
    void traceMap();
    void traceCommand(const rpg::EventCommand &command, int eventId, int depth);
    void traceText(const std::string &text);
    void traceChoice(const std::vector<std::string> &options, int answer);
    void traceScript(const std::string &code);

    std::string formatText(const std::string &text) const;
    void message(const std::string &text);
    void choice(const std::vector<std::string> &options, int &answer, int cancelType = 0);
    void script(const std::string &code, Interpreter *interp = nullptr);

    bool passable(int x, int y, int flag = 1) const;
    bool playerPassable(int x, int y, int flag = 1) const;
    void movePlayer(int dir);
    void checkAction();
    bool checkTouch();
    void applyTransfer();

    void startEvent(RuntimeEvent &ev);
    void setupStartingEvent();

    // Debug menu (F1 -> Debug menu): teleport to a map or run one of its
    // events (cutscenes and transfur scenes) directly, ignoring page
    // conditions when no page is active yet.
    bool debugWarp(int targetMap);
    bool debugPlayEvent(int targetMap, int eventId);
    // Map sweep tool (rmvx --sweep): puts the current map and its events into
    // a clean state for one event page (switches, variables, self switches,
    // party, actors and screen state as in a new game; auto triggers off),
    // then starts one page of one map event directly, ignoring page
    // conditions and triggers. The page gets the same event state the debug
    // menu's play-event path uses.
    void sweepReset();
    bool sweepStartPage(int eventId, int pageIndex);
    // First line of dialogue an event can show, for the debug menu list.
    std::string debugEventPreview(const rpg::EventData &data) const;
    std::string selfKey(int eventId, char ch) const;
    std::string selfKeyOn(int mapId, int eventId, char ch) const;
    const rpg::EventPage *activePage(const rpg::EventData &data);
    const rpg::EventPage *activePageOn(const rpg::EventData &data, int map);

    RuntimeEvent *eventById(int id);
    RuntimeEvent *eventAt(int x, int y, int minPriority = -1);

    void moveCharacter(RuntimeEvent *ev, int dir, bool force = false);

    // Assembly of on-screen text for the console.
    void printStatus() const;
    void printMapView() const;
};

const char *commandName(int code);

} // namespace game
