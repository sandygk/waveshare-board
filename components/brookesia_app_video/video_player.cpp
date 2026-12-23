#include "video_player.hpp"
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <strings.h>
#include <string>
#include <new>
#include "bsp/esp-bsp.h"
#include "control_panel.hpp"
#include "display_brightness.hpp"
#include "esp_heap_caps.h"
#include "esp_jpeg_dec.h"
#include "esp_log.h"
#include "esp_lv_adapter.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/queue.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "frame_pool.hpp"
#include "orientation.hpp"
#include "player_memory.hpp"
#include "show_gate.hpp"
#include "still_frame.hpp"
#include "stack_watch.hpp"
#include "video_overlay.hpp"
#include "video_source.hpp"

namespace esp_brookesia::apps::video {

namespace {

const char *TAG = "VideoPlayer";

constexpr int SCREEN_W = BSP_LCD_H_RES;
constexpr int SCREEN_H = BSP_LCD_V_RES;
constexpr int SLOT_COUNT = 4;
constexpr size_t SLOT_BYTES = 128 * 1024;
constexpr int DECODERS = 2;
// The largest decoded frame: the screen size in RGB565. Every output frame of the pool has this size.
constexpr size_t OUT_BYTES = (size_t)SCREEN_W * SCREEN_H * sizeof(uint16_t);
constexpr int TASK_COUNT = DECODERS + 2;
constexpr int QUEUE_WAIT_MS = 50;
constexpr int STOP_WAIT_MS = 2000;
constexpr int64_t STATS_PERIOD_US = 5 * 1000 * 1000;
constexpr int64_t FPS_WINDOW_US = 1000 * 1000;
constexpr int PAUSE_BOX = 96;
constexpr int PROBE_TRIES = 8;
constexpr int TEXT_SCALE = 3;
constexpr int TEXT_PAD = 6;
constexpr int TEXT_INSET = 24;

constexpr EventBits_t BIT_READER = BIT0;
constexpr EventBits_t BIT_DECODER0 = BIT1;
constexpr EventBits_t BIT_SHOW = BIT3;

constexpr int TASK_READER = 0;
constexpr int TASK_DECODER0 = 1;
constexpr int TASK_SHOW = TASK_DECODER0 + DECODERS;

struct Slot {
    uint8_t *data;
    int len;
    uint32_t index;
    uint32_t gen;
};

struct Out {
    uint16_t *px;
    bool ok;
    uint32_t index;
    uint32_t gen;
};

struct Player;

struct DecoderArg {
    Player *player;
    int id;
};

struct Player {
    lv_display_t *disp = nullptr;
    FrameSource source;
    int w = 0;
    int h = 0;
    int x0 = 0;
    int y0 = 0;
    uint32_t frame_us = FrameSource::DEFAULT_FRAME_US;
    Slot slots[SLOT_COUNT] = {};
    Out outs[DECODERS] = {};
    uint16_t *strip = nullptr;
    int strip_lines = 0;
    int decoders = 0;
    bool dummy_draw = false;
    TaskHandle_t tasks[TASK_COUNT] = {};
    QueueHandle_t slot_free = nullptr;
    QueueHandle_t slot_full[DECODERS] = {};
    QueueHandle_t out_free[DECODERS] = {};
    QueueHandle_t out_full[DECODERS] = {};
    EventGroupHandle_t done = nullptr;
    EventBits_t started = 0;
    DecoderArg dec_args[DECODERS] = {};
    std::atomic<bool> stop{false};
    std::atomic<bool> paused{false};
    std::atomic<uint32_t> dec_us{0};
    std::atomic<uint32_t> dec_count{0};
    std::atomic<uint32_t> dec_fail{0};
    std::atomic<uint32_t> read_us{0};
    std::atomic<uint32_t> read_count{0};
    bool show_fps = true;
    bool loop = true;
    std::mutex switch_lock;
    std::string switch_path;
    std::atomic<bool> switch_req{false};
    std::atomic<uint32_t> gen{0};
    std::atomic<bool> source_ended{false};
    std::atomic<bool> open_failed{false};
    std::atomic<uint32_t> pushed{0};
    std::atomic<uint32_t> shown{0};
    std::atomic<uint32_t> shown_gen{0};
};

Player *s_player = nullptr;
// A player whose tasks did not stop in STOP_WAIT_MS. It still holds the pool; the next start tries again.
Player *s_stuck = nullptr;
FramePool<SLOT_COUNT, DECODERS> s_pool;
std::atomic<Overlay *> s_overlay{nullptr};

// The file the reader has open, for player_uses_file() (the SD upload's rm).
std::mutex s_open_lock;
std::string s_open_path;

void set_open_path(const char *path)
{
    std::lock_guard<std::mutex> guard(s_open_lock);
    s_open_path = (path != nullptr) ? path : "";
}

const uint8_t GLYPHS[][7] = {
    {0x0E, 0x11, 0x13, 0x15, 0x19, 0x11, 0x0E},
    {0x04, 0x0C, 0x04, 0x04, 0x04, 0x04, 0x0E},
    {0x0E, 0x11, 0x01, 0x02, 0x04, 0x08, 0x1F},
    {0x1E, 0x01, 0x01, 0x0E, 0x01, 0x01, 0x1E},
    {0x02, 0x06, 0x0A, 0x12, 0x1F, 0x02, 0x02},
    {0x1F, 0x10, 0x1E, 0x01, 0x01, 0x11, 0x0E},
    {0x06, 0x08, 0x10, 0x1E, 0x11, 0x11, 0x0E},
    {0x1F, 0x01, 0x02, 0x04, 0x08, 0x08, 0x08},
    {0x0E, 0x11, 0x11, 0x0E, 0x11, 0x11, 0x0E},
    {0x0E, 0x11, 0x11, 0x0F, 0x01, 0x02, 0x0C},
    {0x00, 0x00, 0x00, 0x00, 0x00, 0x0C, 0x0C},
    {0x06, 0x09, 0x08, 0x1C, 0x08, 0x08, 0x08},
    {0x00, 0x00, 0x1E, 0x11, 0x1E, 0x10, 0x10},
    {0x00, 0x00, 0x0F, 0x10, 0x0E, 0x01, 0x1E},
    {0x00, 0x00, 0x00, 0x1F, 0x00, 0x00, 0x00},
};

int glyph_index(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    switch (c) {
    case '.':
        return 10;
    case 'f':
        return 11;
    case 'p':
        return 12;
    case 's':
        return 13;
    case '-':
        return 14;
    default:
        return -1;
    }
}

constexpr uint16_t be16(uint16_t c)
{
    return (uint16_t)((c >> 8) | (c << 8));
}

constexpr uint16_t COLOR_WHITE = be16(0xFFFF);
constexpr uint16_t COLOR_BOX = be16(0x18E3);

void fill_rect(uint16_t *px, int stride, int x, int y, int w, int h, uint16_t color)
{
    for (int row = y; row < y + h; row++) {
        uint16_t *p = px + row * stride + x;
        for (int i = 0; i < w; i++) {
            p[i] = color;
        }
    }
}

void draw_text(uint16_t *px, int stride, int frame_h, const char *text)
{
    int count = (int)strlen(text);
    int adv = 6 * TEXT_SCALE;
    int text_w = count * adv - TEXT_SCALE;
    int box_w = text_w + 2 * TEXT_PAD;
    int box_h = 7 * TEXT_SCALE + 2 * TEXT_PAD;
    int x = stride - box_w - TEXT_INSET;
    int y = TEXT_INSET;
    if (x < 0 || y + box_h > frame_h) {
        return;
    }
    fill_rect(px, stride, x, y, box_w, box_h, COLOR_BOX);
    for (int c = 0; c < count; c++) {
        int g = glyph_index(text[c]);
        if (g < 0) {
            continue;
        }
        int gx = x + TEXT_PAD + c * adv;
        for (int row = 0; row < 7; row++) {
            uint8_t bits = GLYPHS[g][row];
            for (int col = 0; col < 5; col++) {
                if (bits & (0x10 >> col)) {
                    fill_rect(px, stride, gx + col * TEXT_SCALE, y + TEXT_PAD + row * TEXT_SCALE,
                              TEXT_SCALE, TEXT_SCALE, COLOR_WHITE);
                }
            }
        }
    }
}

bool decode_jpeg(const uint8_t *data, int len, uint16_t *out, int w, int h, int *got_w, int *got_h,
                 int *out_len)
{
    jpeg_dec_config_t cfg = {};
    cfg.output_type = JPEG_PIXEL_FORMAT_RGB565_BE;
    cfg.rotate = JPEG_ROTATE_0D;
    jpeg_dec_handle_t dec = nullptr;
    if ((jpeg_dec_open(&cfg, &dec) != JPEG_ERR_OK) || (dec == nullptr)) {
        return false;
    }
    jpeg_dec_io_t io = {};
    io.inbuf = (uint8_t *)data;
    io.inbuf_len = len;
    jpeg_dec_header_info_t info = {};
    bool ok = (jpeg_dec_parse_header(dec, &io, &info) == JPEG_ERR_OK);
    if (ok && (got_w != nullptr)) {
        *got_w = info.width;
        *got_h = info.height;
        *out_len = 0;
        ok = (jpeg_dec_get_outbuf_len(dec, out_len) == JPEG_ERR_OK);
    }
    if (ok && (out != nullptr)) {
        ok = (info.width == w) && (info.height == h);
        if (ok) {
            io.outbuf = (uint8_t *)out;
            ok = (jpeg_dec_process(dec, &io) == JPEG_ERR_OK);
        }
    }
    jpeg_dec_close(dec);
    return ok;
}

bool blit(Player *p, const uint16_t *src, int x, int y, int w, int h)
{
    int strip_rows = (p->strip_lines * SCREEN_W / w) & ~1;
    for (int row = 0; row < h; row += strip_rows) {
        int lines = std::min(strip_rows, h - row);
        if (src != nullptr) {
            memcpy(p->strip, src + row * w, (size_t)lines * w * sizeof(uint16_t));
            Overlay *overlay = s_overlay.load();
            if (overlay != nullptr) {
                overlay->compose(p->strip, x, y + row, w, lines);
            }
        } else {
            // Black, again for each part: the draw call draws the control panel into the strip it sends.
            memset(p->strip, 0, (size_t)lines * w * sizeof(uint16_t));
        }
        esp_err_t ret = esp_lv_adapter_dummy_draw_blit(p->disp, x, y + row, x + w, y + row + lines, p->strip, true);
        if (ret != ESP_OK) {
            ESP_LOGE(TAG, "Blit failed: %s", esp_err_to_name(ret));
            return false;
        }
    }
    return true;
}

void clear_screen(Player *p)
{
    blit(p, nullptr, 0, 0, SCREEN_W, SCREEN_H);
}

// The black bars round a video smaller than the screen, in rows [0, rows): the control panel changed over them and
// the frames only cover the video's own rectangle.
void blit_bars(Player *p, int rows)
{
    int top = std::min(p->y0, rows);
    if (top > 0) {
        blit(p, nullptr, 0, 0, SCREEN_W, top);
    }
    int side_end = std::min(p->y0 + p->h, rows);
    if ((side_end > p->y0) && (p->x0 > 0)) {
        blit(p, nullptr, 0, p->y0, p->x0, side_end - p->y0);
        blit(p, nullptr, p->x0 + p->w, p->y0, SCREEN_W - (p->x0 + p->w), side_end - p->y0);
    }
    int bottom = p->y0 + p->h;
    if (rows > bottom) {
        blit(p, nullptr, 0, bottom, SCREEN_W, rows - bottom);
    }
}

void draw_pause_icon(Player *p)
{
    uint16_t *px = p->strip;
    int bar_w = 20;
    int bar_h = 56;
    int gap = 16;
    int bx = (PAUSE_BOX - (2 * bar_w + gap)) / 2;
    int by = (PAUSE_BOX - bar_h) / 2;
    int x = (p->x0 + (p->w - PAUSE_BOX) / 2) & ~1;
    int y = (p->y0 + (p->h - PAUSE_BOX) / 2) & ~1;
    int band = pause_band_rows(SCREEN_W * p->strip_lines, PAUSE_BOX);
    for (int r0 = 0; r0 < PAUSE_BOX; r0 += band) {
        int rows = std::min(band, PAUSE_BOX - r0);
        fill_rect(px, PAUSE_BOX, 0, 0, PAUSE_BOX, rows, COLOR_BOX);
        int top = std::max(by, r0);
        int bottom = std::min(by + bar_h, r0 + rows);
        if (top < bottom) {
            fill_rect(px, PAUSE_BOX, bx, top - r0, bar_w, bottom - top, COLOR_WHITE);
            fill_rect(px, PAUSE_BOX, bx + bar_w + gap, top - r0, bar_w, bottom - top, COLOR_WHITE);
        }
        esp_lv_adapter_dummy_draw_blit(p->disp, x, y + r0, x + PAUSE_BOX, y + r0 + rows, px, true);
    }
}

template <typename T>
bool queue_get(Player *p, QueueHandle_t q, T **item)
{
    while (!p->stop.load()) {
        if (xQueueReceive(q, item, pdMS_TO_TICKS(QUEUE_WAIT_MS)) == pdTRUE) {
            return true;
        }
    }
    return false;
}

template <typename T>
bool queue_put(Player *p, QueueHandle_t q, T *item)
{
    while (!p->stop.load()) {
        if (xQueueSend(q, &item, pdMS_TO_TICKS(QUEUE_WAIT_MS)) == pdTRUE) {
            return true;
        }
    }
    return false;
}

bool switch_source(Player *p, uint32_t *gen)
{
    std::string path;
    {
        std::lock_guard<std::mutex> guard(p->switch_lock);
        path = p->switch_path;
        *gen = p->gen.load();
        p->switch_req.store(false);
    }
    p->source.close();
    set_open_path(nullptr);
    p->source.setLoop(p->loop);
    bool ok = p->source.openFile(path.c_str());
    set_open_path(ok ? path.c_str() : nullptr);
    if (!ok) {
        ESP_LOGE(TAG, "Could not open %s", path.c_str());
    } else {
        ESP_LOGI(TAG, "Now playing %s", path.c_str());
    }
    p->open_failed.store(!ok);
    p->source_ended.store(!ok);
    return ok;
}

void reader_task(void *arg)
{
    Player *p = (Player *)arg;
    uint32_t index = 0;
    uint32_t gen = p->gen.load();
    bool reported = false;
    Slot *slot = nullptr;
    while (queue_get(p, p->slot_free, &slot)) {
        if (p->switch_req.load()) {
            switch_source(p, &gen);
            reported = false;
        }
        if (p->source_ended.load()) {
            xQueueSend(p->slot_free, &slot, portMAX_DELAY);
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        int64_t t0 = esp_timer_get_time();
        int len = p->source.next(slot->data, SLOT_BYTES);
        if (len == FrameSource::END) {
            p->source_ended.store(true);
            xQueueSend(p->slot_free, &slot, portMAX_DELAY);
            continue;
        }
        p->read_us += (uint32_t)(esp_timer_get_time() - t0);
        p->read_count++;
        if (len < 0) {
            if (!reported) {
                ESP_LOGE(TAG, "Read failed: no more frames in the source");
                reported = true;
            }
            len = 0;
            vTaskDelay(pdMS_TO_TICKS(100));
        }
        slot->len = len;
        slot->index = index;
        slot->gen = gen;
        if (!queue_put(p, p->slot_full[index % p->decoders], slot)) {
            break;
        }
        index++;
        p->pushed.store(index);
    }
    xEventGroupSetBits(p->done, BIT_READER);
    vTaskSuspend(nullptr);
}

void decoder_task(void *arg)
{
    DecoderArg *da = (DecoderArg *)arg;
    Player *p = da->player;
    int id = da->id;
    Slot *slot = nullptr;
    while (queue_get(p, p->slot_full[id], &slot)) {
        Out *out = nullptr;
        if (!queue_get(p, p->out_free[id], &out)) {
            break;
        }
        int64_t t0 = esp_timer_get_time();
        out->ok = (slot->len > 0) && decode_jpeg(slot->data, slot->len, out->px, p->w, p->h, nullptr, nullptr, nullptr);
        if (out->ok) {
            p->dec_us += (uint32_t)(esp_timer_get_time() - t0);
            p->dec_count++;
        } else {
            p->dec_fail++;
        }
        out->index = slot->index;
        out->gen = slot->gen;
        xQueueSend(p->slot_free, &slot, portMAX_DELAY);
        if (!queue_put(p, p->out_full[id], out)) {
            break;
        }
        vTaskDelay(1);
    }
    xEventGroupSetBits(p->done, BIT_DECODER0 << id);
    vTaskSuspend(nullptr);
}

unsigned stack_free(TaskHandle_t task)
{
    return (task != nullptr) ? (unsigned)uxTaskGetStackHighWaterMark(task) : 0;
}

void show_task(void *arg)
{
    Player *p = (Player *)arg;
    clear_screen(p);

    uint32_t index = 0;
    int64_t due = 0;
    int64_t window_start = esp_timer_get_time();
    int window_frames = 0;
    int64_t stats_start = window_start;
    uint32_t stats_frames = 0;
    uint32_t show_us = 0;
    char fps_text[16] = "-- fps";
    bool pause_drawn = false;
    int64_t last_shown = 0;     // when the last frame went out, 0 after a pause
    uint32_t late_frames = 0;   // frames that went out more than half a frame after they were due
    uint32_t longest_gap_us = 0;

    bool full_frame = (p->w == SCREEN_W) && (p->h == SCREEN_H);
    bool dark = false;
    uint32_t panel_seen = 0;
    while (!p->stop.load()) {
        // The screen off and on of screen_idle, sent here while this task owns the panel.
        display_brightness_apply_pending();
        ShowTurn turn = show_turn(display_brightness_screen_off(), p->paused.load());
        if (turn == ShowTurn::DARK) {
            // Nothing goes to the panel, not even a rotation: it keeps the last frame for the wake.
            if (!dark) {
                ESP_LOGI(TAG, "Screen off: the video holds at frame %u", (unsigned)index);
                dark = true;
            }
            due = 0;
            last_shown = 0;
            window_start = esp_timer_get_time();
            window_frames = 0;
            stats_start = window_start;
            stats_frames = 0;
            show_us = 0;
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        if (dark) {
            ESP_LOGI(TAG, "Screen on: the video goes on from frame %u", (unsigned)index);
            dark = false;
        }
        if (orientation_apply_from_owner()) {
            if (!full_frame) {
                clear_screen(p);
            }
            pause_drawn = false;
        }
        // The control panel changed: each frame draws it, but a paused video sends no frames and a small one leaves
        // its bars alone. Paused, the screen goes black under the panel (the frame is gone) with the pause sign.
        int panel_rows = 0;
        if (control_panel_take_repaint(&panel_seen, &panel_rows)) {
            if (turn == ShowTurn::PAUSED) {
                clear_screen(p);
                pause_drawn = false;
            } else if (!full_frame) {
                blit_bars(p, panel_rows);
            }
        }
        if (turn == ShowTurn::PAUSED) {
            if (!pause_drawn) {
                draw_pause_icon(p);
                pause_drawn = true;
            }
            due = 0;
            last_shown = 0;
            window_start = esp_timer_get_time();
            window_frames = 0;
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        }
        pause_drawn = false;

        Out *out = nullptr;
        if (xQueueReceive(p->out_full[index % p->decoders], &out, pdMS_TO_TICKS(QUEUE_WAIT_MS)) != pdTRUE) {
            continue;
        }
        if (out->ok && (out->gen == p->gen.load())) {
            int64_t now = esp_timer_get_time();
            if ((due == 0) || (now > due + 2 * (int64_t)p->frame_us)) {
                due = now;
            }
            if (due > now + 1000) {
                vTaskDelay(pdMS_TO_TICKS((due - now) / 1000));
            }
            if (p->show_fps) {
                draw_text(out->px, p->w, p->h, fps_text);
            }
            int64_t t0 = esp_timer_get_time();
            blit(p, out->px, p->x0, p->y0, p->w, p->h);
            p->shown_gen.store(out->gen);
            int64_t t1 = esp_timer_get_time();
            show_us += (uint32_t)(t1 - t0);
            if (last_shown != 0) {
                uint32_t gap = (uint32_t)(t1 - last_shown);
                longest_gap_us = std::max(longest_gap_us, gap);
                if (gap > p->frame_us + p->frame_us / 2) {
                    late_frames++;
                }
            }
            last_shown = t1;
            stats_frames++;
            window_frames++;
            due += p->frame_us;
            if (t1 - window_start >= FPS_WINDOW_US) {
                float fps = window_frames * 1000000.0f / (float)(t1 - window_start);
                snprintf(fps_text, sizeof(fps_text), "%.1f fps", fps);
                window_start = t1;
                window_frames = 0;
            }
            if (t1 - stats_start >= STATS_PERIOD_US) {
                uint32_t dec_count = p->dec_count.exchange(0);
                uint32_t dec_us = p->dec_us.exchange(0);
                uint32_t read_count = p->read_count.exchange(0);
                uint32_t read_us = p->read_us.exchange(0);
                uint32_t fails = p->dec_fail.exchange(0);
                ESP_LOGI(TAG, "%.1f fps shown (target %.1f), decode %.1f ms, read %.1f ms, draw %.1f ms per frame, "
                         "%u late (longest gap %.1f ms), %u bad frames, internal free %u (largest block %u), PSRAM free %u (largest block %u), "
                         "stack free dec %u/%u show %u read %u",
                         stats_frames * 1000000.0f / (float)(t1 - stats_start),
                         1000000.0f / (float)p->frame_us,
                         dec_count ? dec_us / 1000.0f / dec_count : 0.0f,
                         read_count ? read_us / 1000.0f / read_count : 0.0f,
                         stats_frames ? show_us / 1000.0f / stats_frames : 0.0f, (unsigned)late_frames,
                         longest_gap_us / 1000.0f, (unsigned)fails,
                         (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                         (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                         (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                         (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM),
                         (unsigned)stack_free(p->tasks[TASK_DECODER0]),
                         (unsigned)stack_free(p->tasks[TASK_DECODER0 + 1]),
                         (unsigned)stack_free(p->tasks[TASK_SHOW]), (unsigned)stack_free(p->tasks[TASK_READER]));
                stats_start = t1;
                stats_frames = 0;
                show_us = 0;
                late_frames = 0;
                longest_gap_us = 0;
            }
        }
        xQueueSend(p->out_free[index % p->decoders], &out, portMAX_DELAY);
        index++;
        p->shown.store(index);
    }
    xEventGroupSetBits(p->done, BIT_SHOW);
    vTaskSuspend(nullptr);
}

void destroy(Player *p)
{
    // The read slots and output frames belong to s_pool and stay allocated for the next player.
    if (p->slots[0].data != nullptr) {
        s_pool.release();
    }
    heap_caps_free(p->strip);
    if (p->slot_free) {
        vQueueDelete(p->slot_free);
    }
    for (int i = 0; i < DECODERS; i++) {
        if (p->slot_full[i]) {
            vQueueDelete(p->slot_full[i]);
        }
        if (p->out_full[i]) {
            vQueueDelete(p->out_full[i]);
        }
        if (p->out_free[i]) {
            vQueueDelete(p->out_free[i]);
        }
    }
    if (p->done) {
        vEventGroupDelete(p->done);
    }
    p->source.close();
    delete p;
}

void log_memory(const char *when)
{
    ESP_LOGI(TAG, "Memory %s: internal free %u (largest block %u), internal DMA free %u (largest block %u), "
             "PSRAM free %u (largest block %u)", when, (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
}

bool stop_tasks(Player *p)
{
    p->stop.store(true);
    if (p->started != 0) {
        EventBits_t bits = xEventGroupWaitBits(p->done, p->started, pdFALSE, pdTRUE, pdMS_TO_TICKS(STOP_WAIT_MS));
        if ((bits & p->started) != p->started) {
            return false;
        }
    }
    for (int i = 0; i < TASK_COUNT; i++) {
        if (p->tasks[i] != nullptr) {
            vTaskDeleteWithCaps(p->tasks[i]);
            p->tasks[i] = nullptr;
        }
    }
    p->started = 0;
    return true;
}

// Keeps a player whose tasks did not stop, so the next player_start() can try again and then free it.
void keep_stuck(Player *p)
{
    if (s_stuck == nullptr) {
        s_stuck = p;
        ESP_LOGE(TAG, "Player tasks did not stop in %d ms, keeping their buffers until the next start",
                 STOP_WAIT_MS);
    } else {
        ESP_LOGE(TAG, "Player tasks did not stop in %d ms, leaving their buffers allocated", STOP_WAIT_MS);
    }
}

// True when no stuck player is left: its tasks stopped now and its memory went back.
bool finish_stuck(void)
{
    if (s_stuck == nullptr) {
        return true;
    }
    if (!stop_tasks(s_stuck)) {
        return false;
    }
    destroy(s_stuck);
    s_stuck = nullptr;
    set_open_path(nullptr);
    ESP_LOGW(TAG, "The last player's tasks stopped late, its buffers are free again");
    return true;
}

void release_display(Player *p)
{
    if (p->dummy_draw) {
        esp_lv_adapter_set_dummy_draw(p->disp, false);
        p->dummy_draw = false;
    }
}

bool fail(Player *p, char *error, size_t error_len, const char *message)
{
    set_open_path(nullptr);
    snprintf(error, error_len, "%s", message);
    ESP_LOGE(TAG, "%s", message);
    bool stopped = stop_tasks(p);
    release_display(p);
    if (stopped) {
        destroy(p);
    } else {
        keep_stuck(p);
    }
    return false;
}

bool fail_memory(Player *p, char *error, size_t error_len, const char *what)
{
    char message[128];
    snprintf(message, sizeof(message), "%s (internal RAM %u KB free, largest block %u KB)", what,
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
             (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024));
    log_memory("at the failure");
    return fail(p, error, error_len, message);
}

bool start_task(Player *p, int slot, TaskFunction_t fn, const char *name, uint32_t stack, void *arg,
                UBaseType_t prio, BaseType_t core, EventBits_t bit, bool internal_first = false)
{
    TaskHandle_t handle = nullptr;
    auto create = [&](StackPlace where) {
        UBaseType_t caps = (where == StackPlace::PSRAM) ? (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) :
                           (MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        return xTaskCreatePinnedToCoreWithCaps(fn, name, stack, arg, prio, &handle, core, caps) == pdPASS;
    };
    StackPlace place = internal_first ? create_internal_first(create) : create_with_fallback(create);
    if (place == StackPlace::NONE) {
        ESP_LOGE(TAG, "Could not create task %s (core %d, %u byte stack)", name, (int)core, (unsigned)stack);
        return false;
    }
    if ((place == StackPlace::INTERNAL) && !internal_first) {
        ESP_LOGW(TAG, "Task %s has its stack in internal RAM, PSRAM had no room", name);
    }
    if ((place == StackPlace::PSRAM) && internal_first) {
        ESP_LOGW(TAG, "Task %s has its stack in PSRAM, internal RAM had no room: each panel write allocates "
                 "a little internal DMA RAM", name);
    }
    p->tasks[slot] = handle;
    p->started |= bit;
    return true;
}

void collect_last_lvgl_flush(Player *p)
{
    uint16_t *px = (uint16_t *)heap_caps_calloc(4, sizeof(uint16_t), MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (px == nullptr) {
        return;
    }
    esp_lv_adapter_dummy_draw_blit(p->disp, 0, 0, 2, 2, px, true);
    heap_caps_free(px);
}

} // namespace

bool player_reserve_memory(void)
{
    if (s_pool.reserved()) {
        return true;
    }
    bool ok = s_pool.reserve([](size_t bytes, size_t align) {
        return heap_caps_aligned_alloc(align, bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }, SLOT_BYTES, OUT_BYTES);
    if (ok) {
        ESP_LOGI(TAG, "Reserved %u bytes of PSRAM for video: %d read slots of %u and %d frames of %u, PSRAM free %u "
                 "(largest block %u)", (unsigned)s_pool.total_bytes(), SLOT_COUNT, (unsigned)SLOT_BYTES, DECODERS,
                 (unsigned)OUT_BYTES, (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
    } else {
        ESP_LOGE(TAG, "Could not reserve the video buffers yet (PSRAM free %u, largest block %u), trying again "
                 "when a video starts", (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
    }
    return ok;
}

bool player_lend_buffers(LentBuffers *out)
{
    static_assert(DECODERS == 2, "LentBuffers has two frames");
    static_assert(SLOT_COUNT == 4, "LentBuffers has four slots");
    if ((out == nullptr) || (s_player != nullptr) || !finish_stuck() || !player_reserve_memory() ||
            !s_pool.acquire()) {
        return false;
    }
    for (int i = 0; i < DECODERS; i++) {
        out->frames[i] = s_pool.out(i);
    }
    out->frame_bytes = s_pool.out_bytes();
    for (int i = 0; i < SLOT_COUNT; i++) {
        out->slots[i] = s_pool.slot(i);
    }
    out->slot_count = SLOT_COUNT;
    out->slot_bytes = s_pool.slot_bytes();
    ESP_LOGI(TAG, "Lent the video buffers (%d frames of %u, %d slots of %u)", DECODERS, (unsigned)out->frame_bytes,
             SLOT_COUNT, (unsigned)out->slot_bytes);
    return true;
}

void player_return_buffers(void)
{
    if (s_player == nullptr) {
        s_pool.release();
        ESP_LOGI(TAG, "The video buffers are back");
    }
}

bool player_decode_jpeg_lvgl(const uint8_t *jpeg, size_t len, uint16_t *out, size_t out_bytes, int w, int h)
{
    if ((jpeg == nullptr) || (out == nullptr) || (w <= 0) || (h <= 0) || (out_bytes < (size_t)w * h * 2)) {
        return false;
    }
    jpeg_dec_config_t cfg = DEFAULT_JPEG_DEC_CONFIG();
    cfg.output_type = JPEG_PIXEL_FORMAT_RGB565_LE;
    jpeg_dec_handle_t dec = nullptr;
    if ((jpeg_dec_open(&cfg, &dec) != JPEG_ERR_OK) || (dec == nullptr)) {
        return false;
    }
    jpeg_dec_io_t io = {};
    io.inbuf = (uint8_t *)jpeg;
    io.inbuf_len = (int)len;
    jpeg_dec_header_info_t info = {};
    int out_len = 0;
    bool ok = (jpeg_dec_parse_header(dec, &io, &info) == JPEG_ERR_OK) && (info.width == w) && (info.height == h) &&
              (jpeg_dec_get_outbuf_len(dec, &out_len) == JPEG_ERR_OK) && (out_len > 0) &&
              ((size_t)out_len <= out_bytes);
    if (ok) {
        io.outbuf = (uint8_t *)out;
        ok = (jpeg_dec_process(dec, &io) == JPEG_ERR_OK);
    }
    jpeg_dec_close(dec);
    return ok;
}

bool player_show_still(lv_display_t *disp, const uint16_t *px, int64_t *panel_us, int64_t *rows_us)
{
    if ((disp == nullptr) || (px == nullptr) || (s_player != nullptr) || (s_stuck != nullptr)) {
        return false;
    }
    int64_t t0 = esp_timer_get_time();
    // The display strip a video uses, in internal DMA RAM with the same reserve left for Wi-Fi, only for the
    // few tens of ms the still takes. Each piece is copied in from px and turned into the panel's byte order.
    int lines = 0;
    uint16_t *strip = alloc_strip_keeping([](size_t bytes) {
        return (uint16_t *)heap_caps_malloc(bytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    }, [](uint16_t *s) {
        heap_caps_free(s);
    }, []() {
        return (size_t)heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    }, SCREEN_W, INTERNAL_RESERVE, &lines);
    if (strip == nullptr) {
        ESP_LOGW(TAG, "No internal RAM for the display strip of a still");
        return false;
    }
    struct Ops {
        lv_display_t *disp;
        const uint16_t *px;
        uint16_t *strip;
        int64_t first_us = 0;
        int64_t last_us = 0;
        bool take_panel()
        {
            bool taken = (esp_lv_adapter_set_dummy_draw(disp, true) == ESP_OK);
            if (!taken) {
                ESP_LOGW(TAG, "Could not take over the display for a still");
            }
            return taken;
        }
        bool blit(int y, int n)
        {
            if (first_us == 0) {
                first_us = esp_timer_get_time();
            }
            memcpy(strip, px + (size_t)y * SCREEN_W, (size_t)n * SCREEN_W * sizeof(uint16_t));
            lv_draw_sw_rgb565_swap(strip, (uint32_t)n * SCREEN_W);
            esp_err_t ret = esp_lv_adapter_dummy_draw_blit(disp, 0, y, SCREEN_W, y + n, strip, true);
            if (ret != ESP_OK) {
                ESP_LOGE(TAG, "Still blit failed at row %d: %s", y, esp_err_to_name(ret));
                return false;
            }
            last_us = esp_timer_get_time();
            return true;
        }
        void hold_redraws(bool hold)
        {
            lv_display_enable_invalidation(disp, !hold);
        }
        void give_panel()
        {
            esp_lv_adapter_set_dummy_draw(disp, false);
        }
    } ops{disp, px, strip};
    bool ok = send_still(ops, SCREEN_H, lines);
    heap_caps_free(strip);
    if (panel_us != nullptr) {
        *panel_us = esp_timer_get_time() - t0;
    }
    if (rows_us != nullptr) {
        *rows_us = ops.last_us - ops.first_us;
    }
    return ok;
}

bool player_show_still_shifted(lv_display_t *disp, const uint16_t *px, int ox, int oy, const StillRect *rects, int count,
                               int64_t *panel_us, int64_t *rows_us)
{
    if ((disp == nullptr) || (px == nullptr) || (s_player != nullptr) || (s_stuck != nullptr)) {
        return false;
    }
    int64_t t0 = esp_timer_get_time();
    int lines = 0;
    uint16_t *strip = alloc_strip_keeping([](size_t bytes) {
        return (uint16_t *)heap_caps_malloc(bytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    }, [](uint16_t *s) {
        heap_caps_free(s);
    }, []() {
        return (size_t)heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    }, SCREEN_W, INTERNAL_RESERVE, &lines);
    if (strip == nullptr) {
        ESP_LOGW(TAG, "No internal RAM for the display strip of a shifted still");
        return false;
    }
    const StillRect whole = {0, 0, SCREEN_W - 1, SCREEN_H - 1};
    if ((rects == nullptr) || (count <= 0)) {
        rects = &whole;
        count = 1;
    }
    struct Ops {
        lv_display_t *disp;
        const uint16_t *px;
        uint16_t *strip;
        int ox;
        int oy;
        int64_t first_us = 0;
        int64_t last_us = 0;
        bool take_panel()
        {
            bool taken = (esp_lv_adapter_set_dummy_draw(disp, true) == ESP_OK);
            if (!taken) {
                ESP_LOGW(TAG, "Could not take over the display for a shifted still");
            }
            return taken;
        }
        bool blit(const StillRect &r, int y, int n)
        {
            if (first_us == 0) {
                first_us = esp_timer_get_time();
            }
            int w = r.x2 - r.x1 + 1;
            shifted_rows(strip, px, SCREEN_W, SCREEN_H, r.x1, w, y, n, ox, oy);
            lv_draw_sw_rgb565_swap(strip, (uint32_t)(w * n));
            esp_err_t ret = esp_lv_adapter_dummy_draw_blit(disp, r.x1, y, r.x2 + 1, y + n, strip, true);
            if (ret != ESP_OK) {
                ESP_LOGE(TAG, "Shifted still blit failed at %d,%d: %s", r.x1, y, esp_err_to_name(ret));
                return false;
            }
            last_us = esp_timer_get_time();
            return true;
        }
        void hold_redraws(bool hold)
        {
            lv_display_enable_invalidation(disp, !hold);
        }
        void give_panel()
        {
            esp_lv_adapter_set_dummy_draw(disp, false);
        }
    } ops{disp, px, strip, ox, oy};
    bool ok = send_still_rects(ops, rects, count, lines * SCREEN_W);
    heap_caps_free(strip);
    if (panel_us != nullptr) {
        *panel_us = esp_timer_get_time() - t0;
    }
    if (rows_us != nullptr) {
        *rows_us = ops.last_us - ops.first_us;
    }
    return ok;
}

bool player_start(lv_display_t *disp, const ClipInfo &clip, char *error, size_t error_len)
{
    player_stop();
    if (!finish_stuck()) {
        snprintf(error, error_len, "The last video is still stopping");
        ESP_LOGE(TAG, "%s", error);
        return false;
    }
    log_memory("before the player starts");

    Player *p = new (std::nothrow) Player();
    if (p == nullptr) {
        snprintf(error, error_len, "Not enough memory");
        return false;
    }
    p->disp = disp;

    if (esp_lv_adapter_set_dummy_draw(disp, true) != ESP_OK) {
        return fail(p, error, error_len, "Could not take over the display");
    }
    p->dummy_draw = true;
    collect_last_lvgl_flush(p);
    log_memory("after taking over the display");

    p->strip = alloc_strip_keeping([](size_t bytes) {
        return (uint16_t *)heap_caps_malloc(bytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    }, [](uint16_t *strip) {
        heap_caps_free(strip);
    }, []() {
        return (size_t)heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    }, SCREEN_W, INTERNAL_RESERVE, &p->strip_lines);
    if (p->strip == nullptr) {
        return fail_memory(p, error, error_len, "Not enough internal memory for the display strip");
    }
    if (p->strip_lines < STRIP_LINE_CHOICES[0]) {
        ESP_LOGW(TAG, "Display strip is %d lines, %d did not fit in internal RAM with %u bytes left over",
                 p->strip_lines, STRIP_LINE_CHOICES[0], (unsigned)INTERNAL_RESERVE);
    }

    p->loop = clip.loop;
    p->show_fps = clip.show_fps;
    p->source.setLoop(clip.loop);
    bool opened = (clip.data != nullptr) ? p->source.openMemory(clip.data, clip.len) : p->source.openFile(clip.path);
    if (!opened) {
        return fail(p, error, error_len, "Could not open the file");
    }
    if (clip.data == nullptr) {
        set_open_path(clip.path);
    }

    if (!player_reserve_memory()) {
        return fail(p, error, error_len, "Not enough memory for frame buffers");
    }
    if (!s_pool.acquire()) {
        return fail(p, error, error_len, "The frame buffers are still in use");
    }
    for (int i = 0; i < SLOT_COUNT; i++) {
        p->slots[i].data = s_pool.slot(i);
    }

    int w = 0;
    int h = 0;
    int out_len = 0;
    bool found = false;
    for (int i = 0; (i < PROBE_TRIES) && !found; i++) {
        int len = p->source.next(p->slots[0].data, SLOT_BYTES);
        if (len < 0) {
            break;
        }
        found = (len > 0) && decode_jpeg(p->slots[0].data, len, nullptr, 0, 0, &w, &h, &out_len);
    }
    if (!found) {
        return fail(p, error, error_len, "No JPEG frames found in this file");
    }
    if ((w > SCREEN_W) || (h > SCREEN_H) || (w % 2) || (h % 2) || (w < PAUSE_BOX) || (h < PAUSE_BOX)) {
        char message[96];
        snprintf(message, sizeof(message), "Frame size %dx%d is not supported (even sizes up to %dx%d)", w, h,
                 SCREEN_W, SCREEN_H);
        return fail(p, error, error_len, message);
    }
    if (!p->source.rewind()) {
        return fail(p, error, error_len, "Could not rewind the file");
    }
    p->w = w;
    p->h = h;
    p->x0 = ((SCREEN_W - w) / 2) & ~1;
    p->y0 = ((SCREEN_H - h) / 2) & ~1;
    p->frame_us = p->source.frameUs();

    size_t out_bytes = std::max((size_t)out_len, (size_t)w * h * sizeof(uint16_t));
    if (out_bytes > s_pool.out_bytes()) {
        char message[96];
        snprintf(message, sizeof(message), "Frame %dx%d needs %u bytes to decode, more than the %u reserved", w, h,
                 (unsigned)out_bytes, (unsigned)s_pool.out_bytes());
        return fail(p, error, error_len, message);
    }
    for (int i = 0; i < DECODERS; i++) {
        p->outs[i].px = s_pool.out(i);
    }

    p->slot_free = xQueueCreate(SLOT_COUNT, sizeof(Slot *));
    p->done = xEventGroupCreate();
    bool queues_ok = (p->slot_free != nullptr) && (p->done != nullptr);
    for (int i = 0; i < DECODERS; i++) {
        p->slot_full[i] = xQueueCreate(1, sizeof(Slot *));
        p->out_full[i] = xQueueCreate(1, sizeof(Out *));
        p->out_free[i] = xQueueCreate(1, sizeof(Out *));
        queues_ok = queues_ok && (p->slot_full[i] != nullptr) && (p->out_full[i] != nullptr) &&
                    (p->out_free[i] != nullptr);
    }
    if (!queues_ok) {
        return fail_memory(p, error, error_len, "Not enough memory for queues");
    }
    for (int i = 0; i < SLOT_COUNT; i++) {
        Slot *slot = &p->slots[i];
        xQueueSend(p->slot_free, &slot, 0);
    }
    for (int i = 0; i < DECODERS; i++) {
        Out *out = &p->outs[i];
        xQueueSend(p->out_free[i], &out, 0);
    }

    p->decoders = start_decoders(DECODERS, [&](int i) {
        p->dec_args[i] = {p, i};
        return start_task(p, TASK_DECODER0 + i, decoder_task, (i == 0) ? "vid_dec0" : "vid_dec1", 6144,
                          &p->dec_args[i], 3, i, BIT_DECODER0 << i);
    });
    if (p->decoders == 0) {
        return fail_memory(p, error, error_len, "Could not start the decoder task");
    }
    if (p->decoders < DECODERS) {
        ESP_LOGW(TAG, "Only %d of %d decoder tasks started, playing with %d", p->decoders, DECODERS, p->decoders);
    }
    if (!start_task(p, TASK_READER, reader_task, "vid_read", 4096, p, 5, tskNO_AFFINITY, BIT_READER)) {
        return fail_memory(p, error, error_len, "Could not start the reader task");
    }
    if (!start_task(p, TASK_SHOW, show_task, "vid_show", 4096, p, 5, tskNO_AFFINITY, BIT_SHOW, true)) {
        return fail_memory(p, error, error_len, "Could not start the display task");
    }

    ESP_LOGI(TAG, "Playing %s: %dx%d, %.1f fps target, %d decoders, %d line display strip",
             (clip.data != nullptr) ? "clip in memory" : clip.path, w, h, 1000000.0f / (float)p->frame_us,
             p->decoders, p->strip_lines);
    log_memory("while playing");

    s_player = p;
    return true;
}

void player_stop(void)
{
    Player *p = s_player;
    if (p == nullptr) {
        return;
    }
    s_player = nullptr;
    bool stopped = stop_tasks(p);
    release_display(p);
    if (stopped) {
        destroy(p);
        set_open_path(nullptr);
        ESP_LOGI(TAG, "Stopped");
        log_memory("after the player stopped");
        stack_watch_note("after the player stopped");
    } else {
        keep_stuck(p);
    }
}

bool player_running(void)
{
    return s_player != nullptr;
}

bool player_switch(const char *path)
{
    Player *p = s_player;
    if ((p == nullptr) || (path == nullptr)) {
        return false;
    }
    {
        std::lock_guard<std::mutex> guard(p->switch_lock);
        p->switch_path = path;
        p->gen.fetch_add(1);
        p->open_failed.store(false);
        p->source_ended.store(false);
        p->switch_req.store(true);
    }
    return true;
}

bool player_ended(void)
{
    Player *p = s_player;
    if (p == nullptr) {
        return false;
    }
    if (p->switch_req.load()) {
        return false;
    }
    return p->source_ended.load() && (p->open_failed.load() || (p->shown.load() >= p->pushed.load()));
}

bool player_switch_pending(void)
{
    Player *p = s_player;
    return (p != nullptr) && (p->switch_req.load() || (p->shown_gen.load() != p->gen.load()));
}

bool player_open_failed(void)
{
    Player *p = s_player;
    return (p != nullptr) && !p->switch_req.load() && p->open_failed.load();
}

void player_set_overlay(Overlay *overlay)
{
    s_overlay.store(overlay);
}

bool player_uses_file(const char *path)
{
    std::lock_guard<std::mutex> guard(s_open_lock);
    return (path != nullptr) && !s_open_path.empty() && (strcasecmp(s_open_path.c_str(), path) == 0);
}

void player_toggle_pause(void)
{
    if (s_player != nullptr) {
        bool paused = !s_player->paused.load();
        s_player->paused.store(paused);
        ESP_LOGI(TAG, "%s", paused ? "Paused" : "Resumed");
    }
}

} // namespace esp_brookesia::apps::video
