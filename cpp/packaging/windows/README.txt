Whiteout - native port of Changed-special (Windows x64 build)
=============================================================

Whiteout is a native C++17 port of the RPG Maker VX game Changed-special. It
runs the game on Windows, Linux and Steam Deck, without RPG Maker, Ruby or
the original Game.exe. It reads the game files you already own and uses them
to draw the maps, play the sound and run the events.

AI declaration: Whiteout is an AI-generated project. Its code, docs and tests
were written by Buffy, the AI coding agent behind Freebuff, with direction
and testing from the repository owner. The owner is a vibecoder and has no
experience with C++ or Ruby. Please keep that in mind when you read, use or
contribute to it.

WARNING: You must own a legitimate copy of the game. Whiteout contains no
game data, graphics, audio or fonts. It cannot run without a full copy of
Changed-special. Do not download game files from this repository or from
other users.

About this package
------------------
This is the Windows x64 package, changed-native-windows-x64.zip. It contains
changed.exe, rmvx.exe, parity.exe, SDL2.dll, this README.txt, LICENSE and
SDL2-LICENSE.txt. It contains no game data, art or sound.

The project name is Whiteout. The programs keep the executable names
changed.exe, rmvx.exe and parity.exe.

New versions and the other platform package are on the Releases page:
  https://github.com/TunaSamuel/changed-recomp/releases
Each release has changed-native-windows-x64.zip, changed-native-linux-x64.zip
and SHA256SUMS.txt. To check this zip, open Command Prompt in its folder, run
  certutil -hashfile changed-native-windows-x64.zip SHA256
and compare the result with SHA256SUMS.txt from the same release. The
repository holds only the source and docs:
  https://github.com/TunaSamuel/changed-recomp

What works
----------
- The title screen, every map, events, dialogue, choices, pictures,
  animations and effects.
- Saving and loading, including the original .rvdata saves and Whiteout's
  own .csave saves with backups.
- Music, background sound, sound effects and voices through four sound
  channels.
- Keyboard and controller input. Keyboard bindings can be changed in F1.
- The special-edition controls: wild beat (slow motion), the grid, the action
  guide and quick load.
- Test tools: playtest recording and replay, the debug menu and the F8 bug
  report.

Battle, shops, name input, game over, timer, vehicles, encounters and other
RPG Maker menus are not included, because Changed-special never uses them.

Requirements
------------
- 64-bit Windows 10 or 11.
- A full, legitimate copy of the game (the folder with Game.exe,
  System.rvdata, Unifont.ttf, Graphics and Audio).
- Optional: a controller. Keyboard and controller both work, and every
  action can be reached without a mouse.

The C++ runtime is built into all three programs. Keep SDL2.dll next to
changed.exe. rmvx.exe and parity.exe do not need SDL2.dll.

How to run
----------
1. Extract all files from this zip to a folder.
2. Copy changed.exe and SDL2.dll into your full game folder.
   Keep SDL2.dll next to changed.exe.
3. Double-click changed.exe.

You can also keep the files in any folder and give the game folder:
  changed.exe --data "C:\path\to\your\full\game"

To see status messages, open Command Prompt in the folder and run:
  changed.exe

If Windows SmartScreen shows a warning, this build is unsigned.
Choose "More info" and then "Run anyway".

Saves go to Saves\ next to the game data by default. Settings and the crash
log live in %APPDATA%\ChangedNative\ (config.ini and crash.log).

Controls
--------
Arrows or numpad arrows  Move
Z, Enter or Space        Action button / advance text
X, Esc or Num 0          Cancel
Shift                    Dash (off on maps that disable dashing)
A, S, D, Q, W            Extra VX buttons X, Y, Z, L, R (defaults)
F1                       Settings (fullscreen, window size, reduce screen
                         flickering, debug overlay, action guide, controls,
                         controller map, debug menu, player name)
F3                       Debug overlay (FPS, map, camera, textures)
F5 or F11                Fullscreen
F8                       Write a bug report to report-N.txt
F12                      Save a screenshot (screenshot-N.png)
Hold Ctrl                Skip messages and cutscene waits
Hold W                   Wild beat: the world runs at 1/4 speed, the player
                         stays at normal speed
Shift + S                Square grid on/off (follows the player)
Shift + A                Action guide book (Shift+A opens/closes, Left/Right
                         turn pages)
Hold X                   Return to the title screen
Hold Q                   Load the latest save (title screen when no save
                         exists)
Controller               D-pad or left stick moves; A/B/X/Y are action,
                         cancel, skip and dash
