#pragma once

#include "systems/phone/esp_brookesia_phone_app.hpp"

namespace esp_brookesia::apps {

class Aerials: public systems::phone::App {
public:
    static Aerials *requestInstance(bool use_status_bar = false, bool use_navigation_bar = false);

    ~Aerials();

protected:
    Aerials(bool use_status_bar, bool use_navigation_bar);

    bool run(void) override;
    bool back(void) override;
    bool close(void) override;
    bool pause(void) override;
    bool resume(void) override;

private:
    static Aerials *_instance;
};

} // namespace esp_brookesia::apps
