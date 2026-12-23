// Cameras: one Lorex NVR camera on the board as live MJPEG video (Sandy's design, 2026-12-03). The screen shows
// only the video and the camera's name bottom left, plus a spinner over the last picture dimmed while a
// camera connects. Each camera opens filled. A slider on the right edge (cam_slider.hpp) zooms from the whole
// picture to 3x: it shows on any touch and hides 3 s after the finger lifts, and a drag that starts in the
// right strip moves the zoom with the finger. A drag elsewhere pans, a double tap and the Middle key go back
// to filled. First and Last are the previous and next camera, in the board's camera order (board.local's
// CAMERA_ORDER and CAMERA_HIDE; built in: Sandy's, with Kids Room, channel 1, hidden), skipping cameras the NVR
// reports offline.
//
// Tasks while the app is open:
//  - cam_net (core 0): waits for Wi-Fi, then plays the NVR's MJPEG stream (cam_live.hpp: the substream,
//    else the second substream). It copies each JPEG into an input buffer that goes to the decoder.
//  - cam_dec (core 1): decodes the JPEG (esp_new_jpeg: scaled in the decoder for the fit view, else block by
//    block at full size, keeping only the rows and columns the view shows) into the one output frame.
//  - cam_show: owns the panel while the app is open (the video player's dummy draw): the picture, the bars
//    when zoomed out past filled, the name (rendered by LVGL with lv_snapshot, blended with its shadow into
//    every row it crosses), the zoom slider (blended the same way) and the loading spinner (cam_spinner.hpp).
//  - cam_state: at each open, which cameras are connected and the NVR's names for them (read only).
//  - cam_probe: once per boot, a while after the first picture, logs the NVR's encoder settings (read only).
// The buffers are the video player's, lent while the app is open (player_lend_buffers), so the app takes no
// big block of its own. Every 5 s a "Cams:" line logs fps, network, decode, convert and draw times, latency
// and memory; each camera's first picture logs where its start up time went. The login never reaches a log.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>
#include "lvgl.h"
#include "bsp/esp-bsp.h"
#include "driver/gpio.h"
#include "esp_heap_caps.h"
#include "esp_jpeg_dec.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_lv_adapter.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_brookesia.hpp"
#ifdef ESP_UTILS_LOG_TAG
#   undef ESP_UTILS_LOG_TAG
#endif
#define ESP_UTILS_LOG_TAG "BS:Cameras"
#include "esp_lib_utils.h"
#include "aerials_keys.hpp"
#include "cam_digest.hpp"
#include "cam_http.hpp"
#include "cam_live.hpp"
#include "cam_net.hpp"
#include "cam_slider.hpp"
#include "cam_spinner.hpp"
#include "cam_view.hpp"
#include "control_panel.hpp"
#include "display_brightness.hpp"
#include "nvr_config.h"
#include "player_memory.hpp"
#include "screen_idle.hpp"
#include "video_player.hpp"
#include "esp_brookesia_app_cameras.hpp"

#define APP_NAME "Cameras"

using namespace cameras;
using esp_brookesia::apps::aerials::KeyDebounce;

LV_IMG_DECLARE(esp_brookesia_app_icon_launcher_cameras_112_112);

namespace esp_brookesia::apps {

namespace {

const char *TAG = "Cams";

constexpr int IN_COUNT = 3;
constexpr size_t OWN_IN_BYTES = 128 * 1024;  // when the video buffers cannot be lent
constexpr size_t IN_MAX_BYTES = 2 * 1024 * 1024;  // the largest MJPEG part accepted
constexpr size_t OUT_BYTES = (size_t)SCREEN * SCREEN * sizeof(uint16_t);
constexpr int BLOCK_MAX_W = 1024;            // block decode: widest source row kept
constexpr size_t BLOCK_BYTES = (size_t)BLOCK_MAX_W * 16 * sizeof(uint16_t);
// lv_snapshot's buffer for the largest text mask (the name) with room for a label's ext draw size (a quarter of
// the font's line height, 8 px for Montserrat 30) and some to spare.
constexpr size_t SNAP_BYTES = (size_t)(LABEL_W + 2 * 12) * (LABEL_H + 2 * 12) * sizeof(uint16_t);
constexpr int64_t STATS_US = 5 * 1000 * 1000;
constexpr int64_t STALL_US = 5 * 1000 * 1000;           // no frame for this long: reconnect
constexpr int64_t NO_PICTURE_US = 10 * 1000 * 1000;     // a stream with data but no picture: unplayable
constexpr int64_t PROBE_AFTER_US = 15 * 1000 * 1000;    // after the first picture
constexpr int HTTP_TIMEOUT_MS = 8000;
constexpr uint32_t KEY_POLL_MS = 20;
constexpr EventBits_t BIT_NET = BIT0;
constexpr EventBits_t BIT_DEC = BIT1;
constexpr EventBits_t BIT_SHOW = BIT2;
constexpr EventBits_t BIT_PROBE = BIT3;
constexpr EventBits_t BIT_STATE = BIT4;

struct InBuf {
    uint8_t *data = nullptr;
    size_t cap = 0;
    size_t len = 0;
    bool lent = false;  // a video player read slot: fixed size
    uint32_t gen = 0;
    int64_t ready_us = 0;  // when the net task finished it

    bool ensure(size_t want)
    {
        if (want <= cap) {
            return true;
        }
        if (lent || (want > 2 * 1024 * 1024)) {
            return false;
        }
        size_t n = std::max(want, cap + cap / 2);
        uint8_t *p = (uint8_t *)heap_caps_realloc(data, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (p == nullptr) {
            return false;
        }
        data = p;
        cap = n;
        return true;
    }
};

struct OutDesc {
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
    uint32_t gen = 0;
    int64_t ready_us = 0;   // the input's ready time, for the latency
    uint32_t dec_us = 0;    // its decode and convert time, for the first frame line
};

struct Stats {
    std::atomic<uint32_t> net_items{0};
    std::atomic<uint32_t> net_bytes{0};
    std::atomic<uint32_t> net_us{0};
    std::atomic<uint32_t> net_max_us{0};
    std::atomic<uint32_t> dec_count{0};
    std::atomic<uint32_t> dec_us{0};
    std::atomic<uint32_t> dec_max_us{0};
    std::atomic<uint32_t> dec_fail{0};
    std::atomic<uint32_t> conv_us{0};
    std::atomic<uint32_t> shown{0};
    std::atomic<uint32_t> draw_us{0};
    std::atomic<uint32_t> lat_us{0};
    std::atomic<uint32_t> lat_max_us{0};
    std::atomic<uint32_t> dropped{0};
    std::atomic<int> src_w{0};
    std::atomic<int> src_h{0};
    std::atomic<int> out_w{0};
    std::atomic<int> out_h{0};
};

void atomic_max(std::atomic<uint32_t> &a, uint32_t v)
{
    uint32_t cur = a.load();
    while ((v > cur) && !a.compare_exchange_weak(cur, v)) {
    }
}

// Per boot: which stream plays, and that the settings were logged.
LivePlan s_plan;
std::mutex s_plan_lock;
bool s_probed = false;

struct State {
    lv_display_t *disp = nullptr;
    lv_obj_t *screen = nullptr;
    lv_obj_t *name_label = nullptr;
    lv_obj_t *spin_label = nullptr;
    lv_obj_t *pill_label = nullptr;
    lv_timer_t *keys_timer = nullptr;
    lv_timer_t *stats_timer = nullptr;
    lv_timer_t *ui_timer = nullptr;

    std::atomic<bool> stop{false};
    EventGroupHandle_t done = nullptr;
    EventBits_t started = 0;
    TaskHandle_t net_task = nullptr;
    TaskHandle_t dec_task = nullptr;
    TaskHandle_t show_task = nullptr;
    QueueHandle_t free_in = nullptr;
    QueueHandle_t full_in = nullptr;
    SemaphoreHandle_t out_free = nullptr;
    SemaphoreHandle_t out_ready = nullptr;
    SemaphoreHandle_t panel_lock = nullptr;
    InBuf in[IN_COUNT];
    // Lent by the video player (or allocated when it cannot lend): the output frame, and a second frame
    // carved into the small buffers below.
    bool lent = false;
    uint16_t *out_px = nullptr;
    uint8_t *spare = nullptr;
    uint16_t *block_px = nullptr;  // one block row of a full size JPEG decode
    uint16_t *spin_bg = nullptr;   // the spinner box's background: the last picture dimmed, panel order
    uint16_t *spin_px = nullptr;   // one tick of the box
    uint8_t *spin_text = nullptr;  // the spinner line's coverage, SPIN_BOX_W x SPIN_TEXT_H
    uint8_t *label_text = nullptr;    // the name's coverage, LABEL_W x LABEL_H
    uint8_t *label_shadow = nullptr;  // its shadow
    uint8_t *snap_px = nullptr;       // lv_snapshot's buffer for the text masks (LVGL task only)
    uint16_t *slider_bg = nullptr;    // the last picture under the slider's box, panel order, SL_W x SL_H
    uint8_t *slider_light = nullptr;  // the slider's masks (cam_slider.hpp), SL_W x SL_H each
    uint8_t *slider_shade = nullptr;
    uint8_t *pill_text = nullptr;     // the pill's zoom text coverage, PILL_W x PILL_H
    std::atomic<bool> pill_ready{false};
    std::atomic<uint32_t> pill_seq{0};   // bumps when the pill's text is rendered again
    std::atomic<bool> slider_visible{false};  // wanted (LVGL task)
    std::atomic<bool> slider_on{false};       // drawn into the rows sent (display task)
    uint16_t *name_bg = nullptr;              // the last picture under the name's box, panel order, LABEL_W x LABEL_H
    std::atomic<bool> name_visible{false};    // wanted (LVGL task)
    std::atomic<bool> name_on{false};         // drawn into the rows sent (display task)
    std::atomic<bool> name_trigger{false};    // show the name for NAME_SHOW_MS (any task)
    std::atomic<bool> label_ready{false};
    std::atomic<bool> bars_pending{false};
    std::atomic<bool> clear_pending{false};
    OutDesc out;