Controller Start / Back  Settings / screenshot
Controller LB / RB       Extra buttons X / Y (with Y: guide book / grid)
Controller LT / RT       Hold for load latest / wild beat
Controller B (hold)      Return to the title screen
Controller in menus      A confirms / B cancels (B also cancels a key rebind)

The defaults match the original VX player, which does not use WASD to move.
WASD and Q stay free for the special-edition controls. F1 -> Controls
rebinds the arrows and the eight VX buttons A, B, C, X, Y, Z, L and R;
bindings are saved in config.ini. Ctrl and the F-keys are fixed.

Controllers can do every action without a keyboard. F1 -> Controller map
shows this list inside the game. In Player name, A confirms and B cancels.
In Controls, B cancels a key rebind that is waiting for a key.

The special-edition controls run the original common events and Timing
script once switch 313 is on (after the intro save prompt). Wild beat slows
the world to 1/4 speed while the player stays at normal speed. The grid
follows the player, the guide book opens and closes with Shift+A and is read
with Left and Right, holding X returns to the title, and holding Q loads the
latest save. Ctrl skip and W slow motion follow the original Timing and Skip
scripts: while a message or cutscene waits, map logic can run four ticks per
frame, while screen effects stay at one tick per frame.

F1 -> Action guide sets what happens while the guide book is open:
"Lock movement" (default) keeps the player still and lets Left/Right turn
pages, "Shift turns pages" locks movement and turns pages only while Shift
is held (otherwise the player moves and pages do not turn), and "Original"
keeps the special build's behavior. F1 -> Debug menu opens a testing menu
that teleports to any map or plays any event (transfur scenes and cutscenes)
directly.

F1 -> Reduce Screen Flickering is the original VX player option, on by
default. On waits for the display refresh (VSync) before it shows each
frame. Off shows each frame at once without that wait; on a slow machine
this can reduce input lag, but it can also look uneven or tear.

Playtest recording, replay and bug reports
------------------------------------------
--record FILE writes inputs by step, the seed, save slots and the state and
event trace as JSONL; --replay FILE plays the recording back. Add --verify to
compare the replay with the recording: every trace line and the end step and
frame counts must match, or it prints the first difference and exits with
status 1. The header sets the seed, start mode, player name and guide mode.
For recordings that use saves, run with the same --data and --save-dir.
--replay cannot be combined with --keys or --record.

Press F8 during play to write a bug report to the next free report-N.txt and
print its path. It holds recent input, game state, transfer and timing
state and asset warnings. If a recording is active, its file is flushed
first.

Useful options
--------------
  --data DIR        Folder of your own full game copy
  --assets-dir DIR  Take Graphics/ and Audio/ from DIR
  --save-dir DIR    Folder for save slots (default: Saves\ next to the data)
  --config FILE     Use another settings file
  --no-save-config  Do not remember the game folder
  --map N           Start on map N
  --x X --y Y       Start position
  --scale N         Window size factor (0 = fit the desktop)
  --fullscreen      Start fullscreen
  --seed N          Set the random seed (default 12345)
  --frames N        Run N game steps, then exit (for tests)
  --fast            Run at full speed, no 60 Hz wait (with --frames N: stop after N)
  --debug           Start with the debug overlay (same as F3)
  --diagnose        Print paths, drivers, game data and saves, then exit
  --keys STRING     Scripted keys for tests: w/a/s/d, W/A/S/D dash,
                    e = action, x = cancel, c = Ctrl
  --record FILE     Record inputs, seed, saves and state trace (JSONL)
  --replay FILE     Play back a --record file
  --verify          With --replay: compare with the recording and exit 1 on a mismatch
  --screenshot FILE Save a frame as a PNG (with --frames N)
  --audio-test      Play a generated 2 second test tone
  --sound FILE      Play a WAV or OGG file on the SE channel
  --crash-test      Stop with a test crash (writes the crash log)
  --assert-test     Stop with a failed assertion (writes the crash log)
  --help            Show all options

--crash-test and --assert-test test the crash handler and are not needed for
normal play.

rmvx.exe (headless tool)
------------------------
rmvx.exe has no window. It uses the same data and save code:
  rmvx.exe <game-folder> --check
  rmvx.exe <game-folder> --sweep
  rmvx.exe <game-folder> --info
  rmvx.exe <game-folder> --convert-saves --save-dir <saves-folder>
  rmvx.exe <game-folder> --translation-json FILE

