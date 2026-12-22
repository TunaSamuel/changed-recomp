# Making of: how Changed-special uses RPG Maker VX

These notes describe how DragonSnow built Changed-special inside RPG Maker VX.
They are background for Whiteout, the native C++ port. They describe the
original game, not Whiteout itself.

RPG Maker VX has a fixed 544x416 screen, a table-driven map and event editor,
common events, switches, variables and RGSS2 Ruby scripts. Changed-special
stays inside those limits, but it pushes the event system and the Ruby layer
much harder than a normal VX project.

## Events as the main program

- The game has 136 maps, 18,262 map events and 602,387 event commands. It uses
  56 different event command codes.
- Most game logic lives in event pages: dialogue, cutscenes, movement, puzzles
  and rewards. Map events contain 50,427 conditional branches, 3,546 Show
  Picture commands and 887 Move Picture commands.
- Shared systems run as parallel common events. Achievements use common events
  1-7, tied to switches 306-311 and 322. Their script commands call
  `SteamUserStatsLite.instance.set_achievement`.
- The special-edition controls are common events 11-17, gated by switch 313.
  They use pictures for the grid, action guide and overlays, and check held
  buttons to change speed, return to the title or load the latest save.
- Fixed switch and variable numbers act as an interface between events and
  scripts. For example, variable 304 and switch 326 control the title easter
  egg, and `IniUtil` reads `Game.ini` keys into variables (such as 589 for
  `StarterGuide` and 305 for `Round2`) so event branches can react to settings.

## Ruby scripts that extend the engine

The project has 100 scripts. Most are the normal RPG Maker VX runtime; seven
custom plugin scripts near the end add features by reopening and replacing
engine classes:

- **Screen** contains Fullscreen++ v2.2. It uses Win32API calls to find the
  "RGSS Player" window, resize it, change its border style, draw a black
  backdrop and save ratios in `Game.ini`. It also sends synthetic key input
  with `SendInput`. This works around VX's fixed 4:3 window without changing
  the engine.
- **Save** reads a `Bitmap` object's pixel memory through `RtlMoveMemory`,
  compresses it with zlib and stores the screenshot inside `SaveN.rvdata`. It
  raises the save limit to 200 slots without needing a separate screenshot DLL.
- **Save+** reopens `Scene_File` to add Copy, Move and Delete, and uses
  `GetAsyncKeyState` to detect the Right key for its submenu.
- **Skip** replaces `Window_Message` update methods so holding Ctrl speeds up
  text, page breaks and pauses.
- **Load** reopens `Game_Interpreter` to add `load_game(index)` and
  `latest_file_index`, loading the raw game objects from `Saves/` and selecting
  the newest file by modification time.
- **Timing** is the largest custom script, at about 1,800 lines. It reopens map,
  interpreter and common-event update paths to add fast-forward, slow-motion
  ("wild beat"), a title easter egg check, performance guards and off-screen
  update throttling. It uses global flags, fixed variable numbers, tick-time
  checks for its performance guard, and a Windows memory query to clear cached
  bitmaps when memory runs low.
- **Round2** provides `IniUtil`, a small INI reader and writer. It lets events
  read `Game.ini` settings into variables and write settings back, which is how
  some branches and New Game+ flags work.

## Working inside and around the limits

- The event system is used where VX would normally need a custom scene: menus,
  guides and indicators are built from pictures, waits, condition branches and
  common events instead of new RGSS menu classes.
- The special controls reuse the original bank of switches and variables, and
  the original Timing script decides when fast-forward and slow-motion apply.
  The script also records state during dialogue, waits and move routes so those
  controls do not break cutscenes.
- Several features rely on Windows-only APIs, direct memory access and fixed
  window titles. They work in the original RGSS2 player, but they tie the game
  to that player and to 32-bit Windows.
- The result is a game that looks like a standard VX project from the editor,
  but behaves like a custom engine while it runs.

Whiteout keeps these rules where players can see or feel them, and replaces
the Windows and Ruby layers with portable C++ code.
