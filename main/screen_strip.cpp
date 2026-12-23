#include "screen_strip.hpp"
#include "esp_lv_adapter.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "lvgl.h"
#include "lvgl_private.h"

namespace {

struct Shot {
    lv_display_t *disp;
    int32_t width;
    int32_t y0;
    int32_t rows;
    lv_draw_buf_t *buf;
};

Shot s_shot;
SemaphoreHandle_t s_done = nullptr;

// Renders the rows of the strip (bottom layer, active screen, top and system layers, as the display refresh
// does) into its buffer, the way lv_snapshot renders one object.
void render(Shot *shot)
{
    lv_display_t *disp = shot->disp;
    lv_area_t area = {0, shot->y0, shot->width - 1, shot->y0 + shot->rows - 1};
    lv_draw_buf_clear(shot->buf, nullptr);

    lv_layer_t layer;
    lv_layer_init(&layer);
    layer.draw_buf = shot->buf;
    layer.buf_area = area;
    layer.color_format = LV_COLOR_FORMAT_RGB565;
    layer._clip_area = area;
    layer.phy_clip_area = area;

    lv_display_t *disp_old = lv_refr_get_disp_refreshing();
    lv_layer_t *layer_old = disp->layer_head;
    disp->layer_head = &layer;
    lv_refr_set_disp_refreshing(disp);
    lv_obj_t *objs[] = {lv_display_get_layer_bottom(disp), lv_display_get_screen_active(disp),
                        lv_display_get_layer_top(disp), lv_display_get_layer_sys(disp)
                       };
    for (lv_obj_t *obj : objs) {
        if (obj != nullptr) {
            lv_obj_refr(&layer, obj);
        }
    }
    while (layer.draw_task_head) {
        lv_draw_dispatch_wait_for_request();
        lv_draw_dispatch();
    }
    disp->layer_head = layer_old;
    lv_refr_set_disp_refreshing(disp_old);
}

void on_lvgl(void *arg)
{
    Shot *shot = (Shot *)arg;
    shot->buf = lv_draw_buf_create(shot->width, shot->rows, LV_COLOR_FORMAT_RGB565, 0);
    if (shot->buf != nullptr) {
        render(shot);
    }
    xSemaphoreGive(s_done);
}

} // namespace

bool screen_strip_size(int *width, int *height)
{
    lv_display_t *disp = lv_display_get_default();
    if (disp == nullptr) {
        return false;
    }
    *width = lv_display_get_horizontal_resolution(disp);
    *height = lv_display_get_vertical_resolution(disp);
    return true;
}

const uint8_t *screen_strip_take(int y0, int rows, size_t *stride)
{
    if (s_shot.buf != nullptr) {
        return nullptr;
    }
    if (s_done == nullptr) {
        s_done = xSemaphoreCreateBinary();
        if (s_done == nullptr) {
            return nullptr;
        }
    }
    lv_display_t *disp = lv_display_get_default();
    if (disp == nullptr) {
        return nullptr;
    }
    s_shot = {disp, lv_display_get_horizontal_resolution(disp), y0, rows, nullptr};
    // The strip is rendered on the LVGL task (lv_async_call), so the caller's small stack never runs widget
    // draw code.
    if (esp_lv_adapter_lock(-1) != ESP_OK) {
        return nullptr;
    }
    lv_result_t queued = lv_async_call(on_lvgl, &s_shot);
    esp_lv_adapter_unlock();
    if (queued != LV_RESULT_OK) {
        return nullptr;
    }
    xSemaphoreTake(s_done, portMAX_DELAY);
    if (s_shot.buf == nullptr) {
        return nullptr;
    }
    *stride = s_shot.buf->header.stride;
    return s_shot.buf->data;
}

void screen_strip_release(void)
{
    if (s_shot.buf == nullptr) {
        return;
    }
    if (esp_lv_adapter_lock(-1) == ESP_OK) {
        lv_draw_buf_destroy(s_shot.buf);
        esp_lv_adapter_unlock();
    }
    s_shot.buf = nullptr;
}
