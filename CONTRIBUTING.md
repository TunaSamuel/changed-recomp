# Contributing to Whiteout

Thanks for wanting to help! Whiteout is a fan-made, AI-built port, and it gets
better when people test it and send fixes.

## Ways to help

- Report bugs with the [issue form](https://github.com/TunaSamuel/changed-recomp/issues/new/choose).
- Test a build on your own copy and say what differs from the original game.
- Send code, documentation, tools or fixes for mistakes in the docs.
- Improve test coverage, especially for scenes and saves that are hard to
  reach in normal play.

## Human and AI contributions are both welcome

Whiteout was built with AI, so AI-generated code is welcome here. Human
contributors are just as welcome. You do not need to use AI to contribute,
and you do not need to be an expert in C++ or Ruby.

If you use an LLM or another AI tool, please say so in your pull request.
Explain what you asked for and what you checked yourself. Do not send a large
AI-generated change that you have not built, read or tested. Low-effort code
dumps are not helpful, whether a person or a machine wrote them.

## Verify your change on your own copy

This is the most important rule: **build and run your change on your own
legitimate copy of *Changed-special* before you open a pull request.**

The project contains no game files, so automatic tests cannot cover every
scene, sound or save. A change that compiles is not finished until it works
with real game data.

Before sending a pull request:

1. Build the client and tools:

   ```
   cd cpp
   make
   make client
   ```

2. Run the automatic checks:

   ```
   make check
   make sweep
   make test
   ```

   `make test` runs the synthetic tests without game files, a fixture sweep,
   then the golden trace cases. Set `RMVX_GAME_DIR=/path/to/game` to point the
   sweep and golden cases at your copy. `make sweep` runs every event page and
   common event in your own game copy in a clean state and reports unknown
   codes, missing assets and stuck loops. The automatic tests passing does not
   replace a manual check in the game.

3. Run your changed feature in the game. Use a save or scene that exercises
   the change. For visual or control changes, try it with keyboard and with a
   controller if your change touches input.
4. For a bug fix, check whether the bug also happens in the original game.
   Say so in the pull request. If you cannot test the original game, say that
   too.

In your pull request, tell us:

- What you changed and why.
- Which operating system, package or build you used (Windows x64, Linux x64,
  source build on `main`, Steam Deck, and so on).
- What you tested in the game, and what still needs testing.
- If the change includes AI-generated code or documentation.

Screenshots, `--record` files and `report-N.txt` bug reports help for visual
or timing bugs. Do not attach game files, original graphics, audio or other
copyrighted assets.

## Pull requests

- Keep each pull request focused on one change or one bug. Small changes are
  easier to review and test.
- Follow the existing style. The project uses C++17, the existing module
  layout and the current Makefile. Ask before adding a new dependency or
  changing the build system.
- Add or update tests when you change logic that tests can cover. Update the
  docs when you change user-visible behavior, options or file formats.
- Do not commit files from the game copy, `Saves/`, generated build output,
  screenshots, recordings or bug reports. The `.gitignore` covers the common
  ones.
- Make sure the GitHub Actions checks pass. If a failure looks unrelated to
  your change, mention it in the pull request.

This is a hobby project, so reviews can take a while. A clear description and
a tested change help a lot.

## Reporting bugs

Use the [issue form](https://github.com/TunaSamuel/changed-recomp/issues/new/choose).
The [README](README.md#reporting-bugs) lists what to include, such as the F8
report, `--diagnose` output and whether the bug happens in the original game.

## Questions

If you are not sure where to start, open an issue and ask. Bug reports, test
results and small documentation fixes are all useful contributions.
