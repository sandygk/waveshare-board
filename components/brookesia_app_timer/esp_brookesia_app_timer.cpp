#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <new>
#include <strings.h>
#include <vector>
#include "lvgl.h"
#include "bsp/esp-bsp.h"
#include "driver/gpio.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "freertos/idf_additions.h"
#include "esp_brookesia.hpp"
#ifdef ESP_UTILS_LOG_TAG
#   undef ESP_UTILS_LOG_TAG
#endif
#define ESP_UTILS_LOG_TAG "BS:Timer"
#include "esp_lib_utils.h"
#include "aerials_input.hpp"
#include "aerials_keys.hpp"
#include "aerials_shuffle.hpp"
#include "fav_pill.hpp"
#include "heart_icon.hpp"
#include "pin_icon.hpp"
#include "psram_alloc.hpp"
#include "screen_idle.hpp"
#include "settings_store.hpp"
#include "stack_watch.hpp"
#include "video_overlay.hpp"
#include "video_player.hpp"
#include "video_favorites.hpp"
#include "video_pin.hpp"
#include "timer_audio.hpp"
#include "timer_draw.hpp"
#include "timer_layout.hpp"
#include "timer_logic.hpp"
#include "timer_redraw.hpp"
#include "esp_brookesia_app_timer.hpp"

#define APP_NAME "Timer"
#define APP_LABEL "Aerials Timer"

using namespace std;
using namespace esp_brookesia::apps::timer;
using esp_brookesia::apps::aerials::Favorites;
using esp_brookesia::apps::aerials::HeartPress;
using esp_brookesia::apps::aerials::KeyChord;
using esp_brookesia::apps::aerials::KeyDebounce;
using esp_brookesia::apps::aerials::PillText;
using esp_brookesia::apps::aerials::PsramAllocator;
using esp_brookesia::apps::aerials::ShuffleOrder;
using esp_brookesia::apps::aerials::SkipGate;
using esp_brookesia::apps::aerials::TapFilter;
using esp_brookesia::apps::aerials::PinTap;
using esp_brookesia::apps::aerials::VideoPin;
using esp_brookesia::apps::video::Overlay;
using esp_brookesia::apps::video::OverlayImage;

LV_IMG_DECLARE(esp_brookesia_app_icon_launcher_timer_112_112);
LV_FONT_DECLARE(timer_font_digits_144);

namespace esp_brookesia::apps {

namespace {

constexpr const char *VIDEOS_DIR = BSP_SD_MOUNT_POINT "/videos";
constexpr const char *NVS_NAMESPACE = "timer";
constexpr const char *NVS_KEY_MINUTES = "minutes";
constexpr const char *NVS_KEY_PIN = "pin";        // the file name of the video last shown
constexpr const char *NVS_KEY_PINNED = "pinned";  // 1 when the app is pinned
static_assert(aerials::PIN_NAME_MAX <= SETTINGS_STR_MAX, "a pin's name must fit a string setting");
constexpr int MAX_OPEN_FAILURES = 5;
constexpr uint32_t TICK_MS = 100;
constexpr uint32_t KEY_POLL_MS = 20;
constexpr uint32_t PULSE_STEP_MS = 40;
constexpr uint32_t PULSE_PERIOD_MS = 1400;
constexpr float PULSE_LOW = 0.55f;  // the ringing ring's opacity at the bottom of a pulse
const char *KEYS_TAG = "Buttons";

// The same physical keys as Aerials: GPIO0 (BOOT) and GPIO18 have 10K pull ups and read 0 when pressed;
// GPIO16 is the power key through a BSS138, whose resting level is taken at the first poll. Holding the
// power key powers the board off through the AXP2101, so Middle acts only on a short press (KeyHold).
struct KeyMap {
    gpio_num_t gpio;
    Key key;
};
constexpr KeyMap KEYS[KEY_COUNT] = {
    {GPIO_NUM_0, Key::FIRST},
    {GPIO_NUM_16, Key::MIDDLE},
    {GPIO_NUM_18, Key::LAST},
};

// Overlay slots (and LVGL images when no video plays).
enum : int {
    PIC_RING0 = 0,  // PIC_RING0 + i is ring strip i
    PIC_DIGITS = RING_STRIPS,
    PIC_BUTTONS,
    PIC_PIN,
    PIC_HEART,  // the favorites heart, bottom right
    PIC_PILL,   // the mode's pill
    PIC_COUNT,
};
static_assert(PLAN_PIN == (1u << PIC_PIN), "the plan's bits are the picture ids");
static_assert(PLAN_HEART == (1u << PIC_HEART) && PLAN_PILL == (1u << PIC_PILL),
              "the plan's bits are the picture ids");
static_assert(PIC_COUNT <= Overlay::MAX_IMAGES, "the overlay has a slot for each picture");

Rect pic_rect(int id)
{
    if (id < PIC_DIGITS) {
        return ring_strip(id - PIC_RING0);
    }
    if (id == PIC_DIGITS) {
        return {DIGITS_X, DIGITS_Y, DIGITS_W, DIGITS_H};
    }
    if (id == PIC_PIN) {
        return {PIN_PIC_X, PIN_PIC_Y, aerials::PIN_PIC, aerials::PIN_PIC};
    }
    if (id == PIC_HEART) {
        return {HEART_PIC_X, HEART_PIC_Y, aerials::PIN_PIC, aerials::PIN_PIC};
    }
    if (id == PIC_PILL) {
        return {PILL_PIC_X, PILL_PIC_Y, aerials::PILL_PIC_W, aerials::PILL_PIC_H};
    }
    return {BTN_PIC_X, BTN_PIC_Y, BTN_PIC_W, BTN_PIC_H};
}

size_t largest_pic_bytes(void)
{
    size_t most = 0;
    for (int id = 0; id < PIC_COUNT; id++) {
        Rect r = pic_rect(id);
        most = std::max(most, video::overlay_block_bytes(r.w, r.h));
    }
    return most;
}

enum class RingLook {
    NONE,     // not drawn yet
    NORMAL,   // set and paused
    RUNNING,  // with the 12 o'clock mark
    RINGING,
};

using Text = vector<char, PsramAllocator<char>>;

struct State {
    TimerModel model;
    int saved_minutes = -1;
    TimerState last_state = TimerState::SET;

    KeyDebounce debounce[KEY_COUNT];
    KeyHold holds[KEY_COUNT] = {KeyHold(false), KeyHold(true), KeyHold(false)};
    bool keys_started = false;

