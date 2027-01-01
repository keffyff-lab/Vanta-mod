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
}
