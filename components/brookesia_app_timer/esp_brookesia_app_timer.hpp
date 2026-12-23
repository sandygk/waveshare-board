#pragma once

#include "systems/phone/esp_brookesia_phone_app.hpp"
#include "sleep_logic.hpp"

namespace esp_brookesia::apps {

// True while the Timer is set or paused (not counting down, not ringing): the screen may turn off when
// idle (screen_idle). Meaningful while the Timer is the app on screen; call it on the LVGL task.
bool timer_app_lets_screen_off(void);

// Before the board powers off, with the Timer on screen (LVGL task): what to save. False unless it is set or
// paused.
bool timer_app_snapshot(sleep_logic::TimerSave *out);

// After a power on (LVGL task): the next time the Timer opens it starts from this instead of the saved minutes.
void timer_app_restore_next_open(const sleep_logic::TimerSave &save);

class Timer: public systems::phone::App {
public:
    static Timer *requestInstance(bool use_status_bar = false, bool use_navigation_bar = false);

    ~Timer();

protected:
    Timer(bool use_status_bar, bool use_navigation_bar);

    bool run(void) override;
    bool back(void) override;
    bool close(void) override;
    bool pause(void) override;
    bool resume(void) override;

private:
    static Timer *_instance;
};

} // namespace esp_brookesia::apps