--check decodes every data file and checks every command code. --sweep runs
every event page and common event in a clean state, and reports unknown
codes, missing assets, stuck loops and command codes that never ran (exit
status 1 on failure). --info prints a database summary. --translation-json
FILE lists all title and event text from the game data and writes or updates
a translation JSON. Run rmvx.exe <game-folder> --help for the other commands,
such as --assets, --sweep-frames, --dump, --trace-json and --seed.

Parity check with your original game (parity.exe)
-------------------------------------------------
parity.exe compares Whiteout with your own original Game.exe on your own
saves. It runs locally on Windows; you do not upload your game copy.
Graphics, Audio and Animations are linked into a temporary folder, not copied
or changed. Your game folder, Game.ini and saves are never changed.

Open Command Prompt in the folder with parity.exe and run:
  parity.exe run "C:\path\to\your\full\game" --out parity_report

This plays every save in <game>\Saves through the original game and through
Whiteout for 60 map updates, and writes a report. Options:
  --slots 1,2,10    only these SaveN.rvdata slots (default: all)
  --saves DIR       another save folder (default: <game>\Saves)
  --new-game        also compare a new game from the title screen
  --frames N        map updates to compare (default: 60)
  --timeout SEC     seconds to wait for each original launch (default: 30)
  --whiteout-only   only write Whiteout traces (no original game)
  --out DIR         report folder (must be new or empty)

The original game window can appear briefly. Do not click or press keys in
it while the run is active.

Results in parity_report:
  report.txt        summary and first differences for every save
  traces\           <name>.original.jsonl and <name>.whiteout.jsonl, with
                    full text state snapshots and event traces
  logs\             <name>.log with original launch details, timeout and
                    exit code

Send back report.txt, traces and logs. They contain only text state, not
game data, graphics or audio. Exit code is 0 when every save matches, 1 when
a save differs or a side fails, and 2 for a usage error.

Message, choice and number commands (101, 102, 103) are answered
automatically, and command 352 skips the save screen during a run; command
354 keeps the original title-egg branch. Frame numbers are timing notes only.
Both sides start each save from a fixed random seed and use the same Ruby 1.8
random generator, so events that use random numbers draw the same sequence.
Transfer Player (command 201) uses the original fade-out (30 frames), map
switch, 15-frame wait and fade-in (30 frames) on both sides, with map updates
and parallel events during the fade. The trace harness counts the original's
whole transfer inside one outer map update, while Whiteout uses 75 outer
frames for it (30 fade-out, map switch, 15 wait, 30 fade-in). Frame numbers
after a transfer can differ, so compare state after the transfer.

Other commands:
  parity.exe prepare <game-folder> <empty-harness-folder>
  parity.exe whiteout <game-folder> --out FILE (--save FILE | --new-game)
      [--frames N]
  parity.exe compare <original.jsonl> <whiteout.jsonl> [--out FILE]

If a save fails to launch the original game, read logs\<name>.log and try a
larger --timeout (for example --timeout 60).

Examples:
  changed.exe --data "C:\Games\Changed-special"
  changed.exe --data "C:\Games\Changed-special" --scale 3
  changed.exe --data "C:\Games\Changed-special" --fullscreen
  changed.exe --data "C:\Games\Changed-special" --audio-test
  changed.exe --data "C:\Games\Changed-special" --map 9 --x 4 --y 10

Settings and logs
-----------------
Whiteout finds System.rvdata in the game folder or its Data subfolder. It
looks for the data folder in this order:
  1. --data DIR on the command line.
  2. The data key in the settings file.
  3. $CHANGED_DATA.
  4. The current folder, then its parents.
  5. The program folder, then its parents.

It finds Graphics/ and Audio/ in --assets-dir DIR first. With no explicit
folder, it checks the data folder, the parent of a Data folder, the program
folder and the parent of the program folder. It saves the data folder in:
  %APPDATA%\ChangedNative\config.ini

The crash log is next to the settings file:
  %APPDATA%\ChangedNative\crash.log

Whiteout installs a crash log at startup. The log records failed checks,
terminate calls and unhandled exceptions such as access violations, with a
stack trace that gives the module and offset of each frame.

Saves and player name
---------------------
Whiteout writes saves as Saves\SaveN.csave with a SaveN.png thumbnail. Files
go through a temporary file and rename, so a crash cannot leave a
half-written save. Before overwriting a save, it keeps the old file as
.csave.bak1 and rotates up to three backups. If a .csave file is corrupt,
Whiteout loads its .csave.bak1 backup.

Whiteout can also read original Ruby Marshal saves (Saves\SaveN.rvdata),
including the embedded screenshot. If a slot has both, the .csave file is
used. To convert original saves that have no .csave file, run:
  rmvx.exe <game-folder> --save-dir <saves-folder> --convert-saves

