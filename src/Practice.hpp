#pragma once

#include <algorithm>

namespace vanta {
struct Options {
    bool noclip = false;
    int speed = 10; // Tenths of normal speed.
    bool hud = true;
    int cps = 6;

    void setSpeed(int value) { speed = std::clamp(value, 3, 20); }
    bool enabled() const { return noclip || speed != 10; }
};

struct Session {
    bool restricted = false;

    // A restart, checkpoint or settings change must never clear this latch.
    bool activate(Options const& options, bool practice, bool platformer) {
        if (!practice || platformer || !options.enabled()) return false;
        restricted = true;
        return true;
    }
};
}
