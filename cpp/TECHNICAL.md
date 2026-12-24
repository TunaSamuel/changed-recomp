# Whiteout technical reference

This document holds the exact build steps, options, save formats, tools,
parity checks, tests and implementation limits. For the short user guide, see
the [root README](../README.md).

Other docs: [ENHANCEMENTS.md](ENHANCEMENTS.md), [ROADMAP.md](ROADMAP.md),
[MAKING_OF.md](MAKING_OF.md), [MAPS.md](MAPS.md), [CUTSCENES.md](CUTSCENES.md)
and [tests/README.md](tests/README.md).

## Building

```
cd cpp
make            # builds build/rvdata2json, build/extract_scripts, build/rmvx, build/parity
make client     # builds build/changed (needs SDL2)
```

`make` also builds `build/changed` when SDL2 is found, and skips it when not.
Set `SDL2_CONFIG=/path/to/sdl2-config` to use another SDL2 install. The
headless tools need only a C++17 compiler. The windowed client needs SDL2 and
draws text with the vendored `stb_truetype` and the game's `Unifont.ttf`.

The executable and some existing paths keep the name `changed`. The project
name is Whiteout.

### Release packages

Pushing a tag that starts with `v` runs `.github/workflows/release.yml`. It
runs the Linux tests, builds both packages from source, and creates a GitHub
Release with `changed-native-linux-x64.zip`,
`changed-native-windows-x64.zip` and `SHA256SUMS.txt` attached. After the
upload, the workflow writes the SHA-256 table in the release notes from
`SHA256SUMS.txt` with `cpp/scripts/release-notes-checksums.py`, reads the live
notes and GitHub's asset digests back, and fails if they do not match. A tag
with a hyphen, such as `v0.2.0-rc.1`, marks the release as a prerelease. If a
test or build fails, no release is created. Rerunning the workflow replaces
the attached files and rewrites and checks the table on an existing release.

The same scripts build the packages on a local Linux machine:

```
bash cpp/scripts/build-release-linux.sh dist
bash cpp/scripts/build-release-windows.sh dist
```

Both scripts need bash, curl, tar, xz, make, zip, unzip and sha256sum. The
Linux script also needs `apt-get`, `dpkg-deb`, `strip` and `objdump`; run
`sudo apt-get update` first. The Windows script also needs `file`. The Linux
package README and SDL2 license come from `packaging/linux/` and
`packaging/SDL2-LICENSE.txt`; the Windows README comes from
`packaging/windows/`. Both packages also include the root `LICENSE` file
for Whiteout's own code. The package READMEs state that this license does
not cover the game's data, assets or trademarks.

### Windows x64 build

`scripts/build-release-windows.sh` cross-compiles on Linux. It downloads
LLVM MinGW release 20261215 and the official SDL2 2.30.10 MinGW development
package. It builds `changed.exe`, `rmvx.exe` and `parity.exe` with
`x86_64-w64-mingw32-clang++`, links the C++ runtime statically, links against
SDL2, and bundles `SDL2.dll` next to `changed.exe`. The console tools do not
need `SDL2.dll`. The script checks that the client needs no compiler runtime DLLs
and that the zip is valid. `.github/workflows/windows.yml` runs this build on
every push and pull request. A second job on `windows-latest` builds the same
sources with MSYS2 MinGW-w64 GCC and runs the programs: the synthetic test
suites, the `rmvx` data check on the fixture, a headless client smoke test with
the dummy video and audio drivers, and the `--crash-test` and `--assert-test`
crash log checks. Both jobs read the SDL2 package settings and helper script
from `scripts/sdl2-mingw.sh`, so the test job uses the same SDL2 2.30.10
MinGW package as the release build.

### Linux x64 build

`scripts/build-release-linux.sh` downloads Zig 0.13.0 and the SDL2 2.30.10
source. It unpacks the needed Ubuntu 24.04 development packages into a
temporary sysroot, builds static SDL2 with Zig for glibc 2.28, and links
`changed` against it. SDL2 loads X11, Wayland, OpenGL, OpenGL ES, ALSA and
PulseAudio at run time; `rmvx` and `parity` need no SDL2. The package holds
`changed`, `rmvx` and `parity` for 64-bit x86 Linux with glibc 2.28 or newer,
including SteamOS on Steam Deck. The script checks that SDL2 is not a shared
library dependency and runs a smoke test with the synthetic fixture. The
Linux build checks and sanitizer tests run in `.github/workflows/ci.yml`.

## Running Whiteout

