#pragma once

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <string>

namespace vanta {
inline double positiveNumber(std::string value) {
    std::replace(value.begin(), value.end(), ',', '.');
    if (value.empty() || value.find_first_not_of("0123456789.") != std::string::npos) return 0;
    char* end = nullptr;
    double number = std::strtod(value.c_str(), &end);
    return end == value.c_str() + value.size() && std::isfinite(number) && number > 0 ? number : 0;
}

struct Options {
    bool noclip = false;
    double speed = 1.;
    int fps = -1; // Native, frame-driven or a positive simulation rate.
    int hazard = 100;
    bool safe = false;
    bool tabs = true;
    bool hud = false;
    bool ldm = false;
    bool layout = false;
    bool accuracy = false;
    bool practiceFix = false;
    bool hitboxes = false;
    bool deathBoxes = false;
    bool noShake = false;
    bool noFlash = false;
    bool small = false;
    bool showHits = true;
    bool showFPS = false;
    bool showTaps = false;
    bool showBest = false;
    bool showTime = true;
    int cps = 6;

    void setSpeed(double value) { speed = std::isfinite(value) && value > 0 ? value : 1.; }
    bool enabled() const { return hazard != 100 || safe || noclip || speed != 1. || fps >= 0 || noShake || noFlash || ldm || layout || practiceFix || hitboxes || deathBoxes; }
};

inline bool preventCollisionDeath(bool enabled, bool object, bool checking, bool system) {
    return enabled && !system && (object || checking);
}

struct Hits {
    int count = 0;
    int last = -100;

    void contact(int tick) {
        if (tick < last || tick - last > 12) ++count;
        last = tick;
    }
};

struct Session {
    bool restricted = false;
    bool activate(Options const& options, bool practice, bool platformer) {
        if (!practice || platformer || !options.enabled()) return false;
        restricted = true;
        return true;
    }
};
}