    // The videos: every path in one PSRAM text buffer, a video is its offset.
    vector<uint32_t, PsramAllocator<uint32_t>> videos;
    Text text;
    ShuffleOrder order;
    SkipGate skips;
    TapFilter taps;
    lv_point_t press = {};
    bool pressed = false;
    bool playing = false;
    int open_failures = 0;
    bool start_pending = false;
    int current = -1;  // the video playing
    VideoPin pin;
    // Video favorites (video_favorites.hpp): the list on the card, the mode, the heart's touch, First and Last
    // together, the heart's flash and the mode's pill.
    Favorites fav;
    bool fav_only = false;
    HeartPress heart_press;
    KeyChord chord;
    int64_t pill_until = 0;         // 0: the pill is hidden
    int pill_text = -1;             // the pill's text (PillText), -1 before the first mode change

    // Pictures. With a video they go to the player's overlay, drawn first into the scratch block. With no
    // video (no card, no files) they are LVGL images on the black screen instead.
    Overlay *overlay = nullptr;
    uint8_t *scratch = nullptr;
    bool lvgl_mode = false;
    lv_draw_buf_t *bufs[PIC_COUNT] = {};
    lv_obj_t *imgs[PIC_COUNT] = {};

    lv_obj_t *screen = nullptr;
    lv_timer_t *tick = nullptr;
    lv_timer_t *keys_timer = nullptr;
    lv_timer_t *pulse = nullptr;
    uint32_t ring_started_ms = 0;

