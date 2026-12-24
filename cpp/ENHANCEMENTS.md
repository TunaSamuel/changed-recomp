# Whiteout enhancements

Whiteout is a native C++17 port of Changed-special. By default it stays a 1:1
copy of the original game. The implemented items below are on by default. The
future ideas are optional, off by default, and must not change the original
behavior when they are off.

See [MAKING_OF.md](MAKING_OF.md) for notes on how the original game uses RPG
Maker VX.

## Implemented in Whiteout

### Special-edition controls

Whiteout includes the controls from the Special build of Changed-special. They
use the original common events and Timing script and turn on after the intro
save prompt (switch 313):

- **Wild beat (hold W):** the world runs at 1/4 speed while the player keeps
  normal speed.
- **Square grid (Shift+S):** toggles a grid that follows the player.
- **Action guide (Shift+A):** opens and closes the guide book; Left/Right turn
  pages. F1 -> Action guide sets the movement rule: `Lock movement` (default),
  `Shift turns pages` or `Original`.
- **Return to title (hold X):** returns to the title screen.
- **Load latest save (hold Q):** loads the latest save, or opens the title
  screen when there is no save.

These controls are not optional extras; they close a gap with the original
special build. They use the extra VX buttons (X/Y/Z/L/R, default A/S/D/Q/W),
which keeps WASD and Q free for them.

### Action guide movement lock

The guide's Left/Right page keys are also the movement keys in the original
special build. F1 -> Action guide offers three modes:

- **Lock movement** (default): the player cannot walk or dash while the guide
  is open; Left/Right only turn pages.
- **Shift turns pages:** with Shift held, movement is locked and Left/Right
  turn pages. With Shift up, the player moves normally and Left/Right do not
  turn pages.
- **Original:** the special build's behavior, where walking sideways also turns
  the page.

### Reduce Screen Flickering

F1 -> Reduce Screen Flickering is the original VX player's option of the same
name, on by default (also `reduce_flicker` in `config.ini`). With it on,
Whiteout waits for the display refresh (VSync) before it shows a frame. This
reduces tearing and the flicker of fast screen changes; on a slow machine the
screen can update less smoothly. With it off, frames show at once without
that wait. Textures are loaded again when the switch needs a new renderer.

### Automatic fullscreen on small displays and in Game Mode

