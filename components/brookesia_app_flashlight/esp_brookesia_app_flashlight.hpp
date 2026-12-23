#pragma once

#include "systems/phone/esp_brookesia_phone_app.hpp"

namespace esp_brookesia::apps {

// Flashlight: the whole screen one color, no text. It opens White at 100 %
// brightness; First lowers and Last raises the brightness in 10 % steps from 50 % to 100 % (a thin bar at the
// bottom shows the level for about a second), Middle goes White, Warm light, Blue and aqua, Purple and pink
// (the last two cycle slowly between their two colors, 10 s there and back), then White again. Leaving it
// (home, a power off) sets back the brightness the user had (flashlight_logic.hpp). The
// screen never turns off on its own here (screen_idle counts it as an app in use).
class Flashlight: public systems::phone::App {
public:
    static Flashlight *requestInstance(bool use_status_bar = false, bool use_navigation_bar = false);

    ~Flashlight();

protected:
    Flashlight(bool use_status_bar, bool use_navigation_bar);

    bool run(void) override;
    bool back(void) override;
    bool close(void) override;
    bool pause(void) override;
    bool resume(void) override;

private:
    static Flashlight *_instance;
};

} // namespace esp_brookesia::apps
