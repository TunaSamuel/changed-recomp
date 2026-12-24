# Whiteout developer notes

This folder holds the source, build files, tools, tests and release packaging
files for Whiteout, a native C++17 port of *Changed-special*. For the user
guide, downloads and project background, see the [root README](../README.md).

You need your own legitimate copy of the game to run Whiteout. This
repository contains no game data, graphics, audio or fonts.

## Quick start

```
cd cpp
make            # headless tools; also builds build/changed if SDL2 is found
make client     # builds build/changed (needs SDL2)
./build/changed --data /path/to/your/full/game
```

`make` builds `build/rvdata2json`, `build/extract_scripts`, `build/rmvx`
and `build/parity`. Set `SDL2_CONFIG=/path/to/sdl2-config` to use another
SDL2 install.

Whiteout can load a translation JSON file selected by `[Whiteout] Language`
in `Game.ini`; see the short tutorial in
[ENHANCEMENTS.md](ENHANCEMENTS.md#short-tutorial-make-a-translation-json).

## Checks

```
make check      # decode every data file and check every command code
make sweep      # run every event page and common event in a clean state
make test       # synthetic tests, fixture sweep, then the golden trace cases
```

The synthetic tests need no game data. The sweep and the golden cases use the
copy in the parent of `cpp/` by default; set `RMVX_GAME_DIR=/path/to/game` to
use another copy. Without one, the sweep and the golden cases skip. See
[tests/README.md](tests/README.md) for details.

`make sweep` runs every event page and common event in a clean state and
reports unknown codes, missing assets, stuck loops and command codes that
never ran. Use `./build/changed --replay FILE --verify --fast` to check a
recording against its trace and end counts; it exits 1 and prints the first
difference on a mismatch.

## Release packages

Pushing a `v*` tag runs `.github/workflows/release.yml`. It builds both
packages, creates a GitHub Release with the zips and `SHA256SUMS.txt`, and
writes the SHA-256 table in the release notes from `SHA256SUMS.txt`. It reads
the notes and GitHub's digests for the attached assets back, and fails if they
do not match.

To build the packages locally on Linux (after `sudo apt-get update`):

```
scripts/build-release-linux.sh dist
scripts/build-release-windows.sh dist
```

The package READMEs and the SDL2 license are in `packaging/`. Both zips
also include the root `LICENSE` file.

## Making a release

1. Merge the version branch into `main` after CI passes.
2. Update your local `main`, then tag the release and push the tag:

   ```sh
   git switch main
   git pull
   git tag v0.1.0
   git push origin v0.1.0
   ```

   Use a new version number for each release. A tag with a hyphen, such as
   `v0.2.0-rc.1`, is marked as a prerelease.
3. Open the **Release** workflow in the Actions tab. When the tests and both
   builds pass, it creates the GitHub Release with
   `changed-native-windows-x64.zip`, `changed-native-linux-x64.zip` and
   `SHA256SUMS.txt`. It then writes and checks the SHA-256 table as described
   above.
4. If a test or build fails, no release is made. Fix the problem on `main`,
   then push a new tag, or delete the bad tag and tag the fixed commit again.
   Rerunning the workflow on an existing release replaces its attached files,
   then rewrites and checks the SHA-256 table.

### Release notes checklist

The workflow starts each release body with automatic pull request notes and
a SHA-256 table. Do not edit the table by hand. Edit the rest of the
published release so the notes cover what players need:

- [ ] Replace the automatic text with short highlights: new features,
  important fixes and anything that changes saves, settings or controls.
- [ ] Keep the download and install steps, SHA-256 check and bug report link
  current. Link to the README for controls and long details.
- [ ] Include the game-copy warning (no game data is included) and the known
  limits or untested platforms for this release.
- [ ] Keep the SHA-256 table in the notes and check that both zip assets and
  `SHA256SUMS.txt` are attached. If an edit removes or changes the table,
  rerun the Release workflow so it writes and checks the table again.
- [ ] View the published release page and open its download, issue and doc
  links.

## More documentation

- [Technical reference](TECHNICAL.md) - builds, options, save format, tools,
  parity checks and CI.
- [Enhancements](ENHANCEMENTS.md) - implemented extras and future ideas.
- [Making of](MAKING_OF.md) - how *Changed-special* uses RPG Maker VX.
- [Roadmap](ROADMAP.md) - the original project plan.
- [Maps](MAPS.md) and [Cutscenes](CUTSCENES.md) - data reference lists.
- [Contributing](../CONTRIBUTING.md) - how to send fixes and verify them.