    std::mutex view_lock;
    View view;
    std::atomic<int> channel{CHANNEL_ORDER[0]};  // remembered while the board runs
    std::atomic<uint32_t> gen{1};       // bumps when the camera changes
    std::atomic<int> source{-1};        // the stream playing now (Source), -1 none
    // Which cameras are connected, asked at each open (cam_state task); unknown counts as online.
    std::mutex chan_lock;
    ChannelSet channels;
    std::atomic<int> states_result{0};  // 0 asking, 1 known, -1 the NVR did not say
    std::atomic<int> last_dir{1};       // the direction of the last Prev or Next
    std::string titles[CHANNELS];       // the NVR's names, under status_lock
    std::atomic<bool> ui_dirty{true};
    std::atomic<bool> took_over{false};
    std::atomic<bool> auth_refused{false};
    std::atomic<bool> have_picture{false};  // a picture of some camera is on the panel (to dim)

    // The loading indicator: on until the first picture of the current camera (gen) shows.
    std::atomic<bool> loading{true};
    std::atomic<uint32_t> loading_seq{1};   // bumps when it starts again (the dim pass runs once per start)
    std::atomic<bool> spin_text_ready{false};
    std::string spin_text_str;     // under status_lock
    std::string spin_text_drawn;   // LVGL task only
    std::string label_drawn;       // LVGL task only
    std::string pill_drawn;        // LVGL task only

    // The first picture of the current camera: where the time went.
    std::mutex ff_lock;
    FirstFrame ff;
    uint32_t ff_gen = 0;
    int ff_source = -1;
    std::atomic<uint32_t> session_shown{0};  // pictures of the current stream try

    std::string status_text;  // logged only
    std::string note;
    std::mutex status_lock;

    KeyDebounce debounce[3];
    bool keys_started = false;
    bool key_down[3] = {};
    // Touch (LVGL task): a drag from the right strip zooms, elsewhere it pans, a double tap resets.
    ZoomDrag drag;
    SliderShow slider_show;
    NameShow name_show;
    DoubleTap dtap;
    lv_point_t last_touch = {};
    lv_point_t press_at = {};
    uint32_t press_ms = 0;
    bool pressing = false;
    int64_t first_picture_us = 0;

    Login login;
    AuthGuard guard;
    Stats stats;
    int64_t stats_t0 = 0;
};

State s;

int64_t now_us()
{
    return esp_timer_get_time();
}

// The name the NVR gives the channel, else the built in one.
std::string display_name(int ch)
{
    std::lock_guard<std::mutex> g(s.status_lock);
    if ((ch >= 1) && (ch <= CHANNELS) && !s.titles[ch - 1].empty()) {
        return s.titles[ch - 1];
    }
    return channel_name(ch);
}

// What the app is doing, in the log (the screen shows only the video and the name).
void set_status(const char *text)
{
    {
        std::lock_guard<std::mutex> g(s.status_lock);
        if (s.status_text == text) {
            return;
        }
        s.status_text = text;
    }
    ESP_LOGI(TAG, "Status: %s", text);
}

void set_note(const std::string &text)
{
    std::lock_guard<std::mutex> g(s.status_lock);
    if ((s.note != text) && !text.empty()) {
        ESP_LOGI(TAG, "Streams: %s", text.c_str());
    }
    s.note = text;
}

// The line under the spinner. Shows the spinner when it was off.
void set_loading(const char *text)
{
    {
        std::lock_guard<std::mutex> g(s.status_lock);
        if (s.spin_text_str != text) {
            s.spin_text_str = text;
            s.ui_dirty = true;
        }
    }
    if (!s.loading.exchange(true)) {
        s.loading_seq.fetch_add(1);
    }
}

void start_first_frame_clock(uint32_t gen)
{
    std::lock_guard<std::mutex> g(s.ff_lock);
    s.ff = FirstFrame();
    s.ff.start_us = now_us();
    s.ff_gen = gen;
}

// Shows channel ch from now on (a key, or an offline camera skipped), filled. Any task.
void go_to_channel(int ch, const char *why)
{
    s.channel = ch;
    ESP_LOGI(TAG, "Channel %d (%s)%s%s", ch, display_name(ch).c_str(), (why != nullptr) ? ": " : "", (why != nullptr) ? why : "");
    uint32_t gen = s.gen.fetch_add(1) + 1;
    {
        std::lock_guard<std::mutex> g(s.view_lock);
        s.view.reset();
    }
    start_first_frame_clock(gen);
    char status[48];
    snprintf(status, sizeof(status), "Switching to %s", display_name(ch).c_str());
    set_status(status);
    set_loading(display_name(ch).c_str());
    s.ui_dirty = true;  // the name bottom left
    s.name_trigger = true;
}

bool channel_online(int ch)
{
    std::lock_guard<std::mutex> g(s.chan_lock);
    return s.channels.online(ch);
}

// In the camera order (no hidden channel) and online.
bool channel_shown(int ch)
{
    std::lock_guard<std::mutex> g(s.chan_lock);
    return s.channels.shown(ch);
}

void note_first_frame_step(uint32_t gen, int64_t FirstFrame::*field)
{
    std::lock_guard<std::mutex> g(s.ff_lock);
    if ((s.ff_gen == gen) && (s.ff.*field == 0)) {
        s.ff.*field = now_us();
    }
}

// ---------- decoder side ----------

bool wait_out_free()
{
    while (!s.stop.load()) {
        if (xSemaphoreTake(s.out_free, pdMS_TO_TICKS(100)) == pdTRUE) {
            return true;
        }
    }
    return false;
}

void publish_out(int x, int y, int w, int h, const InBuf *b, uint32_t dec_us)
{
    s.out = {x, y, w, h, b->gen, b->ready_us, dec_us};
    s.stats.out_w = w;
    s.stats.out_h = h;
    xSemaphoreGive(s.out_ready);
}

// A JPEG into the output frame for the view now. The fit view (the whole picture) is scaled by the decoder,
// the cheapest decode. Any other view decodes block by block at full size (8 or 16 rows a block) and keeps
// only the rows and columns the window shows, scaled to the screen, so no full size frame is needed; the
// blocks under the window's bottom are not decoded at all.
void decode_jpeg_item(InBuf *b)
{
    jpeg_dec_config_t cfg = DEFAULT_JPEG_DEC_CONFIG();
    cfg.output_type = JPEG_PIXEL_FORMAT_RGB565_BE;
    jpeg_dec_handle_t dec = nullptr;
    if ((jpeg_dec_open(&cfg, &dec) != JPEG_ERR_OK) || (dec == nullptr)) {
        s.stats.dec_fail++;
        return;
    }
    jpeg_dec_io_t io = {};
    io.inbuf = b->data;
    io.inbuf_len = (int)b->len;
    jpeg_dec_header_info_t info = {};
    bool header_ok = (jpeg_dec_parse_header(dec, &io, &info) == JPEG_ERR_OK);
    jpeg_dec_close(dec);
    if (!header_ok) {
        s.stats.dec_fail++;
        return;
    }
    int sw = info.width;
    int sh = info.height;
    s.stats.src_w = sw;
    s.stats.src_h = sh;
    float wx, wy, ww, wh;
    int dx, dy, dw, dh;
    bool fit;
    {
        std::lock_guard<std::mutex> g(s.view_lock);
        s.view.set_source(sw, sh);
        s.view.window(&wx, &wy, &ww, &wh);
        s.view.dest(&dx, &dy, &dw, &dh);
        fit = s.view.is_fit();
    }
    int ow = 0;
    int oh = 0;
    bool scaled = fit && jpeg_fit_scale(sw, sh, &ow, &oh) && (ow == dw) && (oh == dh);
    if (!scaled && (((sw % 8) != 0) || ((sh % 8) != 0) || (sw > BLOCK_MAX_W))) {
        s.stats.dec_fail++;  // block mode needs sizes in multiples of 8
        return;
    }
    if (!wait_out_free()) {
        return;
    }
    int64_t t0 = now_us();
    bool ok;
    if (scaled) {
        cfg.scale.width = (uint16_t)((ow != sw) ? ow : 0);
        cfg.scale.height = (uint16_t)((oh != sh) ? oh : 0);
        ok = (jpeg_dec_open(&cfg, &dec) == JPEG_ERR_OK) && (dec != nullptr);
        if (ok) {
            io = {};
            io.inbuf = b->data;
            io.inbuf_len = (int)b->len;
            int need = 0;
            ok = (jpeg_dec_parse_header(dec, &io, &info) == JPEG_ERR_OK) &&
                 (jpeg_dec_get_outbuf_len(dec, &need) == JPEG_ERR_OK) && ((size_t)need <= OUT_BYTES);
            if (ok) {
                io.outbuf = (uint8_t *)s.out_px;
                ok = (jpeg_dec_process(dec, &io) == JPEG_ERR_OK);
            }
            jpeg_dec_close(dec);
        }
    } else {
        cfg.block_enable = true;
        ok = (jpeg_dec_open(&cfg, &dec) == JPEG_ERR_OK) && (dec != nullptr);
        if (ok) {
            io = {};
            io.inbuf = b->data;
            io.inbuf_len = (int)b->len;
            int need = 0;
            int blocks = 0;
            ok = (jpeg_dec_parse_header(dec, &io, &info) == JPEG_ERR_OK) &&
                 (jpeg_dec_get_outbuf_len(dec, &need) == JPEG_ERR_OK) && (need > 0) && ((size_t)need <= BLOCK_BYTES) &&
                 (jpeg_dec_get_process_count(dec, &blocks) == JPEG_ERR_OK) && (blocks > 0);
            if (ok) {
                int block_rows = need / (sw * 2);
                // Column of the source for each screen column, row of the source for the next screen row.
                static uint16_t xmap[SCREEN];
                for (int x = 0; x < dw; x++) {
                    xmap[x] = (uint16_t)std::min(sw - 1, (int)(wx + (x + 0.5f) * ww / dw));
                }
                auto src_row = [&](int y) {
                    return std::min(sh - 1, (int)(wy + (y + 0.5f) * wh / dh));
                };
                io.outbuf = (uint8_t *)s.block_px;
                int oy = 0;
                for (int k = 0; (k < blocks) && (oy < dh) && ok; k++) {
                    ok = (jpeg_dec_process(dec, &io) == JPEG_ERR_OK);
                    int y0 = k * block_rows;
                    int y1 = y0 + block_rows;
                    while (ok && (oy < dh) && (src_row(oy) < y1)) {
                        int sy = src_row(oy);
                        if (sy >= y0) {
                            const uint16_t *row = s.block_px + (size_t)(sy - y0) * sw;
                            uint16_t *dst = s.out_px + (size_t)oy * dw;
                            for (int x = 0; x < dw; x++) {
                                dst[x] = row[xmap[x]];
                            }
                        }
                        oy++;
                    }
                }
                ok = ok && (oy >= dh);
            }
            jpeg_dec_close(dec);
        }
    }
    uint32_t dt = (uint32_t)(now_us() - t0);
    if (!ok) {
        s.stats.dec_fail++;
        xSemaphoreGive(s.out_free);
        return;
    }
    s.stats.dec_count++;
    s.stats.dec_us += dt;
    atomic_max(s.stats.dec_max_us, dt);
    publish_out(dx, dy, dw, dh, b, dt);
}

void dec_task(void *arg)
{
    (void)arg;
    while (!s.stop.load()) {
        InBuf *b = nullptr;
        if (xQueueReceive(s.full_in, &b, pdMS_TO_TICKS(100)) != pdTRUE) {
            continue;
        }
        if (b->gen == s.gen.load()) {
            decode_jpeg_item(b);
        }
        xQueueSend(s.free_in, &b, portMAX_DELAY);
    }
    xEventGroupSetBits(s.done, BIT_DEC);
    vTaskDeleteWithCaps(nullptr);
}


// ---------- panel ----------

// Sends the screen rectangle (x, y, w, h) to the panel: rows of px (stride pixels a row), or black when px is
// nullptr; with dim at 60 % brightness. The name and its shadow, and the slider while it shows, are blended
// into the rows they cross.
bool blit_rect(uint16_t *strip, int lines, const uint16_t *px, int stride, int x, int y, int w, int h,
               bool dim = false)
{
    if ((w <= 0) || (h <= 0)) {
        return true;
    }
    int rows = std::max(2, (lines * SCREEN / std::max(w, 2)) & ~1);
    const uint8_t *text = (s.label_ready.load() && s.name_on.load()) ? s.label_text : nullptr;
    const uint8_t *light = s.slider_on.load() ? s.slider_light : nullptr;
    for (int r = 0; r < h; r += rows) {
        int n = std::min(rows, h - r);
        for (int k = 0; k < n; k++) {
            uint16_t *dst = strip + (size_t)k * w;
            if (px == nullptr) {
                memset(dst, 0, (size_t)w * sizeof(uint16_t));
            } else {
                const uint16_t *src = px + (size_t)(r + k) * stride;
                if (dim) {
                    for (int i = 0; i < w; i++) {
                        dst[i] = dim565be(src[i], DIM_256);
                    }
                } else {
                    memcpy(dst, src, (size_t)w * sizeof(uint16_t));
                }
            }
            label_row(dst, x, w, y + r + k, text, s.label_shadow);
            slider_row(dst, x, w, y + r + k, light, s.slider_shade);
        }
        if (esp_lv_adapter_dummy_draw_blit(s.disp, x, y + r, x + w, y + r + n, strip, true) != ESP_OK) {
            return false;
        }
    }
    return true;
}

// Black where the picture does not reach (the bars when zoomed out past filled).
bool blit_bars(uint16_t *strip, int lines, const OutDesc &o)
{
    bool ok = blit_rect(strip, lines, nullptr, 0, 0, 0, SCREEN, o.y);
    ok = ok && blit_rect(strip, lines, nullptr, 0, 0, o.y + o.h, SCREEN, SCREEN - (o.y + o.h));
    ok = ok && blit_rect(strip, lines, nullptr, 0, 0, o.y, o.x, o.h);
    ok = ok && blit_rect(strip, lines, nullptr, 0, o.x + o.w, o.y, SCREEN - (o.x + o.w), o.h);
    return ok;
}

// The loading indicator starts (again): the last picture goes to 60 % on the panel (the name over it at
// full white), and its middle, dimmed, becomes the spinner box's background. With no picture the screen and
// the background are black.
bool start_loading_view(uint16_t *strip, int lines, const OutDesc &last)
{
    bool ok = true;
    bool dimmed = false;
    if (s.have_picture.load() && (last.w > 0) && (xSemaphoreTake(s.out_free, pdMS_TO_TICKS(300)) == pdTRUE)) {
        // out_px still holds the last picture: the decoder writes it only after taking out_free.
        ok = blit_rect(strip, lines, s.out_px, last.w, last.x, last.y, last.w, last.h, true);
        ok = ok && blit_bars(strip, lines, last);
        for (int y = 0; y < SPIN_BOX_H; y++) {
            for (int x = 0; x < SPIN_BOX_W; x++) {
                int px = SPIN_BOX_X + x - last.x;
                int py = SPIN_BOX_Y + y - last.y;
                bool inside = (px >= 0) && (px < last.w) && (py >= 0) && (py < last.h);
                s.spin_bg[y * SPIN_BOX_W + x] = inside ? dim565be(s.out_px[(size_t)py * last.w + px], DIM_256) : 0;
            }
        }
        xSemaphoreGive(s.out_free);
        for (int i = 0; i < SL_W * SL_H; i++) {
            s.slider_bg[i] = dim565be(s.slider_bg[i], DIM_256);
        }
        for (int i = 0; i < LABEL_W * LABEL_H; i++) {
            s.name_bg[i] = dim565be(s.name_bg[i], DIM_256);
        }
        dimmed = true;
    }
    if (!dimmed) {
        ok = blit_rect(strip, lines, nullptr, 0, 0, 0, SCREEN, SCREEN);
        memset(s.spin_bg, 0, (size_t)SPIN_BOX_W * SPIN_BOX_H * sizeof(uint16_t));
        memset(s.slider_bg, 0, (size_t)SL_W * SL_H * sizeof(uint16_t));
        memset(s.name_bg, 0, (size_t)LABEL_W * LABEL_H * sizeof(uint16_t));
    }
    return ok;
}

// The control panel changed over the view (the panel draws itself into every row sent, main/lcd_flush.cpp): rows
// [0, rows) again, the last picture (dimmed while loading, as the loading view shows it) and the black round it, or
// all black with no picture. False when the decoder holds the picture (a new one is on its way and is sent whole).
bool repaint_panel_rows(uint16_t *strip, int lines, const OutDesc &last, int rows)
{
    if (!s.have_picture.load() || (last.w <= 0)) {
        return blit_rect(strip, lines, nullptr, 0, 0, 0, SCREEN, rows);
    }
    if (xSemaphoreTake(s.out_free, 0) != pdTRUE) {
        return false;
    }
    // out_px still holds the last picture: the decoder writes it only after taking out_free.
    bool dim = s.loading.load();
    bool ok = blit_rect(strip, lines, nullptr, 0, 0, 0, SCREEN, std::min(last.y, rows));
    int y1 = std::min(last.y + last.h, rows);
    if (y1 > last.y) {
        ok = ok && blit_rect(strip, lines, s.out_px, last.w, last.x, last.y, last.w, y1 - last.y, dim);
        ok = ok && blit_rect(strip, lines, nullptr, 0, 0, last.y, last.x, y1 - last.y);
        ok = ok && blit_rect(strip, lines, nullptr, 0, last.x + last.w, last.y, SCREEN - (last.x + last.w), y1 - last.y);
    }
    if (rows > last.y + last.h) {
        ok = ok && blit_rect(strip, lines, nullptr, 0, 0, last.y + last.h, SCREEN, rows - (last.y + last.h));
    }
    xSemaphoreGive(s.out_free);
    return ok;
}

// What the slider should look like now: shown or not, the thumb's row, the filled view's tick, the pill text.
struct SliderLook {
    bool on = false;
    int thumb_y = -1;
    int tick_y = -1;
    uint32_t pill = 0;

