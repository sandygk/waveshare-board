#pragma once

#include "systems/phone/esp_brookesia_phone_app.hpp"

namespace esp_brookesia::apps {

// Texas Hold'em heads up against one computer opponent, played with the three keys (poker_rules.hpp).
class Poker: public systems::phone::App {
public:
    static Poker *requestInstance(bool use_status_bar = false, bool use_navigation_bar = false);

    ~Poker();

protected:
    Poker(bool use_status_bar, bool use_navigation_bar);

    bool run(void) override;
    bool back(void) override;
    bool close(void) override;
    bool pause(void) override;
    bool resume(void) override;

private:
    static Poker *_instance;
};

} // namespace esp_brookesia::apps
