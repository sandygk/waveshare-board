#include "control_panel.hpp"
#include <atomic>
#include <cstring>
#include <ctime>
#include <new>
#include "battery.hpp"
#include "bsp/esp-bsp.h"
#include "display_brightness.hpp"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_lv_adapter.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "orientation.hpp"
#include "panel_gesture.hpp"
#include "panel_levels.hpp"
#include "panel_paint.hpp"
#include "panel_paint_fast.hpp"
#include "panel_plan.hpp"
#include "screen_idle.hpp"
#include "system_volume.hpp"

using namespace control_panel;

// The status bar's font (Brookesia's size 20, main.cpp's status bar text_font) and battery images (the phone assets
// its stylesheet shows).
extern "C" {
LV_FONT_DECLARE(esp_brookesia_font_maison_neue_book_20);
LV_IMG_DECLARE(esp_brookesia_image_large_status_bar_battery_level1_36_36);
LV_IMG_DECLARE(esp_brookesia_image_large_status_bar_battery_level2_36_36);
LV_IMG_DECLARE(esp_brookesia_image_large_status_bar_battery_level3_36_36);
LV_IMG_DECLARE(esp_brookesia_image_large_status_bar_battery_level4_36_36);
LV_IMG_DECLARE(esp_brookesia_image_large_status_bar_battery_charge_36_36);
}

