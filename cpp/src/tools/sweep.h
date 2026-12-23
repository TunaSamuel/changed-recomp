// Map sweep: runs every non-empty event page of every map in a clean state and
// reports unknown command codes, missing assets, stuck loops and (if the
// process dies) the page that was running. Empty pages still have their
// character sheets checked for missing assets. Used by `rmvx <game> --sweep`.
#pragma once

#include <string>

namespace game {
struct Game;
}

namespace tools {

struct SweepOptions {
    int frames = 120;   // frames each event page may run
    int onlyMap = -1;   // >= 0: sweep only this map (0 or a missing map is an error)
};

// Runs every event page and every common event list, auto-answering prompts.
// Prints a report and returns true when no page used an unknown command code,
// referenced a missing asset, hit the interpreter command limit (a stuck
// loop), or failed to run. Progress goes to stderr so a crash names its page.
bool sweepEvents(game::Game &g, const SweepOptions &options, std::string &error);

} // namespace tools