On a saved slot in the Save/Load screen, press Right for the original Save+
menu: Copy, Move, Delete or Cancel. Copy and Move ask before replacing a
target slot. A save made at a save prompt resumes the running event after
loading. A save from an older game version resets the map and centres the
player, as the original does. Achievement unlocks are stored in
Saves\achievements.txt and stay across new games and loads.

Press F1 to change the player name (default "Colin"). Whiteout stores the
name in config.ini, and each .csave also stores the name it was saved with,
so loading a slot restores that name. Dialogue replaces "Colin" and "柯林" at
run time, and \N[1] shows the chosen name. The game's script files are never
changed. Game.ini writes from the game's IniUtil.write calls go to
game_settings.ini next to config.ini; the game copy's Game.ini is only read.

Translations
------------
Whiteout can show translated game text from a JSON file. Make one with:
  rmvx.exe <game-folder> --translation-json <game-folder>\Translations\german.json
Fill the "translation" field for each row, then add to Game.ini (or to
game_settings.ini next to config.ini):
  [Whiteout]
  Language=german
A name finds NAME.json in the game folder, the data folder, the settings
folder or their Translations subfolders; a relative path or a full path also
works. Language=off keeps the original text. A missing or broken file prints
a warning and the original text stays. A row can use the visible text
without message codes or centring spaces; extra spaces are ignored when no
exact source row matches. When a translation JSON is active (at least one
row has a translation), message lines wrap inside the window and continue
on the next page after four lines; the down arrow shows the page has
finished and the action button scrolls to more text. Without a translation
the original dialogue layout stays. Title and choice labels stay on one row
and shrink or get '..' if they are too long.
The generator creates missing folders for the output file. Whiteout never
changes the game folder.

Known differences from the original
-----------------------------------
- On small displays and in Steam Game Mode (Big Picture), Whiteout starts
  fullscreen by default. With no saved or command-line window setting, it
  starts fullscreen when the display cannot hold the default 2x window
  (1088x832), for example a 1366x768 laptop, or in Steam Game Mode.
  Fullscreen uses the display's current size. F5 or F11 switches to the
  window underneath: 544x416 on a small display, or the default 2x window
  when it fits. The original game always opens a 544x416 window. F1 window
  settings and --scale or --fullscreen override the automatic choice.
- Whiteout uses its own save format with backups. It still reads original
  saves and can convert them.
- It implements only the RPG Maker VX features that Changed-special uses.
  In theory Whiteout could support other fangames made in RPG Maker VX as
  well, but they are not tested. They only work if they do not rely on
  features Whiteout leaves out (such as battles or custom scripts), and
  official support may arrive later.
- Whiteout does not need the original game's performance guard or off-screen
  update throttling, so every planned tick runs.
- .csave saves restore the running event and its page. Original .rvdata saves
  restore saved event positions, pages and movement settings, then rebuild
  events from the current data. A page changed by a switch just before the
  save is refreshed after loading, but the running event finishes the list
  it was on, as in the original.
- Playing the BGM or BGS that is already playing with the same name
  continues it and only changes volume and pitch, as in RGSS2, so a map
  change with the same BGM does not restart it.
- Sound Fadeout BGM and Fadeout BGS commands fade over their given seconds;
  the load transition also fades the old BGM over 1.5 seconds. Like RGSS2,
  a fade, stop or empty-name play clears the saved BGM/BGS name, so map
  autoplay can end loops (for example the balcony wind) and faded tracks do
  not return after loading.

Known limits in this build
--------------------------
- Text needs Unifont.ttf. Art and sound come from Graphics/ and Audio/ in
  --assets-dir, the data folder, the parent of a Data folder, the program
  folder, or the parent of the program folder.
- Windowed mode keeps the 544:416 shape with whole-number scaling when
  possible. Fullscreen fits the same 4:3 canvas to the display and adds
  black bars. True 16:9 widescreen is not part of Whiteout.
- Format 2 saves from older builds stay readable; the stale river loop name
  in a start-room save is cleared on load.
- Choice, number, title, save and menu cursors use the original 32-frame
  alpha pulse; long lines in F1 menus shrink to a 12 px font to stay inside
  the box.
- The opening screen shows the original F5/F6 text. In Whiteout, F5 or F11
  toggles fullscreen and F6 does nothing. F1 opens Whiteout's own settings
  menu.
- MIDI files are not decoded. The game's own music uses OGG.
- This build is only for Changed-special. Menus, shops, name input, battle,
  game over, timer, vehicles and encounters are not included because the
  game's data never uses them.