    // What the pictures were last asked to show (drawn now, or soon by the drawer task).
    Scene requested;
    TimerState requested_state = TimerState::SET;
    ButtonPanel panel;
    bool buttons_shown = false;  // the buttons' picture shows; under s_buttons_mux
    // Under s_buttons_mux too: the pill should show (the LVGL task), and the text its picture holds (the drawer).
    bool pill_wanted = false;
    int pill_drawn = -1;
};

State s;

// A Timer saved before the board slept, for the next run(); then logged once its pictures are up.
bool s_restore_pending = false;
sleep_logic::TimerSave s_restore;
bool s_log_restored = false;

int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

/* ---------- videos: the Aerials list, shuffled the same way ---------- */

bool has_video_ext(const char *name)
{
    const char *dot = strrchr(name, '.');
    return (dot != nullptr) && ((strcasecmp(dot, ".mjpeg") == 0) || (strcasecmp(dot, ".mjpg") == 0));
}

const char *video_path(int index)
{
    return s.text.data() + s.videos[index];
}

// Lists /sdcard/videos into PSRAM, sorted by name. Returns why there is nothing to play, or nullptr.
const char *scan_videos(void)
{
    s.videos.clear();
    s.text.clear();
    uint64_t total = 0;
    uint64_t free_bytes = 0;
    if (esp_vfs_fat_info(BSP_SD_MOUNT_POINT, &total, &free_bytes) != ESP_OK) {
        return "no SD card";
    }
    DIR *dir = opendir(VIDEOS_DIR);
    if (dir == nullptr) {
        return "no /sdcard/videos folder";
    }
    s.text.reserve(32 * 1024);
    struct dirent *de = nullptr;
    size_t dir_len = strlen(VIDEOS_DIR);
    while ((de = readdir(dir)) != nullptr) {
        if ((de->d_name[0] == '.') || !has_video_ext(de->d_name)) {
            continue;
        }
        s.videos.push_back((uint32_t)s.text.size());
        s.text.insert(s.text.end(), VIDEOS_DIR, VIDEOS_DIR + dir_len);
        s.text.push_back('/');
        s.text.insert(s.text.end(), de->d_name, de->d_name + strlen(de->d_name));
        s.text.push_back('\0');
    }
    closedir(dir);
    if (s.videos.empty()) {
        return "no .mjpeg files in /sdcard/videos";
    }
    sort(s.videos.begin(), s.videos.end(), [](uint32_t a, uint32_t b) {
        return strcasecmp(s.text.data() + a, s.text.data() + b) < 0;
    });
    ESP_UTILS_LOGI("%d videos, list %u bytes in PSRAM", (int)s.videos.size(), (unsigned)s.text.capacity());
    return nullptr;
}

void play_index(int index)
{
    if ((index < 0) || (index >= (int)s.videos.size()) || !s.playing) {
        return;
    }
    s.current = index;
    ESP_UTILS_LOGI("Video: %s", video_path(index));
    video::player_switch(video_path(index));
    const char *name = aerials::pin_file_name(video_path(index));
    if (s.pin.shown(index, name)) {
        settings_save_str_later(NVS_NAMESPACE, NVS_KEY_PIN, name);
    }
}

void skip(bool forward)
{
    if (!s.playing) {
        return;
    }
    if (!s.skips.try_skip(video::player_switch_pending(), lv_tick_get())) {
        ESP_UTILS_LOGI("%s dropped: the last skip has not shown a frame yet", forward ? "Next" : "Previous");
        return;
    }
    play_index(forward ? aerials::fav_next(s.order, s.fav, s.fav_only) : aerials::fav_prev(s.order, s.fav, s.fav_only));
}

/* ---------- pictures ---------- */

bool glyph_lookup(void *ctx, char c, GlyphBitmap *out)
{
    const lv_font_t *font = (const lv_font_t *)ctx;
    lv_font_glyph_dsc_t g = {};
    if (!lv_font_get_glyph_dsc(font, &g, (uint32_t)(uint8_t)c, 0) || g.is_placeholder) {
        return false;
    }
    const lv_font_fmt_txt_dsc_t *fd = (const lv_font_fmt_txt_dsc_t *)font->dsc;
    const lv_font_fmt_txt_glyph_dsc_t &gd = fd->glyph_dsc[g.gid.index];
    out->adv_16 = (int)gd.adv_w;
    out->box_w = gd.box_w;
    out->box_h = gd.box_h;
    out->ofs_x = gd.ofs_x;
    out->ofs_y = gd.ofs_y;
    out->bits = fd->glyph_bitmap + gd.bitmap_index;
    return true;
}

struct RingJob {
    RingStyle style;
    float fraction;
};

struct DigitsJob {
    char text[12];
};

void draw_ring_job(Canvas &cv, const void *ctx)
{
    const RingJob *job = (const RingJob *)ctx;
    draw_ring(cv, RingGeometry{}, job->style, job->fraction);
}

void draw_digits_job(Canvas &cv, const void *ctx)
{
    const DigitsJob *job = (const DigitsJob *)ctx;
    uint16_t tmp[std::max(DIGITS_W, DIGITS_H)];
    draw_text_with_shadow(cv, job->text, glyph_lookup, (void *)&timer_font_digits_144, DIGITS_BASELINE, TextShadow{},
                          tmp);
}

void draw_buttons_job(Canvas &cv, const void *ctx)
{
    const ButtonsLook *look = (const ButtonsLook *)ctx;
    draw_buttons(cv, buttons_geom(), *look);
}

struct PinJob {
    bool filled;
};

void draw_pin_job(Canvas &cv, const void *ctx)
{
    const PinJob *job = (const PinJob *)ctx;
    cv.clear();
    aerials::draw_pin_icon(job->filled, [&](int col, int row, int gray, int a) {
        cv.put(col, row, gray, a);
    });
    cv.finish_spans();
}

// The favorites' pictures: the heart's look and the pill's text.
struct FavJob {
    bool heart_filled = false;
    int pill = -1;
};

// The heart in the pin's size and 60%, drawn like the pin (draw_pin_job): only its fill changes.
void draw_heart_job(Canvas &cv, const void *ctx)
{
    const FavJob *job = (const FavJob *)ctx;
    cv.clear();
    aerials::draw_fav_heart(job->heart_filled, [&](int col, int row, int gray, int a) {
        cv.put(col, row, gray, a);
    });
    cv.finish_spans();
}

void draw_pill_job(Canvas &cv, const void *ctx)
{
    const FavJob *job = (const FavJob *)ctx;
    aerials::draw_fav_pill((job->pill == (int)PillText::FAVORITES_ONLY) ? PillText::FAVORITES_ONLY : PillText::ALL_VIDEOS,
                           cv.color, cv.alpha, cv.span, cv.alpha_max);
}

// Timing of the last refresh, for the logs.
struct RedrawTiming {
    uint32_t draw_us[PIC_COUNT];
    uint32_t copy_us[PIC_COUNT];
    unsigned drawn = 0;  // bit per picture id
};
RedrawTiming s_timing;

// Showing or hiding the buttons draws nothing: their picture always holds all five, and only its visibility
// changes, so a touch shows them with the next frame however busy the drawer is. The LVGL task sets
// s.buttons_shown and the drawer applies it after each copy of the picture, both in one short critical
// section (a spinlock, not a mutex, so the low priority drawer never inherits a higher priority from it), so a
// copy that ends after a hide never shows them again.
portMUX_TYPE s_buttons_mux = portMUX_INITIALIZER_UNLOCKED;

void apply_buttons_shown(void)
{
    if (s.lvgl_mode) {
        if (s.imgs[PIC_BUTTONS] != nullptr) {
            if (s.buttons_shown) {
                lv_obj_remove_flag(s.imgs[PIC_BUTTONS], LV_OBJ_FLAG_HIDDEN);
            } else {
                lv_obj_add_flag(s.imgs[PIC_BUTTONS], LV_OBJ_FLAG_HIDDEN);
            }
        }
        return;
    }
    if (s.overlay != nullptr) {
        taskENTER_CRITICAL(&s_buttons_mux);
        s.overlay->set_visible(PIC_BUTTONS, s.buttons_shown);
        // The pin and the heart show and hide with the buttons (no pin or heart with no video: they are never
        // drawn then).
        s.overlay->set_visible(PIC_PIN, s.buttons_shown);
        s.overlay->set_visible(PIC_HEART, s.buttons_shown);
        // The pill once its picture holds the text asked for.
        s.overlay->set_visible(PIC_PILL, s.pill_wanted && (s.pill_drawn == s.pill_text));
        taskEXIT_CRITICAL(&s_buttons_mux);
    }
}

// LVGL task only.
void set_buttons_shown(bool shown)
{
    ESP_UTILS_LOGD("Buttons %s", shown ? "shown" : "hidden");
    taskENTER_CRITICAL(&s_buttons_mux);
    s.buttons_shown = shown;
    taskEXIT_CRITICAL(&s_buttons_mux);
    apply_buttons_shown();
}

// Draws picture id and hands it to whatever shows it.
bool present(int id, void (*draw)(Canvas &, const void *), const void *ctx)
{
    Rect r = pic_rect(id);
    if (s.lvgl_mode) {
        lv_draw_buf_t *&buf = s.bufs[id];
        if (buf == nullptr) {
            buf = lv_draw_buf_create(r.w, r.h, LV_COLOR_FORMAT_RGB565A8, 0);
            if (buf == nullptr) {
                ESP_UTILS_LOGW("No memory for picture %d (%dx%d)", id, r.w, r.h);
                return false;
            }
        }
        Canvas cv;
        cv.x = r.x;
        cv.y = r.y;
        cv.w = r.w;
        cv.h = r.h;
        cv.color = (uint16_t *)buf->data;
        cv.alpha = buf->data + (size_t)buf->header.stride * r.h;
        cv.alpha_max = 255;
        draw(cv, ctx);
        lv_image_cache_drop(buf);
        if (s.imgs[id] == nullptr) {
            s.imgs[id] = lv_image_create(s.screen);
            lv_obj_remove_flag(s.imgs[id], LV_OBJ_FLAG_CLICKABLE);
            lv_obj_set_pos(s.imgs[id], r.x, r.y);
            lv_image_set_src(s.imgs[id], buf);
        }
        lv_obj_invalidate(s.imgs[id]);
        if (id == PIC_BUTTONS) {
            apply_buttons_shown();
        }
        return true;
    }
    if ((s.overlay == nullptr) || (s.scratch == nullptr)) {
        return false;
    }
    OverlayImage img = video::overlay_layout(s.scratch, r.x, r.y, r.w, r.h);
    Canvas cv;
    cv.x = r.x;
    cv.y = r.y;
    cv.w = r.w;
    cv.h = r.h;
    cv.color = img.color;
    cv.alpha = img.alpha;
    cv.span = img.span;
    cv.alpha_max = video::OVERLAY_ALPHA_MAX;
    int64_t t0 = esp_timer_get_time();
    draw(cv, ctx);
    int64_t t1 = esp_timer_get_time();
    bool copied = s.overlay->copy_image(id, img);
    int64_t t2 = esp_timer_get_time();
    s_timing.draw_us[id] = (uint32_t)(t1 - t0);
    s_timing.copy_us[id] = (uint32_t)(t2 - t1);
    s_timing.drawn |= 1u << id;
    if (!copied) {
        ESP_UTILS_LOGW("No PSRAM for overlay picture %d", id);
        return false;
    }
    if ((id == PIC_BUTTONS) || (id == PIC_PIN) || (id == PIC_HEART) || (id == PIC_PILL)) {
        if (id == PIC_PILL) {
            taskENTER_CRITICAL(&s_buttons_mux);
            s.pill_drawn = ((const FavJob *)ctx)->pill;
            taskEXIT_CRITICAL(&s_buttons_mux);
        }
        apply_buttons_shown();
    } else {
        s.overlay->set_visible(id, true);
    }
    return true;
}

// 0..1, for the ringing pulse.
void set_ring_opacity(float opacity)
{
    for (int i = 0; i < RING_STRIPS; i++) {
        int id = PIC_RING0 + i;
        if (s.lvgl_mode) {
            if (s.imgs[id] != nullptr) {
                lv_obj_set_style_image_opa(s.imgs[id], (lv_opa_t)(opacity * 255.0f + 0.5f), 0);
            }
        } else if (s.overlay != nullptr) {
            s.overlay->set_fade(id, (int)(opacity * video::OVERLAY_ALPHA_MAX + 0.5f));
        }
    }
}

RingLook look_for(TimerState st)
{
    switch (st) {
    case TimerState::RUNNING:
        return RingLook::RUNNING;
    case TimerState::RINGING:
        return RingLook::RINGING;
    default:
        return RingLook::NORMAL;
    }
}

RingStyle style_for(RingLook look)
{
    RingStyle st = (look == RingLook::RINGING) ? ring_style_ringing() : ring_style_normal();
    st.start_tick = (look == RingLook::RUNNING);
    return st;
}

// Draws the pictures in mask (bit i is picture i) and hands each to whatever shows it.
void draw_pictures(unsigned mask, const DigitsJob &digits, const RingJob &ring, const ButtonsLook &buttons,
                   const PinJob &pin, const FavJob &fav, int64_t queued_us)
{
    s_timing.drawn = 0;
    int64_t t0 = esp_timer_get_time();
    // The buttons first: a tap on play waits for its new icon, not for the ring and digits.
    if (mask & PLAN_BUTTONS) {
        present(PIC_BUTTONS, draw_buttons_job, &buttons);
    }
    if (mask & PLAN_PIN) {
        present(PIC_PIN, draw_pin_job, &pin);
    }
    if (mask & PLAN_HEART) {
        present(PIC_HEART, draw_heart_job, &fav);
    }
    if (mask & PLAN_PILL) {
        present(PIC_PILL, draw_pill_job, &fav);
    }
    if (mask & PLAN_DIGITS) {
        present(PIC_DIGITS, draw_digits_job, &digits);
    }
    for (int i = 0; i < RING_STRIPS; i++) {
        if (mask & (1u << i)) {
            present(PIC_RING0 + i, draw_ring_job, &ring);
        }
    }
    if ((s.overlay == nullptr) || (s_timing.drawn == 0)) {
        return;
    }
    uint32_t total = (uint32_t)(esp_timer_get_time() - t0);
    char line[160];
    int n = 0;
    for (int id = 0; id < PIC_COUNT; id++) {
        if (s_timing.drawn & (1u << id)) {
            n += snprintf(line + n, sizeof(line) - n, " %s%d %.1f+%.1f",
                          (id == PIC_DIGITS) ? "dig" : ((id == PIC_BUTTONS) ? "btn" : ((id == PIC_PIN) ? "pin" :
                                  ((id == PIC_HEART) ? "heart" :
                                  ((id == PIC_PILL) ? "pill" : "ring")))),
                          (id < PIC_DIGITS) ? id : 0, s_timing.draw_us[id] / 1000.0f, s_timing.copy_us[id] / 1000.0f);
            if (n >= (int)sizeof(line)) {
                break;
            }
        }
    }
    Overlay::LockStats ls = s.overlay->take_lock_stats();
    ESP_UTILS_LOGD("Redraw %.1f ms on core %d prio %u, %.1f ms after it was asked for (draw+copy ms:%s), last copy "
                   "lock wait %.2f hold %.2f ms, compose waited up to %.2f ms", total / 1000.0f, (int)xPortGetCoreID(),
                   (unsigned)uxTaskPriorityGet(nullptr), (t0 - queued_us) / 1000.0f, line, ls.copy_wait_us / 1000.0f,
                   ls.copy_hold_us / 1000.0f, ls.compose_wait_max_us / 1000.0f);
}

/* ---------- the drawer task ---------- */

// While a video plays the pictures are drawn on a task of its own, below the video decoders' priority, so a
// redraw only ever uses time the decoders leave. On the LVGL task (priority 6) each second's redraw (the
// digits with their blurred shadow and a ring strip) held up the decoder on that core, and the video froze
// for a moment every second. LVGL asks for a
// redraw by adding to the pending job; the drawer takes it whole and draws it.
constexpr UBaseType_t DRAWER_PRIORITY = 2;  // the decoders run at 3, the player's reader and display at 5
constexpr uint32_t DRAWER_STACK = 6 * 1024;

struct Drawer {
    SemaphoreHandle_t mutex = nullptr;  // guards the pending job
    SemaphoreHandle_t busy = nullptr;   // held while a job draws; whoever frees the pictures takes it first
    TaskHandle_t task = nullptr;
    unsigned mask = 0;                  // pending pictures, 0 when there is nothing to draw
    DigitsJob digits;
    RingJob ring;
    ButtonsLook buttons;
    PinJob pin;
    FavJob fav;
    int64_t asked_us = 0;
};

Drawer s_drawer;


void drawer_task(void *arg)
{
    (void)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        for (;;) {
            xSemaphoreTake(s_drawer.busy, portMAX_DELAY);
            xSemaphoreTake(s_drawer.mutex, portMAX_DELAY);
            unsigned mask = s_drawer.mask;
            DigitsJob digits = s_drawer.digits;
            RingJob ring = s_drawer.ring;
            ButtonsLook buttons = s_drawer.buttons;
            PinJob pin = s_drawer.pin;
            FavJob fav = s_drawer.fav;
            int64_t asked = s_drawer.asked_us;
            s_drawer.mask = 0;
            xSemaphoreGive(s_drawer.mutex);
            if ((mask != 0) && (s.overlay != nullptr) && (s.scratch != nullptr)) {
                draw_pictures(mask, digits, ring, buttons, pin, fav, asked);
            }
            xSemaphoreGive(s_drawer.busy);
            if (mask == 0) {
                break;
            }
        }
    }
}

// Starts the drawer once; it then waits for work for as long as the board runs (its stack is in PSRAM).
bool drawer_ready(void)
{
    if (s_drawer.task != nullptr) {
        return true;
    }
    if (s_drawer.mutex == nullptr) {
        s_drawer.mutex = xSemaphoreCreateMutex();
    }
    if (s_drawer.busy == nullptr) {
        s_drawer.busy = xSemaphoreCreateMutex();
    }
    if ((s_drawer.mutex == nullptr) || (s_drawer.busy == nullptr)) {
        return false;
    }
    if (xTaskCreatePinnedToCoreWithCaps(drawer_task, "timer_draw", DRAWER_STACK, nullptr, DRAWER_PRIORITY,
                                        &s_drawer.task, tskNO_AFFINITY, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        s_drawer.task = nullptr;
        ESP_UTILS_LOGW("Could not start the drawer task: the pictures are drawn on the LVGL task");
        return false;
    }
    return true;
}

void drawer_post(unsigned mask, const DigitsJob &digits, const RingJob &ring, const ButtonsLook &buttons,
                 const PinJob &pin, const FavJob &fav)
{
    xSemaphoreTake(s_drawer.mutex, portMAX_DELAY);
    if (s_drawer.mask == 0) {
        s_drawer.asked_us = esp_timer_get_time();
    }
    s_drawer.mask |= mask;
    s_drawer.digits = digits;
    s_drawer.ring = ring;
    s_drawer.buttons = buttons;
    s_drawer.pin = pin;
    s_drawer.fav = fav;
    xSemaphoreGive(s_drawer.mutex);
    xTaskNotifyGive(s_drawer.task);
}

// Waits for a drawing in progress to end and drops what is pending; the caller then holds the drawer until
// drawer_release, so nothing draws while the pictures' memory goes.
void drawer_hold(void)
{
    if (s_drawer.busy == nullptr) {
        return;
    }
    xSemaphoreTake(s_drawer.mutex, portMAX_DELAY);
    s_drawer.mask = 0;
    xSemaphoreGive(s_drawer.mutex);
    xSemaphoreTake(s_drawer.busy, portMAX_DELAY);
}

void drawer_release(void)
{
    if (s_drawer.busy != nullptr) {
        xSemaphoreGive(s_drawer.busy);
    }
}

// Brings the pictures up to date: the digits when the shown second changes, the ring strips the moving
// end touches, the buttons' icon; shows or hides the buttons at once. Cheap when nothing changed. While a
// video plays the drawer task draws them; otherwise (before the video starts, or on the black screen with
// no video) they are drawn here.
void refresh(bool force)
{
    int64_t now = now_ms();
    TimerState st = s.model.state();
    ButtonsLook btns;
    btns.pause_icon = middle_shows_pause(st);
    Scene want;
    want.seconds = display_seconds(s.model.remaining_ms(now));
    want.look = (int)look_for(st);
    want.buttons = btns.pause_icon ? 1 : 0;
    want.shown = s.panel.shown(now) ? 1 : 0;
    want.pin = s.pin.pinned() ? 1 : 0;
    want.heart = s.fav.is_favorite(s.current) ? 1 : 0;
    want.pill = s.pill_text;
    force = force || (s.requested.look < 0);
    bool changed = force || (want.seconds != s.requested.seconds) || (st != s.requested_state) ||
                   (want.buttons != s.requested.buttons) || (want.shown != s.requested.shown) ||
                   (want.pin != s.requested.pin) || (want.heart != s.requested.heart) ||
                   (want.pill != s.requested.pill);
    if (!changed) {
        return;
    }
    // The ring's end moves on every call while running; it is drawn again only with the other changes,
    // once a second.
    want.fraction = s.model.ring_fraction(now);
    RingJob ring;
    ring.style = style_for((RingLook)want.look);
    ring.fraction = want.fraction;
    RedrawPlan plan = plan_redraw(s.requested, want, force, RingGeometry{}, ring.style);
    s.requested = want;
    s.requested_state = st;
    if (plan.set_shown) {
        set_buttons_shown(want.shown == 1);
    }
    if (s.lvgl_mode) {
        plan.mask &= ~(PLAN_PIN | PLAN_HEART | PLAN_PILL);  // no video, nothing to pin or mark
    }
    if (plan.mask == 0) {
        return;
    }
    DigitsJob digits;
    format_time(want.seconds, digits.text, sizeof(digits.text));
    PinJob pin;
    pin.filled = (want.pin == 1);
    FavJob fav;
    fav.heart_filled = (want.heart == 1);
    fav.pill = want.pill;
    if (s.lvgl_mode || !s.playing || !drawer_ready()) {
        draw_pictures(plan.mask, digits, ring, btns, pin, fav, esp_timer_get_time());
    } else {
        drawer_post(plan.mask, digits, ring, btns, pin, fav);
    }
}

/* ---------- state changes ---------- */

void on_state_change(TimerState from, TimerState to)
{
    static const char *NAMES[] = {"set", "running", "paused", "ringing"};
    ESP_UTILS_LOGI("Timer %s -> %s (full time %d min)", NAMES[(int)from], NAMES[(int)to], s.model.full_minutes());
    if (to == TimerState::RUNNING) {
        int minutes = s.model.full_minutes();
        if (minutes != s.saved_minutes) {
            settings_save_u8_later(NVS_NAMESPACE, NVS_KEY_MINUTES, (uint8_t)minutes);
            s.saved_minutes = minutes;
        }
    }
    if (to == TimerState::RINGING) {
        s.ring_started_ms = lv_tick_get();
        lv_timer_resume(s.pulse);
        timer_chime_start();
    }
    if (from == TimerState::RINGING) {
        lv_timer_pause(s.pulse);
        set_ring_opacity(1.0f);
        timer_chime_stop();
    }
}

void check_state(void)
{
    TimerState now = s.model.state();
    if (now != s.last_state) {
        TimerState was = s.last_state;
        s.last_state = now;
        on_state_change(was, now);
    }
}

void pulse_cb(lv_timer_t *t)
{
    (void)t;
    uint32_t phase = (lv_tick_get() - s.ring_started_ms) % PULSE_PERIOD_MS;
    float c = cosf(2.0f * (float)M_PI * (float)phase / (float)PULSE_PERIOD_MS);
    set_ring_opacity(PULSE_LOW + (1.0f - PULSE_LOW) * (0.5f + 0.5f * c));
}

/* ---------- the pin ---------- */

// Reads the saved pin mode and the video it was on; a file gone from the card opens as usual, still pinned.
void load_pin(void)
{
    char saved[aerials::PIN_NAME_MAX];
    settings_get_str(NVS_NAMESPACE, NVS_KEY_PIN, saved, sizeof(saved));
    bool pinned = settings_get_u8(NVS_NAMESPACE, NVS_KEY_PINNED, 0) != 0;
    int index = s.pin.load(pinned, saved, (int)s.videos.size(), [](int i) {
        return aerials::pin_file_name(video_path(i));
    });
    if (index >= 0) {
        ESP_UTILS_LOGI("%s, opening on %s", pinned ? "Pinned" : "Not pinned", video_path(index));
    } else if (s.pin.forgot()) {
        ESP_UTILS_LOGI("%s, but %s is not on the card: opening as usual", pinned ? "Pinned" : "Not pinned", saved);
    }
}

// A tap on the pin: pins the app (on the video playing) or unpins it.
void tap_pin(void)
{
    if (!s.playing || (s.current < 0)) {
        return;
    }
    switch (s.pin.tap(s.current)) {
    case PinTap::PINNED:
        ESP_UTILS_LOGI("Pinned on %s", video_path(s.current));
        settings_save_u8_later(NVS_NAMESPACE, NVS_KEY_PINNED, 1);
        break;
    case PinTap::UNPINNED:
        ESP_UTILS_LOGI("Unpinned");
        settings_save_u8_later(NVS_NAMESPACE, NVS_KEY_PINNED, 0);
        break;
    case PinTap::NONE:
        ESP_UTILS_LOGW("No video playing: the pin did not change");
        break;
    }
}

/* ---------- favorites ---------- */

const char *video_name(int index)
{
    return aerials::pin_file_name(video_path(index));
}

// Reads favorites.txt (into the scratch block, free before the first picture) and the saved mode; favorites
// only with no favorite on the card goes back to all videos and says so.
void load_favorites(void)
{
    s.fav.clear();
    if (s.scratch != nullptr) {
        size_t cap = std::min(aerials::FAV_FILE_MAX, largest_pic_bytes());
        s.fav.load(VIDEOS_DIR, (char *)s.scratch, cap);
    }
    s.fav.match((int)s.videos.size(), [](int i) {
        return video_name(i);
    });
    bool saved = settings_get_u8(aerials::FAV_NVS_NAMESPACE, aerials::FAV_NVS_KEY_ONLY, 0) != 0;
    bool fell_back = false;
    s.fav_only = aerials::fav_mode_at_open(saved, s.fav, &fell_back);
    ESP_UTILS_LOGI("Favorites: %d in the list, %d on the card, %s", s.fav.names(), s.fav.present(),
                   s.fav_only ? "favorites only" : "all videos");
    if (fell_back) {
        ESP_UTILS_LOGI("Favorites only with no favorite on the card: all videos");
        settings_save_u8_later(aerials::FAV_NVS_NAMESPACE, aerials::FAV_NVS_KEY_ONLY, 0);
        s.pill_text = (int)PillText::ALL_VIDEOS;
        s.pill_until = now_ms() + aerials::FAV_PILL_SHOW_MS;
        s.pill_wanted = true;
    }
}

void show_pill(PillText which)
{
    taskENTER_CRITICAL(&s_buttons_mux);
    s.pill_text = (int)which;
    s.pill_wanted = true;
    taskEXIT_CRITICAL(&s_buttons_mux);
    s.pill_until = now_ms() + aerials::FAV_PILL_SHOW_MS;
    apply_buttons_shown();
}

void set_fav_only(bool only)
{
    if (only != s.fav_only) {
        s.fav_only = only;
        settings_save_u8_later(aerials::FAV_NVS_NAMESPACE, aerials::FAV_NVS_KEY_ONLY, only ? 1 : 0);
    }
    apply_buttons_shown();
}

// A long press on the heart, or First and Last together: favorites only or all videos, with its pill.
void switch_fav_mode(void)
{
    if (!s.playing || s.lvgl_mode) {
        return;
    }
    bool only = aerials::fav_mode_switch(s.fav_only, s.fav);
    ESP_UTILS_LOGI("Favorites mode: %s (%d favorites on the card)", only ? "favorites only" : "all videos",
                   s.fav.present());
    set_fav_only(only);
    show_pill(only ? PillText::FAVORITES_ONLY : PillText::ALL_VIDEOS);
}

// A tap on the heart: marks or unmarks the video playing and saves the list; the next refresh draws the heart
// filled or outlined, as a tap on the pin redraws the pin. The video keeps playing either way; the last
// favorite unmarked in favorites only goes back to all videos.
void toggle_favorite(void)
{
    if (!s.playing || (s.current < 0)) {
        return;
    }
    const char *name = video_name(s.current);
    bool now_fav = s.fav.toggle(s.current, name);
    bool saved = s.fav.save(VIDEOS_DIR);
    ESP_UTILS_LOGI("%s %s: %d favorites on the card%s", now_fav ? "Favorite" : "Not a favorite any more:", name,
                   s.fav.present(), saved ? "" : " (favorites.txt could not be written)");
    bool fell_back = false;
    bool only = aerials::fav_mode_after_toggle(s.fav_only, s.fav, &fell_back);
    if (fell_back) {
        ESP_UTILS_LOGI("The last favorite was unmarked: all videos");
        set_fav_only(only);
        show_pill(PillText::ALL_VIDEOS);
    }
}

// The pill ends on time.
void fav_tick(void)
{
    int64_t now = now_ms();
    if ((s.pill_until != 0) && (now >= s.pill_until)) {
        s.pill_until = 0;
        taskENTER_CRITICAL(&s_buttons_mux);
        s.pill_wanted = false;
        taskEXIT_CRITICAL(&s_buttons_mux);
        apply_buttons_shown();
    }
}

/* ---------- keys and touch ---------- */

void keys_start(void)
{
    uint64_t mask = 0;
    for (const KeyMap &k : KEYS) {
        mask |= 1ULL << k.gpio;
    }
    gpio_config_t cfg = {};
    cfg.pin_bit_mask = mask;
    cfg.mode = GPIO_MODE_INPUT;
    cfg.pull_up_en = GPIO_PULLUP_ENABLE;
    cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
    cfg.intr_type = GPIO_INTR_DISABLE;
    if (gpio_config(&cfg) != ESP_OK) {
        ESP_LOGW(KEYS_TAG, "Could not set up the key GPIOs");
        return;
    }
    for (int i = 0; i < KEY_COUNT; i++) {
        int level = gpio_get_level(KEYS[i].gpio);
        s.debounce[i].start(level);
        ESP_LOGI(KEYS_TAG, "GPIO%d resting level %d", (int)KEYS[i].gpio, level);
    }
    s.keys_started = true;
}

void keys_cb(lv_timer_t *t)
{
    (void)t;
    if (!s.keys_started) {
        keys_start();
        return;
    }
    uint32_t tick = lv_tick_get();
    bool any = false;
    bool down[KEY_COUNT];
    int first = -1;
    int last = -1;
    for (int i = 0; i < KEY_COUNT; i++) {
        s.debounce[i].update(gpio_get_level(KEYS[i].gpio));
        // The key that turns the screen on after it went off (screen_idle) reads as up until released.
        down[i] = screen_idle_key_level((int)KEYS[i].gpio, s.debounce[i].pressed());
        if (KEYS[i].key == Key::FIRST) {
            first = i;
        } else if (KEYS[i].key == Key::LAST) {
            last = i;
        }
    }
    // First and Last together switch the favorites mode; alone they act CHORD_MS late (KeyChord).
    if (s.chord.update(down[first], down[last], tick)) {
        ESP_LOGI(KEYS_TAG, "First and Last together");
        if (s.model.state() == TimerState::RINGING) {
            key_input(s.model, s.panel, Key::FIRST, KeyEvent::PRESS, now_ms());  // any key stops the chime
            check_state();
        } else {
            switch_fav_mode();
        }
        any = true;
    }
    down[first] = s.chord.first();
    down[last] = s.chord.last();
    for (int i = 0; i < KEY_COUNT; i++) {
        KeyEvent ev;
        if (!s.holds[i].update(down[i], tick, &ev)) {
            continue;
        }
        ESP_LOGI(KEYS_TAG, "GPIO%d %s", (int)KEYS[i].gpio, (ev == KeyEvent::PRESS) ? "pressed" : "held");
        key_input(s.model, s.panel, KEYS[i].key, ev, now_ms());
        check_state();
        any = true;
    }
    if (any) {
        refresh(false);
    }
}

void input_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    lv_indev_t *indev = lv_indev_active();
    if (indev == nullptr) {
        return;
    }
    lv_point_t p;
    lv_indev_get_point(indev, &p);
    uint32_t now = lv_tick_get();
    if (code == LV_EVENT_PRESSED) {
        // The buttons show as the finger goes down, not when it comes up.
        ESP_UTILS_LOGD("Touch down");
        bool were_shown = s.panel.shown(now_ms());
        s.panel.touch_down(now_ms());
        refresh(false);
        if (!s.taps.press(now)) {
            return;
        }
        s.press = p;
        s.pressed = true;
        s.heart_press.press(were_shown && s.playing && (button_at(p.x, p.y) == Button::HEART), now_ms());
        return;
    }
    if (code == LV_EVENT_PRESSING) {
        // A long press on the heart switches the mode while the finger is still down.
        if (s.pressed && s.heart_press.hold(!is_tap(s.press.x, s.press.y, p.x, p.y), now_ms())) {
            switch_fav_mode();
            refresh(false);
        }
        return;
    }
    if (code != LV_EVENT_RELEASED) {
        return;
    }
    bool counts = s.taps.release(now) && s.pressed;
    bool heart_tap = s.heart_press.release(is_tap(s.press.x, s.press.y, p.x, p.y), now_ms()) && counts;
    s.pressed = false;
    if (!counts) {
        return;
    }
    // The buttons act only if they were showing when the finger went down.
    Button hit = tap_button(s.press.x, s.press.y, p.x, p.y);
    switch (tap_input(s.model, s.panel, hit, now_ms())) {
    case Button::PREV:
        skip(false);
        break;
    case Button::NEXT:
        skip(true);
        break;
    case Button::MINUS:
    case Button::PLUS:
    case Button::PLAY:
        check_state();
        break;
    case Button::PIN:
        tap_pin();
        break;
    case Button::HEART:
        if (heart_tap) {
            toggle_favorite();
        }
        break;
    case Button::NONE:
        break;
    }
    refresh(false);
}

/* ---------- start and stop ---------- */

void stop_playback(void)
{
    if (s.playing) {
        video::player_stop();
        s.playing = false;
    }
    video::player_set_overlay(nullptr);
    stack_watch_note("after Timer stopped");
}

void free_overlay(void)
{
    drawer_hold();
    delete s.overlay;
    s.overlay = nullptr;
    heap_caps_free(s.scratch);
    s.scratch = nullptr;
    drawer_release();
}

// No video to play: the pictures become LVGL images on the black screen.
void enter_lvgl_mode(const char *why)
{
    ESP_UTILS_LOGI("No video (%s): the timer shows on a black screen", why);
    stop_playback();
    free_overlay();
    s.lvgl_mode = true;
    refresh(true);
    if (s.model.state() == TimerState::RINGING) {
        set_ring_opacity(1.0f);
    }
}

void start(void)
{
    s.open_failures = 0;
    s.current = -1;
    s.lvgl_mode = false;
    s.requested = Scene();
    s.panel.show(now_ms());
    const char *why = scan_videos();
    if (why != nullptr) {
        enter_lvgl_mode(why);
        return;
    }
    if (s.overlay == nullptr) {
        s.overlay = new (std::nothrow) Overlay();
    }
    if (s.scratch == nullptr) {
        s.scratch = (uint8_t *)heap_caps_malloc(largest_pic_bytes(), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    if ((s.overlay == nullptr) || (s.scratch == nullptr)) {
        enter_lvgl_mode("no PSRAM for the overlay");
        return;
    }
    load_pin();
    load_favorites();
    // The video it was on (pinned, or a favorite in favorites only); previous and next browse from it.
    int first = aerials::fav_first_video(s.pin, s.order, s.videos.size(), s.fav, s.fav_only);
    if (first < 0) {
        first = 0;
    }
    s.current = first;
    {
        const char *first_name = aerials::pin_file_name(video_path(first));
        if (s.pin.shown(first, first_name)) {
            settings_save_str_later(NVS_NAMESPACE, NVS_KEY_PIN, first_name);
        }
    }
    // The pictures are ready before the first frame goes out.
    refresh(true);
    video::ClipInfo clip;
    clip.path = video_path(first);
    clip.loop = false;
    clip.show_fps = false;
    char error[128] = "";
    s.playing = video::player_start(lv_display_get_default(), clip, error, sizeof(error));
    if (!s.playing) {
        ESP_UTILS_LOGE("Could not play %s: %s", clip.path, error);
        enter_lvgl_mode("the player did not start");
        return;
    }
    video::player_set_overlay(s.overlay);
    ESP_UTILS_LOGI("Video: %s", clip.path);
}

// The power on time, for the log: the Timer opened again after a power off, with its pictures drawn.
void log_restored(void)
{
    if (!s_log_restored) {
        return;
    }
    s_log_restored = false;
    char left[8];
    format_time(display_seconds(s.model.remaining_ms(now_ms())), left, sizeof(left));
    ESP_UTILS_LOGI("Power on: Timer open, %s at %s of %d:00, drawn at %lld ms since boot",
                   (s.model.state() == TimerState::PAUSED) ? "paused" : "set", left, s.model.full_minutes(),
                   (long long)(esp_timer_get_time() / 1000));
}

void tick_cb(lv_timer_t *t)
{
    (void)t;
    if (s.start_pending) {
        // Started here rather than in run() or resume(), as in Aerials: run() sits under the launcher's
        // click event, and the first pictures and the player start want the LVGL task's stack.
        s.start_pending = false;
        start();
        log_restored();
        return;
    }
    s.model.tick(now_ms());
    check_state();
    fav_tick();
    refresh(false);
    timer_chime_poll();
    if (!s.playing || !video::player_ended()) {
        return;
    }
    // A video ended (or the next did not open): the next one, as in Aerials.
    if (video::player_open_failed()) {
        if (++s.open_failures >= MAX_OPEN_FAILURES) {
            ESP_UTILS_LOGE("%d videos in a row did not open", s.open_failures);
            enter_lvgl_mode("the videos could not be opened");
            return;
        }
    } else {
        s.open_failures = 0;
    }
    // Pinned, the video that ended plays again; nothing moves on by itself.
    // Not pinned, the next pick honors favorites only (a video unmarked while it played ends first).
    play_index(aerials::video_after_end(s.pin, s.current, video::player_open_failed(), []() {
        return aerials::fav_next(s.order, s.fav, s.fav_only);
    }));
}

void build_ui(lv_obj_t *screen)
{
    s.screen = screen;
    lv_obj_set_style_bg_color(screen, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    lv_obj_remove_flag(screen, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *input = lv_obj_create(screen);
    lv_obj_remove_style_all(input);
    lv_obj_set_size(input, SCREEN, SCREEN);
    lv_obj_align(input, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_obj_add_flag(input, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(input, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(input, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_event_cb(input, input_cb, LV_EVENT_PRESSED, nullptr);
    lv_obj_add_event_cb(input, input_cb, LV_EVENT_PRESSING, nullptr);
    lv_obj_add_event_cb(input, input_cb, LV_EVENT_RELEASED, nullptr);

    s.tick = lv_timer_create(tick_cb, TICK_MS, nullptr);
    s.pulse = lv_timer_create(pulse_cb, PULSE_STEP_MS, nullptr);
    lv_timer_pause(s.pulse);
    s.keys_started = false;
    s.keys_timer = lv_timer_create(keys_cb, KEY_POLL_MS, nullptr);
}

void delete_timers(void)
{
    lv_timer_t **timers[] = {&s.tick, &s.keys_timer, &s.pulse};
    for (lv_timer_t **t : timers) {
        if (*t != nullptr) {
            lv_timer_delete(*t);
            *t = nullptr;
        }
    }
}

void free_pictures(void)
{
    for (int id = 0; id < PIC_COUNT; id++) {
        if (s.imgs[id] != nullptr) {
            lv_image_set_src(s.imgs[id], nullptr);
            lv_obj_delete(s.imgs[id]);
            s.imgs[id] = nullptr;
        }
        if (s.bufs[id] != nullptr) {
            lv_image_cache_drop(s.bufs[id]);
            lv_draw_buf_destroy(s.bufs[id]);
            s.bufs[id] = nullptr;
        }
    }
    free_overlay();
    s.lvgl_mode = false;
    s.pill_until = 0;
    s.pill_text = -1;
    s.pill_wanted = false;
    s.pill_drawn = -1;
}

} // namespace

bool timer_app_lets_screen_off(void)
{
    TimerState st = s.model.state();
    return (st == TimerState::SET) || (st == TimerState::PAUSED);
}

bool timer_app_snapshot(sleep_logic::TimerSave *out)
{
    return s.model.sleep_save(now_ms(), &out->paused, &out->full_minutes, &out->remaining_ms);
}

void timer_app_restore_next_open(const sleep_logic::TimerSave &save)
{
    s_restore = save;
    s_restore_pending = true;
}

Timer *Timer::_instance = nullptr;

Timer *Timer::requestInstance(bool use_status_bar, bool use_navigation_bar)
{
    if (_instance == nullptr) {
        _instance = new Timer(use_status_bar, use_navigation_bar);
    }
    return _instance;
}

Timer::Timer(bool use_status_bar, bool use_navigation_bar):
    App(APP_LABEL, &esp_brookesia_app_icon_launcher_timer_112_112, true, use_status_bar, use_navigation_bar)
{
}

Timer::~Timer()
{
}

bool Timer::run(void)
{
    ESP_UTILS_LOGD("Run");
    uint8_t saved = settings_get_u8(NVS_NAMESPACE, NVS_KEY_MINUTES, 0);
    s.saved_minutes = (saved == 0) ? -1 : saved;
    s.model = TimerModel((saved == 0) ? DEFAULT_MINUTES : saved);
    if (s_restore_pending) {
        // Opened at once after a power on: as it was when the board powered off.
        s_restore_pending = false;
        s.model.restore(s_restore.full_minutes, s_restore.remaining_ms, s_restore.paused);
        s_log_restored = true;
    }
    s.last_state = s.model.state();
    for (int i = 0; i < KEY_COUNT; i++) {
        s.holds[i] = KeyHold(KEYS[i].key == Key::MIDDLE);
    }
    s.chord.reset();
    s.order = ShuffleOrder(esp_random());
    s.order.reset(0);
    build_ui(lv_screen_active());
    s.start_pending = true;
    return true;
}

bool Timer::back(void)
{
    ESP_UTILS_LOGD("Back");
    ESP_UTILS_CHECK_FALSE_RETURN(notifyCoreClosed(), false, "Notify core closed failed");
    return true;
}

bool Timer::close(void)
{
    ESP_UTILS_LOGD("Close");
    s.start_pending = false;
    timer_chime_release();
    stop_playback();
    delete_timers();
    free_pictures();
    s.videos.clear();
    s.videos.shrink_to_fit();
    s.text.clear();
    s.text.shrink_to_fit();
    s.fav = Favorites();
    s.screen = nullptr;
    return true;
}

bool Timer::pause(void)
{
    ESP_UTILS_LOGD("Pause");
    s.start_pending = false;
    timer_chime_release();
    stop_playback();
    lv_timer_pause(s.tick);
    lv_timer_pause(s.keys_timer);
    lv_timer_pause(s.pulse);
    return true;
}

bool Timer::resume(void)
{
    ESP_UTILS_LOGD("Resume");
    free_pictures();
    s.start_pending = true;
    lv_timer_resume(s.tick);
    lv_timer_resume(s.keys_timer);
    if (s.model.state() == TimerState::RINGING) {
        lv_timer_resume(s.pulse);
        timer_chime_start();
    }
    return true;
}

ESP_UTILS_REGISTER_PLUGIN_WITH_CONSTRUCTOR(systems::base::App, Timer, APP_NAME, []()
{
    return std::shared_ptr<Timer>(Timer::requestInstance(), [](Timer * p) {});
})

} // namespace esp_brookesia::apps
