#pragma once

#include <algorithm>

namespace vanta {
struct Options {
    bool noclip = false;
    int speed = 10; // Tenths of normal speed.
    bool hud = false;
    bool noShake = false;
    bool noFlash = false;
    bool moon = false;
    bool small = false;
    bool showHits = true;
    int cps = 6;

    void setSpeed(int value) { speed = std::clamp(value, 3, 20); }
    bool enabled() const { return noclip || speed != 10 || noShake || noFlash; }
};

struct Hits {
    int count = 0;
    int last = -100;

    // Consecutive damage callbacks while overlapping a single hazard count once.
    void contact(int tick) {
        if (tick < last || tick - last > 12) ++count;
        last = tick;
    }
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
