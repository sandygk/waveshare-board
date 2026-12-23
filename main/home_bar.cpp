#include "home_bar.hpp"
#include "esp_log.h"
#include "home_bar_rule.hpp"

using namespace esp_brookesia::systems;
using phone::Gesture;

namespace {

const char *TAG = "HomeBar";

// Poker's tick, which ran this rule before every app had it: the touch is read and the 3 s counted every 15 ms.
constexpr uint32_t TICK_MS = 15;

phone::Phone *s_phone = nullptr;
HomeBarRule s_rule;

void update(void)
{
    Gesture *gesture = s_phone->getManager().getGesture();
    if (gesture == nullptr) {
        return;
    }
    base::App *active = s_phone->getManager().getActiveApp();
    int app = (active != nullptr) ? active->getId() : HOME_BAR_LAUNCHER;
    bool touch_down = false;
    for (lv_indev_t *d = lv_indev_get_next(nullptr); d != nullptr; d = lv_indev_get_next(d)) {
        if ((lv_indev_get_type(d) == LV_INDEV_TYPE_POINTER) && (lv_indev_get_state(d) == LV_INDEV_STATE_PRESSED)) {
            touch_down = true;
        }
    }
    bool visible = gesture->checkIndicatorBarVisible(Gesture::IndicatorBarType::BOTTOM);
    bool springing = gesture->checkIndicatorBarScaleBackAnimRunning(Gesture::IndicatorBarType::BOTTOM);
    BarAct act = s_rule.update(lv_tick_get(), app, touch_down, visible, springing);
    if (act == BarAct::SHOW) {
        gesture->setIndicatorBarVisible(Gesture::IndicatorBarType::BOTTOM, true);
    } else if (act == BarAct::HIDE) {
        // Only on the launcher is the bar hidden while it springs back: the spring stops first, so it does not go on
        // sizing a hidden bar.
        if (springing) {
            gesture->controlIndicatorBarScaleBackAnim(Gesture::IndicatorBarType::BOTTOM, false);
        }
        gesture->setIndicatorBarVisible(Gesture::IndicatorBarType::BOTTOM, false);
    }
}

void tick_cb(lv_timer_t *t)
{
    (void)t;
    update();
}

// Brookesia shows the bar on every screen change, in the same pass of the LVGL task that loads the app's
// screen. Checking again before LVGL draws a frame hides it before the app's first frame shows it.
void refr_start_cb(lv_event_t *e)
{
    (void)e;
    update();
}

} // namespace

bool home_bar_start(phone::Phone *phone)
{
    lv_display_t *disp = lv_display_get_default();
    if ((phone == nullptr) || (disp == nullptr) || (phone->getManager().getGesture() == nullptr)) {
        ESP_LOGW(TAG, "No gesture or display: Brookesia's home bar stays as it is");
        return false;
    }
    s_phone = phone;
    if (lv_timer_create(tick_cb, TICK_MS, nullptr) == nullptr) {
        s_phone = nullptr;
        return false;
    }
    lv_display_add_event_cb(disp, refr_start_cb, LV_EVENT_REFR_START, nullptr);
    ESP_LOGI(TAG, "Home bar off on the launcher; in every app hidden, shown while a finger is down and for %u ms "
             "after it lifts", (unsigned)HOME_BAR_SHOW_MS);
    return true;
}