namespace {

const char *TAG = "ControlPanel";

// The slide's frame time (about 60 a second; LVGL draws as fast as it can behind it).
constexpr uint32_t TICK_MS = 15;

lv_display_t *s_disp = nullptr;
ControlPanelConfig s_cfg;
lv_indev_read_cb_t s_touch_read = nullptr;

Gesture s_gesture;
Levels s_levels;
bool s_was_shown = false;
int s_app = -2;
int s_rotation = -1;
const ControlPanelBrightness *s_target = nullptr;
void (*s_on_close)(void) = nullptr;

// The status row's time and battery, read when the sheet shows and once a second while it does (LVGL task).
constexpr uint32_t STATUS_READ_MS = 1000;
PaintState s_status;
uint32_t s_status_ms = 0;

// What the painter draws, read by whichever task sends rows to the panel.
Art s_art;
bool s_art_ready = false;
const PaintTables *s_tables = nullptr;  // the fast painter's tables (PSRAM, made once at boot); none: paint()
portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
PaintState s_paint;              // under s_mux
std::atomic<bool> s_active{false};  // s_paint is not idle
PaintState s_painted;            // the last one published (LVGL task)

std::atomic<uint32_t> s_repaint_seq{0};
std::atomic<int> s_repaint_rows{0};

// While LVGL owns the panel nothing under the sheet goes through LVGL (which would draw the app again first): the
// sheet's own rows are painted whole on their way (send_sheet), and the app's rows come from main/lcd_flush.cpp's copy
// of the screen as LVGL last sent it (send_copy), darkened on their way at the level the sheet is at.
PaintState s_sent;  // the state the panel's sheet shows now (LVGL task)
PanelRows s_rows;   // the level each row under it shows (LVGL task)
bool s_owned = true;  // LVGL owned the panel at the last push

bool lvgl_owns_panel(void)
{
    return (s_disp != nullptr) && !esp_lv_adapter_get_dummy_draw_enabled(s_disp);
}

// ---------- the look ----------

uint8_t *psram_bytes(size_t n)
{
    return (uint8_t *)heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

// One glyph of a font (Montserrat 20 for the sliders' percentages) as an A8 map in PSRAM.
bool load_glyph(char c, Glyph *out, const lv_font_t *font = &lv_font_montserrat_20)
{
    lv_font_glyph_dsc_t dsc = {};
    if (!lv_font_get_glyph_dsc(font, &dsc, (uint32_t)c, 0)) {
        return false;
    }
    out->w = dsc.box_w;
    out->h = dsc.box_h;
    out->ofs_x = dsc.ofs_x;
    out->ofs_y = dsc.ofs_y;
    out->adv = dsc.adv_w;
    if ((dsc.box_w == 0) || (dsc.box_h == 0)) {
        return true;
    }
    lv_draw_buf_t *buf = lv_draw_buf_create(dsc.box_w, dsc.box_h, LV_COLOR_FORMAT_A8, LV_STRIDE_AUTO);
    if (buf == nullptr) {
        return false;
    }
    const lv_draw_buf_t *got = (const lv_draw_buf_t *)lv_font_get_glyph_bitmap(&dsc, buf);
    uint8_t *a8 = psram_bytes((size_t)dsc.box_w * dsc.box_h);
    bool ok = (got != nullptr) && (a8 != nullptr);
    if (ok) {
        for (int row = 0; row < dsc.box_h; row++) {
            memcpy(a8 + (size_t)row * dsc.box_w, got->data + (size_t)row * got->header.stride, dsc.box_w);
        }
        out->a8 = a8;
    } else if (a8 != nullptr) {
        heap_caps_free(a8);
    }
    lv_font_glyph_release_draw_data(&dsc);
    lv_draw_buf_destroy(buf);
    return ok;
}

// One status bar battery image as a BATTERY_ICON px coverage mask in PSRAM.
const uint8_t *battery_mask(const lv_image_dsc_t &img)
{
    if ((img.header.cf != LV_COLOR_FORMAT_ARGB8888) || (img.header.w != BATTERY_IMAGE) ||
        (img.header.h != BATTERY_IMAGE)) {
        return nullptr;
    }
    uint8_t *mask = psram_bytes(BATTERY_ICON * BATTERY_ICON);
    if (mask != nullptr) {
        scale_alpha(img.data, BATTERY_IMAGE, img.header.stride, BATTERY_ICON, mask);
    }
    return mask;
}

// The status row's glyphs in the status bar's font, its line and its kerning between the characters it uses.
bool make_status_art(void)
{
    const lv_font_t *font = &esp_brookesia_font_maison_neue_book_20;
    // In PSRAM: internal RAM is short, and the painter reads it with the glyphs it points to (PSRAM too).
    TextFont *font_mem = (TextFont *)heap_caps_calloc(1, sizeof(TextFont), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (font_mem == nullptr) {
        return false;
    }
    TextFont &tf = *new (font_mem) TextFont();
    bool ok = true;
    for (int i = 0; i < TEXT_NCHARS; i++) {
        ok = load_glyph(TEXT_CHARS[i], &tf.glyphs[i], font) && ok;
    }
    tf.line_h = lv_font_get_line_height(font);
    tf.base_line = font->base_line;
    for (int a = 0; a < TEXT_NCHARS; a++) {
        lv_font_glyph_dsc_t alone = {};
        if (!lv_font_get_glyph_dsc(font, &alone, (uint32_t)TEXT_CHARS[a], 0)) {
            continue;
        }
        for (int b = 0; b < TEXT_NCHARS; b++) {
            lv_font_glyph_dsc_t pair = {};
            if (lv_font_get_glyph_dsc(font, &pair, (uint32_t)TEXT_CHARS[a], (uint32_t)TEXT_CHARS[b])) {
                tf.kern[a][b] = (int8_t)((int)pair.adv_w - (int)alone.adv_w);
            }
        }
    }
    s_art.status_font = &tf;
    const lv_image_dsc_t *images[BATTERY_IMAGES] = {
        &esp_brookesia_image_large_status_bar_battery_level1_36_36,
        &esp_brookesia_image_large_status_bar_battery_level2_36_36,
        &esp_brookesia_image_large_status_bar_battery_level3_36_36,
        &esp_brookesia_image_large_status_bar_battery_level4_36_36,
        &esp_brookesia_image_large_status_bar_battery_charge_36_36,
    };
    for (int i = 0; i < BATTERY_IMAGES; i++) {
        s_art.battery[i] = battery_mask(*images[i]);
        ok = (s_art.battery[i] != nullptr) && ok;
    }
    return ok;
}

// The icons and the digits, once at boot (about 9 KB of PSRAM with the status row's, kept).
bool make_art(void)
{
    uint8_t *speaker = psram_bytes(ICON * ICON);
    uint8_t *zero = psram_bytes(ICON * ICON);
    uint8_t *sun = psram_bytes(ICON * ICON);
    if ((speaker == nullptr) || (zero == nullptr) || (sun == nullptr)) {
        return false;
    }
    raster_icon(IconKind::SPEAKER, SPEAKER_K, speaker);
    raster_icon(IconKind::SPEAKER_ZERO, SPEAKER_K, zero);
    raster_icon(IconKind::SUN, SUN_K, sun);
    s_art.speaker = speaker;
    s_art.speaker_zero = zero;
    s_art.sun = sun;
    bool ok = true;
    for (int d = 0; d < 10; d++) {
        ok = load_glyph((char)('0' + d), &s_art.digits[d]) && ok;
    }
    ok = load_glyph('%', &s_art.percent) && ok;
    s_art.cap_h = s_art.digits[0].h + s_art.digits[0].ofs_y;
    ok = make_status_art() && ok;
    return ok;
}

// ---------- the values ----------

BrightnessRange brightness_range(void)
{
    BrightnessRange r;
    if (s_target != nullptr) {
        r.min_percent = s_target->min_percent;
        r.max_percent = s_target->max_percent;
        r.saves = false;
    }
    return r;
}

int brightness_now(void)
{
    return (s_target != nullptr) ? s_target->get() : display_brightness_get();
}

void set_brightness(int percent)
{
    if (s_target != nullptr) {
        s_target->set(percent);
    } else if (lvgl_owns_panel()) {
        display_brightness_set(percent);
    } else {
        // The task that owns the panel (the video player, Cameras) sends it before its next frame.
        display_brightness_set_later(percent);
    }
}

void act_on(const TouchOut &t)
{
    LevelAct a = s_levels.apply(t);
    if (a.set_volume) {
        system_volume_set(s_levels.volume());
    }
    if (a.save_volume) {
        system_volume_save();
    }
    if (a.set_brightness) {
        set_brightness(s_levels.brightness());
    }
    if (a.save_brightness) {
        display_brightness_save();
        ESP_LOGI(TAG, "Brightness %d %% saved", s_levels.brightness());
    }
}

// ---------- the status row ----------

// The time as the status bar shows it (main.cpp's clock timer reads the same localtime) and the battery task's last
// view, read without taking it from the status bar (battery_view_now). Before the first reading: the status bar's
// own default, 100 % and no charge icon.
void read_status(uint32_t now)
{
    time_t t;
    struct tm tm_now;
    time(&t);
    localtime_r(&t, &tm_now);
    s_status.clock = tm_now.tm_hour * 60 + tm_now.tm_min;
    battery_logic::View v;
    battery_view_now(&v);
    s_status.battery = v.percent;
    s_status.charging = v.charging_icon;
    s_status.battery_label = v.show_label;
    s_status_ms = now;
}

// ---------- publishing ----------

PaintState state_now(void)
{
    PaintState st;
    if (!s_gesture.shown()) {
        return st;
    }
    st.edge = s_gesture.edge();
    st.keep = keep_for_edge(st.edge);
    st.volume = s_levels.volume();
    st.brightness_fill = s_levels.brightness_fill();
    st.brightness = s_levels.brightness();
    st.clock = s_status.clock;
    st.battery = s_status.battery;
    st.charging = s_status.charging;
    st.battery_label = s_status.battery_label;
    return st;
}

void middle_close(void)
{
    if (s_gesture.shown()) {
        ESP_LOGI(TAG, "Middle: the panel closes");
        s_gesture.close(true, lv_tick_get());
    }
}

// After every touch reading and every tick: the start and end of a showing, the keys, and the rows to send again.
void sync(void)
{
    bool shown = s_gesture.shown();
    if (shown && !s_was_shown) {
        read_status(lv_tick_get());
        s_levels.begin(system_volume_get(), brightness_now(), brightness_range());
        ESP_LOGI(TAG, "Panel shows: volume %d %%, brightness %d %%", s_levels.volume(), s_levels.brightness());
    }
    if (shown != s_was_shown) {
        screen_idle_set_panel(shown, middle_close);
    }
    if (!shown && s_was_shown) {
        ESP_LOGI(TAG, "Panel closed: volume %d %%, brightness %d %%", system_volume_get(), brightness_now());
        if (s_on_close != nullptr) {
            s_on_close();
        }
    }
    s_was_shown = shown;
    PaintState st = state_now();
    if (st == s_painted) {
        return;
    }
    // The rows that look different now: all of them under the sheet when the dim's level changed, the sheet's rows
    // then and now when it moved or a slider changed, only the status row's when only the time or the battery did.
    int rows = repaint_rows(s_painted, st);
    portENTER_CRITICAL(&s_mux);
    s_paint = st;
    portEXIT_CRITICAL(&s_mux);
    s_active.store(!st.idle());
    s_painted = st;
    // While LVGL owns the panel, tick_cb's push sends what changed, once a tick.
    if ((rows <= 0) || lvgl_owns_panel()) {
        return;
    }
    int had = s_repaint_rows.load();
    while ((rows > had) && !s_repaint_rows.compare_exchange_weak(had, rows)) {
    }
    s_repaint_seq.fetch_add(1);
}

// ---------- to the panel ----------

void lvgl_draw_rows(int y0, int y1)
{
    lv_area_t a = {0, y0, SCREEN - 1, y1 - 1};
    lv_obj_invalidate_area(lv_layer_sys(), &a);
}

// Rows [y0, y1) that show the app: from the screen copy where it holds them, through LVGL where it does not (or a
// send failed). True when LVGL has rows to draw.
bool send_app_rows(int y0, int y1)
{
    bool lvgl = false;
    for (int y = y0; y < y1;) {
        bool held = false;
        int end = (s_cfg.copy_run != nullptr) ? s_cfg.copy_run(y, y1, &held) : y1;
        if (end <= y) {
            end = y1;
            held = false;
        }
        if (!held || (s_cfg.send_copy == nullptr) || !s_cfg.send_copy(y, end - y)) {
            lvgl_draw_rows(y, end);
            lvgl = true;
        }
        y = end;
    }
    return lvgl;
}

// Once a tick while LVGL owns the panel: sends what changed since the last push, at most FRAME_ROWS rows
// (panel_plan.hpp). LVGL draws nothing while the screen copy holds the rows: the sheet's rows are painted whole, and
// the rows of the app (the corners, the rows it uncovered, the rows under it not at the sheet's level yet) come from
// the copy.
void push(void)
{
    PaintState now = s_painted;
    if (!lvgl_owns_panel()) {
        s_sent = now;  // the task that owns the panel sends it (control_panel_take_repaint)
        s_owned = false;
        return;
    }
    if (!s_owned) {
        // Back from a task that owned the panel (the sheet closed when it left): LVGL draws its screen again as it is.
        s_owned = true;
        s_rows.reset(32);
    }
    TickPlan p = s_rows.plan(s_sent, now);
    s_sent = now;
    if (p.none()) {
        return;
    }
    if (s_cfg.frame_begin != nullptr) {
        s_cfg.frame_begin();
    }
    bool drew = false;
    if ((p.direct_rows > 0) && ((s_cfg.send_sheet == nullptr) || !s_cfg.send_sheet(0, p.direct_rows))) {
        // No bounce buffers (or a send failed): LVGL draws those rows, the painter over them.
        lvgl_draw_rows(0, p.direct_rows);
        drew = true;
    }
    for (int i = 0; i < p.nruns; i++) {
        drew = send_app_rows(p.runs[i].y0, p.runs[i].y1) || drew;
    }
    if (drew) {
        // In this tick, so the rows LVGL draws go out with the others.
        lv_refr_now(s_disp);
    }
    if (s_cfg.frame_end != nullptr) {
        s_cfg.frame_end();
    }
}

// ---------- input ----------

void touch_read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
    s_touch_read(indev, data);
    bool pressed = (data->state == LV_INDEV_STATE_PRESSED);
    TouchOut out = s_gesture.touch(pressed, data->point.x, data->point.y, lv_tick_get());
    if (out.slider != Slider::NONE) {
        act_on(out);
    }
    if (out.taken) {
        data->state = LV_INDEV_STATE_RELEASED;
    }
    sync();
}

// Closes the sheet at once when what is under it goes away: another app (or home), a turn, the screen going dark.
void tick_cb(lv_timer_t *t)
{
    (void)t;
    uint32_t now = lv_tick_get();
    int app = (s_cfg.app_now != nullptr) ? s_cfg.app_now(s_cfg.ctx) : -1;
    int rotation = (int)orientation_current();
    const char *why = nullptr;
    if (app != s_app) {
        why = "the app on screen changed";
    } else if (rotation != s_rotation) {
        why = "the screen turned";
    } else if (screen_idle_screen_off()) {
        why = "the screen went dark";
    }
    s_app = app;
    s_rotation = rotation;
    if ((why != nullptr) && s_gesture.shown()) {
        ESP_LOGI(TAG, "The panel closes at once: %s", why);
        s_gesture.close(false, now);
    }
    s_gesture.step(now);
    if (s_gesture.shown() && (now - s_status_ms >= STATUS_READ_MS)) {
        read_status(now);
    }
    sync();
    push();
}

} // namespace

bool control_panel_start(lv_display_t *disp, const ControlPanelConfig &config)
{
    lv_indev_t *indev = bsp_display_get_input_dev();
    if ((disp == nullptr) || (indev == nullptr)) {
        return false;
    }
    s_disp = disp;
    s_cfg = config;
    s_touch_read = lv_indev_get_read_cb(indev);
    if (s_touch_read == nullptr) {
        return false;
    }
    s_art_ready = make_art();
    if (!s_art_ready) {
        ESP_LOGW(TAG, "The panel's icons or digits could not be made: it is drawn without them");
    }
    PaintTables *tables = (PaintTables *)heap_caps_malloc(sizeof(PaintTables), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (tables != nullptr) {
        make_tables(tables);
        s_tables = tables;
    } else {
        ESP_LOGW(TAG, "No PSRAM for the painter's tables: the sheet is drawn the slow way");
    }
    s_app = (s_cfg.app_now != nullptr) ? s_cfg.app_now(s_cfg.ctx) : -1;
    s_rotation = (int)orientation_current();
    if (lv_timer_create(tick_cb, TICK_MS, nullptr) == nullptr) {
        return false;
    }
    lv_indev_set_read_cb(indev, touch_read_cb);
    ESP_LOGI(TAG, "Pull down from the top %d px for the volume, the brightness, the time and the battery (%d digits "
             "at %d px)", START_ZONE, s_art.cap_h, s_art.digits[0].adv);
    return true;
}

void control_panel_compose(uint16_t *px, int x, int y, int w, int h)
{
    if (!s_active.load(std::memory_order_relaxed)) {
        return;
    }
    PaintState st;
    portENTER_CRITICAL(&s_mux);
    st = s_paint;
    portEXIT_CRITICAL(&s_mux);
    paint_fast(px, x, y, w, h, st, s_art, s_tables);
}

void control_panel_compose_from(uint16_t *px, const uint16_t *src, int x, int y, int w, int h)
{
    PaintState st;
    if (s_active.load(std::memory_order_relaxed)) {
        portENTER_CRITICAL(&s_mux);
        st = s_paint;
        portEXIT_CRITICAL(&s_mux);
    }
    paint_fast_from(px, src, x, y, w, h, st, s_art, s_tables);
}

bool control_panel_take_repaint(uint32_t *seen, int *rows)
{
    uint32_t seq = s_repaint_seq.load();
    if (seq == *seen) {
        return false;
    }
    *seen = seq;
    *rows = s_repaint_rows.exchange(0);
    if (*rows <= 0) {
        *rows = SCREEN;  // a change that came in between the two reads: send it all
    }
    return true;
}

bool control_panel_drawn(void)
{
    return s_active.load();
}

bool control_panel_shown(void)
{
    return s_gesture.shown();
}

void control_panel_block(bool blocked)
{
    s_gesture.set_blocked(blocked);
}

void control_panel_set_brightness(const ControlPanelBrightness *target)
{
    s_target = target;
    if (s_gesture.shown()) {
        s_levels.begin(system_volume_get(), brightness_now(), brightness_range());
    }
}

void control_panel_on_close(void (*cb)(void))
{
    s_on_close = cb;
}
