#pragma once

#include "systems/phone/esp_brookesia_phone_app.hpp"

namespace esp_brookesia::apps {

class Video: public systems::phone::App {
public:
    static Video *requestInstance(bool use_status_bar = false, bool use_navigation_bar = false);

    ~Video();

protected:
    Video(bool use_status_bar, bool use_navigation_bar);

    bool run(void) override;
    bool back(void) override;
    bool close(void) override;
    bool pause(void) override;
    bool resume(void) override;

private:
    static Video *_instance;
};

} // namespace esp_brookesia::apps
