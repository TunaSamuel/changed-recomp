// Fixed-step game clock. Game logic runs at a constant 60 Hz on every display.
#pragma once

#include <SDL.h>

namespace platform {

class FixedStep {
public:
    explicit FixedStep(double hz = 60.0);

    // Call once per rendered frame. Returns how many fixed steps to run now.
    // A long stall (window drag, debugger) is clamped, not replayed in full.
    int advance(int maxSteps = 5);

    unsigned long long steps() const { return steps_; }

private:
    double step_ = 1.0 / 60.0;
    double accumulator_ = 0.0;
    Uint64 last_ = 0;
    unsigned long long steps_ = 0;
    bool started_ = false;
};

} // namespace platform
