#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <sys/time.h>
#include <dirent.h>
#include <string_view>
#include <strings.h>
#include <vector>
#include "lvgl.h"
#include "bsp/esp-bsp.h"
#include "driver/gpio.h"
#include "esp_heap_caps.h"
#include "esp_jpeg_dec.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "esp_brookesia.hpp"
#ifdef ESP_UTILS_LOG_TAG
#   undef ESP_UTILS_LOG_TAG
#endif
#define ESP_UTILS_LOG_TAG "BS:Photos"
#include "esp_lib_utils.h"
#include "aerials_analog.hpp"
#include "aerials_analog_glyphs.hpp"
#include "aerials_clock.hpp"
#include "aerials_input.hpp"
#include "aerials_keys.hpp"
#include "screen_idle.hpp"
#include "aerials_text.hpp"
#include "aerials_text_fonts.hpp"
#include "psram_alloc.hpp"
#include "photos_analog.hpp"
#include "photos_cut.hpp"
#include "photos_date.hpp"
#include "photos_layout.hpp"
#include "photos_order.hpp"
#include "photos_still.hpp"
#include "photos_timing.hpp"
#include "settings_store.hpp"
#include "stack_watch.hpp"
#include "video_player.hpp"
#include "esp_brookesia_app_photos.hpp"

// The registry name (main.cpp's LAUNCHER_APPS) and the name the launcher shows under the icon.
#define APP_NAME "Photos"
#define APP_LABEL "Album Clock"

using namespace std;
using namespace esp_brookesia::apps::photos;
using esp_brookesia::apps::aerials::ClockText;
using esp_brookesia::apps::aerials::DisplayMode;
using esp_brookesia::apps::aerials::KeyDebounce;
using esp_brookesia::apps::aerials::PsramAllocator;
using esp_brookesia::apps::aerials::TapFilter;
using esp_brookesia::apps::aerials::clock_text;
using esp_brookesia::apps::aerials::next_display_mode;
using esp_brookesia::apps::aerials::AnalogFace;
using esp_brookesia::apps::aerials::CenterClock;
using esp_brookesia::apps::aerials::CornerClock;
using esp_brookesia::apps::aerials::Spot;
using esp_brookesia::apps::aerials::TextRole;
using esp_brookesia::apps::aerials::center_clock;
using esp_brookesia::apps::aerials::corner_clock;
using esp_brookesia::apps::aerials::text_font;
using esp_brookesia::apps::aerials::text_metrics;
using esp_brookesia::apps::aerials::text_style;
using esp_brookesia::apps::aerials::title_spot;

LV_IMG_DECLARE(esp_brookesia_app_icon_launcher_photos_112_112);

