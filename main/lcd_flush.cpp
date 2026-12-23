#include "lcd_flush.hpp"
#include "control_panel.hpp"
#include "esp_lcd_panel_ops.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_lv_adapter.h"
#include "esp_memory_utils.h"
#include "esp_timer.h"
#include <atomic>
#include <cstring>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lcd_flush_bounce.hpp"
#include "lcd_flush_copy.hpp"
#include "lcd_flush_frame.hpp"
#include "lcd_flush_redraw.hpp"
#include "lcd_flush_split.hpp"
#include "lcd_io.hpp"

namespace {

const char *TAG = "LcdFlush";

std::atomic<esp_lcd_panel_handle_t> s_panel{nullptr};
std::atomic<const char *> s_log_what{nullptr};
lv_display_t *s_disp = nullptr;

// ---------- the per frame timing log (LVGL task) ----------

// A frame is one LVGL refresh (its first flush to its last), or one control panel tick (lcd_flush_frame_begin to
// _end: the sheet's own rows, the app's rows from the screen copy and any rows LVGL draws for it). Frames with the control panel on them are logged,
// and the one after them (the one that takes the dim away), each once its last transfer has ended (log_cb).
constexpr int LOG_RING = 8;
constexpr uint32_t LOG_GIVE_UP_MS = 200;
struct Logged {
    lcd_flush::FrameStats f;
    const char *what;
    uint32_t closed_ms;
};
Logged s_log[LOG_RING];
int s_log_tail = 0;
int s_log_n = 0;
lcd_flush::FrameStats s_frame;
bool s_explicit = false;
bool s_log_next = false;

// ---------- the bounce buffers and redraws ----------

// Two internal DMA buffers PSRAM rows go out through (lcd_flush_bounce.hpp), made once in lcd_flush_install; the
// lock keeps their turns whole if two tasks ever sent PSRAM rows at once (today only the LVGL task does).
uint8_t *s_bounce[2] = {};
int s_bounce_next = 0;
SemaphoreHandle_t s_bounce_lock = nullptr;

// The screen as LVGL last sent it (lcd_flush_copy.hpp): 460800 bytes of PSRAM, made once in lcd_flush_install. The
// control panel sends the app's rows from it, so LVGL never draws the app again while the sheet slides.
lcd_flush::ScreenCopy s_copy;

// Who sends a call's rows: LVGL's flushes (kept in the copy), the control panel's own rows (the sheet, which the
// painter draws whole, or the app's rows from the copy), or a task that owns the panel (the video player, still
// frames, Cameras: the copy no longer holds those rows).
enum class From { LVGL, SHEET, COPY };

// Areas to draw again after a failed send (LVGL task: the sends LVGL owns and log_cb), and the driver's failure
// count last seen.
lcd_flush::Redraw s_redraw;
uint32_t s_io_failed_seen = 0;

uint32_t now_us(void)
{
    return (uint32_t)esp_timer_get_time();
}

void frame_close(const char *what)
{
    if (!s_frame.open) {
        return;
    }
    bool log = s_frame.panel || s_log_next;
    s_log_next = s_frame.panel;
    if (log) {
        if (s_log_n == LOG_RING) {
            s_log_tail = (s_log_tail + 1) % LOG_RING;
            s_log_n--;
        }
        s_log[(s_log_tail + s_log_n) % LOG_RING] = {s_frame, what, lv_tick_get()};
        s_log_n++;
    }
    s_frame.open = false;
}

// On the LVGL task: a transfer the SPI driver flagged as failed (lcd_io.cpp) took rows nobody can name, so the whole
// screen is drawn again; a failed draw call names its own area. LVGL draws it again once REDRAW_AFTER_MS passed.
void redraw_failed(void)
{
    uint32_t now = lv_tick_get();
    uint32_t io_failed = lcd_io_failed_count();
    if (io_failed != s_io_failed_seen) {
        s_io_failed_seen = io_failed;
        int w = lv_display_get_horizontal_resolution(s_disp);
        int h = lv_display_get_vertical_resolution(s_disp);
        s_redraw.note({0, 0, w - 1, h - 1}, now);
    }
    if (s_redraw.log_first()) {
        ESP_LOGW(TAG, "A send to the panel failed (%u transfers flagged by the SPI driver so far): drawing it again; "
                 "later failures are not logged", (unsigned)io_failed);
    }
    lcd_flush::Area a;
    if (!s_redraw.take(now, &a) || esp_lv_adapter_get_dummy_draw_enabled(s_disp)) {
        return;  // a task that owns the panel (the video player, Cameras) sends every row again itself
    }
    lv_area_t area = {(int32_t)a.x1, (int32_t)a.y1, (int32_t)a.x2, (int32_t)a.y2};
    lv_obj_invalidate_area(lv_display_get_layer_sys(s_disp), &area);
}

void log_cb(lv_timer_t *t)
{
    (void)t;
    redraw_failed();
    while (s_log_n > 0) {
        const Logged &l = s_log[s_log_tail];
        uint32_t end = 0;
        bool known = lcd_io_color_done_at(l.f.last_done, &end);
        if (!known && (lv_tick_get() - l.closed_ms < LOG_GIVE_UP_MS)) {
            return;  // its last strip is still on the bus
        }
        char line[256];
        lcd_flush::format_frame(line, sizeof(line), l.f, known, end, l.what);
        ESP_LOGI(TAG, "%s", line);
        s_log_tail = (s_log_tail + 1) % LOG_RING;
        s_log_n--;
    }
}

// After the last area of a frame went out: the one line of lcd_flush_log_next_frame.
void note_frame(lv_display_t *disp)
{
    if ((s_log_what.load() == nullptr) || !lv_display_flush_is_last(disp)) {
        return;
    }
    const char *what = s_log_what.exchange(nullptr);
    if (what != nullptr) {
        ESP_LOGI(TAG, "%s, drawn at %lld ms since boot", what, (long long)(esp_timer_get_time() / 1000));
    }
}

// ---------- sending ----------

// PSRAM rows through the bounce buffers: each part is copied into internal RAM and the control panel drawn over it
// there, while the bus sends the part before. ESP_ERR_NOT_SUPPORTED when there are no buffers (nothing was sent).
// color_map nullptr: nothing is copied in (the painter draws every pixel of the rows: the sheet's own). keep: the
// rows are LVGL's, kept in the screen copy before the panel is drawn over them.
// from_copy: color_map is the screen copy, read and darkened into each part in one pass.
esp_err_t send_bounced(esp_lcd_panel_handle_t panel, int x_start, int y_start, int x_end, int y_end,
                       const void *color_map, int bytes_per_px, bool keep, bool from_copy, uint32_t *paint_us)
{
    int width = x_end - x_start;
    int rows_per = lcd_flush::bounce_rows(width, bytes_per_px, lcd_flush::BOUNCE_BYTES);
    if ((s_bounce[0] == nullptr) || (rows_per <= 0) || (bytes_per_px != 2)) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    size_t row_bytes = (size_t)width * bytes_per_px;
    const uint8_t *src = (const uint8_t *)color_map;
    xSemaphoreTake(s_bounce_lock, portMAX_DELAY);
    lcd_flush::BounceResult r = lcd_flush::send_bounced(y_start, y_end, rows_per, s_bounce, s_bounce_next,
    [&](uint8_t *buf, int y, int n) {
        if (from_copy) {
            uint32_t p0 = now_us();
            control_panel_compose_from((uint16_t *)buf, (const uint16_t *)(src + (size_t)(y - y_start) * row_bytes),
                                       x_start, y, width, n);
            *paint_us += now_us() - p0;
            return;
        }
        if (src != nullptr) {
            memcpy(buf, src + (size_t)(y - y_start) * row_bytes, (size_t)n * row_bytes);
        }
        if (keep) {
            s_copy.from_lvgl(x_start, x_end, y, n, buf);
        }
        uint32_t p0 = now_us();
        control_panel_compose((uint16_t *)buf, x_start, y, width, n);
        *paint_us += now_us() - p0;
    }, [&](uint8_t *buf, int y, int n) {
        return (int)esp_lcd_panel_draw_bitmap(panel, x_start, y, x_end, y + n, buf);
    });
    xSemaphoreGive(s_bounce_lock);
    return (esp_err_t)r.error;
}

esp_err_t send(lv_display_t *disp, esp_lcd_panel_handle_t panel, int x_start, int y_start, int x_end, int y_end,
               const void *color_map, From from)
{
    s_panel.store(panel);
    // Only the LVGL task's sends are timed (LVGL's flushes and the control panel's rows); the video player,
    // still frames and Cameras send from their own tasks while LVGL's flushes are off.
    bool timed = (disp == s_disp) && !esp_lv_adapter_get_dummy_draw_enabled(disp);
    // LVGL's own flushes go into the screen copy; any other sender's rows leave it (the control panel's own rows
    // are the copy's or all sheet, so they change nothing in it).
    bool keep = (from == From::LVGL) && timed && s_copy.attached();
    if ((from == From::LVGL) && !timed) {
        s_copy.from_other(y_start, y_end);
    }
    bool panel_drawn = control_panel_drawn();
    uint32_t t0 = now_us();
    int width = x_end - x_start;
    int bytes_per_px = lv_color_format_get_size(lv_display_get_color_format(disp));
    bool psram = esp_ptr_external_ram(color_map);
    // Every row on its way to the panel (LVGL's flushes, the video player's strip, still frames, the Cameras view,
    // the control panel's own rows) gets the control panel drawn over it while it shows. The rows are a scratch
    // buffer each sender fills again. PSRAM rows go through the bounce buffers, where the panel is drawn over them.
    uint32_t paint_us = 0;  // in the painter (the "painting the panel" of the frame line)
    bool own = (from != From::LVGL);
    esp_err_t ret = (psram || own) ? send_bounced(panel, x_start, y_start, x_end, y_end, color_map, bytes_per_px, keep,
                                                  from == From::COPY, &paint_us)
                                   : ESP_ERR_NOT_SUPPORTED;
    if (own && (ret == ESP_ERR_NOT_SUPPORTED)) {
        // The control panel's rows need the bounce buffers (the painter may not draw into the copy, and the sheet's
        // own rows have no pixels to send): it has LVGL draw them instead.
        return ret;
    }
    if (ret == ESP_ERR_NOT_SUPPORTED) {
        if (keep && (bytes_per_px == 2)) {
            s_copy.from_lvgl(x_start, x_end, y_start, y_end - y_start, color_map);
        }
        if (bytes_per_px == 2) {
            uint32_t p0 = now_us();
            control_panel_compose((uint16_t *)const_cast<void *>(color_map), x_start, y_start, width, y_end - y_start);
            paint_us += now_us() - p0;
        }
        if (!psram) {
            // Internal RAM rows (the video player's, still frames, Cameras): one call, DMA from where they are.
            ret = esp_lcd_panel_draw_bitmap(panel, x_start, y_start, x_end, y_end, color_map);
        } else {
            // No bounce buffers: the SPI driver copies each call into a new internal block first, so calls of at most
            // 16 KB, retried smaller when even that block is not there.
            size_t row_bytes = (size_t)width * bytes_per_px;
            const uint8_t *src = (const uint8_t *)color_map;
            lcd_flush::ChunkResult result = lcd_flush::draw_in_chunks(y_start, y_end, width, bytes_per_px,
            lcd_flush::MAX_CHUNK_BYTES, [&](int y, int rows) {
                return (int)esp_lcd_panel_draw_bitmap(panel, x_start, y, x_end, y + rows,
                                                      src + (size_t)(y - y_start) * row_bytes);
            }, []() {
                vTaskDelay(pdMS_TO_TICKS(2));
            });
            if (result.error != 0) {
                ESP_LOGW(TAG, "Lost %d of %d rows at x %d to %d, y %d: %s", result.rows_lost, y_end - y_start, x_start,
                         x_end, y_start, esp_err_to_name(result.error));
            }
            ret = result.error;
        }
    }
    if (timed) {
        if (ret != ESP_OK) {
            // LVGL owns the panel, so it draws these rows again (redraw_failed, on this task).
            s_redraw.note({x_start, y_start, x_end - 1, y_end - 1}, lv_tick_get());
        }
        // The transfer this call queued is the next to end (each call first waits for the one before).
        s_frame.strip(t0, now_us(), y_end - y_start, (size_t)width * bytes_per_px * (y_end - y_start),
                      lcd_io_color_done_count() + 1, panel_drawn, paint_us);
    }
    return ret;
}

esp_err_t draw_bitmap(lv_display_t *disp, esp_lcd_panel_handle_t panel, int x_start, int y_start, int x_end,
                      int y_end, const void *color_map, void *user_ctx)
{
    (void)user_ctx;
    esp_err_t ret = send(disp, panel, x_start, y_start, x_end, y_end, color_map, From::LVGL);
    if (ret == ESP_OK) {
        note_frame(disp);
    }
    if (!s_explicit && (disp == s_disp) && lv_display_flush_is_last(disp) &&
        !esp_lv_adapter_get_dummy_draw_enabled(disp)) {
        frame_close("LVGL");
    }
    return ret;
}

} // namespace

