#include "loop.h"

#include <algorithm>

namespace platform {

FixedStep::FixedStep(double hz) : step_(1.0 / (hz > 1.0 ? hz : 60.0)) {}

int FixedStep::advance(int maxSteps) {
    const Uint64 now = SDL_GetPerformanceCounter();
    if (!started_) {
        last_ = now;
        started_ = true;
        return 0;
    }
    const double frequency = static_cast<double>(SDL_GetPerformanceFrequency());
    double delta = (now - last_) / frequency;
    last_ = now;
    // Do not try to catch up after a pause of more than a quarter second.
    delta = std::min(delta, 0.25);
    accumulator_ += delta;

    int count = 0;
    while (accumulator_ >= step_ && count < maxSteps) {
        accumulator_ -= step_;
        ++count;
        ++steps_;
    }
    // Drop the backlog when the frame took too long for the step limit.
    if (count == maxSteps && accumulator_ >= step_) accumulator_ = step_ * 0.999;
    return count;
}

} // namespace platform
