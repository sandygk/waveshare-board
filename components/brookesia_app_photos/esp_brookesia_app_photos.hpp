#pragma once

#include "systems/phone/esp_brookesia_phone_app.hpp"

namespace esp_brookesia::apps {

class Photos: public systems::phone::App {
public:
    static Photos *requestInstance(bool use_status_bar = false, bool use_navigation_bar = false);

    ~Photos();

protected:
    Photos(bool use_status_bar, bool use_navigation_bar);

    bool run(void) override;
    bool back(void) override;
    bool close(void) override;
    bool pause(void) override;
    bool resume(void) override;

private:
    static Photos *_instance;
};

} // namespace esp_brookesia::apps
