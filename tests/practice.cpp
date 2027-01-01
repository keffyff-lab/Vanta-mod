#include "../src/Replay.hpp"
#include "../src/Practice.hpp"
#include <cassert>

int main() {
    using namespace vanta;
    Session session;
    Options settings;
    assert(!session.activate(settings, true, false));
    settings.setSpeed(-1);
    assert(settings.speed == 3);
    settings.setSpeed(500);
    assert(settings.speed == 20);
    assert(!session.activate(settings, false, false));
    assert(!session.activate(settings, true, true));
    assert(!session.restricted);
    assert(session.activate(settings, true, false));
    settings.setSpeed(10);
    assert(!session.activate(settings, true, false));
    assert(session.restricted);
    Session next;
    assert(!next.restricted);
    settings.noclip = true;
    assert(next.activate(settings, true, false));
    settings.noclip = false;
    assert(!next.activate(settings, false, false));
    assert(next.restricted);

    Hits hits;
    for (int tick = 0; tick < 40; ++tick) hits.contact(tick);
    assert(hits.count == 1);
    hits.contact(55);
    assert(hits.count == 2);
    Options visual;
    visual.noFlash = true;
    Session practice;
    assert(!practice.activate(visual, false, false));
    assert(practice.activate(visual, true, false));

    Tape t;
    assert(!t.valid());
    assert(t.append(4, true, true));
    assert(!t.append(3, false, true));
    assert(t.append(4, true, false));
    assert(t.append(9, false, true));
    assert(t.valid());
    std::vector<int> output;
    auto send = [&](bool down, bool first) { output.push_back(2 * first + down); };
    assert(t.advance(3, send) && output.empty());
    assert(t.advance(5, send) && output == std::vector<int>({3, 1}));
    assert(t.advance(9, send));
    assert(!t.advance(10, send));
    t.release(send);
    assert(output == std::vector<int>({3, 1, 2, 0}));
    assert(t.next == 0 && !t.held[0] && !t.held[1]);
    t.data = {12, 4};
    assert(!t.valid());
    t.data = {-1};
    assert(!t.valid());
}
