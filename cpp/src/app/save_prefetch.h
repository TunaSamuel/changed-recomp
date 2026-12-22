// Chooses the save-slot thumbnail to decode next while the Save/Load list is
// open. The client decodes one thumbnail per frame ahead of the cursor, first
// on the side the user is scrolling to and then on the other side, so a
// cursor move normally finds the thumbnail already in the renderer cache.
#pragma once

#include <string>

namespace save_prefetch {

struct State {
    int direction = -1;         // last cursor move: -1 up (older saves), +1 down
    bool settled = false;       // window around the cursor checked, nothing left
    unsigned settledGeneration = 0;   // thumbnail cache generation when settled

    // Call when the cursor moves; delta 0 keeps the direction.
    void cursorMoved(int delta) {
        if (delta > 0) direction = 1;
        else if (delta < 0) direction = -1;
        settled = false;
    }

    // Returns the path reported by `uncachedPath(slot)` for the first slot in
    // lookahead order that has one, or "" when the window is loaded. `slots`
    // is the number of save slots; `window` is the number of slots checked on
    // each side of the cursor (one list page). Once every slot in the window
    // is loaded, later calls with the same cache generation do nothing until
    // the cursor moves or the thumbnail cache is cleared.
    template <typename UncachedPath>
    std::string next(int cursor, int slots, int window, unsigned generation,
                     UncachedPath uncachedPath) {
        if (settled) {
            if (settledGeneration == generation) return {};
            settled = false;
        }
        for (int pass = 0; pass < 2; ++pass) {
            const int dir = pass == 0 ? direction : -direction;
            for (int step = 1; step <= window; ++step) {
                const int slot = ((cursor + dir * step) % slots + slots) % slots;
                std::string path = uncachedPath(slot);
                if (!path.empty()) return path;
            }
        }
        settled = true;
        settledGeneration = generation;
        return {};
    }
};

} // namespace save_prefetch
