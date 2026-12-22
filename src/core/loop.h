// Event-loop timing helpers (pure, unit tested).
#pragma once

#include <cmath>

namespace burrow {

// Returns the SDL_WaitEventTimeout timeout in milliseconds for the next scheduled deadline.
// All times are already in milliseconds (SDL_GetTicks). -1 means no deadline (wait indefinitely),
// a deadline in the past returns 1 so the loop wakes and processes it immediately.
inline int nextLoopTimeoutMs(double nowMs, double nextDeadlineMs) {
    if (nextDeadlineMs >= 1e17) return -1;
    double remaining = nextDeadlineMs - nowMs;
    if (remaining <= 0.0) return 1;
    return static_cast<int>(std::ceil(remaining));
}

}  // namespace burrow
