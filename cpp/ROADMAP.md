# Whiteout roadmap

Whiteout is a native C++17 recompilation of Changed-special that needs no RPG
Maker runtime, no Ruby and no original `.exe`. This document plans the move
from the current headless tools to the complete game.

The player supplies a copy of the game for the data, graphics and audio. The
program supplies all logic, drawing, sound output, saving, mods and options.

This roadmap records the original plan. Whiteout was later trimmed to the
features Changed-special actually uses: menus, shops, battle, vehicles and
encounters are not included. Current behavior is in [TECHNICAL.md](TECHNICAL.md).

Estimates are rough and assume one experienced developer. Phases can overlap.

## 1. Goals and non-goals

### Goals

- Whiteout on Windows, Linux and Steam Deck (macOS optional).
- Full game: title, map, messages, menus, items, skills, equipment, status,
  shop, save/load, battle, game over and the game's custom systems.
- Read the original `.rvdata` data and the player's `Graphics/` and `Audio/`.
- Read original save files from `Saves/`. Export and import saves.
- Mod support: data patches, asset overrides and scripted hooks.
- Enhancements: any resolution and aspect ratio, frame rate, text options,
  audio mixer, controller support and more.
- Deterministic, testable code with clear module boundaries.

### Non-goals

- Loading `RGSS202E.dll` or any RPG Maker code.
- Running the original Ruby scripts. Whiteout replaces them with C++.
- Changing the player's game folder. All writes go to Whiteout's own folder.
- Emulating Windows APIs used by the old plugins. Their behavior is rebuilt
  natively (fullscreen, screenshot save, speed control).

## 2. Current base

| Area | State |
| --- | --- |
| Ruby Marshal reader | Complete for all 151 data files |
| Data model | Maps, events, actors, classes, skills, items, weapons, armors, states, enemies, troops, animations, common events, system |
| Script extraction | 100 scripts recovered byte-for-byte |
| Event interpreter | All command codes this game uses |
| Map logic | Passability, pages, triggers, movement, transfers, self switches |
| Assets | PNG decode, WAV/OGG decode, path lookup with case folding |
| Sound | SDL2 device, BGM/BGS/ME/SE channels, master volume, game sound commands |
| Tools | `rvdata2json`, `extract_scripts`, `rmvx`, `changed` |
| Still open | Mod support, optional enhancements, MIDI playback (not used by the game) |

The current `rmvx` stays as a test and debug tool after the full client exists.

## 3. Architecture

```
+-------------------------------------------------------------+
| app        scenes, options, save UI, mod menu               |
+-------------------------------------------------------------+
| game       map, events, interpreter, party, battle, systems |
+-------------------------------------------------------------+
| render     tilemap, sprites, windows, text, effects         |
| audio      BGM/BGS/ME/SE mixer, streaming, volume           |
| input      keyboard, mouse, controller, remapping           |
| asset      data loaders, PNG/audio decoders, caches         |
| mod        manifest, patches, Lua hooks, load order         |
| platform   window, GPU, files, clock, clipboard             |
+-------------------------------------------------------------+
```

### Decisions

| Topic | Choice | Reason |
| --- | --- | --- |
| Language | C++17 | Current code, portable, no runtime |
| Window, input, audio device | SDL2 | Stable, many platforms, permissive licence |
| Renderer | SDL_Renderer first, OpenGL/Vulkan later if needed | Simple, fast enough for 2D |
| OGG decode | `stb_vorbis` (single file, public domain) | No large dependency |
| Font | `stb_truetype` + the game's `Unifont.ttf` | Reads the player's font; no font shipping |
| Mod scripts | Lua 5.4, sandboxed | Small, easy to embed, safe API |
| Mod data | JSON with stable IDs | Readable, diffable, no Ruby needed |
| Logical screen | 544 x 416, 60 Hz | Exact RPG Maker VX size and speed |
| Save format | Whiteout text format `SaveN.csave` plus PNG; read original `.rvdata` saves | Small saves and old-save loading |

