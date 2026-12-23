#pragma once

#include "systems/phone/esp_brookesia_phone_app.hpp"

namespace esp_brookesia::apps {

// Orbit Duet, Sandy's own game, ported from his Unity original (orbit_logic.hpp): two balls orbit a ring and
// flip across it together to miss the notches. Keys only (Sandy, 2026-12-04: no touch). In a game: Last flips,
// First ends the run and opens the menu, Middle turns the sound on or off. On the menu: Last starts, First switches
// Symmetric and Equidistant, Middle turns the sound on or off.
class OrbitDuet: public systems::phone::App {
public:
    static OrbitDuet *requestInstance(bool use_status_bar = false, bool use_navigation_bar = false);

    ~OrbitDuet();

protected:
    OrbitDuet(bool use_status_bar, bool use_navigation_bar);

    bool run(void) override;
    bool back(void) override;
    bool close(void) override;
    bool pause(void) override;
    bool resume(void) override;

private:
    static OrbitDuet *_instance;
};

} // namespace esp_brookesia::apps