Reporting bugs
--------------
- Press F8 in game. Whiteout writes report-N.txt in the current folder and
  prints its path. Attach it to your issue.
- Run changed.exe --diagnose and include the output.
- Check whether the same bug happens in the original game. The issue form
  asks for this.
- Add a screenshot (F12) or a recording (--record FILE) for visual or
  replayable bugs.
- Do NOT upload game files, original graphics, audio or other copyrighted
  material. Remove personal paths from logs if you need to.

Open an issue with the issue form:
  https://github.com/TunaSamuel/changed-recomp/issues/new/choose

Crash logs are written to %APPDATA%\ChangedNative\crash.log.

Contributing
------------
Contributions are welcome, from people and from LLMs. The project was built
with AI, so AI-generated code is accepted, but test every change on your own
copy of the game before you send it. Read CONTRIBUTING.md first:
  https://github.com/TunaSamuel/changed-recomp/blob/main/CONTRIBUTING.md

Documentation
-------------
- README and downloads: https://github.com/TunaSamuel/changed-recomp
- Releases: https://github.com/TunaSamuel/changed-recomp/releases
- Technical reference:
  https://github.com/TunaSamuel/changed-recomp/blob/main/cpp/TECHNICAL.md
- Enhancements:
  https://github.com/TunaSamuel/changed-recomp/blob/main/cpp/ENHANCEMENTS.md
- Contributing:
  https://github.com/TunaSamuel/changed-recomp/blob/main/CONTRIBUTING.md

Credits
-------
Changed-special and all of its assets belong to their original creators.
Whiteout is an unofficial fan port and is not affiliated with or endorsed by
them. Whiteout's own code and docs use the MIT License; see LICENSE in the
package. That license does not cover the game's data, graphics, audio, fonts
or other assets, or its names or trademarks.

Whiteout's own code was written with reference to other projects and pages.
Some routines are adapted from them, as noted. Thank you to their authors:
- mkxp-z (https://github.com/mkxp-z/mkxp-z): VX window frame, pause sign,
  cursor pulse and 9-slice, Tilemap drawing, RPG::BGM/BGS play and fade, and
  Bitmap#blur reference. The cursor pulse timing and 3x3 blur model are
  adapted from this code.
- mkxp by Ancurio (https://github.com/Ancurio/mkxp): VX pause sign and
  cursor reference.
- mkxp-oneshot by Eliza Gamedev
  (https://github.com/elizagamedev/mkxp-oneshot): VX cursor 9-slice
  reference.
- Ruby 1.8.1 and 1.8.7 source (https://github.com/ruby/ruby): the random
  number generator and Ruby 1.8 hash iteration order in game.cpp are C++
  adaptations of random.c, st.c and hash.c. The Mersenne Twister is by
  Takuji Nishimura and Makoto Matsumoto. Ruby's source is available under
  the Ruby License or the BSD 2-Clause License.
- OpenRGSS Tilemap documentation
  (https://www.rubydoc.info/gems/openrgss/Tilemap), rpg-maker.fr VX resource
  specifications
  (http://www.rpg-maker.fr/dl/monos/aide/vx/source/rpgvx/resource.html) and
  RGSS reference
  (https://www.rpg-maker.fr/dl/monos/aide/vx/source/rgss/gc_tilemap.html),
  Tiled issue #1022 (https://github.com/mapeditor/tiled/issues/1022), The
  Power to Bring Light autotile article
  (https://thepowertobringlight.blogspot.com/2016/11/autotiles-formats-and-algorithms.html),
  RPG Maker Web forum threads
  (https://forums.rpgmakerweb.com/threads/autotile-tile-ids.2846/) and blog
  articles, and pokemon-essentials
  (https://github.com/Maruno17/pokemon-essentials): RPG Maker VX tileset,
  autotile, windowskin and animation layout reference.

Third-party code: SDL2 under the zlib license (see SDL2-LICENSE.txt);
stb_vorbis and stb_truetype (https://github.com/nothings/stb) under public
domain or MIT; dr_mp3 (https://github.com/mackron/dr_libs) was used for MP3
decoding in early development. SDL source, issues and release notes informed
the Steam controller handling. Build and release tooling notes came from
MSYS2 (https://github.com/msys2/setup-msys2), the GitHub CLI
(https://github.com/cli/cli), ValveSoftware/steam-devices, and public blog
posts on Steam Deck and GitHub download counts. Local test builds also used
LLVM MinGW, winlibs_mingw and Kron4ek/Wine-Builds.