On a start with no saved or command-line window mode or size, Whiteout fills
the display with the game when the default 2x window (1088x832) does not fit,
and in Steam's Game Mode (a Steam Deck in Gaming Mode, or Big Picture) at any
display size. This covers a Steam Deck (1280x800, or the Game Resolution
chosen in Steam's Properties, for example 1920x1080) and 1366x768 laptops.
Fullscreen uses the display's current size, so Steam's Game Resolution is
followed without a setting in the port. F5/F11 switches to the window
underneath: 544x416 when the display cannot hold 2x, else 2x. F1 -> Window
size or `--scale` and `--fullscreen` choose another mode.

This is a deliberate difference from the original VX player, which always
opens a 544x416 window. It replaces a cropped window on 1366x768 screens and
a rescaled, blurry picture in Steam Deck Game Mode. The automatic choice is
not written to the settings file, so it follows the display on each start.

### Debug menu

F1 -> Debug menu is a testing aid with two commands: teleport to any map (a
walkable tile near the map centre) and play any event of a map directly. The
event list shows the first dialogue line of the page that runs: the first page
with dialogue text, else the first page with commands. This skips to transfur
scenes and regular cutscenes and replaces the separate debug room idea for
day-to-day testing. It also opens from the title and save screens.

DEBUG IS FOR TESTING ONLY AND MAY RESULT IN EXPOSURE TO DANGEROUS LEVELS OF FUN.

(More debug functions coming eventually, as they are required.)

### Player name in saves

F1 -> Player name is kept in `config.ini` and in each `.csave` (format 3).
Loading a slot restores the name the save was made with. The name is applied at
run time in dialogue (`Colin`, `柯林` and `\N[1]`); the game copy is never
modified. Game.ini writes from `IniUtil.write` go to `game_settings.ini` next
to `config.ini`, with the original `Game.ini` as read-only defaults.

### Translations

Whiteout can show a translation of the game text without changing the game
copy. `rmvx <game-dir> --translation-json FILE` lists all event and title text
stored in the game data, in game order (title labels, then maps by ID, then
common events), and writes a JSON file with a `source` and an empty
`translation` field for each string. Run it again after a game update:
finished translations stay, new text is marked `[new ...]` on the console and
appended to the JSON, and text the game no longer uses stays in the file with
`"obsolete": true`. The game copy is never changed.

#### Short tutorial: make a translation JSON

1. Run the generator from a terminal. This example writes
   `Translations/german.json` in your game folder (the folder is created if
   needed, or use any other path):

   ```
   rmvx /path/to/game --translation-json /path/to/game/Translations/german.json
   ```

2. Open the JSON file in a text editor. Each row in `"strings"` has a `where`
   place, the original `source` text and an empty `translation`. Put your
   translated text in `"translation"`. Do not change `"source"` or `"where"`.
   Leave `"translation"` empty to show the original text for that row.
   Generated rows use the game's raw text, with message codes and centring
   spaces. A row you add by hand can use the visible text without message
   codes or centring spaces: if the exact `source` is not in the file,
   Whiteout ignores message codes and extra spaces. Keep codes such as
   `\V[5]` and `\N[1]` in `source` when the line shows a value, because the
   visible text has the value instead.
   Keep message codes such as `\N[1]`, `\V[5]` and `\C[1]` in the translation
   when they appear in `source`. Use `\n` inside the JSON string for an
   explicit line break. Each row is one line of the message box. Your
   translation can be longer or shorter than the source text: when a
   translation JSON is active (at least one row has a translation), every
   line wraps to the window width and the rest continues on the next page
   after four lines, so you do not need to add line breaks for width. Title
   and choice labels stay on one row; a long label uses the smaller menu
   font and is cut with `..` if it still does not fit, so keep choice
   labels short.

   ```json
   {
     "where": "title: new game",
     "source": "New Game",
     "translation": "Neues Spiel"
   }
   ```

3. Add this section to `Game.ini` in your game folder (or to
   `game_settings.ini` next to `config.ini`, which wins over `Game.ini`):

   ```ini
   [Whiteout]
   Language=german
   ```

   A name without folders finds `german.json` in the game folder, the data
   folder, the settings folder (where `config.ini` is) or a `Translations`
   folder inside one of them. A value with folders or a full path, such as
   `Language=Translations/german.json` or an absolute path, is used as given
   from the game folder. `Language=off`, `none`, `original` or no option
   shows the original text. `Language=...` in the existing `[Game]` section
   also works.

4. Start Whiteout. Whiteout prints the translation file it loaded. A missing
   or broken file prints a warning and the game keeps the original text.

After a game update, run the same `--translation-json` command on the same
file. Existing rows and translations stay, new strings show with `[new ...]`
and are appended at the end, and removed strings get `"obsolete": true`.
Rows written with the visible text are moved to the game's exact `source`
text and keep their translation.
Obsolete rows and empty translations are skipped when the game runs.

### Dialogue wrapping and paging

When a translation JSON is active (at least one row has a translation),
every Show Text line in a message uses the wrapped layout, also a line whose
text has no translation row. Without a translation JSON the original
dialogue layout stays unchanged: each Show Text line keeps its one row in
the message window.

With an active translation, lines wrap inside the message window instead of
running past its edge. Latin words move to the next line at a space when
possible, CJK text breaks between characters, and an explicit newline in a
translation starts a new line. Lines that the game pads with leading spaces
to centre stay centred after translation. Four lines fit on a page. When the
page is complete, the small down arrow at the bottom of the window (the VX
pause sign) appears: press the action button to scroll to the next page while
more lines remain, or to close the window on the last page. A long Show Text
followed by Input Number or Show Choices shows its later pages first; a full
last page gives the number window its own page. Title labels and choice
labels stay on one row: a long label uses the smaller menu font and is cut
with `..` when it still does not fit.

### Keyboard controls

Whiteout uses the original VX button layout by default. F1 -> Controls lets
the player rebind the arrows and the eight VX buttons (A, B, C, X, Y, Z, L, R).
Bindings are saved in the settings file. This matches the original VX player
and is needed before the special-edition controls.

### Native achievement tracking

The achievement events (common events 1-7) fire on switches 306-311 and 322.
Whiteout records unlocked IDs (`1/0` to `1/6`) in `Saves/achievements.txt`,
and they stay across new games and loads. On-screen pop-ups and an overlay are
not implemented yet; they are listed below.

### Playtest recorder, replay and bug reports

`--record FILE` saves gameplay input by step, the random seed, save slots,
state snapshots and the event command trace as JSON lines. `--replay FILE`
plays the recording back without live input. `--replay FILE --verify` checks
the replay against the recording: every trace line (map, command, text,
choice, script, state and scene) and the end step and frame counts must
match. It prints the first difference and exits with status 1 on a mismatch.
Press F8 during play to write a small text bug report (`report-N.txt`) with
recent input, current game state, the active event interpreter and any image
or sound load warnings.

### Map sweep

`rmvx <game-dir> --sweep` runs every non-empty event page of every map and
every common event in a clean state, with prompts auto-answered. It reports
unknown command codes, missing assets, stuck loops (command limit hits) and
command codes used by the game data that never executed, and exits with
status 1 on failure. `make sweep` runs it on your game copy; `--map N`
limits it to one map and `--sweep-frames N` sets the 120-frame limit per page.

## Performance enhancements

Performance work has two groups. The safe group matches VX's own behaviour and
is on in every build. The optional group changes timing, memory use, sound
output or event order, so it stays off by default and lives behind toggles.

### Safe default fixes

These keep the original event order, random numbers, messages and timing, so
the golden traces stay the same.

- **Map data is released on map change.** VX's `Game_Map#setup` replaces
  `@map` and lets Ruby free the old map. Whiteout now frees cached maps other
  than the current one. A running event interpreter copies its command list
  before a transfer leaves the old map.
- **Event command lists are shared.** Starting an event or a common event uses
  the page or common-event list directly instead of copying it. Restored
  original-save lists and lists crossing a transfer keep their own copy.
- **Event lookup uses a tile index.** `eventAt`, `characterPassable` and
  `eventById` use tile buckets and an event-ID map. Results and event order
  stay the same. Movement, jump, diagonal routes and Set Event Location keep
  the index in step.
- **The title screen caches the save count.** `countSaves` no longer checks all
  200 slots every frame. Saving, copying, moving, deleting and converting a
  save clear the cache, and a folder change is noticed too.
- **Text measuring is cached and single-pass.** Glyph advances are cached per
  font scale, and a menu line that is too long is cut in one pass instead of
  re-measuring the whole line for each removed character.
- **The mixer shares decoded audio.** Starting a sound shares the decoded
  clip with the loader instead of copying every sample, and the old clip is
  freed after the audio lock is released.
- **Forgotten assets can load again.** A cached image or sound lookup no
  longer leaves an empty error entry behind, so an asset the renderer or
  mixer released can be decoded again later.

Safe fixes still open for later:

- Store event command parameters in a compact form instead of low-level
  `shared_ptr` value trees. This lowers swap and load-time memory further.
- Cache folder listings for case-insensitive asset lookup.
- Table-driven PNG inflate and unfiltering, if texture load hitches remain.

### Toggleable performance enhancements

These change something measurable or visible: update rate, memory profile,
audio output or event order. They never take precedence over the original
behaviour. With every toggle off, Whiteout must match the original game.

Toggle rules:

- One top-level setting `enhancements` in `config.ini`, a `--enhancements`
  command-line option, and an F1 -> Enhancements page. The main value is a
  profile name such as `off` (the default) or `speed`; each item also has its
  own key.
- Every item is off unless the player turns it on, except that a homebrew
  build may pick a tested profile at build time when F1 is not available.
- Each item is tested with the toggle off and on. Off must pass the golden
  traces and keep the original timing.
- A toggle must not change save files or asset formats. It may change only
  the speed or resource use named by the item.

Initial items:

- **Event update throttling:** update off-screen events less often, and
  possibly parallel events at a lower rate. Helps heavy maps, but changes
  event timing and random order.
- **Frame skip and lower render rate:** present fewer frames or use a lower
  internal resolution on weak hardware. Changes visible smoothness.
- **Streaming music:** stream BGM and BGS instead of decoding the whole track
  at once. Saves memory and start time, but loop timing may differ.
- **Linear audio resampling:** smooth pitch changes instead of nearest-sample
  steps. Changes the sound output slightly.
- **Fixed event order:** use a simple stable event order instead of the Ruby
  1.8 hash-order copy. Can change random outcomes.
- **Homebrew profile:** a build-time group of tested items for low-memory
  homebrew targets.

## Concepts and unimplemented ideas

### Modding suite

- Players do not edit their own game copy. They put mods in a `Mods/` folder.
- Each mod is a folder with a `.json` manifest and files that mirror the game
  folder layout. To replace `Audio/BGM/1.wav`, the mod has
  `Audio/BGM/1.wav`.
- The loader overlays mod folders on the base game, like the Source engine
  `custom/` folder. If an enabled mod has a file at a path, the game uses the
  mod file. Otherwise it uses the base game file. The base game folder is never
  changed, so removing a mod is safe.
- Load order decides which mod wins when two mods have the same path.
- Initial versions of the mod loader will only support replacement mods. New
  files, data patches and new code may come later.
- Replacement mods need little validation. Check the manifest JSON and the load
  order, then report errors in the mod menu.
- A library for transfurs and cutscenes would help modders the most.
- Use cases: higher-quality sound effects, music remixes, custom sprites and
  new features, all without editing the original files.
- Replacing the black goo zone theme with a WAV is a useful test case. The
  WAV decoder downmixes to 44.1 kHz stereo 16-bit and loops the whole file
  without loop points, as in the original RGSS2 player. Seamless loop points
  are a separate idea below.

### Visual and display ideas

- **True widescreen.** Whiteout currently pillarboxes the game to 544x416. True widescreen would show more of the game. One cutscene uses a full-screen frame-by-frame "camera rotation" built for the old aspect ratio. Fade the pillars in before that cutscene, and fade them out after it.
- **Dimmed dialogue background.** The message box background graphic (grey lines behind white pixel text) is harsh to read. Optional dimming or softening of that background would help, while off by default because the original look is intended.
- **Font and dialogue box replacement.** Optional TrueType/OpenType dialogue fonts (smaller, clearer, dyslexia-friendly choices) and a replacement dialogue box skin, for readability and accessibility beyond the pixelated RPG Maker look.
- **Colourblindness filters.** In-game option with manually tuned filters. An accessibility feature; off by default.
- **Pillarbox borders.** When true widescreen is off, the bars beside the 4:3 picture can show a chosen border, or a "dynamic" border that changes with the location (the idea comes from Undertale's console ports). The current pure black bars stay the default.
- **High-resolution save thumbnails.** Original saves hold a 326x249 RGSS bitmap. Whiteout's own saves could render a larger thumbnail (544x416 or window size) without changing how original saves are read.
- **Additional graphical effects.** Optional effects beyond the original look: a VHS fast-forward effect while Ctrl skips, tuneable bloom and reflections in puddles. More effects can be added later.
- **Parallax maps.** Whiteout could support creating and using parallax maps, both full maps and overlays, for better lighting.
- **Achievements overlay.** The original achievement switches (306-311 and 322) already fire from common events 1-7, and Whiteout keeps unlocked IDs in `Saves/achievements.txt`. An optional native overlay could show pop-ups from those switches; off by default so the original look stays unchanged.
- **3D mode.** An ambitious idea taken from the Pokemon Game Boy recomp (gen1recomp). Floor tiles become the floor, wall tiles (i.e. collision tiles, with manual overrides) become walls, and actors, latex beasts and items stand upright Doom-style. Map support would likely be manual, not automatic. The camera view is not decided: isometric, first-person or over-the-shoulder. Probably will not be built.
- **Map View.** Connect each map together by their transfer points, almost like a top-down roguelike or Mega Man, with the active map being lit fully and the rest half-bright.

### Launcher

- A tool to point Whiteout at a game folder, change settings, and install or remove mods without restarting the game.
- Could also start RPG Maker fangames and the original Changed (the 2018 release) in the same engine.
- Not needed until Whiteout is feature-complete. Many players will still prefer the drop-in method, particularly Steam users.

### Other platforms

Long-term goal: homebrew consoles. As a matter of fact, this is why C++ was selected in the first place. PC and mobile stay the focus.

Memory limits:

| System | RAM | Video memory |
| --- | --- | --- |
| Old 3DS | 128 MB FCRAM | 6 MB VRAM |
| New 3DS | 256 MB FCRAM | 10 MB VRAM |
| PSP-1000 | 32 MB | 2 MB VRAM, 4 MB DRAM total |
| PSP-2000/3000/Go/Street | 64 MB | 2 MB VRAM, 4 MB DRAM total |
| Wii | 88 MB: 24 MB MEM1, 64 MB MEM2 | 3 MB eDRAM |
| Wii U | 2 GB DDR3 (1 GB for games) | 32 MB eDRAM |

- Wii U is the easiest strong candidate thanks to the memory available.
- The main problems are graphics memory and audio memory. Low resolutions and the game's flat art help with texture size.
- Switch needs user testing.
- Other candidates: Dreamcast, libretro.

### Debug room

The F1 debug menu already covers teleporting and skipping to events. A fuller
debug room would use any tiles (no need to match the game's maps) and include
stations to test as many features as possible: name changing, switches,
variables, self switches, transfers, transfurs, pictures, screen effects,
message/choice/number input, save/load, audio, animations and the special
controls. It would speed up testing, but not replace real play testing on the
game's maps.

### Optimisation "hacks"

This ties into the homebrew ports. The primary focus of this port is to replicate the behaviour of the original game as best as possible. However, optional "hacky" tricks may be implemented to help with users on extremely weak hardware, or on the aformentioned homebrew ports. For example, map-specific texture caches, useful for maps with heavy use of animated sprites.

These belong in the toggleable group in [Performance enhancements](#performance-enhancements) above. Safe fixes that match VX's own behaviour are always on.
