# Tests

`make test` runs these groups of tests:

- `build/save_tests` uses `fixture/` to test save round-trip, the save-list
  header cache (save, copy, move, delete and an external rewrite refresh it,
  a removed thumbnail clears the cached path and a new one restores it),
  original `.rvdata` saves
  (save-list metadata, and the PNG sidecar created from the embedded bitmap,
  reused while it matches, and rebuilt when it is stale or damaged), old save
  compatibility,
  corrupt save recovery from `.bak1`, backup rotation and cleanup, BGM/BGS
  loop, fade and same-track continue state (including the format 2 river
  cleanup), the translation JSON generator, atomic writes for screenshots,
  achievements and settings, and bad asset and data handling (truncated
  PNG/OGG, huge PNG dimensions, NaN float audio and a broken data file).
  These tests need no game data. `game_tests` covers the runtime translation
  loader: the `Game.ini` `Language` option and file lookup, obsolete and
  empty rows, malformed, missing and UTF-8 BOM files, translated
  title/choice/message text, long-line wrapping with and without a face,
  explicit newlines, centred lines, custom font width, untranslated lines
  wrapped while a translation is active, the original one-row layout without
  a translation, paging after four wrapped lines, a number page after a full
  last page, and wrapped Show Text followed by Input Number (103) or Show
  Choices (102).
- `build/playtest_tests` uses `fixture/` to test the playtest recorder and
  replay parser (JSON escaping, trace and scene lines kept for `--verify`,
  malformed inputs, unsupported versions and missing headers), replay
  verification (matching trace and end counts, the first changed line, an
  early end, an extra line and step or frame count mismatches), mask text, the
  80-entry input history cap, bug report fields and asset warnings, and
  Transfer Player timing: 30 fadeout
  map updates on the old map, map switch with one map update, 15 wait frames
  with no map updates, 30 fadein map updates, brightness 246 then 255, and
  Game_Screen fade independent from Graphics.brightness. These tests need no
  game data.
- `build/input_tests` checks the controller map with SDL's virtual joystick:
  A/B/X/Y, Start/Back, LB/RB and LT/RT. It also checks the hint that lets SDL
  2.30.9 and newer see Steam Input's virtual gamepad, and that an explicit
  environment value wins. It is built and run only when SDL2 is available.
- `build/window_tests` checks the first-run window size and mode rule: a small
  display (1280x800, 1366x768, 1024x768) starts fullscreen at 1x, a large one
  stays windowed at 2x, Steam Game Mode fills the screen at any size, and
  saved or command-line choices win. It needs SDL2 but no display.
- `build/render_tests` checks the save-thumbnail cache with SDL's software
  renderer: prefetching loads an image once, a missing file is remembered as
  bad, clearing drops every entry and changes the cache generation, and only
  the 40 most recently used thumbnails stay loaded. It also checks the
  save-list prefetch order, wrap-around, settled state and cache-generation
  rescan, the combined Game_Screen fade and Graphics.brightness overlay, the
  save preview's hard shadow without a snapshot and its blurred shadow halo
  bands with one. It needs SDL2 but no display.
- `build/dash_tests` uses `fixture/` to test player dash: holding VX button A
  doubles step speed and speeds up the walk animation, while forced move routes
  and maps with "Disable Dashing" keep normal speed. These tests need no game
  data.
- The fixture sweep runs `build/rmvx tests/fixture --sweep`. Synthetic map 11
  "Command Sweep" has pages that execute every executable command code (all 56
  known codes except the data-only 401 and 655 lines); the sweep must report
  `56/56 command codes in the game executed (56 known)` with no unknown codes,
  missing assets or stuck loops. The count is part of the
  check: adding a command code to the interpreter fails `make test` until the
  fixture runs it.
- The golden trace cases in `cases/` each hold one argument per line. The
  runner starts `build/rmvx` with a stable JSON trace and compares the result
  with `golden/<name>.jsonl`.

```
make check    # every data file decodes, every command code is known
make sweep    # run every event page and common event in a clean state (needs a game copy)
make test     # synthetic tests, fixture sweep, golden cases
make golden   # accept the current output as the new reference
```

The golden game folder defaults to the parent of `cpp/`. Set `RMVX_GAME_DIR`
to use another copy. Without a game copy the golden cases print a skip message
and exit 0, so CI can build Whiteout from a folder that holds no game files.
The synthetic tests still run.

`fixture/` holds a tiny synthetic data set for the tests. It has three 17x13
maps: map 9 with an open start at (4,10), map 10 with dashing disabled and an
empty autoplay BGS (which stops a running loop), and map 11 "Command Sweep"
with six events whose pages execute every executable command code (messages,
choices, loops, transfer, fades, pictures, audio, save screen and more). Maps
9 and 10 have no events. The fixture contains no data from the real game. Run
`python3 fixture/generate.py` to rebuild its `.rvdata` files.

A golden file records what Whiteout does now, not what is correct. Review a diff
before you accept it.

The windowed client can be checked from a terminal with the fixture:

```
SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy ./build/changed \
  --data tests/fixture --save-dir /tmp/saves --config /tmp/c.ini \
  --no-save-config --scale 1 --fast --frames 30 --keys dddd \
  --map 9 --record /tmp/rec.jsonl
SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy ./build/changed \
  --data tests/fixture --save-dir /tmp/saves --config /tmp/c.ini \
  --no-save-config --scale 1 --fast --frames 30 --replay /tmp/rec.jsonl \
  --verify
```

The recording holds the seed, start position, inputs, state snapshots and
command trace. Both runs print the same player position, `map 9 (6,10)`.
With `--verify` the replay also checks every trace line and the recorded end
step and frame counts; it prints `replay verify: ok (3 trace lines, 30 steps,
30 frames match)` and exits 0. A changed input prints `replay verify: FAILED`,
the first differing line (recorded and replay), and exits 1. Without
`--frames`, `--fast` plays a replay at full speed to its recorded end.

Traces are repeatable because Whiteout uses a fixed random seed; pass
`--seed N` to change it. A direct-start recording of the fixture choice event
(`--map 11 --x 4 --y 2 --keys eee --frames 40 --fast`) adds `cmd`, `choice`
and `text` lines to the trace.

The trace has one JSON object per line:

- `map`: a map was set up.
- `cmd`: an event command ran, with its frame, map, event and parameters.
- `text`: a message line.
- `choice`: the options and the answer Whiteout selected.
- `script`: a script command (logged, not run).
- `state`: player, switches, variables and self switches at start and end.
- `scene`: a new game, title, load, save, copy, move or delete scene.

Use `rmvx <game> --dump FILE` to write the full database as JSON. The dump shows
maps, events, pages, commands, tiles, music and parallax settings.

`rmvx <game> --translation-json FILE` lists all event and title text in the
game data, in game order, and writes or updates a translation JSON. Existing
translations are kept, new text is marked `[new ...]` and appended, and text
no longer in the game is kept with `"obsolete": true`. Missing output folders
are created, UTF-8 BOM files are accepted, and the generator ignores the
`Game.ini` language option. The same JSON file is loaded at run time when
`Game.ini` sets `[Whiteout] Language` (see
[ENHANCEMENTS.md](../ENHANCEMENTS.md#translations) for the short tutorial).
