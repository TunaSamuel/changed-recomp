# Whiteout

[![CI (Linux)](https://img.shields.io/github/actions/workflow/status/TunaSamuel/changed-recomp/ci.yml?branch=main&style=for-the-badge&label=ci%20%28linux%29)](https://github.com/TunaSamuel/changed-recomp/actions/workflows/ci.yml)
[![CI (Windows)](https://img.shields.io/github/actions/workflow/status/TunaSamuel/changed-recomp/windows.yml?branch=main&style=for-the-badge&label=ci%20%28windows%29)](https://github.com/TunaSamuel/changed-recomp/actions/workflows/windows.yml)
[![Latest release](https://img.shields.io/github/v/release/TunaSamuel/changed-recomp?style=for-the-badge&label=latest%20release)](https://github.com/TunaSamuel/changed-recomp/releases/latest)
[![Windows downloads](https://img.shields.io/github/downloads/TunaSamuel/changed-recomp/changed-native-windows-x64.zip?style=for-the-badge&logo=github&label=windows%20downloads&displayAssetName=false)](https://github.com/TunaSamuel/changed-recomp/releases)
[![Linux downloads](https://img.shields.io/github/downloads/TunaSamuel/changed-recomp/changed-native-linux-x64.zip?style=for-the-badge&logo=github&label=linux%20downloads&displayAssetName=false)](https://github.com/TunaSamuel/changed-recomp/releases)
[![Stars](https://img.shields.io/github/stars/TunaSamuel/changed-recomp?style=for-the-badge&logo=github&label=stars)](https://github.com/TunaSamuel/changed-recomp/stargazers)

[![Windows x64](https://img.shields.io/badge/Windows%20x64-supported-0078D6?style=for-the-badge&logo=windows&logoColor=white)](#download-and-play)
[![Linux x64](https://img.shields.io/badge/Linux%20x64-supported-FCC624?style=for-the-badge&logo=linux&logoColor=black)](#download-and-play)
![AI-generated](https://img.shields.io/badge/AI--generated-vibe%20coded-8A2BE2?style=for-the-badge)

> [!IMPORTANT]
> **AI declaration.** Whiteout is an AI-generated project. Its code, docs and
> tests were written by **Buffy**, the AI coding agent behind Freebuff, with
> direction and testing from the repository owner. The owner is a vibecoder
> and has no experience with C++ or Ruby. Please keep that in mind when you
> read, use or contribute to it.

> [!WARNING]
> **You must own a legitimate copy of the game.** Whiteout contains no game
> data, graphics, audio or fonts. It cannot run without a full copy of
> *Changed-special*. Do not download game files from this repository or from
> other users.

Whiteout is a native C++17 port of the RPG Maker VX game *Changed-special*.
It runs the game on Windows, Linux and Steam Deck, without RPG Maker, Ruby
or the original `Game.exe`. It reads the game files you already own and uses
them to draw the maps, play the sound and run the events.

## Download and play

You need a full, legitimate copy of *Changed-special* first. Download the
latest packages from the [Releases page](https://github.com/TunaSamuel/changed-recomp/releases).
Each release has both zip files below and a `SHA256SUMS.txt` checksum file.

1. **Windows x64:** download `changed-native-windows-x64.zip`. Extract it,
   copy `changed.exe` and `SDL2.dll` into your game folder, and run
   `changed.exe`. You can also keep the files in another folder and run
   `changed.exe --data "C:\path\to\your\game"`.
2. **Linux x64:** download `changed-native-linux-x64.zip`. Extract it, then
   run:

   ```sh
   chmod +x changed rmvx parity
   ./changed --data "/path/to/your/game"
   ```

   It needs 64-bit x86 Linux with glibc 2.28 or newer. That includes SteamOS
   on Steam Deck. SDL2 is built in.
3. **Steam Deck:** use the Linux package. Add `changed` as a non-Steam game
   and run it natively; do not use Proton. The README inside the zip has the
   short launch options.

Saves go to `Saves/` next to the game data by default. On Linux, settings and
the crash log live in `~/.config/changed/`. On Windows, they live in
`%APPDATA%\ChangedNative\`.

## What works

- The title screen, every map, events, dialogue, choices, pictures,
  animations and effects.
- Saving and loading, including the original `.rvdata` saves and Whiteout's
  own `.csave` saves with backups.
- Music, background sound, sound effects and voices through four sound
  channels.
- Keyboard and controller input. Keyboard bindings can be changed in F1.
- The special-edition controls: wild beat (slow motion), the grid, the action
  guide and quick load.
- Test tools: playtest recording and replay, the debug menu and the F8 bug
  report.

Battle, shops, name input, game over, timer, vehicles, encounters and other
RPG Maker menus are not included, because *Changed-special* never uses them.

## Requirements

- **Windows:** 64-bit Windows 10 or 11.
- **Linux:** 64-bit x86 Linux with glibc 2.28 or newer, X11 or Wayland, and
  PulseAudio/PipeWire or ALSA. The package includes SDL2.
- **Game:** a full, legitimate copy of *Changed-special*. Whiteout reads
  `System.rvdata`, `Unifont.ttf`, `Graphics/` and `Audio/` from your copy.
- **Optional:** a controller. Keyboard and controller both work, and every
  action can be reached without a mouse.

## Controls

| Input | Action |
| --- | --- |
| Arrows | Move |
| Z, Enter or Space | Action / advance text |
| X or Esc | Cancel |
| Shift | Dash |
| Hold Ctrl | Skip messages and cutscene waits |
| Hold W | Wild beat: slow the world to 1/4 speed while the player keeps normal speed |
| Shift + S | Toggle the square grid |
| Shift + A | Open or close the action guide; Left/Right turn pages |
| Hold X | Return to the title screen |
| Hold Q | Load the latest save |
| F1 | Settings: fullscreen, window size, controls, guide, player name, debug menu |
| F3 | Debug overlay |
| F8 | Write a bug report (`report-N.txt`) |
| F5 or F11 | Fullscreen |
| F12 | Screenshot (`screenshot-N.png`) |

Controllers use the D-pad or left stick to move. A, B, X and Y are action,
cancel, skip and dash. Start opens settings and Back takes a screenshot.
LB/RB work as the extra buttons (with Y for the guide and grid), and LT/RT
load the latest save and start wild beat.

The special controls unlock after the opening save prompt. Keyboard bindings
can be changed in F1 → Controls, and F1 → Controller map shows the controller
layout. The full input table and the other settings are in
[the technical reference](cpp/TECHNICAL.md#controls-and-options).

## Translations

Whiteout can load a translation JSON file instead of showing the original
game text. Run `rmvx <game-folder> --translation-json <file>` to make a JSON
with every text line. Fill in the `translation` fields, then add this to your
game's `Game.ini` (or to `game_settings.ini` next to `config.ini`):

```ini
[Whiteout]
Language=german
```

`german` finds `Translations/german.json` in your game folder. `Language=off`
keeps the original text. A missing or broken file prints a warning and the
game shows the original text. Rows from the generator use the game's raw
text. A row you write by hand can use the visible text without message codes
or centring spaces: if no exact row matches, Whiteout ignores message codes
and extra spaces. Keep codes such as `\V[5]` and `\N[1]` in rows that use
them, because they show values. When a translation JSON is active (at least
one row has a translation), message lines wrap inside the window and
continue on the next page after four lines; the down arrow shows the page
has finished and the action button scrolls to more text. Without a
translation the original dialogue layout stays. Title and choice labels stay
on one row and shrink or get `..` if they are too long. The short tutorial
is in
[the enhancements guide](cpp/ENHANCEMENTS.md#short-tutorial-make-a-translation-json).

## Known differences from the original

- On small displays and in Steam's Game Mode, Whiteout starts fullscreen by
  default. The original always opens a 544x416 window. F1 changes this.
- Whiteout uses its own save format with backups. It still reads original
  saves and can convert them.
- It implements only the RPG Maker VX features that *Changed-special* uses.
  In theory Whiteout could support other fangames made in RPG Maker VX as
  well, but they are not tested. They only work if they do not rely on
  features Whiteout leaves out (such as battles or custom scripts), and
  official support may arrive later.

The [technical reference](cpp/TECHNICAL.md) has the full list of differences.

## Reporting bugs

- Press **F8** in game. Whiteout writes `report-N.txt` in the current folder
  and prints its path. Attach it to your issue.
- Run `changed --diagnose` and include the output.
- Check whether the same bug happens in the original game. The issue form
  asks for this.
- Add a screenshot (F12) or a recording for visual or replayable bugs; see
  [the technical reference](cpp/TECHNICAL.md) for how.
- Do **not** upload game files, original graphics, audio or other copyrighted
  material. Remove personal paths from logs if you need to.

Open an issue with the [issue form](https://github.com/TunaSamuel/changed-recomp/issues/new/choose).
Crash logs are written to `~/.config/changed/crash.log` on Linux and
`%APPDATA%\ChangedNative\crash.log` on Windows.

## Contributing

Contributions are welcome, from people and from LLMs. The project was built
with AI, so AI-generated code is accepted, but please test every change on
your own copy of the game before you send it. Read
[CONTRIBUTING.md](CONTRIBUTING.md) first.

## Documentation

- [Technical reference](cpp/TECHNICAL.md) - builds, options, saves, tools,
  parity checks and tests.
- [Developer quick start](cpp/README.md) - a short build guide and doc map.
- [Tests](cpp/tests/README.md) - what the test suites cover and how to run
  them.
- [Enhancements and ideas](cpp/ENHANCEMENTS.md) - what Whiteout adds and what
  may come next.
- [Making of](cpp/MAKING_OF.md) - how *Changed-special* pushes RPG Maker VX
  beyond its limits.
- [Roadmap](cpp/ROADMAP.md) - the original plan for Whiteout.
- [Maps](cpp/MAPS.md) and [Cutscenes](cpp/CUTSCENES.md) - reference lists for
  the game.

## License

Whiteout's own source code and documentation use the [MIT License](LICENSE).
That license does not cover the *Changed-special* game data, graphics, audio,
fonts or other assets, or the names and trademarks of the game or its
creators. They belong to their original owners. SDL2 and other bundled
third-party code keep their own licenses.

## Credits

*Changed-special* and all of its assets belong to their original creators,
Shizi and DragonSnow. Whiteout is an unofficial fan port made as an
experiment into porting RPG Maker games to different languages, and is not
affiliated with or endorsed by them.

Whiteout's own code was written with reference to these projects and pages.
Some routines are adapted from them, as noted. Thank you to their authors:

- **RGSS2 runtime behavior**
  - [mkxp-z](https://github.com/mkxp-z/mkxp-z) - reference for the VX window
    frame and pause sign, the cursor pulse and 9-slice, `Tilemap` drawing,
    `RPG::BGM` / `RPG::BGS` play, fade and stop behavior, and
    `Bitmap#blur`. The cursor pulse timing and the 3x3 blur model are
    adapted from this code.
  - [mkxp](https://github.com/Ancurio/mkxp) by Ancurio and contributors -
    reference for the VX window pause sign and cursor drawing.
  - [mkxp-oneshot](https://github.com/elizagamedev/mkxp-oneshot) by Eliza
    Gamedev - reference for the VX window cursor 9-slice.
- **Ruby 1.8.1 and 1.8.7 source**
  ([ruby/ruby](https://github.com/ruby/ruby)) - the random number generator
  (`rubyMtInitGenrand`, `rubyMtNextState`, `rubyGenrandInt32`) and the Ruby
  1.8 hash iteration order (`ruby18HashOrder`) in `cpp/src/game/game.cpp`
  are C++ adaptations of Ruby 1.8's `random.c`, `st.c` and `hash.c`. The
  Mersenne Twister is by Takuji Nishimura and Makoto Matsumoto. Ruby's
  source is available under the Ruby License or the BSD 2-Clause License.
- **RPG Maker VX data references**
  - [OpenRGSS Tilemap documentation](https://www.rubydoc.info/gems/openrgss/Tilemap)
    - VX tile ID ranges, autotile composition and tilemap layers.
  - [rpg-maker.fr VX resource specifications](http://www.rpg-maker.fr/dl/monos/aide/vx/source/rpgvx/resource.html)
    and [RGSS reference](https://www.rpg-maker.fr/dl/monos/aide/vx/source/rgss/gc_tilemap.html)
    - tileset and windowskin layout.
  - [Tiled issue #1022](https://github.com/mapeditor/tiled/issues/1022) -
    VX autotile block layout.
  - [The Power to Bring Light: Autotiles - Formats and Algorithms](https://thepowertobringlight.blogspot.com/2016/11/autotiles-formats-and-algorithms.html)
    - autotile formats and lookup.
  - RPG Maker Web forum "Autotile Tile IDs"
    ([2846](https://forums.rpgmakerweb.com/threads/autotile-tile-ids.2846/),
    [2829](https://forums.rpgmakerweb.com/threads/autotile-tile-ids.2829/))
    and the RPG Maker Web blog articles on
    [windowskins](https://rpgmakerweb.com/blog/what-makes-up-a-windowskin)
    and
    [autotiles](http://blog.rpgmakerweb.com/tutorials/anatomy-of-an-autotile/)
    - tile and windowskin layout.
  - [pokemon-essentials](https://github.com/Maruno17/pokemon-essentials) -
    RGSS animation script checked for frame and cell layout.
- **Third-party code**
  - [SDL2](https://github.com/libsdl-org/SDL) by Sam Lantinga and
    contributors, zlib license - window, input, audio and the dummy drivers
    used by the tests. The SDL source, wiki, issue tracker and release notes
    were also read for the Steam virtual gamepad hint, Steam Game Mode
    handling and the dummy display size. See `SDL2-LICENSE.txt` in the
    package.
  - [stb](https://github.com/nothings/stb) by Sean Barrett and contributors,
    public domain or MIT - `stb_vorbis` and `stb_truetype` in
    `cpp/third_party`.
  - [dr_libs](https://github.com/mackron/dr_libs) by David Reid, public
    domain or MIT-0 - `dr_mp3` was used for MP3 decoding in early
    development.
- **Build, CI and platform references** - these informed the build scripts,
  CI and release tooling only, not the game code:
  [ValveSoftware/steam-devices](https://github.com/ValveSoftware/steam-devices)
  Steam Input udev rules;
  [forest0923: Steam Deck note](https://forest0923.github.io/memo/en/blog/steamdeck);
  the [GitHub CLI](https://github.com/cli/cli) source and manual;
  [msys2/setup-msys2](https://github.com/msys2/setup-msys2) and
  packages.msys2.org; the
  [mostlynerdless.de article on GitHub download statistics](https://mostlynerdless.de/blog/2026/09/08/what-do-github-download-statistics-really-mean);
  and
  [parttimenerd/download-count-experiment](https://github.com/parttimenerd/download-count-experiment).
  Local test builds also used
  [LLVM MinGW](https://github.com/mstorsjo/llvm-mingw),
  [winlibs_mingw](https://github.com/brechtsanders/winlibs_mingw) and
  [Kron4ek/Wine-Builds](https://github.com/Kron4ek/Wine-Builds).