`build/changed` is the windowed client. It has keyboard and controller input,
a fixed 60 Hz game loop, a 544x416 canvas scaled to the window, and four sound
channels (BGM, BGS, ME and SE). It draws VX maps, autotiles, character sprites,
windows, faces, pictures, parallax layers, animations, weather and screen
effects. Messages, choices, number input, the title screen, saves and the
special-edition controls are included.

### Finding your game copy

Whiteout ships no game data, art or sound. It always reads them from a copy
you own, so a game update is used without a new build.

It looks for the data folder in this order:

1. `--data DIR` on the command line.
2. The `data` key in the settings file.
3. `$CHANGED_DATA`.
4. The current folder, then its parents.
5. The program folder, then its parents.

Each place can hold `System.rvdata` directly or in a `Data` subfolder. Whiteout
uses the folder that holds `System.rvdata`. It saves that path in the settings
file: `~/.config/changed/config.ini` on Linux,
`%APPDATA%/ChangedNative` on Windows. Use `--config FILE` to pick another
file, or `--no-save-config` to keep the settings unchanged.

For `Graphics/` and `Audio/`, the client checks `--assets-dir DIR` first. With
no explicit folder, it checks the data folder, the parent of the data folder
when it is named `Data`, the program folder, and the parent of the program
folder. With no art or sound, the debug view still runs.

### Command-line options

| Option | Effect |
| --- | --- |
| `--data DIR` | Folder of your own full game copy |
| `--assets-dir DIR` | Take `Graphics/` and `Audio/` from DIR |
| `--save-dir DIR` | Folder for save slots (default: `Saves/` next to the data) |
| `--config FILE` | Use another settings file |
| `--no-save-config` | Do not remember the game folder |
| `--map N`, `--x X`, `--y Y` | Start map and position |
| `--scale N` | Window size factor (0 = fit the desktop) |
| `--fullscreen` | Start fullscreen |
| `--seed N` | Set the random seed (default 12345) |
| `--frames N` | Run N game steps, then exit (for tests) |
| `--fast` | Run steps at full speed, no 60 Hz wait (with `--frames N`: stop after N steps) |
| `--debug` | Start with the debug overlay (same as F3) |
| `--diagnose` | Print platform, paths, drivers, game data and saves, then exit |
| `--keys STRING` | Scripted keys `w/a/s/d`, `W/A/S/D` = dash, `e` = action, `x` = cancel, `c` = Ctrl (for tests) |
| `--record FILE` | Record inputs by step, seed, save slots and state trace as JSONL |
| `--replay FILE` | Play back a `--record` file (cannot be combined with `--keys` or `--record`) |
| `--verify` | With `--replay`: compare the result with the recording and exit with status 1 on a mismatch |
| `--screenshot FILE` | Save a frame as 544x416 PNG (with `--frames N`, after N steps) |
| `--audio-test` | Play a generated 2 s WAV tone and show the sound test scene |
| `--sound FILE` | Play a WAV or OGG file on the SE channel |
| `--crash-test` | Stop with a test crash (writes the crash log) |
| `--assert-test` | Stop with a failed assertion (writes the crash log) |

### Graphics and audio from your own copy

Whiteout ships no art or sound. Copy your full game folder, then give Whiteout
its path with `--assets-dir` or `--data`. File names are matched without
regard to case, so a Windows copy works on Linux. A missing or bad file never
stops the game: Whiteout records the error and continues.

| Folder | Files |
| --- | --- |
| `Graphics/Characters`, `Faces`, `Battlers`, `Pictures`, `Animations`, `Parallaxes`, `System` | PNG images (decoded to RGBA) |
| `Audio/BGM`, `BGS`, `ME`, `SE` | OGG and WAV files |

`stb_vorbis` (in `third_party/`) decodes OGG Vorbis, WAV is decoded in
`src/asset/asset.cpp`, and SDL2 plays the mixed 16-bit stereo PCM.

## Controls and options

