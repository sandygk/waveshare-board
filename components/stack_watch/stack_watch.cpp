#include "stack_watch.hpp"
#include <cstring>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lvgl.h"

namespace {

const char *TAG = "LvglStack";
constexpr uint32_t STEP_BYTES = 128;
uint32_t s_reported = UINT32_MAX;

bool on_lvgl_task(void)
{
    const char *name = pcTaskGetName(nullptr);
    return (name != nullptr) && (strcmp(name, "lvgl") == 0);
}

void check(const char *when, bool always)
{
    if (!on_lvgl_task()) {
        return;
    }
    uint32_t free_bytes = (uint32_t)uxTaskGetStackHighWaterMark(nullptr);
    bool new_low = (s_reported == UINT32_MAX) || (free_bytes + STEP_BYTES <= s_reported);
    if (new_low) {
        s_reported = free_bytes;
    }
    if (new_low || always) {
        ESP_LOGI(TAG, "LVGL task stack: lowest free %u bytes so far (%s)", (unsigned)free_bytes, when);
    }
}

void timer_cb(lv_timer_t *t)
{
    (void)t;
    check("periodic check", false);
}

} // namespace

void stack_watch_start(void)
{
    lv_timer_create(timer_cb, 1000, nullptr);
}

void stack_watch_note(const char *when)
{
    check(when, true);
}