Keep the current no-dependency core. SDL2 and the three single-file decoders are
the only external code. Build them from source or vendor them in `third_party/`.

### Frame model

- Fixed 60 logic ticks per second. Render as fast as the display allows.
- Optional render interpolation for 120/144 Hz screens.
- The original game's speed control becomes a tick multiplier (see Phase 6).
- Draw calls scale with visible tiles only. Off-screen events update less often.

## 4. Phases

### Phase 0 - Baseline and test harness (1-2 weeks)

**Goal:** Make regressions visible before the rewrite grows.

- Add a `--dump` command: full JSON of maps, events, pages and commands.
- Add a `--trace` format with stable output for scripted replays.
- Record golden traces for 20 maps: positions, switches, variables, messages.
- Add a tiny test runner (`ctest` or a `make test` script).
- Add data checks: every `.rvdata` decodes; every command code is known.
- Add CI build for Linux (and Windows cross-build later).

**Exit:** one command runs all checks. A change that breaks map logic fails it.

**Status:** done. `rmvx <game> --check` is the data check, `make test` runs
the golden traces and `.github/workflows/ci.yml` builds and runs both on Linux.

### Phase 1 - Platform shell (3-4 weeks)

**Goal:** A window with input, timing and sound output.

- SDL2 window, resize, fullscreen, borderless, high-DPI, VSync.
- Integer scaling by default. Logical 544x416 canvas.
- Keyboard map: arrows, Z/Enter, X/Esc, Shift, Ctrl, F5/F6/F12, debug keys.
- Controller support with hot-plug and button prompts.
- Audio device open, four channels (BGM, BGS, ME, SE), master volume.
- Frame timer and fixed-step loop.
- Command line: `--data DIR`, `--assets-dir DIR`, `--save-dir DIR`, `--config FILE`.
- Crash log and assertion handler.

**Exit:** a test scene draws a moving sprite and plays a WAV with correct timing.

**Status:** core done. `build/changed` has an SDL2 window, keyboard and
controller input with hot-plug, integer scaling of the 544x416 canvas, a fixed
60 Hz loop, and an SDL2 audio device with BGM, BGS, ME and SE channels. WAV,
OGG playback works, and the game's sound commands and map autoplay use
the channels. The window shows a debug view,
saves 544x416 PNG screenshots and has a WAV test scene (`--audio-test`). A
crash log with backtraces and an assertion handler are installed at startup.
The game folder comes from `--data`, a remembered path, `$CHANGED_DATA` or a
search next to the program, so the player always uses their own game copy.
Still open in this phase: controller button prompts.

### Phase 2 - Renderer, text and effects (5-7 weeks)

**Goal:** Draw the game world the way VX does.

- Texture cache and loader using the existing asset layer.
- Tilemap: A1-A5 autotiles, B-E tiles, layers, priorities, animation frames.
- Character sprites: 8 directions, patterns, hue, opacity, blend, bush depth.
- Camera: scroll types, locks, map loop edges, shake.
- Windowskin: 9-slice windows, cursor, pause sign.
- Text: `stb_truetype`, Unifont + fallback list, sizes, colors, outlines.
- Message window: typewriter, pause, choices, number input, name input, faces.
- Pictures: show, move, rotate, tint, erase, origin, blend.
- Animation player: 2 sheets, frames, timings, sound timing.
- Weather: rain, storm, snow, screen tone, flash, fade.
- Balloons, timer sprite, battle floor.
- Save a screenshot of the frame for save slots.

**Exit:** map 2 renders correctly at 1x and 4x. A side-by-side capture matches
the original game apart from scaling.