namespace esp_brookesia::apps {

namespace {

constexpr const char *PHOTOS_DIR = BSP_SD_MOUNT_POINT "/pictures";
constexpr const char *NVS_NAMESPACE = "photos";
constexpr const char *NVS_KEY_SHOW_CLOCK = "show_clock";
constexpr const char *NVS_KEY_SHOW_TITLE = "show_title";
constexpr const char *NVS_KEY_ANALOG = "analog";  // 1 in the analog clock mode (clock on, title off)
constexpr int PHOTO_W = 480;
constexpr int PHOTO_H = 480;
constexpr long MAX_FILE_BYTES = 2 * 1024 * 1024;
constexpr int MAX_OPEN_FAILURES = 5;
constexpr int SWIPE_MIN = 70;
constexpr int EDGE = 40;
constexpr uint32_t TICK_MS = 100;
constexpr time_t CLOCK_VALID_AFTER = 1700000000;  // 2023-11: anything earlier means SNTP has not set it

// The board's three keys, as in Aerials: first previous, middle the display mode, last next.
enum class KeyAction {
    PREVIOUS,
    MODE,
    NEXT,
};
struct KeyMap {
    gpio_num_t gpio;
    KeyAction action;
};
constexpr KeyMap KEYS[] = {
    {GPIO_NUM_0, KeyAction::PREVIOUS},
    {GPIO_NUM_16, KeyAction::MODE},
    {GPIO_NUM_18, KeyAction::NEXT},
};
constexpr int KEY_COUNT = sizeof(KEYS) / sizeof(KEYS[0]);
constexpr uint32_t KEY_POLL_MS = 20;
const char *KEYS_TAG = "Buttons";

// The photo list lives in PSRAM: every string sits in one text buffer, and a photo keeps offsets into it.
using Text = vector<char, PsramAllocator<char>>;

struct Photo {
    uint32_t path;
    uint32_t name;
    uint32_t title;  // "" when the name has no date
};

// One of the two full screen pictures, each showing one of the borrowed decode frames. The front one is on
// screen; the other is hidden (photos_cut.hpp). A layer keeps the photo it holds after it is hidden, so
// going back to it, or a photo decoded ahead of its turn, needs no decode.
struct Layer {
    lv_obj_t *img = nullptr;
    lv_image_dsc_t dsc = {};
    int photo = -1;
};

// One picture of the analog clock (photos_analog.hpp): an LVGL image over the photo, its pixels in a lent slot.
struct AnalogImage {
    lv_obj_t *img = nullptr;
    lv_image_dsc_t dsc = {};
};
constexpr int ANALOG_IMAGES = ANALOG_PIECES;  // the hands, over the marks

// A label with its dark copy behind it, as the Aerials overlay draws its text (aerials_text.hpp).
struct Shadowed {
    lv_obj_t *shadow = nullptr;
    lv_obj_t *label = nullptr;
};

struct State {
    vector<Photo, PsramAllocator<Photo>> photos;
    Text text;
    PhotoOrder<PsramAllocator<uint32_t>> order;
    video::LentBuffers buffers = {};
    bool have_buffers = false;
    Layer layers[2];
    Layers shown;  // which layer is on screen
    SlideTimer slide;
    bool manual_change = false;  // the change in progress comes from next or previous
    bool preload_tried = false;
    int current = -1;  // the photo on screen
    int open_failures = 0;
    lv_obj_t *screen = nullptr;
    lv_obj_t *message = nullptr;
    Shadowed corner_hm, corner_ampm, corner_date;
    Shadowed center_hm, center_ampm, center_date;
    Shadowed title;
    lv_obj_t *analog_marks = nullptr;  // draws the marks' pictures from the marks slot (draw_analog_marks)
    AnalogImage analog_imgs[ANALOG_IMAGES];
    lv_obj_t *analog_seconds = nullptr;  // draws the seconds hand's bands from the marks slot, over the hands
    lv_area_t seconds_area = {0, 0, -1, -1};  // what the seconds hand covers now, to redraw when it moves
    bool analog_drawn = false;  // the analog images hold this minute's clock
    bool analog_log = false;    // log the next analog draw's time (the app opened or the mode key showed it)
    lv_timer_t *tick = nullptr;
    lv_timer_t *keys_timer = nullptr;
    KeyDebounce keys[KEY_COUNT];
    bool key_seen[KEY_COUNT] = {};  // each key as screen_idle passes it on (up while the control panel shows)
    bool keys_started = false;
    bool show_clock = true;
    bool show_title = true;
    bool analog = false;  // the analog clock mode (with the clock on and the title off)
    bool clock_valid = false;
    int clock_minute = -1;
    int clock_second = -1;
    int clock_day = -1;
    lv_point_t press = {};
    bool pressed = false;
    TapFilter taps;
    bool start_pending = false;
    bool showing = false;  // photos are up (not a message)
};

State s;

void log_memory(const char *when)
{
    ESP_UTILS_LOGI("Memory %s: internal free %u (largest block %u), PSRAM free %u (largest block %u)", when,
                   (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                   (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                   (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                   (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
}

const char *str(uint32_t offset)
{
    return s.text.data() + offset;
}

uint32_t add_text(string_view v)
{
    uint32_t offset = (uint32_t)s.text.size();
    s.text.insert(s.text.end(), v.begin(), v.end());
    s.text.push_back('\0');
    return offset;
}

bool has_photo_ext(const char *name)
{
    const char *dot = strrchr(name, '.');
    return (dot != nullptr) && ((strcasecmp(dot, ".jpg") == 0) || (strcasecmp(dot, ".jpeg") == 0));
}

// Lists the photos into s.photos, sorted by name. Returns a message to show, or nullptr.
const char *scan_photos(void)
{
    s.photos.clear();
    s.text.clear();
    uint64_t total = 0;
    uint64_t free_bytes = 0;
    if (esp_vfs_fat_info(BSP_SD_MOUNT_POINT, &total, &free_bytes) != ESP_OK) {
        return "No SD card";
    }
    DIR *dir = opendir(PHOTOS_DIR);
    if (dir == nullptr) {
        return "No /sdcard/pictures folder";
    }
    s.text.reserve(16 * 1024);
    struct dirent *de = nullptr;
    char title[40];
    while ((de = readdir(dir)) != nullptr) {
        if ((de->d_name[0] == '.') || !has_photo_ext(de->d_name)) {
            continue;
        }
        Photo p = {};
        p.path = (uint32_t)s.text.size();
        s.text.insert(s.text.end(), PHOTOS_DIR, PHOTOS_DIR + strlen(PHOTOS_DIR));
        s.text.push_back('/');
        p.name = add_text(de->d_name);
        title_from_name(de->d_name, title, sizeof(title));
        p.title = add_text(title);
        s.photos.push_back(p);
    }
    closedir(dir);
    if (s.photos.empty()) {
        return "No .jpg photos in /sdcard/pictures";
    }
    sort(s.photos.begin(), s.photos.end(), [](const Photo & a, const Photo & b) {
        return strcasecmp(str(a.name), str(b.name)) < 0;
    });
    int dated = 0;
    for (const Photo &p : s.photos) {
        dated += (str(p.title)[0] != '\0') ? 1 : 0;
    }
    ESP_UTILS_LOGI("%d photos in %s, %d with a date in the name, list %u bytes in PSRAM", (int)s.photos.size(),
                   PHOTOS_DIR, dated, (unsigned)s.text.capacity());
    return nullptr;
}

void load_display_settings(void)
{
    s.show_clock = settings_get_u8(NVS_NAMESPACE, NVS_KEY_SHOW_CLOCK, 1) != 0;
    s.show_title = settings_get_u8(NVS_NAMESPACE, NVS_KEY_SHOW_TITLE, 1) != 0;
    s.analog = aerials::analog_mode(s.show_clock, s.show_title, settings_get_u8(NVS_NAMESPACE, NVS_KEY_ANALOG, 0) != 0);
}

void save_display_settings(void)
{
    settings_save_u8_later(NVS_NAMESPACE, NVS_KEY_SHOW_CLOCK, s.show_clock ? 1 : 0);
    settings_save_u8_later(NVS_NAMESPACE, NVS_KEY_SHOW_TITLE, s.show_title ? 1 : 0);
    settings_save_u8_later(NVS_NAMESPACE, NVS_KEY_ANALOG, s.analog ? 1 : 0);
}

/* ---------- decoding ---------- */

// Decodes one photo file into a frame (RGB565, LVGL's byte order). The file is read into the first lent
// read slot (128 KB); a larger file gets a PSRAM block of its own for the decode, freed right after.
bool decode_photo(const char *path, uint16_t *out)
{
    int64_t t0 = esp_timer_get_time();
    FILE *f = fopen(path, "rb");
    if (f == nullptr) {
        ESP_UTILS_LOGW("Could not open %s", path);
        return false;
    }
    long size = -1;
    if (fseek(f, 0, SEEK_END) == 0) {
        size = ftell(f);
        fseek(f, 0, SEEK_SET);
    }
    if ((size <= 0) || (size > MAX_FILE_BYTES)) {
        ESP_UTILS_LOGW("Skipping %s: size %ld", path, size);
        fclose(f);
        return false;
    }
    uint8_t *in = s.buffers.slots[0];
    uint8_t *own = nullptr;
    if ((size_t)size > s.buffers.slot_bytes) {
        own = (uint8_t *)heap_caps_aligned_alloc(16, (size_t)size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (own == nullptr) {
            ESP_UTILS_LOGW("Skipping %s: %ld bytes is over the %u byte read slot and no PSRAM block of that size "
                           "is free (largest %u)", path, size, (unsigned)s.buffers.slot_bytes,
                           (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
            fclose(f);
            return false;
        }
        in = own;
    }
    size_t got = fread(in, 1, (size_t)size, f);
    fclose(f);
    int64_t t1 = esp_timer_get_time();
    bool ok = (got == (size_t)size);
    const char *why = ok ? nullptr : "short read";

    jpeg_dec_handle_t dec = nullptr;
    if (ok) {
        jpeg_dec_config_t cfg = DEFAULT_JPEG_DEC_CONFIG();
        cfg.output_type = JPEG_PIXEL_FORMAT_RGB565_LE;
        ok = (jpeg_dec_open(&cfg, &dec) == JPEG_ERR_OK) && (dec != nullptr);
        why = ok ? nullptr : "decoder did not open";
    }
    jpeg_dec_io_t io = {};
    jpeg_dec_header_info_t info = {};
    if (ok) {
        io.inbuf = in;
        io.inbuf_len = (int)size;
        ok = (jpeg_dec_parse_header(dec, &io, &info) == JPEG_ERR_OK);
        why = ok ? nullptr : "not a baseline JPEG";
    }
    if (ok && ((info.width != PHOTO_W) || (info.height != PHOTO_H))) {
        ESP_UTILS_LOGW("Skipping %s: %dx%d, not %dx%d", path, (int)info.width, (int)info.height, PHOTO_W, PHOTO_H);
        ok = false;
        why = "wrong size";
    }
    int out_len = 0;
    if (ok) {
        ok = (jpeg_dec_get_outbuf_len(dec, &out_len) == JPEG_ERR_OK) && (out_len > 0) &&
             ((size_t)out_len <= s.buffers.frame_bytes);
        why = ok ? nullptr : "output larger than the frame";
    }
    if (ok) {
        io.outbuf = (uint8_t *)out;
        ok = (jpeg_dec_process(dec, &io) == JPEG_ERR_OK);
        why = ok ? nullptr : "decode failed";
    }
    if (dec != nullptr) {
        jpeg_dec_close(dec);
    }
    heap_caps_free(own);
    int64_t t2 = esp_timer_get_time();
    if (ok) {
        ESP_UTILS_LOGI("Decoded %s (%ld bytes%s): read %d ms, decode %d ms", path, size, own ? ", own block" : "",
                       (int)((t1 - t0) / 1000), (int)((t2 - t1) / 1000));
    } else {
        ESP_UTILS_LOGW("Could not show %s: %s", path, why);
    }
    return ok;
}

// Decodes photo index into layer i, unless it holds it already.
bool load_into(int i, int index)
{
    Layer &l = s.layers[i];
    if (l.photo == index) {
        return true;
    }
    l.photo = -1;
    if (!decode_photo(str(s.photos[index].path), s.buffers.frames[i])) {
        return false;
    }
    l.photo = index;
    return true;
}

int back_layer(void)
{
    return photos::back_layer(s.shown);
}

// Puts the layers' visibility on screen as s.shown says.
void apply_layers(void)
{
    for (int i = 0; i < 2; i++) {
        if (s.shown.visible[i]) {
            lv_obj_remove_flag(s.layers[i].img, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s.layers[i].img, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

/* ---------- the clock and the title ---------- */

Shadowed make_text(TextRole role)
{
    Shadowed t;
    t.shadow = lv_label_create(s.screen);
    t.label = lv_label_create(s.screen);
    lv_obj_t *both[] = {t.shadow, t.label};
    for (lv_obj_t *l : both) {
        lv_obj_set_style_text_font(l, text_font(role), 0);
        lv_label_set_text(l, "");
        lv_obj_add_flag(l, LV_OBJ_FLAG_HIDDEN);
    }
    lv_obj_set_style_text_color(t.shadow, lv_color_hex(aerials::SHADOW_COLOR), 0);
    lv_obj_set_style_text_opa(t.shadow, aerials::OPA_SHADOW, 0);
    lv_obj_set_style_text_color(t.label, lv_color_hex(aerials::TEXT_COLOR), 0);
    lv_obj_set_style_text_opa(t.label, text_style(role).opa, 0);
    return t;
}

int text_w(TextRole role, const char *text)
{
    lv_point_t size;
    lv_text_get_size(&size, text, text_font(role), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return size.x;
}

void place(Shadowed &t, const char *text, Spot at)
{
    lv_label_set_text(t.shadow, text);
    lv_label_set_text(t.label, text);
    lv_obj_set_pos(t.shadow, at.x + aerials::SHADOW_DX, at.y + aerials::SHADOW_DY);
    lv_obj_set_pos(t.label, at.x, at.y);
}

void show(Shadowed &t, bool visible)
{
    lv_obj_t *both[] = {t.shadow, t.label};
    for (lv_obj_t *l : both) {
        if (visible) {
            lv_obj_remove_flag(l, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(l, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

void layout_clock(const struct tm &t)
{
    static const char *DAYS_SHORT[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    static const char *DAYS[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
    static const char *MONTHS[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    ClockText ct = clock_text(t.tm_hour, t.tm_min);
    char short_date[24];
    char long_date[40];
    snprintf(short_date, sizeof(short_date), "%s, %s %d", DAYS_SHORT[t.tm_wday % 7], MONTHS[t.tm_mon % 12],
             t.tm_mday);
    snprintf(long_date, sizeof(long_date), "%s, %s %d", DAYS[t.tm_wday % 7], MONTHS[t.tm_mon % 12], t.tm_mday);

    CornerClock c = corner_clock(text_metrics(TextRole::CORNER_TIME), text_metrics(TextRole::CORNER_AMPM),
                                 text_w(TextRole::CORNER_TIME, ct.hm), text_w(TextRole::CORNER_AMPM, ct.ampm),
                                 text_w(TextRole::CORNER_DATE, short_date));
    place(s.corner_hm, ct.hm, c.time);
    place(s.corner_ampm, ct.ampm, c.ampm);
    place(s.corner_date, short_date, c.date);

    CenterClock m = center_clock(text_metrics(TextRole::CENTER_TIME), text_metrics(TextRole::CENTER_AMPM),
                                 text_w(TextRole::CENTER_TIME, ct.hm), text_w(TextRole::CENTER_AMPM, ct.ampm),
                                 text_w(TextRole::CENTER_DATE, long_date));
    place(s.center_hm, ct.hm, m.time);
    place(s.center_ampm, ct.ampm, m.ampm);
    place(s.center_date, long_date, m.date);
}

/* ---------- the analog clock ---------- */

// The most of the marks slot any minute uses (pinned sizes, no scan).
constexpr size_t marks_slot_bytes(void)
{
    return analog_marks_slot_bytes(sizeof(lv_image_dsc_t));
}

// The most of the marks slot the seconds hand uses after the marks.
size_t seconds_slot_bytes(void)
{
    static size_t bytes = 0;
    if (bytes == 0) {
        bytes = analog_seconds_slot_bytes(sizeof(lv_image_dsc_t));
    }
    return bytes;
}

// Points dsc at a picture (RGB565A8, colors then alphas) of box b's size.
void set_analog_dsc(lv_image_dsc_t *dsc, uint8_t *data, const AnalogBox &b)
{
    *dsc = {};
    dsc->header.magic = LV_IMAGE_HEADER_MAGIC;
    dsc->header.cf = LV_COLOR_FORMAT_RGB565A8;
    dsc->header.w = b.w;
    dsc->header.h = b.h;
    dsc->header.stride = b.w * 2;
    dsc->data_size = (uint32_t)aerials::analog_picture_bytes(b);
    dsc->data = data;
}

// The marks object's drawing: each of the marks' small pictures at its box.
void draw_analog_marks(lv_event_t *e)
{
    if (!s.analog_drawn) {
        return;
    }
    lv_layer_t *layer = lv_event_get_layer(e);
    uint8_t *slot = s.buffers.slots[ANALOG_SLOT_MARKS];
    const aerials::AnalogMarks *m = (const aerials::AnalogMarks *)slot;
    const lv_image_dsc_t *dsc = (const lv_image_dsc_t *)(slot + ANALOG_MARKS_HEADERS_AT);
    for (int p = 0; p < m->count; p++) {
        const AnalogBox &b = m->pic[p].box;
        lv_draw_image_dsc_t d;
        lv_draw_image_dsc_init(&d);
        d.src = &dsc[p];
        lv_area_t a = {b.x, b.y, b.x + b.w - 1, b.y + b.h - 1};
        lv_draw_image(layer, &d, &a);
    }
}

// The seconds object's drawing: each band of the seconds hand at its box, after the marks in the marks slot.
void draw_analog_seconds(lv_event_t *e)
{
    if (!s.analog_drawn) {
        return;
    }
    lv_layer_t *layer = lv_event_get_layer(e);
    size_t marks = marks_slot_bytes();
    uint8_t *slot = s.buffers.slots[ANALOG_SLOT_MARKS];
    const aerials::AnalogSeconds *sec = (const aerials::AnalogSeconds *)(slot + analog_seconds_at(marks));
    const lv_image_dsc_t *dsc = (const lv_image_dsc_t *)(slot + analog_seconds_headers_at(marks));
    for (int i = 0; i < sec->count; i++) {
        const AnalogBox &b = sec->band[i];
        lv_draw_image_dsc_t d;
        lv_draw_image_dsc_init(&d);
        d.src = &dsc[i];
        lv_area_t a = {b.x, b.y, b.x + b.w - 1, b.y + b.h - 1};
        lv_draw_image(layer, &d, &a);
    }
}

// Draws the seconds hand for this time after the marks in the marks slot, over the hands' images (the same
// bands Aerials Clock draws), and redraws where it was and where it is now. Once a second; the slot was checked
// by draw_analog.
void draw_seconds(const struct tm &t)
{
    uint8_t *slot = s.buffers.slots[ANALOG_SLOT_MARKS];
    size_t marks = marks_slot_bytes();
    AnalogFace f = aerials::analog_face(t.tm_hour, t.tm_min, t.tm_sec);
    aerials::AnalogSeconds *sec = (aerials::AnalogSeconds *)(slot + analog_seconds_at(marks));
    aerials::analog_seconds_bands(f, sec);
    lv_image_dsc_t *dsc = (lv_image_dsc_t *)(slot + analog_seconds_headers_at(marks));
    uint8_t *at = slot + analog_seconds_pictures_at(marks, sec->count, sizeof(lv_image_dsc_t));
    lv_area_t area = {SCREEN, SCREEN, -1, -1};
    for (int i = 0; i < sec->count; i++) {
        const AnalogBox &b = sec->band[i];
        uint8_t *alpha = at + (size_t)b.w * b.h * 2;
        aerials::analog_seconds_planes(f, b, (uint16_t *)at, alpha, 255);
        set_analog_dsc(&dsc[i], at, b);
        at += analog_align8(aerials::analog_picture_bytes(b));
        area.x1 = std::min<int32_t>(area.x1, b.x);
        area.y1 = std::min<int32_t>(area.y1, b.y);
        area.x2 = std::max<int32_t>(area.x2, b.x + b.w - 1);
        area.y2 = std::max<int32_t>(area.y2, b.y + b.h - 1);
    }
    if (s.seconds_area.x2 >= s.seconds_area.x1) {
        lv_obj_invalidate_area(s.analog_seconds, &s.seconds_area);
    }
    if (area.x2 >= area.x1) {
        lv_obj_invalidate_area(s.analog_seconds, &area);
    }
    s.seconds_area = area;
}

// Draws the analog clock for this time into the lent slots (photos_analog.hpp) and points the images at it,
// the same pictures Aerials Clock draws (aerials_analog.hpp). False without the slots.
bool draw_analog(const struct tm &t)
{
    int64_t t0 = esp_timer_get_time();
    s.analog_drawn = false;
    if (!s.have_buffers || (s.buffers.slot_count < ANALOG_SLOTS_NEEDED) ||
            !analog_fits(s.buffers.slot_count, s.buffers.slot_bytes, marks_slot_bytes(), seconds_slot_bytes())) {
        return false;
    }
    AnalogFace f = aerials::analog_face(t.tm_hour, t.tm_min, t.tm_sec);
    // The marks: the AnalogMarks, their image headers and their pictures in the marks slot.
    uint8_t *slot = s.buffers.slots[ANALOG_SLOT_MARKS];
    aerials::AnalogMarks *m = (aerials::AnalogMarks *)slot;
    aerials::analog_marks(f, aerials::analog_glyph, m);
    lv_image_dsc_t *dsc = (lv_image_dsc_t *)(slot + ANALOG_MARKS_HEADERS_AT);
    uint8_t *at = slot + analog_marks_pictures_at(m->count, sizeof(lv_image_dsc_t));
    for (int p = 0; p < m->count; p++) {
        const AnalogBox &b = m->pic[p].box;
        uint8_t *alpha = at + (size_t)b.w * b.h * 2;
        aerials::analog_mark_coverage(f, *m, m->pic[p], alpha, aerials::analog_glyph);
        aerials::analog_finish_planes(b.w, b.h, (uint16_t *)at, alpha, 255);
        set_analog_dsc(&dsc[p], at, b);
        at += analog_align8(aerials::analog_picture_bytes(b));
    }
    lv_obj_invalidate(s.analog_marks);
    // The hands' coverage in the read slot, then the hands with their shadow into the two halves.
    AnalogBox box = aerials::analog_shape_box(f);
    uint8_t *cov = s.buffers.slots[ANALOG_SLOT_COVERAGE];
    aerials::analog_shape_coverage(f, box, cov);
    AnalogPieces pieces = analog_pieces(box);
    uint8_t *data[ANALOG_PIECES] = {s.buffers.slots[ANALOG_SLOT_TOP], s.buffers.slots[ANALOG_SLOT_BOTTOM]};
    aerials::analog_finish(cov, box.w, box.h, [&](int col, int row, int gray, int a) {
        int p = (row >= pieces.piece[0].h) ? 1 : 0;
        const AnalogBox &pb = pieces.piece[p];
        size_t i = (size_t)(row - (pb.y - box.y)) * pb.w + col;
        ((uint16_t *)data[p])[i] = aerials::analog_gray565(gray);
        data[p][(size_t)pb.w * pb.h * 2 + i] = (uint8_t)a;
    });
    for (int p = 0; p < ANALOG_PIECES; p++) {
        AnalogImage &a = s.analog_imgs[p];
        set_analog_dsc(&a.dsc, data[p], pieces.piece[p]);
        lv_image_set_src(a.img, &a.dsc);
        lv_obj_set_pos(a.img, pieces.piece[p].x, pieces.piece[p].y);
        lv_obj_set_size(a.img, pieces.piece[p].w, pieces.piece[p].h);
        lv_obj_invalidate(a.img);
    }
    s.seconds_area = {0, 0, -1, -1};
    draw_seconds(t);
    s.analog_drawn = true;
    if (s.analog_log) {
        s.analog_log = false;
        ESP_UTILS_LOGI("Analog clock %d:%02d drawn in %d ms", t.tm_hour, t.tm_min,
                       (int)((esp_timer_get_time() - t0) / 1000));
    } else {
        ESP_UTILS_LOGD("Analog clock %d:%02d drawn in %d ms", t.tm_hour, t.tm_min,
                       (int)((esp_timer_get_time() - t0) / 1000));
    }
    return true;
}

// The analog images let go of the lent slots (before they go back to the player).
void drop_analog(void)
{
    s.analog_drawn = false;
    if (s.analog_marks != nullptr) {
        lv_obj_add_flag(s.analog_marks, LV_OBJ_FLAG_HIDDEN);
    }
    if (s.analog_seconds != nullptr) {
        lv_obj_add_flag(s.analog_seconds, LV_OBJ_FLAG_HIDDEN);
    }
    for (AnalogImage &a : s.analog_imgs) {
        if (a.img != nullptr) {
            lv_obj_add_flag(a.img, LV_OBJ_FLAG_HIDDEN);
            lv_image_set_src(a.img, nullptr);
        }
        a.dsc = {};
    }
}

void update_visibility(void)
{
    bool has_date = s.showing && (s.current >= 0) && (str(s.photos[s.current].title)[0] != '\0');
    Visible v = visible_for(s.show_clock, s.show_title, s.clock_valid, has_date, s.analog);
    show(s.corner_hm, s.showing && v.corner_clock);
    show(s.corner_ampm, s.showing && v.corner_clock);
    show(s.corner_date, s.showing && v.corner_clock);
    show(s.center_hm, s.showing && v.center_clock);
    show(s.center_ampm, s.showing && v.center_clock);
    show(s.center_date, s.showing && v.center_clock);
    show(s.title, s.showing && v.title);
    bool analog = s.showing && v.analog_clock && s.analog_drawn;
    lv_obj_t *analog_objs[] = {s.analog_marks, s.analog_seconds};
    for (lv_obj_t *o : analog_objs) {
        if (o == nullptr) {
            continue;
        }
        if (analog) {
            lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
        }
    }
    for (AnalogImage &a : s.analog_imgs) {
        if (a.img == nullptr) {
            continue;
        }
        if (analog) {
            lv_obj_remove_flag(a.img, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(a.img, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

void update_clock(bool force)
{
    time_t now = time(nullptr);
    bool valid = now > CLOCK_VALID_AFTER;
    struct tm t = {};
    localtime_r(&now, &t);
    bool changed = force || (valid != s.clock_valid) ||
                   (valid && ((t.tm_min != s.clock_minute) || (t.tm_mday != s.clock_day)));
    if (!changed) {
        // The analog clock's seconds hand ticks once a second; nothing else changes within a minute.
        if (valid && s.analog && s.analog_drawn && (t.tm_sec != s.clock_second)) {
            s.clock_second = t.tm_sec;
            draw_seconds(t);
        }
        return;
    }
    if (valid && !s.clock_valid) {
        ESP_UTILS_LOGI("Clock set, showing the time");
    }
    s.clock_valid = valid;
    s.clock_minute = t.tm_min;
    s.clock_second = t.tm_sec;
    s.clock_day = t.tm_mday;
    if (valid) {
        layout_clock(t);
        if (s.analog) {
            draw_analog(t);
        }
    }
    update_visibility();
}

void set_title_for(int index)
{
    const char *title = str(s.photos[index].title);
    lv_label_set_text(s.title.shadow, title);
    lv_label_set_text(s.title.label, title);
}

/* ---------- showing photos ---------- */

void show_message(const char *text)
{
    s.showing = false;
    s.slide.stop();
    lv_label_set_text(s.message, text);
    lv_obj_remove_flag(s.message, LV_OBJ_FLAG_HIDDEN);
    s.shown = hide_all(s.shown);
    apply_layers();
    update_visibility();
}

// The system time in ms since 1970, or -1 when SNTP has not set it.
int64_t wall_ms_now(void)
{
    struct timeval tv;
    if (gettimeofday(&tv, nullptr) != 0) {
        return -1;
    }
    int64_t ms = (int64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000;
    return (ms >= CLOCK_SET_AFTER_MS) ? ms : -1;
}

// Renders the whole screen as LVGL would draw it into the frame of layer spare, which is hidden and given up
// for it (it holds no photo after this). False when LVGL could not.
bool render_into(int spare)
{
    Layer &l = s.layers[spare];
    l.photo = -1;
    lv_draw_buf_t buf;
    if (lv_draw_buf_init(&buf, SCREEN, SCREEN, LV_COLOR_FORMAT_RGB565, SCREEN * sizeof(uint16_t),
                         s.buffers.frames[spare], (uint32_t)s.buffers.frame_bytes) != LV_RESULT_OK) {
        return false;
    }
    // The new positions of the changed labels are worked out here, while LVGL's dirty areas are held.
    lv_obj_update_layout(s.screen);
    return lv_snapshot_take_to_draw_buf(s.screen, LV_COLOR_FORMAT_RGB565, &buf) == LV_RESULT_OK;
}

// Shows photo index in place of the one on screen, in one step (a plain cut, photos_cut.hpp), decoding it
// into the hidden layer first unless that layer holds it already (the decode ahead). The title changes in
// the same step, and the whole new screen reaches the panel at once (photos_still.hpp). False when it does
// not decode (nothing changes on screen).
bool show_photo(int index)
{
    if ((index < 0) || (index >= (int)s.photos.size())) {
        return false;
    }
    int i = back_layer();
    if (!load_into(i, index)) {
        return false;
    }
    int spare = 1 - i;
    lv_display_t *disp = lv_obj_get_display(s.screen);
    int64_t t0 = esp_timer_get_time();
    int64_t t_render = 0;
    int64_t panel_us = 0;
    int64_t rows_us = 0;
    struct Ops {
        lv_display_t *disp;
        int i;
        int spare;
        int index;
        int64_t *t_render;
        int64_t *panel_us;
        int64_t *rows_us;
        void hold_redraws(bool hold)
        {
            lv_display_enable_invalidation(disp, !hold);
        }
        void change()
        {
            Layer &l = s.layers[i];
            lv_image_set_src(l.img, &l.dsc);
            s.shown = cut_to(s.shown, i);
            apply_layers();
            s.current = index;
            s.showing = true;
            lv_obj_add_flag(s.message, LV_OBJ_FLAG_HIDDEN);
            set_title_for(index);
            update_visibility();
        }
        bool render_into_spare()
        {
            bool ok = render_into(spare);
            *t_render = esp_timer_get_time();
            return ok;
        }
        bool send_spare()
        {
            return video::player_show_still(disp, s.buffers.frames[spare], panel_us, rows_us);
        }
        void redraw_all()
        {
            lv_obj_invalidate(s.screen);
        }
    } ops{disp, i, spare, index, &t_render, &panel_us, &rows_us};
    if (change_in_one_step(ops)) {
        ESP_UTILS_LOGI("Photo change shown in one step %d ms after it started (render %d ms, panel %d ms, of which "
                       "the rows took %d ms)", (int)((esp_timer_get_time() - t0) / 1000),
                       (int)((t_render - t0) / 1000), (int)(panel_us / 1000), (int)(rows_us / 1000));
    } else {
        ESP_UTILS_LOGW("Photo change not sent in one step, LVGL draws it");
    }
    s.slide.shown(lv_tick_get(), wall_ms_now(), s.manual_change);
    s.preload_tried = false;
    s.open_failures = 0;
    const Photo &p = s.photos[index];
    ESP_UTILS_LOGI("Photo: %s (%s)", str(p.name), (str(p.title)[0] != '\0') ? str(p.title) : "no date");
    return true;
}

// The next or previous photo. A photo that does not decode is skipped, up to MAX_OPEN_FAILURES in a row;
// after that, or when no photo decodes at all, a message shows.
void advance(bool forward)
{
    if (s.photos.empty()) {
        return;
    }
    int tries = std::min((int)s.photos.size(), MAX_OPEN_FAILURES);
    for (int n = 0; n < tries; n++) {
        int before = s.current;
        int index = forward ? s.order.next() : s.order.prev();
        if ((index == before) && (before >= 0)) {
            // One photo, or already at the oldest one in the history: it stays, and its hold starts over.
            s.slide.shown(lv_tick_get(), wall_ms_now(), s.manual_change);
            return;
        }
        if (show_photo(index)) {
            return;
        }
        s.open_failures++;
        if (!forward) {
            return;
        }
    }
    if (s.shown.front < 0) {
        show_message("The photos on the SD card could not be opened");
    } else {
        ESP_UTILS_LOGE("%d photos in a row did not open, keeping the one on screen", s.open_failures);
        s.slide.shown(lv_tick_get(), wall_ms_now(), s.manual_change);
    }
}

// The next photo is decoded into the hidden layer ahead of its turn, so the cut comes at once.
void preload_next(void)
{
    s.preload_tried = true;
    if (s.photos.size() < 2) {
        return;
    }
    int index = s.order.peek_next();
    if ((index < 0) || (index == s.current)) {
        return;
    }
    load_into(back_layer(), index);
}

void start_photos(void);

void tick_cb(lv_timer_t *t)
{
    (void)t;
    if (s.start_pending) {
        // Started here rather than in run() or resume(), at the top of lv_timer_handler where the LVGL task's
        // stack is shallow, as Aerials does.
        s.start_pending = false;
        start_photos();
        return;
    }
    update_clock(false);
    if (!s.showing) {
        return;
    }
    uint32_t now = lv_tick_get();
    if (s.slide.advance_due(now)) {
        advance(true);
    } else if (!s.preload_tried && s.slide.preload_due(now)) {
        preload_next();
    }
}

// Next and previous from a swipe or a key.
void skip(bool forward)
{
    if (!s.showing) {
        return;
    }
    ESP_UTILS_LOGI("%s", forward ? "Next" : "Previous");
    s.manual_change = true;
    advance(forward);
    s.manual_change = false;
}

// The middle key: clock and title, clock only (centered), the analog clock, title only, nothing. As Aerials.
void cycle_display_mode(void)
{
    DisplayMode m = next_display_mode({s.show_clock, s.show_title, s.analog});
    s.show_clock = m.show_clock;
    s.show_title = m.show_title;
    s.analog = m.analog;
    save_display_settings();
    ESP_UTILS_LOGI("Mode key: clock %s, title %s%s", m.show_clock ? "on" : "off", m.show_title ? "on" : "off",
                   m.analog ? ", analog" : "");
    if (s.analog && !s.analog_drawn) {
        s.analog_log = true;
        update_clock(true);  // draws it now, once
        return;
    }
    update_visibility();
}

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
        s.keys[i].start(level);
        s.key_seen[i] = false;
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
    for (int i = 0; i < KEY_COUNT; i++) {
        s.keys[i].update(gpio_get_level(KEYS[i].gpio));
        // Through screen_idle: a key pressed while the control panel is open reads as up until it is released.
        bool down = screen_idle_key_level((int)KEYS[i].gpio, s.keys[i].pressed());
        bool pressed = down && !s.key_seen[i];
        s.key_seen[i] = down;
        if (!pressed) {
            continue;
        }
        ESP_LOGI(KEYS_TAG, "GPIO%d pressed", (int)KEYS[i].gpio);
        switch (KEYS[i].action) {
        case KeyAction::PREVIOUS:
            skip(false);
            break;
        case KeyAction::NEXT:
            skip(true);
            break;
        case KeyAction::MODE:
            cycle_display_mode();
            break;
        }
    }
}

// Swipe left for the next photo, right for the previous one, as in Aerials. Swipes that start at a side
// edge belong to Brookesia's back gesture.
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
        if (!s.taps.press(now)) {
            return;
        }
        s.press = p;
        s.pressed = true;
        return;
    }
    if (code != LV_EVENT_RELEASED) {
        return;
    }
    bool counts = s.taps.release(now) && s.pressed;
    s.pressed = false;
    if (!counts) {
        return;
    }
    int dx = p.x - s.press.x;
    int dy = p.y - s.press.y;
    bool from_edge = (s.press.x < EDGE) || (s.press.x > SCREEN - EDGE);
    if ((abs(dx) >= SWIPE_MIN) && (abs(dx) > 2 * abs(dy)) && !from_edge) {
        skip(dx < 0);
    }
}

void build_ui(lv_obj_t *screen)
{
    s.screen = screen;
    lv_obj_set_style_bg_color(screen, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    lv_obj_remove_flag(screen, LV_OBJ_FLAG_SCROLLABLE);

    for (Layer &l : s.layers) {
        l.img = lv_image_create(screen);
        lv_obj_remove_style_all(l.img);
        lv_obj_set_pos(l.img, 0, 0);
        lv_obj_set_size(l.img, PHOTO_W, PHOTO_H);
        lv_obj_add_flag(l.img, LV_OBJ_FLAG_HIDDEN);
        lv_obj_remove_flag(l.img, LV_OBJ_FLAG_CLICKABLE);
        l.photo = -1;
    }

    s.corner_hm = make_text(TextRole::CORNER_TIME);
    s.corner_ampm = make_text(TextRole::CORNER_AMPM);
    s.corner_date = make_text(TextRole::CORNER_DATE);
    s.center_hm = make_text(TextRole::CENTER_TIME);
    s.center_ampm = make_text(TextRole::CENTER_AMPM);
    s.center_date = make_text(TextRole::CENTER_DATE);
    s.title = make_text(TextRole::TITLE);
    Spot title = title_spot(text_metrics(TextRole::TITLE));
    lv_obj_t *both[] = {s.title.shadow, s.title.label};
    for (lv_obj_t *l : both) {
        lv_obj_set_width(l, aerials::TITLE_MAX_W);
        lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    }
    place(s.title, "", title);

    // The analog clock over the photo: the marks, then the hands, then the seconds hand. Hidden until drawn.
    s.analog_marks = lv_obj_create(screen);
    lv_obj_remove_style_all(s.analog_marks);
    lv_obj_set_pos(s.analog_marks, 0, 0);
    lv_obj_set_size(s.analog_marks, SCREEN, SCREEN);
    lv_obj_remove_flag(s.analog_marks, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s.analog_marks, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s.analog_marks, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(s.analog_marks, draw_analog_marks, LV_EVENT_DRAW_MAIN, nullptr);
    for (AnalogImage &a : s.analog_imgs) {
        a.img = lv_image_create(screen);
        lv_obj_remove_style_all(a.img);
        lv_obj_remove_flag(a.img, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_flag(a.img, LV_OBJ_FLAG_HIDDEN);
        a.dsc = {};
    }
    s.analog_seconds = lv_obj_create(screen);
    lv_obj_remove_style_all(s.analog_seconds);
    lv_obj_set_pos(s.analog_seconds, 0, 0);
    lv_obj_set_size(s.analog_seconds, SCREEN, SCREEN);
    lv_obj_remove_flag(s.analog_seconds, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s.analog_seconds, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(s.analog_seconds, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_event_cb(s.analog_seconds, draw_analog_seconds, LV_EVENT_DRAW_MAIN, nullptr);

    s.message = lv_label_create(screen);
    lv_obj_set_width(s.message, SCREEN - 2 * 60);
    lv_label_set_long_mode(s.message, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(s.message, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(s.message, &aerials_font_20, 0);
    lv_obj_set_style_text_color(s.message, lv_color_hex(0xC8CCD4), 0);
    lv_obj_center(s.message);
    lv_obj_add_flag(s.message, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *input = lv_obj_create(screen);
    lv_obj_remove_style_all(input);
    lv_obj_set_size(input, SCREEN, SCREEN);
    lv_obj_align(input, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_obj_add_flag(input, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(input, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(input, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_event_cb(input, input_cb, LV_EVENT_PRESSED, nullptr);
    lv_obj_add_event_cb(input, input_cb, LV_EVENT_RELEASED, nullptr);

    s.tick = lv_timer_create(tick_cb, TICK_MS, nullptr);
    s.keys_started = false;
    s.keys_timer = lv_timer_create(keys_cb, KEY_POLL_MS, nullptr);
}

void start_photos(void)
{
    update_clock(true);
    if (!s.have_buffers) {
        s.have_buffers = video::player_lend_buffers(&s.buffers);
    }
    if (!s.have_buffers) {
        show_message("Not enough memory for photos");
        log_memory("after open (no buffers)");
        return;
    }
    for (int i = 0; i < 2; i++) {
        Layer &l = s.layers[i];
        l.photo = -1;
        l.dsc = {};
        l.dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
        l.dsc.header.cf = LV_COLOR_FORMAT_RGB565;
        l.dsc.header.w = PHOTO_W;
        l.dsc.header.h = PHOTO_H;
        l.dsc.header.stride = PHOTO_W * 2;
        l.dsc.data_size = (uint32_t)PHOTO_W * PHOTO_H * 2;
        l.dsc.data = (const uint8_t *)s.buffers.frames[i];
    }
    s.shown = Layers();
    if (s.analog) {
        // The analog clock lives in the lent slots, here only now.
        s.analog_log = true;
        update_clock(true);
    }
    const char *note = scan_photos();
    if (note != nullptr) {
        show_message(note);
        log_memory("after open");
        return;
    }
    if (s.order.count() != s.photos.size()) {
        s.order.reset(s.photos.size());
        s.current = -1;
    }
    bool shown = false;
    if ((s.current >= 0) && (s.current < (int)s.photos.size())) {
        // Resume: the photo that was on screen comes back.
        shown = show_photo(s.current);
    }
    if (!shown) {
        advance(true);
    }
    log_memory("after open");
}

void stop_photos(void)
{
    s.start_pending = false;
    s.slide.stop();
    s.showing = false;
    for (Layer &l : s.layers) {
        if (l.img != nullptr) {
            lv_obj_add_flag(l.img, LV_OBJ_FLAG_HIDDEN);
            lv_image_set_src(l.img, nullptr);
        }
        l.photo = -1;
    }
    s.shown = Layers();
    drop_analog();
    if (s.have_buffers) {
        video::player_return_buffers();
        s.have_buffers = false;
        s.buffers = {};
    }
    stack_watch_note("after Photos stopped");
}

void delete_timers(void)
{
    lv_timer_t **timers[] = {&s.tick, &s.keys_timer};
    for (lv_timer_t **t : timers) {
        if (*t != nullptr) {
            lv_timer_delete(*t);
            *t = nullptr;
        }
    }
}

} // namespace

Photos *Photos::_instance = nullptr;

Photos *Photos::requestInstance(bool use_status_bar, bool use_navigation_bar)
{
    if (_instance == nullptr) {
        _instance = new Photos(use_status_bar, use_navigation_bar);
    }
    return _instance;
}

Photos::Photos(bool use_status_bar, bool use_navigation_bar):
    App(APP_LABEL, &esp_brookesia_app_icon_launcher_photos_112_112, true, use_status_bar, use_navigation_bar)
{
}

Photos::~Photos()
{
}

bool Photos::run(void)
{
    ESP_UTILS_LOGD("Run");
    log_memory("before open");
    s.order = PhotoOrder<PsramAllocator<uint32_t>>(esp_random());
    s.order.reset(0);
    s.current = -1;
    load_display_settings();
    build_ui(lv_screen_active());
    s.start_pending = true;
    return true;
}

bool Photos::back(void)
{
    ESP_UTILS_LOGD("Back");
    ESP_UTILS_CHECK_FALSE_RETURN(notifyCoreClosed(), false, "Notify core closed failed");
    return true;
}

bool Photos::close(void)
{
    ESP_UTILS_LOGD("Close");
    stop_photos();
    delete_timers();
    s.photos.clear();
    s.photos.shrink_to_fit();
    s.text.clear();
    s.text.shrink_to_fit();
    s.order.release();
    s.screen = nullptr;
    s.message = nullptr;
    for (Layer &l : s.layers) {
        l.img = nullptr;
    }
    s.corner_hm = s.corner_ampm = s.corner_date = Shadowed{};
    s.center_hm = s.center_ampm = s.center_date = Shadowed{};
    s.title = Shadowed{};
    s.analog_marks = nullptr;
    s.analog_seconds = nullptr;
    s.seconds_area = {0, 0, -1, -1};
    for (AnalogImage &a : s.analog_imgs) {
        a = AnalogImage{};
    }
    s.analog_drawn = false;
    s.current = -1;
    // The screen and its labels go when Brookesia deletes the app's screen, after this returns.
    log_memory("after close");
    return true;
}

bool Photos::pause(void)
{
    ESP_UTILS_LOGD("Pause");
    stop_photos();
    lv_timer_pause(s.tick);
    lv_timer_pause(s.keys_timer);
    return true;
}

bool Photos::resume(void)
{
    ESP_UTILS_LOGD("Resume");
    s.start_pending = true;
    lv_timer_resume(s.tick);
    lv_timer_resume(s.keys_timer);
    return true;
}

ESP_UTILS_REGISTER_PLUGIN_WITH_CONSTRUCTOR(systems::base::App, Photos, APP_NAME, []()
{
    return std::shared_ptr<Photos>(Photos::requestInstance(), [](Photos * p) {});
})

} // namespace esp_brookesia::apps
