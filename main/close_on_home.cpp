#include "close_on_home.hpp"
#include <vector>
#include "close_on_home_plan.hpp"
#include "esp_heap_caps.h"
#include "esp_log.h"

using namespace esp_brookesia::systems;

namespace {

const char *TAG = "CloseOnHome";

// Brookesia pauses an app on home and keeps it open; the check runs from an LVGL timer and before each frame LVGL
// draws, so it never lands inside Brookesia's own pause or close. Before each frame: the first launcher frame after
// home comes after the app closed, so the launcher can take back the video frame for its wallpaper before that frame
// draws (launcher_folders.cpp, whose check runs after this one). The timer covers the times no frame is drawn.
constexpr uint32_t CHECK_MS = 100;

phone::Phone *s_phone = nullptr;

void check(phone::Phone *phone)
{
    base::Manager &manager = phone->getManager();
    int count = manager.getRunningAppCount();
    if (count == 0) {
        return;
    }
    std::vector<int> running;
    for (int i = 0; i < count; i++) {
        base::App *app = manager.getRunningAppByIdenx(i);
        if (app != nullptr) {
            running.push_back(app->getId());
        }
    }
    base::App *active = manager.getActiveApp();
    CloseOnHomePlan plan = plan_close_on_home(running, (active != nullptr) ? active->getId() : -1);
    for (int id : plan.close) {
        ESP_LOGI(TAG, "Closing app %d, it left the screen", id);
        base::Context::AppEventData event = {
            .id = id,
            .type = base::Context::AppEventType::STOP,
            .data = nullptr,
        };
        if (!phone->sendAppEvent(&event)) {
            ESP_LOGE(TAG, "Could not close app %d", id);
        }
        // With the app gone, what it left behind shows here: each close should come back to the same numbers.
        ESP_LOGI(TAG, "Closed app %d: PSRAM free %u (largest block %u), internal free %u (largest block %u)", id,
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
    }
}

void check_cb(lv_timer_t *t)
{
    check((phone::Phone *)lv_timer_get_user_data(t));
}

void refr_start_cb(lv_event_t *e)
{
    (void)e;
    check(s_phone);
}

} // namespace

bool close_on_home_start(phone::Phone *phone)
{
    lv_display_t *disp = lv_display_get_default();
    if ((phone == nullptr) || (disp == nullptr)) {
        return false;
    }
    s_phone = phone;
    lv_display_add_event_cb(disp, refr_start_cb, LV_EVENT_REFR_START, nullptr);
    return lv_timer_create(check_cb, CHECK_MS, phone) != nullptr;
}