**Status:** in progress. The client draws the VX tilemap (A1-A5 autotiles,
B-E tiles, animated water frames), character sprites from `Characters/` with
direction and pattern, event tiles, the camera, and the windowskin
(`Window.png`). Text uses `stb_truetype` with the game's `Unifont.ttf`, and
messages wait for the player with a typewriter, paging, the pause sign, face
graphics and a choice cursor. Pictures (show, move, rotate, erase, zoom,
opacity, add blend), weather (rain, storm, snow), screen fade, tint, flash and
shake, balloon icons and actor graphic changes are drawn. Rendering is checked
with the game's own `Graphics/` folder: map 1, 4, 9 and 30, the picture in the
map 1 intro and the message face of the map 4 audio log. The number input
window opens inside the message box (Up/Down change a digit, Left/Right move
the cursor, Ok confirms) and writes the variable when the event checks it.
Animation playback (command 212) draws both sheets with the VX frame timing,
cell offsets, zoom, angle, flip, opacity, additive blend and timing sounds, on
the player or an event. Parallax layers draw behind the tiles with the VX
scroll and loop rules. The timer sprite shows the remaining time at the top
right (88x48, white 32 px `MM:SS`). Save-slot screenshots are implemented in
the save system. Name input is not included because this game's data never uses
it.

### Phase 3 - Full map gameplay (5-7 weeks)

**Goal:** All map behavior, including vehicles and encounters.

- Player and event movement: speeds, frequencies, jumps, diagonal moves.
- Move routes: every command code, wait, skippable, repeat, switch control.
- Vehicles: boat, ship, airship, landing, boarding, terrain rules.
- Encounters: steps, regions/areas, troop selection, escape and battle start.
- Event triggers, common events, parallel processes and interpreter timing.
- Screen transitions, transfer with fade, map name display.
- Timers, battle processing command, shop processing command.
- Menu access, save access, encounter and formation commands.
- Debug scene (F9) and variable monitor, if useful.

**Exit:** walk every map, enter every transfer, start a battle from a random
encounter, and finish the game's event script from start to end.

**Status:** in progress. The player and events now use VX character movement:
sub-tile positions, speed from `2^moveSpeed` per frame, walking and stepping
animation, jumps with the VX arc, diagonal moves, self movement types (random,
toward the player, custom page route), and forced move routes that run one
command at a time and wait for steps to finish. The player dashes while VX
button A (Shift) is held: step speed doubles and the walk animation runs one
speed level faster, unless a move route forces movement or the map disables
dashing. Move route commands for
speed, frequency, animation flags, direction fix, through, transparency,
graphic, opacity, blend, switches and SE work. Transfer Player fades out for
30 frames, changes the map, waits 15 frames and fades in for 30 frames. The
camera follows the drawn position, Scroll Map (204) moves the camera with the
VX speed and parallax rules, and the golden traces are updated.
The rest of the VX map gameplay is in. Commands 134/135/136 set the save,
menu and encounter flags, and command 352 opens the Save screen. The custom
Timing 352 also erases pictures 8 and 10. The interpreter waits while the Save
request is pending, as Scene_Map does, and the client opens the Save/Load
screen when the player is standing still.

Whiteout is now trimmed to Changed-special. Vehicles (202/206), encounters,
the timer (124), battle (301), shop (302), name input (303), menu (351),
game over (353) and battle branches (601-603) were removed because this game's
data never uses them. The two `rand()` calls that the original encounter
count makes on map refresh and command 136 are kept, so later random events
get the same numbers as the original. The empty database tables (classes,
skills, items, weapons, armors, states, enemies and troops) are no longer
decoded, and the command-name table lists only the 56 codes this game uses.
Common events are kept because the achievement and helper events run from
them.

### Phase 4 - Menus, items and save/load (5-7 weeks)

**Goal:** Everything outside the map and battle.

- Title screen: new game, continue, exit, title BGM, title graphic.
- Menu, item, skill, equip, status, formation and end scenes.
- Shop: buy, sell, quantities, price rules, party restrictions.
- Save/load: 200 slots in `Saves/`, latest slot rule.
- Original save files: read Ruby Marshal, including the screenshot bitmap.
- Save writer: byte-compatible save files if practical; else a new format plus
  an importer for old saves.