    bool operator!=(const SliderLook &o) const
    {
        return (on != o.on) || (thumb_y != o.thumb_y) || (tick_y != o.tick_y) || (pill != o.pill);
    }
};

SliderLook slider_look()
{
    SliderLook l;
    l.on = s.slider_visible.load();
    if (l.on) {
        std::lock_guard<std::mutex> g(s.view_lock);
        l.thumb_y = slider_y_at(zoom_position(s.view));
        l.tick_y = slider_y_at(zoom_position(s.view, s.view.fill_scale()));
        l.pill = s.pill_seq.load();
    }
    return l;
}

void show_task(void *arg)
{
    (void)arg;
    int lines = 0;
    uint16_t *strip = esp_brookesia::apps::video::alloc_strip_keeping([](size_t bytes) {
        return (uint16_t *)heap_caps_malloc(bytes, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    }, [](uint16_t *p) {
        heap_caps_free(p);
    }, []() {
        return (size_t)heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    }, SCREEN, esp_brookesia::apps::video::INTERNAL_RESERVE, &lines);
    if (strip == nullptr) {
        ESP_LOGE(TAG, "No internal RAM for the display strip");
    } else {
        ESP_LOGI(TAG, "Display strip: %d lines", lines);
    }
    OutDesc last = {};
    SliderLook drawn;
    uint32_t panel_seen = 0;
    int panel_rows = 0;   // rows the control panel changed over that still wait to be sent
    bool name_drawn = false;
    uint32_t loading_seen = 0;
    int64_t last_tick = 0;
    while (!s.stop.load()) {
        bool loading = s.loading.load();
        uint32_t wait_ms = loading ? SPIN_TICK_MS : ((s.slider_visible.load() || s.name_visible.load()) ? 20 : 50);
        if (control_panel_drawn() || (panel_rows > 0)) {
            wait_ms = 15;  // the control panel slides: its rows go out at about the LVGL frame rate
        }
        bool frame = (xSemaphoreTake(s.out_ready, pdMS_TO_TICKS(wait_ms)) == pdTRUE);
        if ((strip == nullptr) || !s.took_over.load()) {
            if (frame) {
                xSemaphoreGive(s.out_free);
            }
            continue;
        }
        OutDesc o = s.out;
        if (frame && (o.gen != s.gen.load())) {
            // A picture of the camera before the switch: the dimmed last picture stays.
            xSemaphoreGive(s.out_free);
            frame = false;
        }
        if (xSemaphoreTake(s.panel_lock, pdMS_TO_TICKS(500)) != pdTRUE) {
            if (frame) {
                xSemaphoreGive(s.out_free);
            }
            continue;
        }
        bool ok = true;
        // A brightness the control panel set while this task owns the panel.
        display_brightness_apply_pending();
        int changed_rows = 0;
        if (control_panel_take_repaint(&panel_seen, &changed_rows)) {
            panel_rows = std::max(panel_rows, changed_rows);
        }
        // The slider's masks follow the zoom, the pill's text and the show rule; the rows sent from here on
        // carry them.
        SliderLook want = slider_look();
        bool slider_changed = (want != drawn);
        if (slider_changed) {
            if (want.on) {
                draw_slider(s.slider_light, s.slider_shade, want.thumb_y, want.tick_y,
                            s.pill_ready.load() ? s.pill_text : nullptr);
            }
            s.slider_on = want.on;
            drawn = want;
        }
        bool name_want = s.name_visible.load();
        bool name_changed = (name_want != name_drawn);
        if (name_changed) {
            s.name_on = name_want;
            name_drawn = name_want;
        }
        bool slider_sent = false;
        if (s.clear_pending.exchange(false)) {
            memset(s.slider_bg, 0, (size_t)SL_W * SL_H * sizeof(uint16_t));
            memset(s.name_bg, 0, (size_t)LABEL_W * LABEL_H * sizeof(uint16_t));
            ok = blit_rect(strip, lines, nullptr, 0, 0, 0, SCREEN, SCREEN);
            slider_sent = true;
        }
        int64_t t0 = now_us();
        if (frame) {
            copy_under_slider(s.slider_bg, s.out_px, o.x, o.y, o.w, o.h);
            copy_under_rect(s.name_bg, LABEL_X, LABEL_Y, LABEL_W, LABEL_H, s.out_px, o.x, o.y, o.w, o.h);
            // The bars change only with the picture's size (and the name, which may sit on one).
            bool moved = (o.x != last.x) || (o.y != last.y) || (o.w != last.w) || (o.h != last.h);
            if (moved || s.bars_pending.exchange(false)) {
                ok = ok && blit_bars(strip, lines, o);
            }
            ok = ok && blit_rect(strip, lines, s.out_px, o.w, o.x, o.y, o.w, o.h);
            last = o;
            slider_sent = true;
            s.have_picture = true;
            s.loading = false;
        } else if (s.loading.load()) {
            uint32_t seq = s.loading_seq.load();
            if (seq != loading_seen) {
                loading_seen = seq;
                ok = ok && start_loading_view(strip, lines, last);
                slider_sent = true;
            }
            if (now_us() - last_tick >= (int64_t)SPIN_TICK_MS * 1000) {
                last_tick = now_us();
                draw_spinner_box(s.spin_px, s.spin_bg, s.spin_text_ready.load() ? s.spin_text : nullptr,
                                 (uint32_t)(last_tick / 1000));
                ok = ok && blit_rect(strip, lines, s.spin_px, SPIN_BOX_W, SPIN_BOX_X, SPIN_BOX_Y, SPIN_BOX_W, SPIN_BOX_H);
            }
        } else if (s.bars_pending.exchange(false) && (last.w > 0)) {
            ok = ok && blit_bars(strip, lines, last);
        }
        if (slider_changed && !slider_sent) {
            // The slider moved, showed or hid with no new picture: its box again, over the last picture.
            ok = ok && blit_rect(strip, lines, s.slider_bg, SL_W, SL_X, SL_Y, SL_W, SL_H);
        }
        if (name_changed && !slider_sent) {
            // The name showed or hid with no new picture: its box again, over the last picture (no ghost).
            ok = ok && blit_rect(strip, lines, s.name_bg, LABEL_W, LABEL_X, LABEL_Y, LABEL_W, LABEL_H);
        }
        if (panel_rows > 0) {
            // The control panel moved or changed: a new picture carried it over its own rectangle (the bars still
            // need it); else the rows it changed, from the last picture.
            if (frame) {
                ok = ok && blit_bars(strip, lines, o);
                panel_rows = 0;
            } else if (repaint_panel_rows(strip, lines, last, panel_rows)) {
                panel_rows = 0;
            }
        }
        xSemaphoreGive(s.panel_lock);
        uint32_t dt = (uint32_t)(now_us() - t0);
        if (frame) {
            xSemaphoreGive(s.out_free);
        }
        if (!ok) {
            ESP_LOGW(TAG, "Blit failed");
            continue;
        }
        if (!frame) {
            continue;
        }
        s.stats.shown++;
        s.stats.draw_us += dt;
        s.session_shown++;
        uint32_t lat = (uint32_t)(now_us() - o.ready_us);
        s.stats.lat_us += lat;
        atomic_max(s.stats.lat_max_us, lat);
        FirstFrame ff;
        int src = -1;
        bool first = false;
        {
            std::lock_guard<std::mutex> g(s.ff_lock);
            if ((s.ff_gen == o.gen) && (s.ff.shown_us == 0) && (s.ff.start_us > 0)) {
                s.ff.shown_us = now_us();
                ff = s.ff;
                src = s.ff_source;
                first = true;
            }
        }
        if (first) {
            if (s.first_picture_us == 0) {
                s.first_picture_us = now_us();
            }
            int64_t net_from = (ff.network_up_us > 0) ? ff.network_up_us : ff.start_us;
            int ch = s.channel.load();
            ESP_LOGI(TAG, "First picture ch%d (%s, %s): %d ms after the start: Wi-Fi wait %d ms, connect and login to "
                     "the stream's answer %d ms, first frame after the answer %d ms, decode %u ms, then the panel %d ms",
                     ch, display_name(ch).c_str(), (src >= 0) ? source_name((Source)src) : "?",
                     FirstFrame::ms(ff.start_us, ff.shown_us),
                     (ff.network_up_us > 0) ? FirstFrame::ms(ff.start_us, ff.network_up_us) : 0,
                     FirstFrame::ms(net_from, ff.answer_us), FirstFrame::ms(ff.answer_us, ff.data_us),
                     (unsigned)(o.dec_us / 1000), (int)(dt / 1000));
        }
    }
    if (strip != nullptr) {
        heap_caps_free(strip);
    }
    xEventGroupSetBits(s.done, BIT_SHOW);
    vTaskDelete(nullptr);
}

// ---------- the NVR side ----------

bool have_ip();

bool running(uint32_t gen)
{
    return !s.stop.load() && (s.gen.load() == gen);
}

InBuf *take_free(int wait_ms)
{
    InBuf *b = nullptr;
    if (xQueueReceive(s.free_in, &b, pdMS_TO_TICKS(wait_ms)) != pdTRUE) {
        return nullptr;
    }
    return b;
}

void queue_full(InBuf *b)
{
    b->ready_us = now_us();
    xQueueSend(s.full_in, &b, portMAX_DELAY);
}

// Logs the lines of a text answer that contain every word of one of the filters.
class LineFilter {
public:
    LineFilter(const char *what, std::vector<std::vector<std::string>> filters) : _what(what), _filters(filters) {}

    bool feed(const uint8_t *d, size_t n)
    {
        for (size_t i = 0; i < n; i++) {
            char c = (char)d[i];
            if (c == '\n') {
                flush();
            } else if (c != '\r') {
                if (_line.size() < 400) {
                    _line += c;
                }
            }
        }
        return _logged < 160;
    }

    void flush()
    {
        for (const auto &f : _filters) {
            bool all = true;
            for (const auto &word : f) {
                all = all && (_line.find(word) != std::string::npos);
            }
            if (all && !_line.empty()) {
                ESP_LOGI(TAG, "Probe %s: %s", _what, _line.c_str());
                _logged++;
                break;
            }
        }
        _line.clear();
    }

    int logged() const
    {
        return _logged;
    }

private:
    const char *_what;
    std::vector<std::vector<std::string>> _filters;
    std::string _line;
    int _logged = 0;
};

bool check_auth(NetResult r)
{
    if (r == NetResult::AUTH_REFUSED) {
        s.auth_refused = true;
        set_status("Login refused");
        set_loading("Login refused");
        return false;
    }
    return true;
}

// Once per boot, in its own task while the video plays: the NVR's encoder settings for this camera (read
// only), to know what each stream is and what it could be set to. Its own AuthGuard, the same rule.
void probe_task(void *arg)
{
    (void)arg;
    AuthGuard guard;
    int ch = s.channel.load();
    std::string idx = "[" + std::to_string(ch - 1) + "]";
    struct Req {
        const char *what;
        std::string path;
        std::vector<std::vector<std::string>> filters;
    };
    std::vector<Req> reqs = {
        {"encode", "/cgi-bin/configManager.cgi?action=getConfig&name=Encode",
            {{"Encode" + idx + ".MainFormat[0].Video."}, {"Encode" + idx + ".ExtraFormat[0].Video."},
             {"Encode" + idx + ".ExtraFormat[0].VideoEnable"}, {"Encode" + idx + ".ExtraFormat[1].Video."},
             {"Encode" + idx + ".ExtraFormat[1].VideoEnable"}}
        },
        {"caps", "/cgi-bin/encode.cgi?action=getConfigCaps&channel=" + std::to_string(ch),
            {{"ExtraFormat[0].Video.CompressionTypes"}, {"ExtraFormat[0].Video.ResolutionTypes"},
             {"ExtraFormat[0].Video.FPSMax"}, {"ExtraFormat[0].Video.BitRateOptions"},
             {"ExtraFormat[0].Video.H264Profile"}, {"ExtraFormat[0].Video.Profile"},
             {"ExtraFormat[1].Video.CompressionTypes"}, {"ExtraFormat[1].Video.ResolutionTypes"},
             {"ExtraFormat[1].Video.FPSMax"}, {"MainFormat[0].Video.CompressionTypes"}}
        },
    };
    for (auto &r : reqs) {
        if (s.stop.load() || s.auth_refused.load()) {
            break;
        }
        LineFilter f(r.what, r.filters);
        HttpReply reply;
        NetResult res = http_get(s.login, guard, r.path, &reply, [&](const uint8_t *d, size_t n) {
            return f.feed(d, n);
        }, s.stop, HTTP_TIMEOUT_MS);
        f.flush();
        if (!check_auth(res)) {
            break;
        }
        ESP_LOGI(TAG, "Probe %s ch%d: %s, HTTP %d, %u bytes in %u ms, %d lines kept", r.what, ch, net_result_name(res),
                 reply.status, (unsigned)reply.body_bytes, (unsigned)(reply.total_us / 1000), f.logged());
    }
    xEventGroupSetBits(s.done, BIT_PROBE);
    vTaskDeleteWithCaps(nullptr);
}

// A stream request for channel ch got a 4xx answer (not 401 or 403). True when that is this camera being
// offline rather than the stream not existing: the NVR's camera states say so (waited for up to 1.5 s when
// still asked), or this stream already played for another camera.
bool answer_means_offline(int ch, Source source)
{
    int64_t until = now_us() + 1500 * 1000;
    while ((s.states_result.load() == 0) && (now_us() < until) && !s.stop.load()) {
        vTaskDelay(pdMS_TO_TICKS(50));
    }
    if ((s.states_result.load() == 1) && !channel_online(ch)) {
        return true;
    }
    std::lock_guard<std::mutex> g(s_plan_lock);
    return s_plan.played() == (int)source;
}

bool offline_status(int status)
{
    return (status >= 400) && (status < 500) && (status != 401) && (status != 403);
}

// One MJPEG stream until the camera changes, the app closes, or it stalls.
Outcome play_mjpeg(uint32_t gen, int subtype, std::string *why)
{
    int ch = s.channel.load();
    std::string path = "/cgi-bin/mjpg/video.cgi?channel=" + std::to_string(ch) + "&subtype=" + std::to_string(subtype);
    MultipartReader *reader = nullptr;
    std::string text;
    bool checked = false;
    bool multipart = false;
    bool stalled = false;
    HttpReply reply;
    int64_t t_last = now_us();
    int64_t t_answer = 0;
    uint32_t shown_at_start = s.session_shown.load();
    NetResult res = http_get(s.login, s.guard, path, &reply, [&](const uint8_t *d, size_t n) {
        if (!checked) {
            checked = true;
            t_answer = now_us();
            note_first_frame_step(gen, &FirstFrame::answer_us);
            const std::string *ct = reply.head.get("Content-Type");
            std::string boundary = (ct != nullptr) ? multipart_boundary(*ct) : "";
            ESP_LOGI(TAG, "MJPEG ch%d subtype %d: HTTP %d, Content-Type %s, answer %u ms after the login request", ch,
                     subtype, reply.status, (ct != nullptr) ? ct->c_str() : "none", (unsigned)(reply.first_byte_us / 1000));
            if ((reply.status == 200) && !boundary.empty()) {
                multipart = true;
                reader = new MultipartReader(boundary, IN_MAX_BYTES);
                set_loading("Connecting to the camera");
            }
        }
        if (!multipart) {
            for (size_t i = 0; (i < n) && (text.size() < 200); i++) {
                char c = (char)d[i];
                text += ((c >= 32) && (c < 127)) ? c : ' ';
            }
            return text.size() < 200;
        }
        reader->feed(d, n, [&](const uint8_t *part, size_t len) {
            if ((len < 4) || (part[0] != 0xff) || (part[1] != 0xd8)) {
                return;
            }
            int64_t t = now_us();
            note_first_frame_step(gen, &FirstFrame::data_us);
            s.stats.net_items++;
            s.stats.net_bytes += (uint32_t)len;
            s.stats.net_us += (uint32_t)(t - t_last);
            atomic_max(s.stats.net_max_us, (uint32_t)(t - t_last));
            t_last = t;
            InBuf *b = take_free(0);
            if ((b == nullptr) || !b->ensure(len)) {
                s.stats.dropped++;  // the decoder is behind: this frame goes, the next one is newer anyway
                if (b != nullptr) {
                    xQueueSend(s.free_in, &b, portMAX_DELAY);
                }
                return;
            }
            memcpy(b->data, part, len);
            b->len = len;
            b->gen = gen;
            queue_full(b);
        });
        if (now_us() - t_last > STALL_US) {
            stalled = true;
            return false;
        }
        if ((t_answer > 0) && (now_us() - t_answer > NO_PICTURE_US) && (s.session_shown.load() == shown_at_start)) {
            return false;
        }
        return running(gen);
    }, s.stop, (int)(STALL_US / 1000));
    unsigned parts = (reader != nullptr) ? reader->parts : 0;
    delete reader;
    if (!check_auth(res)) {
        return Outcome::LOGIN_REFUSED;
    }
    if (!running(gen)) {
        return Outcome::STOPPED;
    }
    if (!checked) {
        ESP_LOGW(TAG, "MJPEG ch%d subtype %d: no answer (%s)", ch, subtype, net_result_name(res));
        return Outcome::NO_ANSWER;
    }
    if (!multipart && offline_status(reply.status) &&
            answer_means_offline(ch, (subtype == 1) ? Source::MJPEG_1 : Source::MJPEG_2)) {
        ESP_LOGW(TAG, "MJPEG ch%d (%s): HTTP %d, the camera is offline", ch, display_name(ch).c_str(), reply.status);
        return Outcome::CHANNEL_OFFLINE;
    }
    if (!multipart) {
        ESP_LOGW(TAG, "MJPEG ch%d subtype %d: not an MJPEG stream (HTTP %d), first bytes: %s", ch, subtype,
                 reply.status, text.c_str());
        *why = std::string(source_name((subtype == 1) ? Source::MJPEG_1 : Source::MJPEG_2)) + ": not offered";
        return Outcome::UNPLAYABLE;
    }
    bool played = s.session_shown.load() != shown_at_start;
    ESP_LOGW(TAG, "MJPEG ch%d subtype %d ended: %u parts, %s", ch, subtype, parts,
             stalled ? "no frame for 5 s" : (played ? "the stream closed" : "no picture in 10 s"));
    if (!played && (parts == 0)) {
        *why = std::string(source_name((subtype == 1) ? Source::MJPEG_1 : Source::MJPEG_2)) + ": no frames";
        return Outcome::UNPLAYABLE;
    }
    if (!played) {
        *why = std::string(source_name((subtype == 1) ? Source::MJPEG_1 : Source::MJPEG_2)) + ": frames do not decode";
        return Outcome::UNPLAYABLE;
    }
    return Outcome::PLAYED;
}

// At each open, in its own task beside the stream: which cameras the NVR has connected (read only). A camera
// that came back since the last open shows again. Its own AuthGuard, the same rule.
void state_task(void *arg)
{
    (void)arg;
    AuthGuard guard;
    while (!s.stop.load() && !have_ip()) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    std::string body;
    HttpReply reply;
    NetResult res = NetResult::STOPPED;
    if (!s.stop.load()) {
        res = http_get(s.login, guard, "/cgi-bin/LogicDeviceManager.cgi?action=getCameraState&uniqueChannels[0]=-1",
                       &reply, [&](const uint8_t *d, size_t n) {
            body.append((const char *)d, std::min(n, (size_t)16384 - std::min(body.size(), (size_t)16384)));
            return body.size() < 16384;
        }, s.stop, HTTP_TIMEOUT_MS);
    }
    if (check_auth(res) && (res == NetResult::OK) && (reply.status == 200)) {
        ChannelSet found;
        int n = parse_camera_states(body, &found);
        if (n > 0) {
            std::string line;
            for (int ch = 1; ch <= CHANNELS; ch++) {
                line += " ch" + std::to_string(ch) + (found.online(ch) ? " on" : " OFF");
            }
            ESP_LOGI(TAG, "Camera states (%d channels, %u ms):%s", n, (unsigned)(reply.total_us / 1000), line.c_str());
            {
                std::lock_guard<std::mutex> g(s.chan_lock);
                s.channels = found;
            }
            s.states_result = 1;
        } else {
            ESP_LOGW(TAG, "Camera states: HTTP 200 with no states, first bytes: %.80s", body.c_str());
            s.states_result = -1;
        }
    } else {
        ESP_LOGW(TAG, "Camera states: %s, HTTP %d; offline cameras are found when their stream answers 4xx",
                 net_result_name(res), reply.status);
        s.states_result = -1;
    }
    // The names as the NVR has them (ChannelTitle), shown from now on.
    if (!s.stop.load() && !s.auth_refused.load()) {
        std::string titles;
        HttpReply treply;
        NetResult tres = http_get(s.login, guard, "/cgi-bin/configManager.cgi?action=getConfig&name=ChannelTitle", &treply,
        [&](const uint8_t *d, size_t n) {
            titles.append((const char *)d, std::min(n, (size_t)8192 - std::min(titles.size(), (size_t)8192)));
            return titles.size() < 8192;
        }, s.stop, HTTP_TIMEOUT_MS);
        std::string names[CHANNELS];
        int n = (check_auth(tres) && (tres == NetResult::OK) && (treply.status == 200)) ? parse_channel_titles(titles, names) : 0;
        if (n > 0) {
            std::string line;
            {
                std::lock_guard<std::mutex> g(s.status_lock);
                for (int i = 0; i < CHANNELS; i++) {
                    if (!names[i].empty()) {
                        s.titles[i] = names[i];
                    }
                    line += " ch" + std::to_string(i + 1) + "=" + (names[i].empty() ? "?" : names[i]);
                }
            }
            ESP_LOGI(TAG, "Channel titles from the NVR:%s", line.c_str());
            s.ui_dirty = true;
        } else {
            ESP_LOGW(TAG, "Channel titles: %s, HTTP %d; the built in names stay", net_result_name(tres), treply.status);
        }
    }
    xEventGroupSetBits(s.done, BIT_STATE);
    vTaskDeleteWithCaps(nullptr);
}

bool have_ip()
{
    esp_netif_t *netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    esp_netif_ip_info_t ip = {};
    return (netif != nullptr) && (esp_netif_get_ip_info(netif, &ip) == ESP_OK) && (ip.ip.addr != 0);
}

// Waits until Wi-Fi has an address (checked every 100 ms, so the stream starts as soon as it is up).
// False when the app is closing.
bool wait_for_wifi(uint32_t gen)
{
    if (have_ip()) {
        return true;
    }
    int64_t t0 = now_us();
    set_status("Connecting to Wi-Fi");
    set_loading("Connecting to Wi-Fi");
    while (!s.stop.load() && !have_ip()) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    if (s.stop.load()) {
        return false;
    }
    note_first_frame_step(gen, &FirstFrame::network_up_us);
    ESP_LOGI(TAG, "Wi-Fi has an address after %u ms of waiting", (unsigned)((now_us() - t0) / 1000));
    return true;
}

std::string bad_streams_note()
{
    std::lock_guard<std::mutex> g(s_plan_lock);
    std::string out;
    for (int i = 0; i < SOURCE_COUNT; i++) {
        if (s_plan.bad(i)) {
            out += (out.empty() ? "" : ", ");
            out += std::string("no ") + source_name((Source)i);
        }
    }
    return out;
}

void net_task(void *arg)
{
    (void)arg;
    int no_answer = 0;
    while (!s.stop.load()) {
        if (s.auth_refused.load()) {
            vTaskDelay(pdMS_TO_TICKS(200));
            continue;
        }
        uint32_t gen = s.gen.load();
        if (!wait_for_wifi(gen)) {
            break;
        }
        int ch = s.channel.load();
        int online_count;
        int other;
        {
            std::lock_guard<std::mutex> g(s.chan_lock);
            online_count = s.channels.count_shown();
            other = s.channels.step(ch, s.last_dir.load());
        }
        if (online_count == 0) {
            set_status("No camera is connected to the NVR");
            set_loading("No camera connected");
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }
        if (!channel_shown(ch)) {
            go_to_channel(other, listed(ch) ? "offline, skipped" : "not in the list, skipped");
            continue;
        }
        int src;
        {
            std::lock_guard<std::mutex> g(s_plan_lock);
            src = s_plan.next();
        }
        if (src < 0) {
            set_status("No live stream the board can play");
            set_loading("No live stream");
            set_note(bad_streams_note());
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }
        Source source = (Source)src;
        s.source = src;
        {
            std::lock_guard<std::mutex> g(s.ff_lock);
            if (s.ff_gen == gen) {
                s.ff_source = src;
            }
        }
        char status[64];
        snprintf(status, sizeof(status), "Connecting (%s)", source_name(source));
        set_status(status);
        ESP_LOGI(TAG, "Live ch%d (%s) over %s", s.channel.load(), display_name(s.channel.load()).c_str(), source_name(source));
        std::string why;
        Outcome o = play_mjpeg(gen, subtype_of(source), &why);
        {
            std::lock_guard<std::mutex> g(s_plan_lock);
            s_plan.result(src, o);
        }
        s.source = -1;
        switch (o) {
        case Outcome::PLAYED:
            no_answer = 0;
            // The stream ended or stalled: the last picture stays dimmed while it connects again.
            set_loading("Connecting to the camera");
            start_first_frame_clock(gen);
            break;
        case Outcome::UNPLAYABLE:
            ESP_LOGW(TAG, "%s", why.c_str());
            set_note(bad_streams_note());
            break;
        case Outcome::NO_ANSWER:
            set_status("Waiting for the NVR");
            set_loading("Connecting to the camera");
            vTaskDelay(pdMS_TO_TICKS(std::min(250 * (1 << std::min(no_answer, 3)), 2000)));
            no_answer++;
            break;
        case Outcome::CHANNEL_OFFLINE: {
            std::lock_guard<std::mutex> g(s.chan_lock);
            s.channels.set_online(ch, false);
            break;
        }
        case Outcome::LOGIN_REFUSED:
        case Outcome::STOPPED:
            break;
        }
    }
    xEventGroupSetBits(s.done, BIT_NET);
    vTaskDeleteWithCaps(nullptr);
}

// ---------- LVGL side ----------

// White text on black rendered by LVGL into a w x h coverage mask (its brightness). The snapshot buffer has
// room for the label's ext draw size around it (snapshot_shape): with a buffer of only w x h, lv_snapshot
// refuses every label and nothing is drawn.
bool render_coverage(lv_obj_t *label, const std::string &text, int w, int h, uint8_t *out)
{
    lv_label_set_text(label, text.c_str());
    lv_obj_update_layout(label);
    int ext = (int)lv_obj_get_ext_draw_size(label);
    SnapshotShape shape = snapshot_shape(w, h, ext);
    shape.stride = (int)lv_draw_buf_width_to_stride((uint32_t)shape.w, LV_COLOR_FORMAT_RGB565);
    shape.bytes = (size_t)shape.stride * shape.h;
    uint8_t *tmp = s.snap_px;
    if ((tmp == nullptr) || (shape.bytes > SNAP_BYTES)) {
        ESP_LOGW(TAG, "No room for a %dx%d text snapshot (%u bytes)", shape.w, shape.h, (unsigned)shape.bytes);
        return false;
    }
    lv_draw_buf_t buf;
    bool ok = (lv_draw_buf_init(&buf, shape.w, shape.h, LV_COLOR_FORMAT_RGB565, shape.stride, tmp, (uint32_t)shape.bytes) ==
               LV_RESULT_OK) && (lv_snapshot_take_to_draw_buf(label, LV_COLOR_FORMAT_RGB565, &buf) == LV_RESULT_OK) &&
              ((int)buf.header.w == shape.w) && ((int)buf.header.h == shape.h);
    if (ok) {
        coverage_from_snapshot(tmp, (int)buf.header.stride, ext, w, h, out);
    } else {
        ESP_LOGW(TAG, "Text snapshot %dx%d (ext %d) failed: \"%s\" is not drawn", w, h, ext, text.c_str());
    }
    return ok;
}

// On the LVGL task. The panel belongs to the camera display path for as long as the app is open: LVGL
// renders the name and the spinner's line into masks (lv_snapshot) and the show task blends them in, so
// nothing depends on LVGL's own flushes.
void ui_cb(lv_timer_t *t)
{
    (void)t;
    if (s.show_task == nullptr) {
        return;
    }
    if (!s.took_over.load()) {
        if (esp_lv_adapter_set_dummy_draw(s.disp, true) != ESP_OK) {
            ESP_LOGW(TAG, "Could not take over the display, trying again");
            return;
        }
        s.took_over = true;
        s.clear_pending = true;
        s.ui_dirty = true;
    }
    bool show = s.slider_show.update(lv_tick_get(), s.pressing);
    s.slider_visible = show;
    if (s.name_trigger.exchange(false)) {
        s.name_show.trigger(lv_tick_get());
    }
    s.name_visible = s.name_show.update(lv_tick_get(), s.pressing);
    if (show) {
        char zt[16];
        {
            std::lock_guard<std::mutex> g(s.view_lock);
            zoom_text(s.view, zt, sizeof(zt));
        }
        if ((s.pill_drawn != zt) && (xSemaphoreTake(s.panel_lock, pdMS_TO_TICKS(50)) == pdTRUE)) {
            if (render_coverage(s.pill_label, zt, PILL_W, PILL_H, s.pill_text)) {
                s.pill_drawn = zt;
                s.pill_ready = true;
                s.pill_seq.fetch_add(1);
            }
            xSemaphoreGive(s.panel_lock);
        }
    }
    if (!s.ui_dirty.exchange(false)) {
        return;
    }
    std::string name = display_name(s.channel.load());
    std::string spin;
    {
        std::lock_guard<std::mutex> g(s.status_lock);
        spin = s.spin_text_str;
    }
    if ((name == s.label_drawn) && (spin == s.spin_text_drawn)) {
        return;
    }
    if (xSemaphoreTake(s.panel_lock, pdMS_TO_TICKS(200)) != pdTRUE) {
        s.ui_dirty = true;
        return;
    }
    if (name != s.label_drawn) {
        if (render_coverage(s.name_label, name, LABEL_W, LABEL_H, s.label_text)) {
            make_shadow(s.label_text, s.label_shadow, LABEL_W, LABEL_H, SHADOW_DY, SHADOW_BLUR, SHADOW_256);
            s.label_drawn = name;
            s.label_ready = true;
            // The name shows over the next picture; over a dimmed picture or a bar it is drawn again now.
            s.bars_pending = true;
            if (s.loading.load()) {
                s.loading_seq.fetch_add(1);
            }
        }
    }
    if (spin != s.spin_text_drawn) {
        if (render_coverage(s.spin_label, spin, SPIN_BOX_W, SPIN_TEXT_H, s.spin_text)) {
            s.spin_text_drawn = spin;
            s.spin_text_ready = true;
        }
    }
    xSemaphoreGive(s.panel_lock);
}

void handle_key(Key key)
{
    int step = key_channel_step(key);
    ChannelSet set;
    {
        std::lock_guard<std::mutex> g(s.chan_lock);
        set = s.channels;
    }
    int cur = s.channel.load();
    int ch;
    {
        std::lock_guard<std::mutex> g(s.view_lock);
        ch = apply_key(key, set, cur, &s.view);  // Middle: the same camera, filled again
    }
    if (step != 0) {
        s.last_dir = step;
    }
    s.name_trigger = true;  // Middle (reset) shows the name too
    if (ch != cur) {
        go_to_channel(ch, nullptr);
    }
}

constexpr gpio_num_t KEY_GPIO[3] = {GPIO_NUM_0, GPIO_NUM_16, GPIO_NUM_18};

void keys_cb(lv_timer_t *t)
{
    (void)t;
    if (!s.keys_started) {
        gpio_config_t cfg = {};
        // As in Aerials: the internal pull up also keeps GPIO16 (the power key through a BSS138) from floating.
        cfg.pin_bit_mask = (1ULL << GPIO_NUM_0) | (1ULL << GPIO_NUM_16) | (1ULL << GPIO_NUM_18);
        cfg.mode = GPIO_MODE_INPUT;
        cfg.pull_up_en = GPIO_PULLUP_ENABLE;
        cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
        cfg.intr_type = GPIO_INTR_DISABLE;
        if (gpio_config(&cfg) != ESP_OK) {
            return;
        }
        for (int i = 0; i < 3; i++) {
            s.debounce[i].start(gpio_get_level(KEY_GPIO[i]));
            s.key_down[i] = false;
        }
        s.keys_started = true;
        return;
    }
    // A short press of Middle resets the view; a long press still powers off through the AXP2101.
    static const Key KEYS[3] = {Key::FIRST, Key::MIDDLE, Key::LAST};
    static const char *NAMES[3] = {"First (Prev)", "Middle (reset)", "Last (Next)"};
    for (int i = 0; i < 3; i++) {
        s.debounce[i].update(gpio_get_level(KEY_GPIO[i]));
        bool down = screen_idle_key_level((int)KEY_GPIO[i], s.debounce[i].pressed());
        if (down == s.key_down[i]) {
            continue;
        }
        s.key_down[i] = down;
        if (down) {
            ESP_LOGI(TAG, "Key %s", NAMES[i]);
            handle_key(KEYS[i]);
        }
    }
}

// One finger: from the right strip it drives the zoom slider (the finger's height is the zoom), elsewhere it
// pans; a double tap goes back to filled. Any touch shows the slider (ui_cb).
void touch_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    lv_indev_t *indev = lv_indev_active();
    if (indev == nullptr) {
        return;
    }
    lv_point_t p;
    lv_indev_get_point(indev, &p);
    if (code == LV_EVENT_PRESSED) {
        s.pressing = true;
        s.last_touch = p;
        s.press_at = p;
        s.press_ms = lv_tick_get();
        s.drag.press(p.x, p.y);
    } else if ((code == LV_EVENT_PRESSING) && s.pressing) {
        int dx = p.x - s.last_touch.x;
        int dy = p.y - s.last_touch.y;
        s.last_touch = p;
        if (s.drag.grabbing()) {
            if (s.drag.move(p.x, p.y)) {
                std::lock_guard<std::mutex> g(s.view_lock);
                if (set_zoom_position(&s.view, slider_position_at(p.y))) {
                    ESP_LOGD(TAG, "Slider: zoom %.2f", s.view.zoom());
                }
            }
        } else if ((dx != 0) || (dy != 0)) {
            std::lock_guard<std::mutex> g(s.view_lock);
            s.view.pan(dx, dy);
        }
    } else if ((code == LV_EVENT_RELEASED) || (code == LV_EVENT_PRESS_LOST)) {
        if (s.pressing && (code == LV_EVENT_RELEASED) && !s.drag.active()) {
            if (s.dtap.release(s.press_at.x, s.press_at.y, s.press_ms, p.x, p.y, lv_tick_get())) {
                std::lock_guard<std::mutex> g(s.view_lock);
                s.view.reset();
                ESP_LOGI(TAG, "Double tap: filled view");
            }
        } else {
            s.dtap.cancel();
        }
        if (s.drag.active()) {
            std::lock_guard<std::mutex> g(s.view_lock);
            ESP_LOGI(TAG, "Slider: zoom %.2f", s.view.zoom());
        }
        s.drag.release();
        s.pressing = false;
    }
}

void stats_cb(lv_timer_t *t)
{
    (void)t;
    int64_t now = now_us();
    float secs = (float)(now - s.stats_t0) / 1e6f;
    s.stats_t0 = now;
    if (secs <= 0) {
        return;
    }
    Stats &st = s.stats;
    uint32_t items = st.net_items.exchange(0);
    uint32_t bytes = st.net_bytes.exchange(0);
    uint32_t net_us = st.net_us.exchange(0);
    uint32_t net_max = st.net_max_us.exchange(0);
    uint32_t dec = st.dec_count.exchange(0);
    uint32_t dec_us = st.dec_us.exchange(0);
    uint32_t dec_max = st.dec_max_us.exchange(0);
    uint32_t dec_fail = st.dec_fail.exchange(0);
    uint32_t conv_us = st.conv_us.exchange(0);
    uint32_t shown = st.shown.exchange(0);
    uint32_t draw_us = st.draw_us.exchange(0);
    uint32_t lat_us = st.lat_us.exchange(0);
    uint32_t lat_max = st.lat_max_us.exchange(0);
    uint32_t dropped = st.dropped.exchange(0);
    int src = s.source.load();
    float zoom;
    {
        std::lock_guard<std::mutex> g(s.view_lock);
        zoom = s.view.zoom();
    }
    ESP_LOGI(TAG, "[%s ch%d zoom %.2f] %.1f s: shown %.1f fps, in %.1f/s %.0f kbit/s (%.1f KB each), frame gap %.0f ms "
             "avg (max %u), decode %.1f ms avg (max %u, %u failed), convert %.1f ms, draw %.1f ms, latency %.0f ms avg "
             "(max %u), dropped %u, %dx%d -> %dx%d | PSRAM free %u (largest %u), internal free %u "
             "(largest %u)",
             (src >= 0) ? source_name((Source)src) : "none", s.channel.load(), zoom, secs, shown / secs, items / secs,
             bytes * 8.0f / 1000.0f / secs, items ? bytes / 1024.0f / items : 0.0f, items ? net_us / 1000.0f / items : 0.0f,
             net_max / 1000, dec ? dec_us / 1000.0f / dec : 0.0f, dec_max / 1000, dec_fail,
             dec ? conv_us / 1000.0f / dec : 0.0f, shown ? draw_us / 1000.0f / shown : 0.0f,
             shown ? lat_us / 1000.0f / shown : 0.0f, lat_max / 1000, dropped, st.src_w.load(),
             st.src_h.load(), st.out_w.load(), st.out_h.load(), (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
    if (!s.auth_refused.load() && (src >= 0) && (shown > 0)) {
        char text[64];
        snprintf(text, sizeof(text), "Live %s: %.1f fps", source_name((Source)src), shown / secs);
        set_status(text);
    }
    // Once per boot, the encoder settings, while the video plays.
    if (!s_probed && (s.first_picture_us > 0) && (now - s.first_picture_us > PROBE_AFTER_US) && !s.stop.load()) {
        s_probed = true;
        TaskHandle_t h = nullptr;
        if (xTaskCreatePinnedToCoreWithCaps(probe_task, "cam_probe", 8192, nullptr, 3, &h, 0,
                                            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) == pdPASS) {
            s.started |= BIT_PROBE;
        }
    }
}

// The screen object and three labels that are never drawn by LVGL itself (the panel is the app's while it is
// open): the name, the spinner's line and the slider's zoom, rendered with lv_snapshot as white on black.
lv_obj_t *make_mask_label(lv_obj_t *parent, int w, int h, const lv_font_t *font, lv_text_align_t align)
{
    lv_obj_t *label = lv_label_create(parent);
    lv_obj_set_size(label, w, h);
    lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(label, align, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_bg_color(label, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(label, LV_OPA_COVER, 0);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_pad_top(label, (h - lv_font_get_line_height(font)) / 2, 0);
    return label;
}

void build_ui(lv_obj_t *screen)
{
    s.screen = screen;
    lv_obj_set_style_bg_color(screen, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    lv_obj_remove_flag(screen, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(screen, LV_OBJ_FLAG_CLICKABLE);
    s.name_label = make_mask_label(screen, LABEL_W, LABEL_H, &lv_font_montserrat_30, LV_TEXT_ALIGN_LEFT);
    lv_obj_set_pos(s.name_label, LABEL_X, LABEL_Y);
    lv_obj_set_style_pad_left(s.name_label, 2, 0);
    s.spin_label = make_mask_label(screen, SPIN_BOX_W, SPIN_TEXT_H, &lv_font_montserrat_20, LV_TEXT_ALIGN_CENTER);
    lv_obj_set_pos(s.spin_label, SPIN_BOX_X, SPIN_BOX_Y + SPIN_TEXT_Y);
    lv_obj_set_style_pad_top(s.spin_label, 0, 0);
    s.pill_label = make_mask_label(screen, PILL_W, PILL_H, &lv_font_montserrat_20, LV_TEXT_ALIGN_CENTER);
    lv_obj_set_pos(s.pill_label, PILL_X, TRACK_BOTTOM - PILL_H / 2);
    lv_obj_add_event_cb(screen, touch_cb, LV_EVENT_PRESSED, nullptr);
    lv_obj_add_event_cb(screen, touch_cb, LV_EVENT_PRESSING, nullptr);
    lv_obj_add_event_cb(screen, touch_cb, LV_EVENT_RELEASED, nullptr);
    lv_obj_add_event_cb(screen, touch_cb, LV_EVENT_PRESS_LOST, nullptr);
}

void free_all()
{
    for (InBuf &b : s.in) {
        if (!b.lent) {
            heap_caps_free(b.data);
        }
        b = InBuf();
    }
    if (s.lent) {
        esp_brookesia::apps::video::player_return_buffers();
        s.lent = false;
    } else {
        heap_caps_free(s.out_px);
        heap_caps_free(s.spare);
    }
    s.out_px = nullptr;
    s.spare = nullptr;
    s.block_px = s.spin_bg = s.spin_px = nullptr;
    s.spin_text = s.label_text = s.label_shadow = nullptr;
    s.snap_px = nullptr;
    s.slider_bg = nullptr;
    s.name_bg = nullptr;
    s.slider_light = s.slider_shade = s.pill_text = nullptr;
    s.label_ready = false;
    s.pill_ready = false;
    s.slider_on = false;
    if (s.free_in) vQueueDelete(s.free_in);
    if (s.full_in) vQueueDelete(s.full_in);
    if (s.out_free) vSemaphoreDelete(s.out_free);
    if (s.out_ready) vSemaphoreDelete(s.out_ready);
    if (s.panel_lock) vSemaphoreDelete(s.panel_lock);
    if (s.done) vEventGroupDelete(s.done);
    s.free_in = s.full_in = nullptr;
    s.out_free = s.out_ready = s.panel_lock = nullptr;
    s.done = nullptr;
}

void stop_all()
{
    s.stop = true;
    if ((s.done != nullptr) && (s.started != 0)) {
        EventBits_t got = xEventGroupWaitBits(s.done, s.started, pdFALSE, pdTRUE, pdMS_TO_TICKS(3000));
        if ((got & s.started) != s.started) {
            ESP_LOGE(TAG, "Camera tasks did not stop in 3 s (bits 0x%x of 0x%x); their memory is kept", (unsigned)got,
                     (unsigned)s.started);
            s.net_task = s.dec_task = s.show_task = nullptr;
            return;
        }
    }
    if (s.took_over.load() && (s.disp != nullptr)) {
        esp_lv_adapter_set_dummy_draw(s.disp, false);
        s.took_over = false;
    }
    s.net_task = s.dec_task = s.show_task = nullptr;
    s.started = 0;
    free_all();
    ESP_LOGI(TAG, "Stopped (PSRAM free %u, largest block %u, internal free %u)",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
}

// The output frame from the video player's first frame, the small buffers from its second, the input
// buffers from its read slots. Only when it cannot lend them (a video still stopping) are they allocated.
bool take_buffers()
{
    esp_brookesia::apps::video::LentBuffers lb = {};
    size_t spare_need = BLOCK_BYTES + 2 * (size_t)SPIN_BOX_W * SPIN_BOX_H * 2 + (size_t)SPIN_BOX_W * SPIN_TEXT_H +
                        2 * (size_t)LABEL_W * LABEL_H + SNAP_BYTES + (size_t)SL_W * SL_H * 2 + (size_t)LABEL_W * LABEL_H * 2 + 2 * (size_t)SL_W * SL_H +
                        (size_t)PILL_W * PILL_H + 16 * 10;
    if (esp_brookesia::apps::video::player_lend_buffers(&lb) && (lb.frame_bytes >= OUT_BYTES) &&
            (lb.frame_bytes >= spare_need) && (lb.slot_count >= IN_COUNT)) {
        s.lent = true;
        s.out_px = lb.frames[0];
        s.spare = (uint8_t *)lb.frames[1];
        for (int i = 0; i < IN_COUNT; i++) {
            s.in[i].data = lb.slots[i];
            s.in[i].cap = lb.slot_bytes;
            s.in[i].lent = true;
        }
    } else {
        if (s.lent) {
            esp_brookesia::apps::video::player_return_buffers();
        }
        s.lent = false;
        ESP_LOGW(TAG, "The video buffers could not be lent; allocating our own");
        s.out_px = (uint16_t *)heap_caps_aligned_alloc(64, OUT_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        s.spare = (uint8_t *)heap_caps_aligned_alloc(64, spare_need, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        for (InBuf &b : s.in) {
            b.lent = false;
            if (!b.ensure(OWN_IN_BYTES)) {
                return false;
            }
        }
        if ((s.out_px == nullptr) || (s.spare == nullptr)) {
            return false;
        }
    }
    uint8_t *p = s.spare;
    auto take = [&](size_t n) {
        uint8_t *r = p;
        p += (n + 15) & ~(size_t)15;
        return r;
    };
    s.block_px = (uint16_t *)take(BLOCK_BYTES);
    s.spin_bg = (uint16_t *)take((size_t)SPIN_BOX_W * SPIN_BOX_H * 2);
    s.spin_px = (uint16_t *)take((size_t)SPIN_BOX_W * SPIN_BOX_H * 2);
    s.spin_text = take((size_t)SPIN_BOX_W * SPIN_TEXT_H);
    s.label_text = take((size_t)LABEL_W * LABEL_H);
    s.label_shadow = take((size_t)LABEL_W * LABEL_H);
    s.snap_px = take(SNAP_BYTES);
    s.slider_bg = (uint16_t *)take((size_t)SL_W * SL_H * 2);
    s.name_bg = (uint16_t *)take((size_t)LABEL_W * LABEL_H * 2);
    s.slider_light = take((size_t)SL_W * SL_H);
    s.slider_shade = take((size_t)SL_W * SL_H);
    s.pill_text = take((size_t)PILL_W * PILL_H);
    memset(s.slider_bg, 0, (size_t)SL_W * SL_H * 2);
    memset(s.name_bg, 0, (size_t)LABEL_W * LABEL_H * 2);
    memset(s.pill_text, 0, (size_t)PILL_W * PILL_H);
    memset(s.spin_text, 0, (size_t)SPIN_BOX_W * SPIN_TEXT_H);
    memset(s.spin_bg, 0, (size_t)SPIN_BOX_W * SPIN_BOX_H * 2);
    memset(s.out_px, 0, OUT_BYTES);
    return true;
}

bool start_all()
{
    s.stop = false;
    s.took_over = false;
    s.auth_refused = false;
    s.have_picture = false;
    s.spin_text_ready = false;
    s.label_ready = false;
    s.spin_text_drawn.clear();
    s.label_drawn.clear();
    s.pill_drawn.clear();
    s.pill_ready = false;
    s.slider_visible = false;
    s.slider_on = false;
    s.name_visible = false;
    s.name_on = false;
    s.name_show.reset();
    s.name_trigger = true;
    s.slider_show.reset();
    s.drag.release();
    s.pressing = false;
    s.first_picture_us = 0;
    s.session_shown = 0;
    s.dtap = DoubleTap();
    {
        std::lock_guard<std::mutex> g(s.status_lock);
        s.note.clear();
        s.status_text.clear();
    }
    s.guard.reset();
    {
        std::lock_guard<std::mutex> g(s.chan_lock);
        s.channels.reset();
    }
    s.states_result = 0;
    s.gen = s.gen.load() + 1;
    s.source = -1;
    {
        std::lock_guard<std::mutex> g(s.view_lock);
        s.view = View();
    }
    s.stats_t0 = now_us();
    s.login.host = NVR_HOST;
    s.login.user = NVR_USERNAME;
    s.login.pass = NVR_PASSWORD;
    s.login.http_port = NVR_HTTP_PORT;
    start_first_frame_clock(s.gen.load());
    s.loading = true;
    s.loading_seq.fetch_add(1);
    set_status("Connecting to the camera");
    set_loading("Connecting to the camera");
    size_t psram_before = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    s.free_in = xQueueCreate(IN_COUNT, sizeof(InBuf *));
    s.full_in = xQueueCreate(IN_COUNT, sizeof(InBuf *));
    s.out_free = xSemaphoreCreateBinary();
    s.out_ready = xSemaphoreCreateBinary();
    s.panel_lock = xSemaphoreCreateMutex();
    s.done = xEventGroupCreate();
    bool ok = s.free_in && s.full_in && s.out_free && s.out_ready && s.panel_lock && s.done && take_buffers();
    if (!ok) {
        ESP_LOGE(TAG, "Not enough memory to start (PSRAM free %u, largest block %u)",
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
        free_all();
        return false;
    }
    for (InBuf &b : s.in) {
        InBuf *p = &b;
        xQueueSend(s.free_in, &p, 0);
    }
    {
        std::lock_guard<std::mutex> g(s_plan_lock);
        ESP_LOGI(TAG, "Open: NVR %s (HTTP %d), ch%d (%s, remembered while the board runs), stream %s; video "
                 "buffers %s; PSRAM free %u before the app's buffers, %u after (largest block %u), internal free %u",
                 s.login.host.c_str(), s.login.http_port, s.channel.load(),
                 display_name(s.channel.load()).c_str(), (s_plan.next() >= 0) ? source_name((Source)s_plan.next()) : "none left",
                 s.lent ? "lent" : "not lent, own ones", (unsigned)psram_before,
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    }
    xSemaphoreGive(s.out_free);
    // The display task starts even without a login, so the spinner's line shows.
    if (xTaskCreatePinnedToCore(show_task, "cam_show", 4096, nullptr, 5, &s.show_task, tskNO_AFFINITY) == pdPASS) {
        s.started |= BIT_SHOW;
    }
    if (!NVR_CONFIGURED) {
        ESP_LOGE(TAG, "No NVR login in this build (nvr.local missing at build time)");
        set_loading("No NVR login");
        return true;
    }
    // The decoder's stack is in PSRAM: it writes no flash. The display task's is internal (the panel driver
    // puts command parameters on it, see the video player). The network tasks talk to lwIP only.
    if (xTaskCreatePinnedToCoreWithCaps(dec_task, "cam_dec", 16384, nullptr, 4, &s.dec_task, 1,
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) == pdPASS) {
        s.started |= BIT_DEC;
    }
    TaskHandle_t state = nullptr;
    if (xTaskCreatePinnedToCoreWithCaps(state_task, "cam_state", 8192, nullptr, 4, &state, 0,
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) == pdPASS) {
        s.started |= BIT_STATE;
    } else {
        s.states_result = -1;
    }
    if (xTaskCreatePinnedToCoreWithCaps(net_task, "cam_net", 8192, nullptr, 5, &s.net_task, 0,
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) == pdPASS) {
        s.started |= BIT_NET;
    }
    if ((s.started & (BIT_DEC | BIT_SHOW | BIT_NET)) != (BIT_DEC | BIT_SHOW | BIT_NET)) {
        ESP_LOGE(TAG, "Could not start the camera tasks (started 0x%x)", (unsigned)s.started);
        stop_all();
        return false;
    }
    return true;
}

void delete_timers()
{
    lv_timer_t **timers[] = {&s.keys_timer, &s.stats_timer, &s.ui_timer};
    for (lv_timer_t **t : timers) {
        if (*t != nullptr) {
            lv_timer_delete(*t);
            *t = nullptr;
        }
    }
}

} // namespace

Cameras *Cameras::_instance = nullptr;

Cameras *Cameras::requestInstance(bool use_status_bar, bool use_navigation_bar)
{
    if (_instance == nullptr) {
        _instance = new Cameras(use_status_bar, use_navigation_bar);
    }
    return _instance;
}

Cameras::Cameras(bool use_status_bar, bool use_navigation_bar):
    App(APP_NAME, &esp_brookesia_app_icon_launcher_cameras_112_112, true, use_status_bar, use_navigation_bar)
{
}

Cameras::~Cameras()
{
}

bool Cameras::run(void)
{
    s.disp = lv_display_get_default();
    build_ui(lv_screen_active());
    s.keys_started = false;
    s.keys_timer = lv_timer_create(keys_cb, KEY_POLL_MS, nullptr);
    s.stats_timer = lv_timer_create(stats_cb, (uint32_t)(STATS_US / 1000), nullptr);
    s.ui_timer = lv_timer_create(ui_cb, 30, nullptr);
    start_all();
    return true;
}

bool Cameras::back(void)
{
    ESP_UTILS_CHECK_FALSE_RETURN(notifyCoreClosed(), false, "Notify core closed failed");
    return true;
}

bool Cameras::close(void)
{
    stop_all();
    delete_timers();
    s.screen = nullptr;
    return true;
}

bool Cameras::pause(void)
{
    stop_all();
    return true;
}

bool Cameras::resume(void)
{
    start_all();
    return true;
}

ESP_UTILS_REGISTER_PLUGIN_WITH_CONSTRUCTOR(systems::base::App, Cameras, APP_NAME, []()
{
    return std::shared_ptr<Cameras>(Cameras::requestInstance(), [](Cameras * p) {});
})

} // namespace esp_brookesia::apps
