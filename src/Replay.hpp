#pragma once
#include <array>
#include <cstddef>
#include <vector>

namespace vanta {
enum class Mode { idle, record, play, taps };

// Each entry is one simulation tick followed by two bits for player and edge.
struct Tape {
    static constexpr int limit = 30000;
    std::vector<int> data;
    std::size_t next = 0;
    std::array<bool, 2> held{};

    bool valid() const {
        if (data.empty() || data.size() > limit) return false;
        int previous = 0;
        for (auto e : data) {
            if (e < 0 || e / 4 < previous) return false;
            previous = e / 4;
        }
        return true;
    }

    bool append(int tick, bool down, bool first) {
        if (tick < 0 || tick > 500000000 || data.size() >= limit ||
            (!data.empty() && tick < data.back() / 4)) return false;
        data.push_back(tick * 4 + (first ? 2 : 0) + down);
        return true;
    }

    template<class Send>
    bool advance(int tick, Send send) {
        while (next < data.size() && data[next] / 4 <= tick) {
            int e = data[next++];
            bool first = (e & 2) != 0;
            held[first] = (e & 1) != 0;
            send(held[first], first);
        }
        return next < data.size() || (!data.empty() && tick <= data.back() / 4);
    }

    template<class Send>
    void release(Send send) {
        for (int i = 0; i < 2; ++i) {
            if (held[i]) send(false, bool(i));
        }
        held = {};
        next = 0;
    }
};
}