- Save manager: copy, move, delete, overwrite confirmation (the game's `Save+`).
- Game over scene, return to title, restart with latest save.
- Name input screen with the game's character set.

**Status:** in progress, trimmed to Changed-special. Done: the 200-slot Save
and Load screens with the latest-slot rule, PNG thumbnails and party sprites,
the title screen's Resume Adventure, and the client opening the Save screen
for command 352. Saves use Whiteout's own text format (`Saves/SaveN.csave`)
with a `SaveN.png` sidecar; original Ruby Marshal saves (`SaveN.rvdata`) are
read when no `.csave` exists for that slot (`.csave` wins on a conflict),
including the embedded screenshot and the `version_id` map reset check.
`.csave` now stores full runtime state (camera, parallax, player movement,
map events, interpreter branch stack, audio parameters, save count); Save+
Copy/Move/Delete with overwrite confirmation works in the Save/Load screen;
`rmvx --save-dir DIR --convert-saves` converts original saves; three backups
are kept before overwrite. Saves, screenshots, achievements and settings use
temporary files and rename, and a corrupt `.csave` loads its `.bak1` backup.
The player name can be changed in Settings; the
default is Colin. The pause menu, shop, name input, battle stub and game over
screen were removed because this game's data never opens them. Still open:
byte-compatible `.rvdata` save writing.

**Exit:** save in slot 5, quit, restart, load slot 5, and get the same map,
position, switches, variables, party and screenshot. An original save loads too.

### Phase 5 - Battle system (4-6 weeks)

**Goal:** A working VX battle engine, even though this game uses little of it.

- Turn structure, action input, party and troop commands.
- Damage formulas for physical, magic, recovery and drain.
- Hit, evasion, critical, guard, elements, states and state turns.
- Items, skills, MP costs, scope and targeting.
- Enemy actions and rating, troop pages and battle events.
- Animation and damage popups, battle status window, results and drops.
- Escape, defeat, game over, victory ME and rewards.
- Battle test scene (F10) using `@test_troop_id`.

**Exit:** battle test runs against the test troop with correct damage, states,
drops and victory flow.

### Phase 6 - The game's custom features (2-3 weeks)

**Goal:** Replace each Ruby plugin with native code.

| Original plugin | Native replacement |
| --- | --- |
| `Fullscreen++` | Window mode, fullscreen, F5, F6 ratio, saved in config |
| `Screen 屏幕倍放` | Any window size, integer scale, widescreen option |
| `Skip 对话加速` | Hold Ctrl to fast-forward text and events |
| `Timing 屏息凝神` | W slow motion (world 1/4 speed), Ctrl skip x4, tick plan, helper UI common events 10-17 |
| `Save 截图存档` | 200 slots, PNG thumbnail per slot, fast save list |
| `Save+` | Copy, move and delete save files |
| `Load 便捷重开` | Load latest save from the title or the pause menu |
| `Round2 第二周目` | New Game+ flags and INI keys |
| `Steam 正版验证` | Removed (the script is empty; no DRM behavior to port) |

- Read `Game.ini` settings (`EasterEgg`, `SpecialSwitch`, and others).
- Keep the original numeric meanings for variables and switches used by these
  plugins.
- Add a config screen for every option the original stored in `Game.ini`.

**Exit:** every custom feature works with keyboard and controller, and settings
survive a restart.

### Phase 7 - Save compatibility and migration (2-3 weeks)

**Goal:** Players keep progress.

- Finish the Ruby Marshal writer: objects, ivars, strings, arrays, symbols.
- Write original-format saves with the screenshot bitmap (raw RGBA + zlib).
- Import old saves, including version mismatch handling.
- Add a new save format (JSON + PNG thumbnail) as the default.
- Add `--import-saves DIR`, `--export-saves DIR`.
- Back up a save before overwrite. Keep the last 3 backups. (Done for
  `.csave`: `SaveN.csave.bak1` to `.bak3`, with automatic `.bak1` recovery.)
- Autosave to a separate slot, optional.
- Cloud save folder support: point `--save-dir` at a synced folder.

**Exit:** round-trip test: original save to new game and back. All state matches.

### Phase 8 - Mod support (6-8 weeks)

**Goal:** Safe, documented, data-driven mods.

- Start with replacement mods only. A mod is a folder in `Mods/<id>/` with a
  `mod.json` manifest and files that mirror the game folder layout (for
  example `Audio/BGM/1.wav`).
- The loader overlays mod folders on the base game, like the Source engine
  `custom/` folder. A matching path in an enabled mod wins; otherwise the base
  game file is used. The player's game folder is never changed.
- Replacement mods need little validation: check the manifest and the load
  order, and report errors. New files and data patches come after this.
- Mod folder: `mods/<id>/mod.json`, assets and patches.
- Load order from dependencies and `load_after`.
- Override layers: base game, then mods in order.
- Asset overrides: any file under `Graphics/` or `Audio/` replaces the original.
  A library for transfurs and cutscenes is a high-value extra for modders.
- Data patches: add or replace actors, items, skills, enemies, troops, common
  events, maps and event pages by ID. Use JSON with explicit operations.
- Lua hooks with a sandboxed API (see section 6).
- Hot reload for JSON and assets. Lua reload from the mod menu.
- Conflict report: `rvmx mods --check`.
- In-game mod menu: enable, disable, order, error display.
- Pack format: zip with a checksum. `rvmx mod pack` and `rvmx mod verify`.
- Documentation and 3 example mods: a skin, a translation, a Lua mini-game.

**Exit:** the three example mods work, and a broken mod shows an error but does
not stop the game.

### Phase 9 - Enhancements (6-10 weeks, can run in parallel)

**Goal:** Make Whiteout better than the original without changing the story.

All enhancements are optional and off by default. Whiteout stays a 1:1 copy
of the original when they are off. See the backlog in section 7 and the
implemented items and future ideas in [ENHANCEMENTS.md](ENHANCEMENTS.md). Build
in this order:

1. Special controls and the action guide (parity with Changed-special): done
   (CE11-CE17, W wild beat, Ctrl skip, Shift+S grid, Shift+A guide, hold X
title, hold Q load latest).
2. Resolution, aspect ratio, integer scaling and true widescreen.
3. Volume mixer, text speed, skip, backlog, VHS skip effect.
4. Save anywhere, autosave, slot manager.
5. Controller remapping, accessibility options.
6. Localization and translation mods.
7. Photo mode, gallery, jukebox, achievements.

**Exit:** each option appears in the options screen, is saved, and has a test.

### Phase 10 - QA, packaging and release (4-6 weeks)

- Play the full game on Windows and Linux, including Steam Deck.
- Compare 30 key scenes with the original: text, timing, sound, saves.
- Long-run test: 4 hours, no leaks, stable memory.
- Asset matrix: PNG color types, all audio formats, missing files, bad files.
- Package: portable zip, installer, Steam build. No game assets inside.
- First-run check: if assets are missing, show a clear folder picker.
- Write a player guide and a modding guide.
- Version the data format. Show a warning on unknown game versions.

**Exit:** release candidate passes the checklist in section 10.

## 5. Milestones

| Milestone | Content | Target |
| --- | --- | --- |
| M0 | Tests, traces, CI | week 2 |
| M1 | Window, input, audio, scaling | week 6 |
| M2 | Map renders, text works | week 13 |
| M3 | Whole game playable on the map | week 20 |
| M4 | Menus and save/load | week 27 |
| M5 | Battle complete | week 33 |
| M6 | Custom plugins native | week 36 |
| M7 | Save compatibility | week 39 |
| M8 | Mod system | week 47 |
| M9 | Enhancements | week 55 |
| M10 | Release candidate | week 60 |

Rough total: 12-15 months for one developer, 6-8 months for two.

## 6. Mod support design

### Manifest

```json
{
  "id": "example.skin",
  "name": "Blue UI",
  "version": "1.0.0",
  "game_version": ">=1.0",
  "load_after": ["example.base"],
  "permissions": ["assets", "data"],
  "entry": "main.lua"
}
```

### Override rules

1. Base game data loads first.
2. Mods load in resolved order.
3. `assets/` replaces files by path.
4. `data/` patches apply by stable ID, with `add`, `replace`, `remove`.
5. A patch that targets a missing ID fails with a clear message.
6. The game keeps a log of every override and conflict.

### Lua API (sandboxed)

Read-only by default. Permissions unlock more.

- Game state: `game.map_id`, `game.player`, `game.switches`, `game.variables`.
- Party: actors, items, gold, equipment.
- Events: `on_map_enter`, `on_event_start`, `on_command(code, params)`,
  `on_message(text)`, `on_choice(options)`, `on_save`, `on_load`.
- World: move event, set self switch, transfer, play BGM/SE.
- UI: draw HUD text or a bar, add a menu command, add an options page.
- Utilities: timers, random with seed, JSON, logging.
- No direct file, network or OS access without a permission.

### Tools

- `rvmx mod init <id>` creates a manifest and folders.
- `rvmx mod check` validates JSON, IDs, assets and Lua syntax.
- `rvmx mod pack` and `rvmx mod verify`.
- In-game console for errors and reload.

## 7. Enhancement backlog

| Idea | Value | Effort | Phase |
| --- | --- | --- | --- |
| Any window size, integer scale, borderless fullscreen | High | M | 1 |
| 16:9 and 21:9 with extra map visible | High | L | 9 |
| 60/120/144 Hz with smooth movement | High | M | 1-2 |
| Volume sliders per channel, mute on focus loss | High | S | 1 |
| Text speed, instant text, auto-advance, skip read text | High | S | 2 |
| Message backlog with scroll and export | High | M | 2 |
| Save anywhere, autosave, 200 slots, thumbnails | High | M | 4 |
| Save backup and cloud folder | Medium | S | 7 |
| Save screen party sprite toggle in Settings | Low | S | 4 |
| High-resolution save thumbnails (original saves are 326x249 RGSS bitmaps) | Low | S | 4 |
| Save file converter for `.rvdata` to `.csave` (done: `rmvx --convert-saves`) | Medium | S | 7 |
| Controller support and remapping | High | M | 1 |
| Keyboard remapping (VX buttons and arrows, defaults match VX; done in F1 -> Controls) | High | S | 1 |
| Mouse UI | Medium | S | 9 |
| UI scale for small and large screens | High | M | 2 |
| Font choice, size and outline | Medium | S | 2 |
| Accessibility: no flash, no shake, high contrast | Medium | M | 9 |
| Dimmed dialogue background (optional; original grey lines are harsh) | Medium | S | 9 |
| Dialogue font (TrueType/OpenType, dyslexia-friendly) and box replacement | High | M | 9 |
| Colourblindness filters (in-game option, hand-tuned) | Medium | M | 9 |
| Pillarbox borders: fixed choice or dynamic per location (Undertale console ports idea) | Medium | S | 9 |
| Language packs: JSON text tables that replace in-game text | High | M | 8 |
| Photo mode: hide UI, free camera, PNG capture | Medium | M | 9 |
| Gallery: pictures, animations, music jukebox | Medium | M | 9 |
| Achievements (Steam) and stats (native unlock tracking done; overlay/pop-ups optional) | Medium | M | 10 |
| New Game+, chapter select | Medium | M | 6 |
| Debug room with feature test stations (name change, switches, saves, effects, audio) | High | M | 6 |
| Speedrun timer and split file | Low | S | 9 |
| Randomizer mod (items, enemies, events) | Medium | L | mod |
| Difficulty mod hooks (damage, HP, EXP) | Medium | S | mod |
| HUD mods (clock, steps, location) | Low | S | mod |
| Texture pack support (higher resolution art) | Medium | M | 9 |
| Audio pack support (remastered music) | Medium | S | 8 |
| Seamless music loop points (original RGSS2 loops the whole file, no loop points) | Low | S | 9 |
| Special controls: wild beat (W), square grid (Shift+S), action guide (Shift+A), return to title (hold X), load latest (hold Q) (done) | High | M | 9 |
| Special-control extras: quick restart, achievement overlay/pop-ups (original switches 306-311, 322; unlock IDs now saved in `Saves/achievements.txt`) | Medium | S | 9 |
| True widescreen with pillar fade for the 3D-rotating cutscene | Medium | M | 9 |
| VHS fast-forward effect while Ctrl skips | Low | S | 9 |
| 3D mode (maybe never; camera view undecided) | Low | XL | 9 |
| Launcher for game folders, settings and mods | Medium | L | after release |
| Port to Wii U, Wii, 3DS, PSP, Switch, Dreamcast, libretro | Medium | XL | later |

S = days, M = 1-3 weeks, L = 3-6 weeks, XL = months.

### Aspect ratio details

- Keep 544x416 as the logical view. Scale by an integer when possible.
- Widescreen mode shows more map tiles instead of stretching pixels.
- UI anchors to the safe area. The message window stays centered and readable.
- Letterbox with a configurable color when the aspect does not fit.
- F5 toggles fullscreen. F6 cycles scale modes, like the original plugin.

## 8. Testing

- **Data:** every `.rvdata` decodes; every command code is known; counts match.
- **Traces:** replay scripts and diff state against golden traces.
- **Replay verify:** `changed --replay FILE --verify` checks a replay against
  the recording's trace and end step/frame counts and prints the first
  difference (done).
- **Sweep:** `rmvx <game> --sweep` runs every event page and common event in a
  clean state and reports unknown codes, missing assets, stuck loops and
  command codes that never ran (done).
- **Rendering:** screenshot compare at 1x with a small tolerance.
- **Saves:** round-trip original and new formats; corrupt-file tests.
- **Assets:** generated PNG for each color type; WAV/OGG/MP3/MIDI; missing and
  bad files must not crash.
- **Mods:** load order, conflicts, bad JSON, bad Lua, hot reload.
- **Performance:** 60 fps on a 2015 laptop at 1080p, 4K window, map with 300
  events; memory under 1 GB; load under 2 seconds.
- **Long run:** 4-hour soak test with no leak or timer drift.
- **Platforms:** Windows 10/11, Linux, Steam Deck, macOS if a maintainer
  exists.

## 9. Risks

| Risk | Impact | Mitigation |
| --- | --- | --- |
| Original save format is hard to write | Players lose progress | New format first, importer second; test with real saves |
| Ruby timing is subtle | Events run too fast or slow | Record traces from the original; fixed 60 Hz; timing tests |
| Custom plugins are undocumented | Missing behavior | Rebuild one plugin at a time; test with saves and maps |
| Font licensing | Cannot ship Unifont | Read the font from the player's copy; fallback to system fonts |
| Asset folder differs per copy | Missing art | Case-insensitive lookup; folder picker on first run |
| Widescreen changes event visibility | Events trigger off screen | Use a safe-area rule for triggers; default to 4:3 |
| Mods break saves | Data loss | Version saves; validate mod set; backup before load |
| Battle data is minimal | Battle looks untested | Use battle test and synthetic troops for coverage |

## 10. Definition of done

- The full game runs from title to credits without RPG Maker or Ruby.
- All maps, events, messages, menus and battles work.
- A player's own `Graphics/` and `Audio/` are used. No art or sound is shipped.
- Original saves load, and new saves export cleanly.
- Every custom plugin behavior is native and configurable.
- Mods load safely, in order, with clear errors and a mod menu.
- Resolution, aspect ratio, frame rate, text and audio options work.
- Windows, Linux and Steam Deck builds pass the test suite.
- Player guide, modding guide and example mods are included.
- Every enhancement is optional and off by default; with all of them off, the
  game matches the original.

## 11. Long-term porting targets

Not part of release. Notes and memory limits are in
[ENHANCEMENTS.md](ENHANCEMENTS.md).

- Wii U first (vWii covers Wii); PSP and 3DS need small textures and audio.
- Switch needs user testing. Dreamcast and libretro are possible later.
