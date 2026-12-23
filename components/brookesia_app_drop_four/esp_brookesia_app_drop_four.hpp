#pragma once

#include "systems/phone/esp_brookesia_phone_app.hpp"

namespace esp_brookesia::apps {

// 4 in a Row: four in a row on a 7 by 6 grid, two players on one board or one against the board (Easy, Medium,
// Hard), played with the three keys only (drop_ui.hpp has the keys). The rules and the board's player are in
// drop_logic.hpp, the drawing in drop_paint.hpp.
class DropFour: public systems::phone::App {
public:
    static DropFour *requestInstance(bool use_status_bar = false, bool use_navigation_bar = false);

    ~DropFour();

protected:
    DropFour(bool use_status_bar, bool use_navigation_bar);

    bool run(void) override;
    bool back(void) override;
    bool close(void) override;
    bool pause(void) override;
    bool resume(void) override;

private:
    static DropFour *_instance;
};

} // namespace esp_brookesia::apps