| Input | Action |
| --- | --- |
| Arrows or numpad arrows | Move (the arrows can be rebound in F1 -> Controls) |
| Z, Enter or Space | Action button (VX button C; Z is the default binding) |
| X, Esc or Num 0 | Cancel (VX button B; X is the default binding) |
| Left or Right Shift | Dash (VX button A; doubles move speed on maps that allow dashing) |
| A, S, D, Q, W | Extra VX buttons X, Y, Z, L, R (defaults, as in the VX player) |
| F1 | Settings menu (fullscreen, window size, reduce screen flickering, debug overlay, action guide, key controls, controller map, debug menu, player name) |
| F3 | Debug overlay (FPS, map, interpreter, message, camera, textures) |
| F8 | Write a bug report to `report-N.txt` |
| F5 or F11 | Fullscreen |
| F12 | Screenshot to `screenshot-N.png` |
| Hold Ctrl | Skip messages and cutscene waits (shows the fast-forward arrow) |
| Hold W (VX button R) | Wild beat: slow the world to 1/4 speed while the player keeps normal speed |
| Shift + S (VX buttons A + Y) | Square grid on or off; the grid follows the player |
| Shift + A (VX buttons A + X) | Action guide book; Shift+A opens or closes it, Left/Right turn pages |
| Hold X (VX button B) | Return to the title screen |
| Hold Q (VX button L) | Load the latest save (returns to the title when there is no save) |
| Controller D-pad or left stick | Move |
| Controller A / B / X / Y | Action / Cancel / Ctrl (skip) / Shift (dash) |
| Controller Start / Back | Settings (F1) / Screenshot (F12) |
| Controller LB / RB | Button X / Button Y (with Y: guide book / square grid) |
| Controller LT / RT | Hold for Button L (load latest) / Button R (wild beat) |

Controllers can do every action without a keyboard. Hold B returns to the
title, Y + LB opens the guide book, Y + RB toggles the grid, hold LT loads
the latest save, and hold RT starts wild beat. F1 -> Controller map shows
this list inside the game. In Player name, A confirms and B cancels. In
Controls, B cancels a key rebind that is waiting for a key. In a choice,
Cancel selects the cancel option when Show Choices allows cancel (parameter 1
is not 0); this includes the When Cancel branch. Cancel does nothing when the
choice disallows it.

On a Steam Deck, Steam Input shows the built-in controls as a virtual
gamepad. SDL2 2.30.9 and newer hide that virtual gamepad from programs that
Steam did not start, so Whiteout tells SDL2 to allow it before the controller
system starts. In Desktop Mode, hold Start to switch Steam's Action Set to
Gamepad, and the built-in controls use the mapping above. This works from a
terminal and from a non-Steam game started in Steam. An explicit value in the
environment variable `SDL_GAMECONTROLLER_ALLOW_STEAM_VIRTUAL_GAMEPAD` keeps
priority over Whiteout's default.

These defaults match the original VX player: arrows move, C = Z, B = X,
A = Shift, X/Y/Z/L/R = A/S/D/Q/W. The original game does not use WASD for
movement, so WASD and Q stay free for the special-edition controls. F1 ->
Controls rebinds the arrows and the eight VX buttons (A, B, C, X, Y, Z, L,
R), like the original F1 key configuration. Ctrl and the F-keys are fixed.
Bindings are saved in the settings file.

The special-edition controls use the original common events 11-17 and the
Timing script once switch 313 is on (after the intro save prompt). They cover
wild beat, the player-following grid, the action guide, return to title and
load latest save. Ctrl skip and W slow motion follow the original Timing and
Skip scripts: while a message or cutscene waits, map logic can run four ticks
per frame, while screen effects stay at one tick per frame.

The F1 option `Action guide` (saved as `guide_mode` in `config.ini`) sets what
happens while the guide is open. `Lock movement` (default) keeps the player
still and lets Left/Right turn pages. `Shift turns pages` locks movement and
turns pages only while Shift is held; without Shift the player moves and
Left/Right do not turn pages. `Original` keeps the special build's behavior:
Left/Right turn pages and also move the player.

The F1 option `Reduce Screen Flickering` (saved as `reduce_flicker` in
`config.ini`, on by default) is the original VX player option of the same
name. On waits for the display refresh (VSync) before it shows each frame.
This removes tearing and the flicker of fast screen changes. Off shows each
frame at once without that wait; on a slow machine this can reduce input lag,
but it can also look uneven or tear. If the SDL2 renderer cannot change
VSync while it runs, Whiteout makes a new renderer and loads the textures
again.

F1 -> `Debug menu...` is a testing menu. `Teleport to a map...` warps to any
map on a walkable tile near its centre. `Play an event / cutscene...` lists
the events of a map and runs one directly, to skip to transfur scenes and
regular cutscenes. It runs the event's first page with dialogue text, or its
first page with commands when there is no text. The lists show map names and
the first dialogue line of the page that runs. It also works from the title
screen and the save screen. F1 or Esc closes it.