bool lcd_flush_install(lv_display_t *disp)
{
    esp_lv_adapter_draw_bitmap_callbacks_t cbs = {};
    cbs.custom_draw_bitmap = draw_bitmap;
    s_bounce_lock = xSemaphoreCreateMutex();
    for (uint8_t *&buf : s_bounce) {
        buf = (uint8_t *)heap_caps_aligned_alloc(4, lcd_flush::BOUNCE_BYTES, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    }
    if ((s_bounce[0] == nullptr) || (s_bounce[1] == nullptr) || (s_bounce_lock == nullptr)) {
        for (uint8_t *&buf : s_bounce) {
            heap_caps_free(buf);
            buf = nullptr;
        }
        ESP_LOGW(TAG, "No internal RAM for the display's bounce buffers: PSRAM rows go in 16 KB calls the driver "
                 "copies");
    } else {
        // After the video frame pool (main.cpp reserves it first, while PSRAM is in one piece).
        uint16_t *copy = (uint16_t *)heap_caps_aligned_alloc(64, lcd_flush::ScreenCopy::BYTES,
                                                             MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        s_copy.attach(copy);
        if (copy == nullptr) {
            ESP_LOGW(TAG, "No PSRAM for the screen copy: LVGL draws the app under the control panel again");
        } else {
            ESP_LOGI(TAG, "Screen copy for the control panel: %u bytes of PSRAM, PSRAM free %u (largest block %u)",
                     (unsigned)lcd_flush::ScreenCopy::BYTES, (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                     (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
        }
        ESP_LOGI(TAG, "PSRAM rows go to the panel through 2 internal buffers of %d rows (%u bytes each), internal "
                 "free %u (largest block %u)", lcd_flush::BOUNCE_ROWS, (unsigned)lcd_flush::BOUNCE_BYTES,
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
    }
    esp_err_t ret = esp_lv_adapter_lock(-1);
    if (ret == ESP_OK) {
        s_disp = disp;
        ret = esp_lv_adapter_set_draw_bitmap_callbacks(disp, &cbs, nullptr);
        if (lv_timer_create(log_cb, 30, nullptr) == nullptr) {
            ESP_LOGW(TAG, "No timer for the frame log");
        }
        esp_lv_adapter_unlock();
    }
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Could not install the flush: %s", esp_err_to_name(ret));
        return false;
    }
    return true;
}

esp_lcd_panel_handle_t lcd_flush_panel(void)
{
    return s_panel.load();
}

void lcd_flush_log_next_frame(const char *what)
{
    s_log_what.store(what);
}

void lcd_flush_frame_begin(void)
{
    frame_close("LVGL");
    s_explicit = true;
}

bool lcd_flush_send_sheet(int y, int rows)
{
    esp_lcd_panel_handle_t panel = s_panel.load();
    if ((s_disp == nullptr) || (panel == nullptr) || (rows <= 0)) {
        return false;
    }
    int width = lv_display_get_horizontal_resolution(s_disp);
    return send(s_disp, panel, 0, y, width, y + rows, nullptr, From::SHEET) == ESP_OK;
}

int lcd_flush_copy_run(int y, int y1, bool *held)
{
    return s_copy.run(y, y1, held);
}

bool lcd_flush_send_copy(int y, int rows)
{
    esp_lcd_panel_handle_t panel = s_panel.load();
    if ((s_disp == nullptr) || (panel == nullptr) || (rows <= 0) || !s_copy.holds(y, y + rows) ||
        (lv_display_get_horizontal_resolution(s_disp) != lcd_flush::ScreenCopy::W)) {
        return false;
    }
    return send(s_disp, panel, 0, y, lcd_flush::ScreenCopy::W, y + rows, s_copy.row(y), From::COPY) == ESP_OK;
}

void lcd_flush_frame_end(void)
{
    s_explicit = false;
    frame_close("control panel");
}