Controllers connect and disconnect while the game runs. Game logic always
steps at 60 Hz, and the window draws at the display rate with VSync when it is
available. A window keeps the 544:416 shape with whole-number scaling when
possible. Fullscreen fits the same 4:3 canvas to the display and adds black
bars. True 16:9 widescreen is not part of Whiteout.

On each start, when the settings file and command line choose no window mode
or size, Whiteout starts fullscreen if the display cannot hold the default 2x
window (1088x832), or when Steam runs the game in Game Mode. This covers a
Steam Deck, where the display is 1280x800 or the Game Resolution set in the
game's Steam Properties, and 1366x768 laptops. In Game Mode the screen is
filled at any Game Resolution, for example 1920x1080. The fullscreen picture
uses the display's current size, so in Steam it follows Game Resolution
without another setting. F5 or F11 switches to the window underneath: 544x416
on a small display, or the default 2x window when it fits. This is a
difference from the original game, which always opens in its 544x416 window.
F1 window settings and `--scale` or `--fullscreen` override the automatic
choice.

## Translations

Whiteout can replace the game's title labels, Show Text lines and Show
Choices labels with a translation JSON file. The file is made by
`rmvx <game-dir> --translation-json FILE` (see the short tutorial in
[ENHANCEMENTS.md](ENHANCEMENTS.md#short-tutorial-make-a-translation-json)).

Select the file with `[Whiteout] Language=VALUE` in `Game.ini`. The settings
copy `game_settings.ini` next to `config.ini` is read first, then the game
copy's `Game.ini`; `[Game] Language=VALUE` is a fallback when `[Whiteout]`
has no value. An empty value, `off`, `none` or `original` (any case) keeps the
original text. Any other value is a language name or file path: a name
without `.json` gets that suffix. An absolute path is used as it is. A
relative path is checked in the game folder (the parent of `Data`), the data
folder and the settings folder (the folder of `game_settings.ini`), in that
order; in each folder Whiteout tries `VALUE` first and then
`Translations/VALUE`. So `Language=german` finds
`<game>/Translations/german.json`, and `Language=Translations/german.json`
works from the game folder.

The runtime reader uses `format` 1 and accepts an optional UTF-8 byte order
mark. It skips rows with `"obsolete": true` and rows with an empty
`translation`; for duplicate `source` strings the first non-empty translation
wins. The lookup uses the exact `source` text before message codes and the
player name are expanded, so translations may keep codes such as `\N[1]` and
`\V[5]`. If no exact row matches, Whiteout tries the visible text: message
codes (`\C[1]`, `\|`, `\V[5]`, ...) are dropped and runs of spaces count as
one, with the ends trimmed. A hand-written row can therefore use the plain
line text without message codes or centring spaces; an exact `source` row
always wins. Lines with `\V[n]`, `\N[n]` or `\G` show values, so their rows
must keep those codes. Title labels are translated on the title screen, Show
Text lines on the map and in the headless tools, and Show Choices labels in
the choice window. Whiteout prints the loaded file at startup (and
`rmvx --info` shows its status). A missing or malformed file prints a
warning, sets no translation table, and shows the original text; it never
stops the game or fails `rmvx`. `--diagnose` prints the translation status.
`rmvx --no-translation`, the sweep, the JSON generator, the golden test
runner and `parity` ignore the language option, so their output and traces
stay comparable with the original game.

When a translation JSON is active (it holds at least one non-empty
translation), every Show Text line wraps to the window text width: 512 px,
or 400 px when the message has a face (shared constants `kMessageTextWidth`
and `kMessageFaceTextWidth` in `game/message_text.h`). This includes lines
without a row in the translation file. The windowed client measures with the
loaded font; the headless tools and tests use Unifont's 8 px narrow and 16 px
wide glyphs. Latin text breaks at a space when a word does not fit and
splits a word that is wider than the line; CJK text breaks between
characters. Spaces at a line break are dropped. A `\n` in the translation
starts a new line, and a line whose source is centred with leading spaces
stays centred (the translation keeps the centre flag without needing the
spaces). Four wrapped lines fit on a page; further lines scroll to a new
page on the action button, matching VX `Window_Message` `MAX_LINE = 4`. The
VX pause sign (the small down arrow) is drawn when a page is complete,
including a page with more lines after it. The typewriter count includes all
wrapped lines of the page. A Show Text followed by Input Number (command
103) shows all its wrapped pages and opens the number window only on the
last page, below the text; when the last page holds four wrapped lines, the
number window gets an empty page after it. Show Choices (command 102) opens
after the last page as well.
Without an active translation JSON the original one-row layout is
unchanged, so the game without a language option behaves as before. Title
labels and choice labels stay on one row; a long label is drawn with the
12 px menu font and cut with `..` when it still does not fit.

## Saves, player name and compatibility

Whiteout writes saves as `Saves/SaveN.csave` with a `SaveN.png` thumbnail.
Files go through a temporary file and rename, so a crash cannot leave a
half-written save. Before overwriting a save, it keeps the old file as
`.csave.bak1` and rotates up to three backups. If a `.csave` file is corrupt,
Whiteout loads its `.csave.bak1` backup. Screenshots, achievement unlocks and
the settings file use the same temporary-file and rename method. It can also
read original Ruby Marshal saves (`Saves/SaveN.rvdata`), including the
embedded screenshot. If a slot has both, the `.csave` file is used. For an
original save, `SaveN.png` is only a cache of the embedded bitmap: Whiteout
reuses it while it still shows that bitmap, and rebuilds it when it is
missing, damaged or different.

While the selected thumbnail is loaded, the Save/Load screen decodes one
thumbnail per frame ahead of the cursor, so a cursor move normally shows a
thumbnail that is already loaded. It keeps the 40 most recently used
thumbnails (about 13 MB) and drops the rest when it leaves the screen. This
includes the first start with a folder of original `.rvdata` saves: the
bitmap copy for the next row is made before you reach it.

A save made at a save prompt resumes the running event after loading. A save
from an older game version resets the map and centres the player, as the
original does. On a saved slot in the Save/Load screen, press Right for the
original Save+ menu: Copy, Move, Delete or Cancel. Copy and Move ask before
replacing a target slot.

`rmvx <game-dir> --save-dir DIR --convert-saves` converts every original
`SaveN.rvdata` that has no `.csave` into `.csave`, keeping the screenshot and
save count. Achievement unlocks are stored in `Saves/achievements.txt` and
stay across new games and loads. Press F1 to change the player name (default
`Colin`). Whiteout stores the name in `config.ini`, and each `.csave` also
stores the name it was saved with, so loading a slot restores that name. The
name is applied at run time: Whiteout replaces `Colin` and `柯林` in dialogue
and `\N[1]` with the chosen name. It never edits the game's script files.

Game.ini writes from the game's `IniUtil.write` script calls (for example the
opening easter egg) go to `game_settings.ini` next to `config.ini`. Whiteout
reads that file first and falls back to the game copy's own `Game.ini`, which
it only reads and never changes. Saves created by format 2 builds are still
read; the stale river loop name in a start-room save is cleared on load.

Known differences from the original game:

- With no saved or command-line window setting, Whiteout starts fullscreen
  on a small display or in Steam Game Mode. The window section above has the
  rule; the original game always opens a 544x416 window.
- Whiteout does not need the original game's performance guard or off-screen
  update throttling, so every planned tick runs.
- `.csave` saves restore the running event and its page. Original `.rvdata`
  saves restore saved event positions, pages and movement settings, then
  rebuild events from the current data. A page changed by a switch just
  before the save is refreshed after loading, but the running event finishes
  the list it was on, as in the original.

## Playtest recording, replay and bug reports

`--record FILE` writes a JSON lines recording while you play: a header with
the random seed, start mode, map/position at start, latest save slot, save
count, save directory, player name and guide mode; one input line for each
step that has held or newly pressed game buttons; scene lines for new game,
title, load, save, copy, move and delete; and the same state snapshots, map
changes and event command trace as `rmvx --trace-json`. Gameplay input is
logged by game step, so frame-by-frame timing and the random seed are both
saved.

`--replay FILE` plays the recorded inputs back. The header sets the seed,
start mode (title or direct map/position), player name and guide mode. For
recordings that use saves, run with the same `--data` and `--save-dir`. The
replay stops after the recorded number of steps unless `--frames N` ends it
first. `--replay` cannot be combined with `--keys` or `--record`. With
`--fast` and no `--frames`, a replay runs at full speed to its recorded end.

`--replay FILE --verify` compares the replay with the recording. It checks
every trace line in order (`map`, `cmd`, `text`, `choice`, `script`, `state`
and `scene`), then the recorded end step count and frame count. On a match it
prints `replay verify: ok (N trace lines, N steps, N frames match)`. On a
difference it prints `replay verify: FAILED`, the first differing line (or the
missing or extra line, or the step or frame count), and exits with status 1.
`--verify` without `--replay` is an error.

Press F8 during play to write a small text bug report to the next free
`report-N.txt` in the current folder and print its path. It holds the seed,
frame and step, data/save/config paths, map and player/camera state, transfer
and timing state, interpreter, message/choice/number state, screen effects,
ON switches, nonzero variables, ON self switches, the last 80 nonzero input
steps, and any image or sound load warnings. If a recording is active, its
file is flushed first.

## Sound

Whiteout opens the default SDL2 audio device at 44.1 kHz, 16-bit stereo, and
mixes four channels: BGM, BGS, ME and SE. BGM and BGS loop; ME and SE play
once. Each channel has a volume, and so does the master output. Whiteout
decodes WAV and OGG Vorbis files from the game copy, applies volume and pitch,
pauses BGM during a ME, and fades BGM and BGS as the game commands request.
Playing the BGM or BGS that is already playing with the same name continues
from where it is and only changes volume and pitch, as in RGSS2. A map change
therefore keeps the BGM running when the next map uses the same track. A
fade, stop or empty-name play clears the track, so playing it again starts
from the beginning. As in RGSS2, a play with an empty name, a stop or a fade
also clears the saved track name; this is how a map's autoplay BGS ends loops
such as the balcony wind. Choice, number, title, save and menu cursors use
the original 32-frame alpha pulse.

`--audio-test` plays a generated 2-second WAV tone on the SE channel and shows
a test scene with channel lamps and a mixed sound bar. `--sound FILE` plays an
audio file from your copy.

## Crash log and diagnostics

Whiteout installs a crash log at startup. On Linux, a fatal signal or failed
assertion writes a report with a backtrace, then stops with a non-zero status.
On Windows, the same report is written for a fatal signal, a failed assertion
and an unhandled exception such as an access violation. Its stack trace gives
the module and offset of each frame, plus function names and source lines
when symbols are available. The log is `crash.log` next to the settings file:
`~/.config/changed/crash.log` on Linux or `%APPDATA%\ChangedNative\crash.log`
on Windows. `--crash-test` and `--assert-test` test the handler and are not
needed for normal play.

`--diagnose` prints the platform, paths, video and audio drivers, game data
status, save folder and controller count, then exits. It is the first thing
to include in a bug report when startup or file lookup fails.

## Tools

### `rvdata2json <file.rvdata>`

Decodes any RPG Maker VX data file (Ruby Marshal) to JSON, including RGSS
`Table`, `Color`, `Tone` and `AudioFile` values.

### `extract_scripts <Scripts.rvdata> <outdir>`

Recovers the RGSS script sources from `Scripts.rvdata`. The output matches the
game's `.rb` files, and `index.txt` maps script IDs to file names.

### `rmvx <game-dir> [options]`

A headless player and data tool. Text, choices and game state go to the
console; graphics and audio come from the game copy when needed.

```
rmvx .                      interactive: w/a/s/d move, e action, l status, m map, q quit
rmvx . --info               database summary
rmvx . --map 1 --events     events on map 1
rmvx . --frames 300         run 300 frames
rmvx . --keys "wwse"        scripted keys (for tests and replays)
rmvx . --choices 0,1        answers for the next choices (4 = Cancel)
rmvx . --trace              print every executed event command
rmvx . --assets             read all referenced graphics and sounds, then report
rmvx . --assets-dir DIR     take Graphics/ and Audio/ from another folder
rmvx . --probe FILE         decode one PNG or sound file and print its details
rmvx . --check              decode all data files and check every command code
rmvx . --sweep              run every event page and common event in a clean state
rmvx . --sweep-frames N     frames each swept page may run (default 120)
rmvx . --dump FILE          write maps, events, pages and commands as JSON
rmvx . --translation-json FILE
                            list all game text in order and write/update a translation JSON
rmvx . --no-translation    ignore [Whiteout] Language and use the source text
rmvx . --trace-json FILE    write a stable JSON-lines trace
rmvx . --save-dir DIR       use DIR for Saves/ (default: Saves/ next to data)
rmvx . --convert-saves      convert SaveN.rvdata files to .csave and exit
rmvx . --seed N             set the random seed (default 12345)
```

`--assets` checks the data against a full copy of the game and exits with
status 1 when a referenced file is missing or cannot be decoded. `--check`
decodes every `.rvdata` file, loads every map, scans event pages and reports
unknown command codes. `--sweep` runs every event page that has commands and
every common event in a clean state (fresh switches, variables, party, self
switches and random seed; the player moves next to the event; messages and
choices are auto-answered with answer 0). A page stops when its command list
ends. The sweep reports unknown command codes, missing graphics and sound
(character sheets of every page, faces, pictures, animations, music and
sound), pages that hit the 20,000-command limit (stuck loops), pages still
running after `--sweep-frames`, missing map files and command codes used by
the game data that never executed. It exits with status 1 on any failure. `--map N` sweeps one map,
and `--sweep-frames N` changes the 120-frame limit per page. The sweep keeps
each page isolated, so switches do not start other events. Choices are
auto-answered with answer 0, so the default sweep does not reach either
real-game 403 (When Cancel) body: map 52's answer-0 branch skips the loop,
and map 123 event 9 page 2 stalls before its choice in the current data.
Code 403 runs when a player cancels a choice that allows cancel (`rmvx .
--choices 4` scripts a cancel). `--dump FILE` writes the database as JSON
for comparing game versions.

`--translation-json FILE` lists every text string stored in the game data,
in order, and writes a JSON file with an empty `translation` field for each
one. Script text and Whiteout's own menus are not part of the game data. It
covers the title labels, then every map from 1 up (events by ID, pages, Show
Text and Show Scrolling Text lines, Show Choices labels), then the common
events. Repeated strings appear once, at their first place. Run it on a file
that already holds translations: the old rows and their translations stay in
order, strings that are no longer in the game are kept and marked
`"obsolete": true`, and new strings from a game update are appended at the
end and shown with `[new ...]`. A row written with the visible text (no
message codes or centring spaces) finds its game string and moves to the
exact `source` text, so its translation stays. The console list marks new
and old rows the same way. A
file that is not valid JSON is reported and left unchanged. Missing output
folders are created, UTF-8 BOM files are accepted, and the generator ignores
the `Game.ini` language option. Whiteout loads the same JSON format at run
time when `Game.ini` selects a language; see [Translations](#translations)
for the option and wrapping rules. `--no-translation` disables the language
option for a trace run; the golden tests pass it, and `--sweep` always
behaves as if it were set.

See [MAPS.md](MAPS.md) for all map numbers with their Chinese names and
English translations, and [CUTSCENES.md](CUTSCENES.md) for the list of story
and transfur scenes.

### `parity` - compare Whiteout with the original game

`parity` runs the original Windows `Game.exe` and Whiteout from the same
save, then compares the game state and event trace. It runs on your own
computer, so you do not upload your game copy. Graphics, Audio and Animations
are linked into a small temporary folder, not copied or changed.

The tool uses your own full game folder and saves. It does not change the
game folder, `Game.ini` or any save file. It makes a temporary trace copy of
the small data files and adds a tracer script to that copy's
`Scripts.rvdata`. When the original game loads the save or starts a new game,
the tracer records snapshots and event commands; Whiteout runs the same
steps in-process. The temporary folder is removed at the end.

On Windows, put `parity.exe` in the package folder and run it from Command
Prompt:

```
parity.exe run "C:\path\to\your\full\game" --out parity_report
```

This checks every `SaveN.rvdata` in `<game>\Saves` for 60 map updates.
`--slots 1,2,10` picks slots, `--saves DIR` uses another save folder,
`--new-game` also checks a new game from the title screen, `--frames N`
changes the number of map updates, and `--timeout SEC` changes the wait per
original launch (default 30). The original game window can appear briefly;
do not click or press keys in it while a run is active.

Outputs go into the `--out` folder (it must be new or empty):

- `report.txt` - summary and first differences for each save.
- `traces/<name>.original.jsonl` and `traces/<name>.whiteout.jsonl` - full
  text state snapshots and event traces.
- `logs/<name>.log` - original launch details, timeout and exit code.

Send back `report.txt`, `traces/` and `logs/`; they contain only text state,
not game data, graphics or audio. The exit code is 0 when every save matches,
1 when a save differs or a side failed, and 2 for a usage error.

Other commands:

```
parity prepare <game-dir> <harness-dir>   only build the trace copy
parity whiteout <game-dir> --out FILE (--save FILE | --new-game) [--frames N]
parity compare <original.jsonl> <whiteout.jsonl> [--out FILE]
```

`--whiteout-only` with `run` writes Whiteout traces without launching the
original game; it also works on Linux. Frame numbers in the snapshots are
shown as timing notes, not compared, because the original's title, fade and
transition ticks differ from the headless run. Message, choice and number
input commands (101, 102, 103) are answered automatically and command 352
skips the save screen, so no dialogs are shown in the original window during
a trace run; command 354 keeps the game's own title-egg branch. Both sides
start each save from a fixed random seed and use the same Ruby 1.8 random
generator, so events that use random values or random movement draw the same
sequence. Transfer Player (command 201) uses the original fade-out (30
frames), map switch, 15-frame wait and fade-in (30 frames) on both sides;
during the fade, map updates and parallel events run while the player waits.
The trace harness counts the original's whole transfer inside one outer map
update, while Whiteout uses 75 outer frames for it (30 fade-out, map switch,
15 wait, 30 fade-in). Frame numbers after a transfer can differ, so compare
state after the transfer.

If the original side fails or times out, see `logs/<name>.log`. You can use
`parity prepare` and run `Game.exe` in the kept folder to check that the
original game starts on that computer; a larger `--timeout` helps on slow
disks.

## Tests and CI

```
make check      # decode every data file and check every command code
make sweep      # run every event page and common event in a clean state
make test       # synthetic tests, fixture sweep, then golden cases
make golden     # accept the current output as the new reference
```

`make test` first runs synthetic tests against `tests/fixture`: saves,
corruption recovery, backups and atomic file writes, audio channel state
(empty-name BGS stop, fades, ME pause, same-track BGM/BGS continue and format
2 cleanup), the translation JSON generator, bad asset and data handling,
then recorder/replay parsing and replay verification, bug report contents and
Transfer Player timing, then map and event index checks, choice cancel, the
runtime translation loader (`Game.ini` language lookup, missing, broken and
UTF-8 BOM files, message wrapping and page scrolling, untranslated lines
wrapped while a translation is active, the original one-row layout without
one, wrapped Show Text followed by Input Number or Show Choices including
the number page after a full last page, choice labels)
and player dash speed and the map dash flag. When
SDL2 is available it also checks the controller mapping through SDL's virtual
joystick, the Steam virtual gamepad hint, the first-run window size and mode
rule, and the renderer's combined fade brightness and save-shadow halo. It
then runs `rmvx tests/fixture --sweep`, which must execute 56 of 56 known
command codes on the synthetic command pages, and runs the golden tests in
`tests/`: scripted runs compared with a saved JSON trace.
The random seed is fixed, so runs repeat exactly. See
[tests/README.md](tests/README.md) for details. `make test` does not need a
display, and the synthetic tests need no game data.

The CI window smoke test runs `build/changed` with the dummy video driver and
the synthetic fixture in `tests/fixture`, moves the player two tiles and checks
the 544x416 screenshot. A replay verify step records a run and the fixture
choice event, replays both with `--verify --fast`, checks that a changed input
fails with the first differing line, and checks the text and choice trace
lines. When game data is present, a second CI step tests the sound mixer and
crash log. GitHub Actions runs the build, `make check` and `make test` on
every push and pull request, plus a second job that repeats the synthetic,
window smoke and replay verify tests with memory and undefined-behaviour
checks. The workflow is in `.github/workflows/ci.yml`.

`.github/workflows/windows.yml` cross-compiles the Windows package on Ubuntu
for every push and pull request and checks the package contents. A second job
on `windows-latest` builds with MSYS2 MinGW-w64 and SDL2 2.30.10, then runs
`make test`, `rmvx tests/fixture --check`, the headless client smoke test and
the replay verify tests with the dummy drivers, and the crash and assertion
log tests.
`.github/workflows/release.yml` builds both release packages when a `v*` tag
is pushed, creates the GitHub Release, and writes and checks the SHA-256 table
in its notes.

## Status

Whiteout plays Changed-special from the title screen through maps, messages,
choices, saves, pictures, animations, weather, sound and the special-edition
controls. It reads original `.rvdata` saves and can convert them to `.csave`.
Menus, shops, name input, battle, game over, timer, vehicles and encounters are
not included because the game's data never uses them. Every event command code
that occurs in the game's data is handled.

## Source layout

```
src/rgss/marshal.*    Ruby Marshal reader and JSON writer
src/rgss/inflate.*    zlib/deflate decompressor
src/asset/asset.*     PNG, WAV and OGG decoders; path lookup
src/asset/png_write.* PNG writer for screenshots
src/render/render.*   tilemap, sprites, windowskin, text (SDL2 renderer)
src/rpg/rpg.*         game database and file loading
src/game/game.*       map runtime, events, interpreter
src/game/message_text.* message text wrapping for the translated layout
src/game/translation.* translation JSON reader and runtime translation table
src/platform/         SDL2 window, input, audio, crash log, fixed-step clock,
                      game folder search
src/app/client.cpp    windowed client (build/changed)
src/tools/            rvdata2json, extract_scripts, rmvx, parity
third_party/          stb_vorbis (OGG), stb_truetype (fonts)
```
