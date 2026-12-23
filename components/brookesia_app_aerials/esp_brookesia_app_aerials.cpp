#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <new>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <string>
#include <strings.h>
#include <sys/stat.h>
#include <sys/time.h>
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
#include "freertos/idf_additions.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_brookesia.hpp"
#ifdef ESP_UTILS_LOG_TAG
#   undef ESP_UTILS_LOG_TAG
#endif
#define ESP_UTILS_LOG_TAG "BS:Aerials"
#include "esp_lib_utils.h"
#include "aerials_analog.hpp"
#include "aerials_analog_glyphs.hpp"
#include "aerials_analog_slots.hpp"
#include "aerials_caption.hpp"
#include "aerials_clock.hpp"
#include "aerials_compare.hpp"
#include "aerials_index.hpp"
#include "aerials_input.hpp"
#include "aerials_keys.hpp"
#include "screen_idle.hpp"
#include "aerials_layout.hpp"
#include "aerials_seconds.hpp"
#include "aerials_shuffle.hpp"
#include "aerials_text.hpp"
#include "aerials_text_fonts.hpp"
#include "fav_pill.hpp"
#include "heart_icon.hpp"
#include "pin_icon.hpp"
#include "psram_alloc.hpp"
#include "orientation.hpp"
#include "settings_store.hpp"
#include "stack_watch.hpp"
#include "video_overlay.hpp"
#include "video_player.hpp"
#include "video_favorites.hpp"
#include "video_pin.hpp"
#include "esp_brookesia_app_aerials.hpp"

// The registry name (main.cpp's LAUNCHER_APPS) and the name the launcher shows under the icon.
#define APP_NAME "Aerials"
#define APP_LABEL "Aerials Clock"

using namespace std;
using namespace esp_brookesia::apps::aerials;
using esp_brookesia::apps::video::Overlay;

LV_IMG_DECLARE(esp_brookesia_app_icon_launcher_aerials_112_112);

namespace esp_brookesia::apps {

namespace {

constexpr const char *VIDEOS_DIR = BSP_SD_MOUNT_POINT "/videos";
constexpr const char *INDEX_PATH = BSP_SD_MOUNT_POINT "/videos/aerials.tsv";
// Compare mode: while this folder holds .mjpeg files, Aerials plays only those (see aerials_compare.hpp).
constexpr const char *COMPARE_DIR = BSP_SD_MOUNT_POINT "/compare";
constexpr const char *COMPARE_INDEX_PATH = BSP_SD_MOUNT_POINT "/compare/compare.tsv";
constexpr const char *NVS_NAMESPACE = "aerials";
constexpr const char *NVS_KEY_CAPTION = "caption";  // old: Time and title
constexpr const char *NVS_KEY_CENTER = "center";    // old: Center clock
constexpr const char *NVS_KEY_SHOW_CLOCK = "show_clock";
constexpr const char *NVS_KEY_SHOW_TITLE = "show_title";
constexpr const char *NVS_KEY_ANALOG = "analog";  // 1 in the analog clock mode (clock on, title off)
constexpr const char *NVS_KEY_PIN = "pin";        // the file name of the video last shown
constexpr const char *NVS_KEY_PINNED = "pinned";  // 1 when the app is pinned
static_assert(PIN_NAME_MAX <= SETTINGS_STR_MAX, "a pin's name must fit a string setting");
constexpr size_t INDEX_MAX_BYTES = 64 * 1024;
constexpr int SCREEN = 480;
constexpr int MARGIN = TEXT_MARGIN;  // keeps text clear of the round corners (aerials_text.hpp)
constexpr uint32_t FADE_MS = 600;
constexpr uint32_t FADE_STEP_MS = 40;
constexpr int SWIPE_MIN = 70;
constexpr int EDGE = 40;
constexpr int MAX_OPEN_FAILURES = 5;
// The board's three keys and what each does in Aerials. The physical order is not known yet: every press
// logs its GPIO (tag "Buttons"), so once Sandy presses them left to right this table is a one line change.
// GPIO0 (BOOT) and GPIO18 have 10K pull ups and read 0 when pressed. GPIO16 is the power key through a
// BSS138 (SYS_OUT); its resting level is logged. Long pressing the power key still powers off through the
// AXP2101, which this code does not touch.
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

constexpr time_t CLOCK_VALID_AFTER = 1700000000;  // 2023-11: anything earlier means SNTP has not set it

// Overlay slots in the player, drawn in this order. The middle picture is the center clock, or in the analog
// mode the analog clock's hands, over its marks.
enum : int {
    IMG_CLOCK = 0,
    IMG_CAPTION,
    IMG_MARKS,  // the analog clock's marks, divisions and numbers: one group of small pictures round the edge
    IMG_CENTER_CLOCK,
    IMG_SECONDS,  // the analog clock's seconds hand: one group of bands over the hands, redrawn every second
    IMG_COMPARE_BADGE,
    IMG_PIN,
    IMG_HEART,  // the favorites heart, bottom right, shown with the pin
    IMG_PILL,   // the favorites mode's pill
    IMG_COUNT,
};
static_assert(IMG_COUNT <= Overlay::MAX_IMAGES, "the overlay has a slot for each picture");

// Screen layout: the picture boxes are in aerials_layout.hpp.
static_assert(LAYOUT_SCREEN == SCREEN, "one screen size");
static_assert(CENTER_H == CENTER_BAND_H && CENTER_Y == CENTER_BAND_Y, "the center clock box is the text band");

// The snapshot buffer holds any overlay picture of up to this many bytes in ARGB8888 (384000): the center
// clock (480x200) is the largest, the caption (480x112, 215040 bytes) next.
constexpr int SNAPSHOT_SCRATCH_W = CENTER_W;
constexpr int SNAPSHOT_SCRATCH_H = CENTER_H;

// The compare badge's border: white at about 26 %.
constexpr lv_opa_t OPA_BADGE_BORDER = 66;

// The video list lives in PSRAM: every string sits in one text buffer, and a video keeps offsets into it.
using Text = vector<char, PsramAllocator<char>>;

struct Video {
    uint32_t path;
    uint32_t name;
    uint32_t title;
    uint32_t place;
};

struct State {
    vector<Video, PsramAllocator<Video>> videos;
    Text text;
    ShuffleOrder order;
    StepOrder steps;  // compare mode
    bool compare = false;
    bool order_compare = false;  // the mode the order was last reset for
    Overlay *overlay = nullptr;
    lv_obj_t *screen = nullptr;
    lv_obj_t *message = nullptr;
    lv_obj_t *ov_screen = nullptr;
    lv_timer_t *tick = nullptr;
    lv_timer_t *fade = nullptr;
    lv_timer_t *keys_timer = nullptr;
    KeyDebounce keys[KEY_COUNT];
    bool key_seen[KEY_COUNT] = {};  // each key as screen_idle passes it on (up while the control panel shows)
    bool keys_started = false;
    bool playing = false;
    bool show_clock = true;
    bool show_title = true;
    bool analog = false;          // the analog clock mode (with the clock on and the title off)
    bool middle_analog = false;   // what the middle picture holds: the analog clock or the center clock
    bool analog_log = false;      // log the next analog draw's time (the app opened or the mode key showed it)
    bool clock_valid = false;
    int clock_minute = -1;
    int clock_second = -1;
    int64_t tick_last_us = 0;
    std::atomic<uint32_t> tick_gap_max_us{0};
    int clock_day = -1;
    int current = -1;
    int fade_level = 32;
    int open_failures = 0;
    lv_point_t press = {};
    bool pressed = false;
    TapFilter taps;
    SkipGate skips;
    int pending_caption = -1;
    bool caption_corner = false;  // the clock placement the caption was last laid out for
    bool start_pending = false;
    // The pin: which video is pinned, when a tap shows the icon, and what the icon's picture holds.
    VideoPin pin;
    PinReveal reveal;
    uint8_t *pin_block = nullptr;  // the icon is drawn here, then copied into the overlay
    int pin_drawn = -1;            // 1 filled, 0 outline, -1 not drawn
    bool pin_visible = false;
    // Video favorites (video_favorites.hpp): the list on the card, the mode, the heart's touch, First and Last
    // together, and what the heart and pill pictures hold. They are drawn in the snapshot buffer and
    // copied into their slots, so they keep no block of their own besides the slots'.
    Favorites fav;
    bool fav_only = false;
    HeartPress heart_press;
    KeyChord chord;
    bool chord_out[2] = {false, false};  // First's and Last's levels after the chord filter, last poll
    int heart_drawn = -1;                // 1 filled, 0 outline, -1 not drawn
    bool heart_bottom = false;           // where the heart's picture was drawn: bottom right, else top right
    bool heart_visible = false;
    int pill_drawn = -1;                 // the PillText the pill's slot holds, -1 none
    int64_t pill_until = 0;              // 0: the pill is hidden
};

State s;

bool has_video_ext(const char *name)
{
    const char *dot = strrchr(name, '.');
    return (dot != nullptr) && ((strcasecmp(dot, ".mjpeg") == 0) || (strcasecmp(dot, ".mjpg") == 0));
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

// Reads aerials.tsv (or compare.tsv) into PSRAM.
Text read_index(const char *index_path)
{
    Text text;
    FILE *f = fopen(index_path, "rb");
    if (f == nullptr) {
        return text;
    }
    char buf[512];
    size_t n = 0;
    while (((n = fread(buf, 1, sizeof(buf), f)) > 0) && (text.size() < INDEX_MAX_BYTES)) {
        text.insert(text.end(), buf, buf + n);
    }
    fclose(f);
    return text;
}

// Lists the videos of one folder into s.videos, sorted by name. False when the folder is missing.
bool list_folder(const char *folder, bool compare)
{
    s.videos.clear();
    s.text.clear();
    DIR *dir = opendir(folder);
    if (dir == nullptr) {
        return false;
    }
    s.text.reserve(64 * 1024);
    struct dirent *de = nullptr;
    while ((de = readdir(dir)) != nullptr) {
        if (compare ? !is_compare_file(de->d_name) : ((de->d_name[0] == '.') || !has_video_ext(de->d_name))) {
            continue;
        }
        Video v = {};
        v.path = (uint32_t)s.text.size();
        s.text.insert(s.text.end(), folder, folder + strlen(folder));
        s.text.push_back('/');
        v.name = add_text(de->d_name);
        v.title = UINT32_MAX;
        v.place = UINT32_MAX;
        s.videos.push_back(v);
    }
    closedir(dir);
    if (compare) {
        sort(s.videos.begin(), s.videos.end(), [](const Video & a, const Video & b) {
            return compare_name_less(str(a.name), str(b.name));
        });
    } else {
        sort(s.videos.begin(), s.videos.end(), [](const Video & a, const Video & b) {
            return strcasecmp(str(a.name), str(b.name)) < 0;
        });
    }
    return true;
}

const char *scan_videos(void)
{
    s.videos.clear();
    s.text.clear();
    s.compare = false;
    uint64_t total = 0;
    uint64_t free_bytes = 0;
    if (esp_vfs_fat_info(BSP_SD_MOUNT_POINT, &total, &free_bytes) != ESP_OK) {
        return "No SD card";
    }
    const char *index_path = INDEX_PATH;
    if (list_folder(COMPARE_DIR, true) && !s.videos.empty()) {
        s.compare = true;
        index_path = COMPARE_INDEX_PATH;
        ESP_UTILS_LOGI("Compare mode: %d files in %s, in name order, each looping", (int)s.videos.size(),
                       COMPARE_DIR);
    } else if (!list_folder(VIDEOS_DIR, false)) {
        return "No /sdcard/videos folder";
    }
    if (s.videos.empty()) {
        return "No .mjpeg files in /sdcard/videos";
    }

    // Index lines by exact file name, through a list of video numbers sorted with strcmp.
    vector<uint16_t, PsramAllocator<uint16_t>> by_name(s.videos.size());
    for (size_t i = 0; i < by_name.size(); i++) {
        by_name[i] = (uint16_t)i;
    }
    sort(by_name.begin(), by_name.end(), [](uint16_t a, uint16_t b) {
        return strcmp(str(s.videos[a].name), str(s.videos[b].name)) < 0;
    });
    Text index = read_index(index_path);
    for_each_index_line(string_view(index.data(), index.size()), [&](string_view name, string_view title,
    string_view place) {
        if (title.empty()) {
            return;
        }
        auto it = lower_bound(by_name.begin(), by_name.end(), name, [](uint16_t i, string_view n) {
            return string_view(str(s.videos[i].name)) < n;
        });
        if ((it == by_name.end()) || (string_view(str(s.videos[*it].name)) != name)) {
            return;
        }
        Video &v = s.videos[*it];
        v.title = add_text(title);
        v.place = add_text(place);
    });
    int named = 0;
    for (auto &v : s.videos) {
        if (v.title != UINT32_MAX) {
            named++;
            continue;
        }
        v.title = add_text(title_from_name(str(v.name)));
        v.place = add_text("");
    }
    ESP_UTILS_LOGI("%d videos, %d with a title from %s (%u bytes), list %u bytes in PSRAM",
                   (int)s.videos.size(), named, index_path, (unsigned)index.size(), (unsigned)s.text.capacity());
    return nullptr;
}

// Show clock and Show title. On the first boot after the update (neither new key saved yet) the old
// Time and title and Center clock values are mapped: Time and title on is clock and title, else Center
// clock on is clock only, else both off.
void load_display_settings(bool &show_clock, bool &show_title, bool &analog)
{
    uint8_t c = settings_get_u8(NVS_NAMESPACE, NVS_KEY_SHOW_CLOCK, 255);
    uint8_t t = settings_get_u8(NVS_NAMESPACE, NVS_KEY_SHOW_TITLE, 255);
    analog = false;
    if ((c != 255) && (t != 255)) {
        show_clock = (c != 0);
        show_title = (t != 0);
        analog = analog_mode(show_clock, show_title, settings_get_u8(NVS_NAMESPACE, NVS_KEY_ANALOG, 0) != 0);
        return;
    }
    bool old_caption = settings_get_u8(NVS_NAMESPACE, NVS_KEY_CAPTION, 1) != 0;
    bool old_center = settings_get_u8(NVS_NAMESPACE, NVS_KEY_CENTER, 0) != 0;
    show_clock = old_caption || old_center;
    show_title = old_caption;
    settings_save_u8_later(NVS_NAMESPACE, NVS_KEY_SHOW_CLOCK, show_clock ? 1 : 0);
    settings_save_u8_later(NVS_NAMESPACE, NVS_KEY_SHOW_TITLE, show_title ? 1 : 0);
}

void save_display_settings(void)
{
    settings_save_u8_later(NVS_NAMESPACE, NVS_KEY_SHOW_CLOCK, s.show_clock ? 1 : 0);
    settings_save_u8_later(NVS_NAMESPACE, NVS_KEY_SHOW_TITLE, s.show_title ? 1 : 0);
    settings_save_u8_later(NVS_NAMESPACE, NVS_KEY_ANALOG, s.analog ? 1 : 0);
}

/* ---------- overlay pictures, drawn with LVGL on a screen that is never shown ---------- */

lv_obj_t *box(lv_obj_t *parent, int x, int y, int w, int h)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    return o;
}

lv_obj_t *text(lv_obj_t *parent, const lv_font_t *font, uint32_t color, lv_opa_t opa, const char *str)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    lv_obj_set_style_text_opa(l, opa, 0);
    lv_label_set_text(l, str);
    return l;
}

// A label with its soft dark copy (aerials_text.hpp), so light text stays readable on bright sky.
lv_obj_t *shadowed(lv_obj_t *parent, const lv_font_t *font, lv_opa_t opa, const char *str, lv_align_t align, int x,
                   int y)
{
    lv_obj_t *shadow = text(parent, font, SHADOW_COLOR, OPA_SHADOW, str);
    lv_obj_align(shadow, align, x + SHADOW_DX, y + SHADOW_DY);
    lv_obj_t *l = text(parent, font, TEXT_COLOR, opa, str);
    lv_obj_align(l, align, x, y);
    return l;
}

// A role's label (aerials_text.hpp) with its shadow, its top left corner at a screen spot, in a box whose
// top left corner is at (box_x, box_y) on the screen.
lv_obj_t *shadowed_at(lv_obj_t *box_obj, int box_x, int box_y, TextRole role, const char *str, Spot at)
{
    return shadowed(box_obj, text_font(role), text_style(role).opa, str, LV_ALIGN_TOP_LEFT, at.x - box_x,
                    at.y - box_y);
}

int text_width(TextRole role, const char *str)
{
    lv_point_t size;
    lv_text_get_size(&size, str, text_font(role), 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return size.x;
}

// One ARGB8888 buffer every overlay picture is drawn into, made by the first picture (before the video
// starts) and kept until Aerials closes. A new buffer per picture needed 352000 bytes or more in one
// block for the center clock every minute while a video played, and with PSRAM split up that often
// failed and the clock went missing.
lv_draw_buf_t *s_scratch = nullptr;

lv_draw_buf_t *snapshot_scratch(void)
{
    if (s_scratch == nullptr) {
        s_scratch = lv_draw_buf_create(SNAPSHOT_SCRATCH_W, SNAPSHOT_SCRATCH_H, LV_COLOR_FORMAT_ARGB8888, 0);
        if (s_scratch == nullptr) {
            ESP_UTILS_LOGW("No PSRAM for the %dx%d snapshot buffer, pictures get a buffer each", SNAPSHOT_SCRATCH_W,
                           SNAPSHOT_SCRATCH_H);
        }
    }
    return s_scratch;
}

void release_snapshot_scratch(void)
{
    if (s_scratch != nullptr) {
        lv_draw_buf_destroy(s_scratch);
        s_scratch = nullptr;
    }
}

bool snapshot_into(lv_obj_t *obj, int id)
{
    if (s.overlay == nullptr) {
        return false;
    }
    lv_obj_update_layout(obj);
    lv_area_t a;
    lv_obj_get_coords(obj, &a);
    lv_draw_buf_t *scratch = snapshot_scratch();
    lv_draw_buf_t *buf = nullptr;
    if ((scratch != nullptr) && (lv_snapshot_take_to_draw_buf(obj, LV_COLOR_FORMAT_ARGB8888, scratch) == LV_RESULT_OK)) {
        buf = scratch;
    } else {
        // Larger than the scratch buffer, or it could not be made: a buffer of its own, as before.
        buf = lv_snapshot_take(obj, LV_COLOR_FORMAT_ARGB8888);
    }
    if (buf == nullptr) {
        ESP_UTILS_LOGW("Snapshot %d failed (PSRAM?)", id);
        return false;
    }
    int w = buf->header.w;
    int h = buf->header.h;
    int x = a.x1 - (w - lv_area_get_width(&a)) / 2;
    int y = a.y1 - (h - lv_area_get_height(&a)) / 2;
    bool ok = s.overlay->set_image(id, (const uint8_t *)buf->data, buf->header.stride, x, y, w, h);
    if (buf != scratch) {
        lv_draw_buf_destroy(buf);
    }
    return ok;
}

void clean_ov_screen(void)
{
    lv_obj_clean(s.ov_screen);
}

void render_clock(const struct tm &t)
{
    static const char *DAYS[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    static const char *MONTHS[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    ClockText ct = clock_text(t.tm_hour, t.tm_min);
    char date[24];
    snprintf(date, sizeof(date), "%s, %s %d", DAYS[t.tm_wday % 7], MONTHS[t.tm_mon % 12], t.tm_mday);

    // The places, fonts and opacities are aerials_text.hpp's, shared with Album Clock.
    CornerClock c = corner_clock(text_metrics(TextRole::CORNER_TIME), text_metrics(TextRole::CORNER_AMPM),
                                 text_width(TextRole::CORNER_TIME, ct.hm), text_width(TextRole::CORNER_AMPM, ct.ampm),
                                 text_width(TextRole::CORNER_DATE, date));
    clean_ov_screen();
    int bx = SCREEN - CLOCK_W;
    lv_obj_t *b = box(s.ov_screen, bx, 0, CLOCK_W, CLOCK_H);
    shadowed_at(b, bx, 0, TextRole::CORNER_AMPM, ct.ampm, c.ampm);
    shadowed_at(b, bx, 0, TextRole::CORNER_TIME, ct.hm, c.time);
    shadowed_at(b, bx, 0, TextRole::CORNER_DATE, date, c.date);
    snapshot_into(b, IMG_CLOCK);
    clean_ov_screen();
}

// The center clock: large thin digits with AM/PM in the date's font and opacity after them, baselines
// aligned, and the full date under them, text shadow only.
void render_center_clock(const struct tm &t)
{
    static const char *DAYS[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
    static const char *MONTHS[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    ClockText ct = clock_text(t.tm_hour, t.tm_min);
    char date[40];
    snprintf(date, sizeof(date), "%s, %s %d", DAYS[t.tm_wday % 7], MONTHS[t.tm_mon % 12], t.tm_mday);
    // The places, fonts and opacities are aerials_text.hpp's, shared with Album Clock.
    CenterClock c = center_clock(text_metrics(TextRole::CENTER_TIME), text_metrics(TextRole::CENTER_AMPM),
                                 text_width(TextRole::CENTER_TIME, ct.hm), text_width(TextRole::CENTER_AMPM, ct.ampm),
                                 text_width(TextRole::CENTER_DATE, date));
    clean_ov_screen();
    lv_obj_t *b = box(s.ov_screen, CENTER_X, CENTER_Y, CENTER_W, CENTER_H);
    shadowed_at(b, CENTER_X, CENTER_Y, TextRole::CENTER_TIME, ct.hm, c.time);
    shadowed_at(b, CENTER_X, CENTER_Y, TextRole::CENTER_AMPM, ct.ampm, c.ampm);
    shadowed_at(b, CENTER_X, CENTER_Y, TextRole::CENTER_DATE, date, c.date);
    snapshot_into(b, IMG_CENTER_CLOCK);
    clean_ov_screen();
}

// The analog clock (aerials_analog.hpp, shared with Album Clock), drawn without LVGL in the snapshot buffer and
// copied into the overlay: the marks as one group of small pictures (with the AnalogMarks and the group's
// headers before them in the buffer), then the hour and minute hands and hub into the middle picture, then the
// seconds hand as one group of bands over them. The marks and the seconds use parts of the middle clock's block
// past the hands, sized for the largest minute's (or second's) pictures (reserve_analog, analog_middle_layout),
// so the mode takes no PSRAM of its own and a new minute or second never allocates. A new second redraws only
// the seconds (about 15 KB).
constexpr size_t analog_align8(size_t n)
{
    return (n + 7) & ~(size_t)7;
}

size_t analog_marks_slot_bytes(void)
{
    return analog_marks_reserve_bytes(sizeof(video::OverlayImage));
}

size_t analog_seconds_slot_bytes(void)
{
    static size_t s_bytes = 0;
    if (s_bytes == 0) {
        s_bytes = analog_seconds_max_bytes(sizeof(video::OverlayImage), [](const AnalogBox & b) {
            return video::overlay_block_bytes(b.w, b.h);
        });
    }
    return s_bytes;
}

AnalogMiddleLayout middle_layout(void)
{
    return analog_middle_layout(analog_marks_slot_bytes(), analog_seconds_slot_bytes());
}

// The marks and the seconds hand get their part of the middle clock's block, past the hands (the center clock,
// drawn there in the other mode, takes the parts back). Only when that block is missing do they get blocks of
// their own, as before.
void reserve_analog(void)
{
    AnalogMiddleLayout l = middle_layout();
    size_t marks = analog_marks_slot_bytes();
    size_t seconds = analog_seconds_slot_bytes();
    if (s.overlay->share(IMG_CENTER_CLOCK, l.marks_at, IMG_MARKS, marks) &&
            s.overlay->share(IMG_CENTER_CLOCK, l.seconds_at, IMG_SECONDS, seconds)) {
        return;
    }
    ESP_UTILS_LOGW("The middle clock's block has no room for the analog marks and seconds: they get their own");
    if ((marks == 0) || !s.overlay->reserve(IMG_MARKS, marks)) {
        ESP_UTILS_LOGW("Could not reserve %u bytes for the analog clock's marks", (unsigned)marks);
    }
    if (!s.overlay->reserve(IMG_SECONDS, seconds)) {
        ESP_UTILS_LOGW("Could not reserve %u bytes for the analog clock's seconds hand", (unsigned)seconds);
    }
}

bool draw_analog_marks(lv_draw_buf_t *scratch, const AnalogFace &f)
{
    uint8_t *at = scratch->data;
    AnalogMarks *m = (AnalogMarks *)at;
    at += analog_align8(sizeof(AnalogMarks));
    analog_marks(f, analog_glyph, m);
    video::OverlayImage *src = (video::OverlayImage *)at;
    for (int p = 0; p < m->count; p++) {
        const AnalogBox &b = m->pic[p].box;
        src[p] = video::OverlayImage();
        src[p].x = b.x;
        src[p].y = b.y;
        src[p].w = b.w;
        src[p].h = b.h;
    }
    size_t need = analog_align8(sizeof(AnalogMarks)) + video::overlay_group_bytes(src, m->count);
    if (need > scratch->data_size) {
        ESP_UTILS_LOGW("The analog marks (%u bytes) are larger than the snapshot buffer", (unsigned)need);
        return false;
    }
    video::overlay_group_layout(at, src, m->count);
    for (int p = 0; p < m->count; p++) {
        const AnalogBox &b = m->pic[p].box;
        analog_mark_coverage(f, *m, m->pic[p], src[p].alpha, analog_glyph);
        analog_finish_planes(b.w, b.h, src[p].color, src[p].alpha, video::OVERLAY_ALPHA_MAX);
        analog_spans(src[p].alpha, b.w, b.h, src[p].span);
    }
    return s.overlay->copy_group(IMG_MARKS, src, m->count);
}

bool draw_analog_hands(lv_draw_buf_t *scratch, const AnalogFace &f)
{
    AnalogBox b = analog_shape_box(f);
    if (video::overlay_block_bytes(b.w, b.h) > scratch->data_size) {
        ESP_UTILS_LOGW("The analog hands (%dx%d) are larger than the snapshot buffer", b.w, b.h);
        return false;
    }
    video::OverlayImage img = video::overlay_layout(scratch->data, b.x, b.y, b.w, b.h);
    analog_shape_coverage(f, b, img.alpha);
    analog_finish_planes(b.w, b.h, img.color, img.alpha, video::OVERLAY_ALPHA_MAX);
    analog_spans(img.alpha, b.w, b.h, img.span);
    return s.overlay->copy_image(IMG_CENTER_CLOCK, img);
}

// The seconds hand's bands over the hands (AnalogSeconds and the group's headers first in the buffer).
bool draw_analog_seconds(uint8_t *buf, size_t buf_bytes, Overlay *overlay, const AnalogFace &f)
{
    uint8_t *at = buf;
    AnalogSeconds *sec = (AnalogSeconds *)at;
    at += analog_align8(sizeof(AnalogSeconds));
    analog_seconds_bands(f, sec);
    if (sec->count == 0) {
        return false;
    }
    video::OverlayImage *src = (video::OverlayImage *)at;
    for (int i = 0; i < sec->count; i++) {
        const AnalogBox &b = sec->band[i];
        src[i] = video::OverlayImage();
        src[i].x = b.x;
        src[i].y = b.y;
        src[i].w = b.w;
        src[i].h = b.h;
    }
    size_t need = analog_align8(sizeof(AnalogSeconds)) + video::overlay_group_bytes(src, sec->count);
    if (need > buf_bytes) {
        ESP_UTILS_LOGW("The seconds hand (%u bytes) is larger than its buffer", (unsigned)need);
        return false;
    }
    video::overlay_group_layout(at, src, sec->count);
    for (int i = 0; i < sec->count; i++) {
        const AnalogBox &b = sec->band[i];
        analog_seconds_planes(f, b, src[i].color, src[i].alpha, video::OVERLAY_ALPHA_MAX);
        analog_spans(src[i].alpha, b.w, b.h, src[i].span);
    }
    return overlay->copy_group(IMG_SECONDS, src, sec->count);
}

constexpr UBaseType_t SECONDS_PRIORITY = 4;
constexpr uint32_t SECONDS_STACK = 4096;
constexpr uint32_t TICK_GAP_LOG_US = 300 * 1000;
constexpr uint32_t SECONDS_LATE_LOG_US = 250 * 1000;  // a second copied this far into itself or later is logged

struct SecondsTask {
    SemaphoreHandle_t lock = nullptr;
    TaskHandle_t task = nullptr;
    uint8_t *buf = nullptr;
    size_t buf_bytes = 0;
    Overlay *overlay = nullptr;
    bool on = false;
    bool visible = false;
    bool restarted = false;
    int hour = 0;
    int minute = 0;
    SecondsSchedule schedule;
    uint32_t late_max_us = 0;
    int64_t last_second = INT64_MIN;  // the last second drawn, for the skipped seconds' log line
    bool failed = false;  // the task could not start since Aerials opened: the LVGL task draws the hand
};

SecondsTask s_sec;

int64_t wall_us(void)
{
    struct timeval tv = {};
    gettimeofday(&tv, nullptr);
    return (int64_t)tv.tv_sec * SECOND_US + tv.tv_usec;
}

void seconds_draw_locked(const SecondsStep &st, bool restarted, int64_t wake)
{
    time_t sec = (time_t)st.second;
    struct tm t = {};
    localtime_r(&sec, &t);
    int64_t t0 = esp_timer_get_time();
    bool ok = draw_analog_seconds(s_sec.buf, s_sec.buf_bytes, s_sec.overlay, analog_face(s_sec.hour, s_sec.minute, t.tm_sec));
    int64_t t1 = esp_timer_get_time();
    // A line only for a second that went wrong: drawn late, skipped or not drawn.
    uint32_t late = (uint32_t)std::max<int64_t>(0, wall_us() - st.second * SECOND_US);
    int64_t skipped = (restarted || (s_sec.last_second == INT64_MIN)) ? 0 : (st.second - s_sec.last_second - 1);
    s_sec.last_second = st.second;
    if (!ok || (skipped != 0) || (!restarted && (late >= SECONDS_LATE_LOG_US))) {
        ESP_UTILS_LOGW("Seconds hand at :%02d %s: woke %d ms into the second, drawn in %d ms, copied %u ms into it, "
                       "%lld second(s) skipped, PSRAM free %u (largest block %u)", t.tm_sec, ok ? "late" : "not drawn",
                       (int)((wake - st.second * SECOND_US) / 1000), (int)((t1 - t0) / 1000), (unsigned)(late / 1000),
                       (long long)skipped, (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                       (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
    }
    if (!ok) {
        return;
    }
    if (!s_sec.visible) {
        s_sec.overlay->set_visible(IMG_SECONDS, true);
        s_sec.visible = true;
    }
    if (!restarted) {
        s_sec.late_max_us = std::max(s_sec.late_max_us, late);
    }
    if (t.tm_sec == 30) {
        video::Overlay::LockStats ls = s_sec.overlay->take_lock_stats();
        uint32_t gap = s.tick_gap_max_us.exchange(0);
        ESP_UTILS_LOGI("Analog seconds drawn in %d us on core %d, shown at most %u ms into their second in the last "
                       "minute, copy held the overlay %u us, a frame waited at most %u us, the LVGL tick's longest "
                       "gap %u ms", (int)(t1 - t0), (int)xPortGetCoreID(), (unsigned)(s_sec.late_max_us / 1000),
                       (unsigned)ls.copy_hold_us, (unsigned)ls.compose_wait_max_us, (unsigned)(gap / 1000));
        s_sec.late_max_us = 0;
    }
}

void seconds_task(void *arg)
{
    (void)arg;
    TickType_t wait = portMAX_DELAY;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, wait);
        wait = portMAX_DELAY;
        xSemaphoreTake(s_sec.lock, portMAX_DELAY);
        if (s_sec.on && (s_sec.overlay != nullptr)) {
            bool restarted = s_sec.restarted;
            s_sec.restarted = false;
            int64_t wake = wall_us();
            SecondsStep st = s_sec.schedule.step(wake);
            if (st.draw) {
                seconds_draw_locked(st, restarted, wake);
            }
            int64_t left_us = st.wake_us - wall_us();
            int64_t tick_us = (int64_t)portTICK_PERIOD_MS * 1000;
            wait = (TickType_t)std::max<int64_t>(1, (left_us + tick_us - 1) / tick_us);
        }
        xSemaphoreGive(s_sec.lock);
    }
}

bool seconds_ready(void)
{
    if (s_sec.task != nullptr) {
        return true;
    }
    if (s_sec.failed) {
        return false;
    }
    if (s_sec.lock == nullptr) {
        s_sec.lock = xSemaphoreCreateMutex();
    }
    if ((s_sec.buf == nullptr) && (s_sec.lock != nullptr)) {
        s_sec.buf_bytes = analog_align8(sizeof(AnalogSeconds)) + analog_seconds_slot_bytes();
        s_sec.buf = (uint8_t *)heap_caps_malloc(s_sec.buf_bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    if ((s_sec.lock == nullptr) || (s_sec.buf == nullptr) ||
            (xTaskCreatePinnedToCoreWithCaps(seconds_task, "aerials_sec", SECONDS_STACK, nullptr, SECONDS_PRIORITY,
                                             &s_sec.task, tskNO_AFFINITY, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS)) {
        s_sec.task = nullptr;
        s_sec.failed = true;
        ESP_UTILS_LOGW("Could not start the seconds hand's task: it is drawn on the LVGL task (lock %d, buf %d, "
                       "PSRAM free %u, largest %u)", (int)(s_sec.lock != nullptr), (int)(s_sec.buf != nullptr),
                       (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                       (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
        return false;
    }
    return true;
}

void seconds_show(int hour, int minute)
{
    xSemaphoreTake(s_sec.lock, portMAX_DELAY);
    if (s_sec.overlay != s.overlay) {
        s_sec.overlay = s.overlay;
        s_sec.visible = false;
    }
    s_sec.hour = hour;
    s_sec.minute = minute;
    s_sec.on = true;
    s_sec.restarted = true;
    s_sec.schedule.restart();
    xSemaphoreGive(s_sec.lock);
    xTaskNotifyGive(s_sec.task);
}

void seconds_hide(bool detach)
{
    if (s_sec.lock == nullptr) {
        return;
    }
    xSemaphoreTake(s_sec.lock, portMAX_DELAY);
    s_sec.on = false;
    if (s_sec.visible && (s_sec.overlay != nullptr)) {
        s_sec.overlay->set_visible(IMG_SECONDS, false);
    }
    s_sec.visible = false;
    if (detach) {
        s_sec.overlay = nullptr;
    }
    xSemaphoreGive(s_sec.lock);
}

void render_analog(const struct tm &t)
{
    int64_t t0 = esp_timer_get_time();
    lv_draw_buf_t *scratch = snapshot_scratch();
    if ((scratch == nullptr) || (s.overlay == nullptr)) {
        ESP_UTILS_LOGW("No snapshot buffer for the analog clock");
        return;
    }
    reserve_analog();
    AnalogFace f = analog_face(t.tm_hour, t.tm_min, t.tm_sec);
    bool ok = draw_analog_marks(scratch, f);
    ok = draw_analog_hands(scratch, f) && ok;
    if (seconds_ready()) {
        seconds_show(t.tm_hour, t.tm_min);
    } else {
        ok = draw_analog_seconds(scratch->data, scratch->data_size, s.overlay, f) && ok;
    }
    if (!ok) {
        ESP_UTILS_LOGW("The analog clock's pictures did not all fit (PSRAM?)");
    }
    if (s.analog_log) {
        s.analog_log = false;
        ESP_UTILS_LOGI("Analog clock %d:%02d drawn in %d ms", t.tm_hour, t.tm_min,
                       (int)((esp_timer_get_time() - t0) / 1000));
    } else {
        ESP_UTILS_LOGD("Analog clock %d:%02d drawn in %d ms", t.tm_hour, t.tm_min,
                       (int)((esp_timer_get_time() - t0) / 1000));
    }
}

// A new second: only the seconds hand. Once a minute (at :30) it logs its cost, how long its copy held the
// overlay's lock and the longest a frame waited for that lock in the last minute.
void render_analog_seconds(const struct tm &t)
{
    lv_draw_buf_t *scratch = snapshot_scratch();
    if ((scratch == nullptr) || (s.overlay == nullptr)) {
        return;
    }
    int64_t t0 = esp_timer_get_time();
    if (!draw_analog_seconds(scratch->data, scratch->data_size, s.overlay, analog_face(t.tm_hour, t.tm_min, t.tm_sec))) {
        ESP_UTILS_LOGW("The analog clock's seconds hand did not fit (PSRAM?)");
    }
    if (t.tm_sec == 30) {
        video::Overlay::LockStats st = s.overlay->take_lock_stats();
        ESP_UTILS_LOGI("Analog seconds drawn in %d us, copy held the overlay %u us, a frame waited at most %u us",
                       (int)(esp_timer_get_time() - t0), (unsigned)st.copy_hold_us, (unsigned)st.compose_wait_max_us);
    }
}

Layout current_layout(void)
{
    // Compare mode always shows the title: it names the encode settings of the file playing.
    return layout_for(s.show_clock, s.show_title || s.compare, s.analog);
}

// The text modes' pictures get their parts of the shared block (the center or analog clock, drawn there in the
// other modes, takes them back). The seconds hand's task stops first: the caption's part covers the seconds'.
void share_text_parts(void)
{
    seconds_hide(false);
    TextLayout l = text_layout();
    if (!s.overlay->share(IMG_CENTER_CLOCK, 0, IMG_CLOCK, l.clock_bytes) ||
            !s.overlay->share(IMG_CENTER_CLOCK, l.caption_at, IMG_CAPTION, l.caption_bytes)) {
        ESP_UTILS_LOGW("The shared block has no room for the corner clock and caption: they get their own");
    }
}

// The middle picture for the mode: the analog clock in the analog mode, else the center clock.
void render_middle(const struct tm &t)
{
    s.middle_analog = s.analog;
    if (s.analog) {
        render_analog(t);
    } else {
        // The center clock fills the parts of the block the marks and the seconds hand use: the hand's task
        // stops first, so it copies nothing while the center clock is drawn.
        seconds_hide(false);
        render_center_clock(t);
    }
}

void render_caption(const Video &v)
{
    // The lines to show (the TV launcher's rule), copied out of the list because labels want C strings.
    // In compare mode the title (the encode settings) and the place (the shot) always show as written.
    share_text_parts();
    CaptionLines lines = s.compare ? CaptionLines{str(v.title), str(v.place)} : caption_lines(str(v.title), str(v.place));
    string title_text(lines.title);
    string place_text(lines.place);
    // Compare mode keeps both lines at full brightness so the variant stays readable.
    lv_opa_t title_opa = s.compare ? (lv_opa_t)LV_OPA_COVER : text_style(TextRole::TITLE).opa;
    lv_opa_t place_opa = s.compare ? (lv_opa_t)LV_OPA_COVER : text_style(TextRole::PLACE).opa;
    const lv_font_t *title_font = text_font(TextRole::TITLE);
    const lv_font_t *place_font = text_font(TextRole::PLACE);
    bool corner = layout_for(s.show_clock, s.show_title).clock == ClockPlacement::CORNER;
    s.caption_corner = corner;
    // Outside compare mode the title and place share one line, 12 px apart with baselines aligned, when
    // both fit, measured in their own fonts for this video.
    bool one_line = false;
    int title_w = 0;
    if (!s.compare && !place_text.empty()) {
        lv_point_t ts;
        lv_point_t ps;
        lv_text_get_size(&ts, title_text.c_str(), title_font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        lv_text_get_size(&ps, place_text.c_str(), place_font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        title_w = ts.x;
        one_line = caption_fits_one_line(ts.x, ps.x, caption_max_width(SCREEN, MARGIN, corner));
    }
    clean_ov_screen();
    lv_obj_t *b = box(s.ov_screen, 0, SCREEN - CAPTION_H, SCREEN, CAPTION_H);
    if (one_line) {
        shadowed(b, title_font, title_opa, title_text.c_str(), LV_ALIGN_BOTTOM_LEFT, MARGIN, -MARGIN);
        // A label's baseline sits base_line above its bottom; move the place so both baselines meet.
        int place_y = -MARGIN - title_font->base_line + place_font->base_line;
        shadowed(b, place_font, place_opa, place_text.c_str(), LV_ALIGN_BOTTOM_LEFT,
                 MARGIN + title_w + CAPTION_ONE_LINE_GAP, place_y);
    } else if (place_text.empty()) {
        // The title alone: title_spot, as Album Clock places the photo's date.
        lv_obj_t *title = shadowed_at(b, 0, SCREEN - CAPTION_H, TextRole::TITLE, title_text.c_str(),
                                      title_spot(text_metrics(TextRole::TITLE)));
        lv_obj_set_width(title, TITLE_MAX_W);
        lv_label_set_long_mode(title, LV_LABEL_LONG_DOT);
    } else {
        int place_h = 26;
        lv_obj_t *title = shadowed(b, title_font, title_opa, title_text.c_str(), LV_ALIGN_BOTTOM_LEFT, MARGIN,
                                   -MARGIN - place_h);
        lv_obj_set_width(title, SCREEN - 2 * MARGIN);
        lv_label_set_long_mode(title, LV_LABEL_LONG_DOT);
        if (!place_text.empty()) {
            shadowed(b, place_font, place_opa, place_text.c_str(), LV_ALIGN_BOTTOM_LEFT, MARGIN, -MARGIN + 2);
        }
    }
    snapshot_into(b, IMG_CAPTION);
    clean_ov_screen();
}

// Compare mode's badge at the top left, so it is clear the card's compare folder is playing.
void render_compare_badge(void)
{
    clean_ov_screen();
    lv_obj_t *b = lv_obj_create(s.ov_screen);
    lv_obj_remove_style_all(b);
    lv_obj_remove_flag(b, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_size(b, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(b, 120, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_style_border_opa(b, OPA_BADGE_BORDER, 0);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_pad_hor(b, 14, 0);
    lv_obj_set_style_pad_ver(b, 6, 0);
    lv_obj_set_pos(b, MARGIN, MARGIN);
    text(b, &aerials_font_20, 0xFFFFFF, LV_OPA_COVER, "Compare");
    snapshot_into(b, IMG_COMPARE_BADGE);
    clean_ov_screen();
}

/* ---------- what shows ---------- */

// The clock and caption have no gradient behind them, only their text shadow.
void update_visibility(void)
{
    if (s.overlay == nullptr) {
        return;
    }
    Layout layout = current_layout();
    // The caption is drawn only while a text mode shows (its part of the shared block holds another picture in
    // the other modes): a text mode with no caption drawn gets one.
    if (layout.title && (s.current >= 0) && (s.pending_caption < 0) && !s.overlay->has_picture(IMG_CAPTION)) {
        s.pending_caption = s.current;
    }
    // A one line caption is narrower beside the corner clock, so a clock change lays the caption out again.
    if (!s.compare && layout.title && (s.current >= 0) && (s.pending_caption < 0) &&
            ((layout.clock == ClockPlacement::CORNER) != s.caption_corner)) {
        s.pending_caption = s.current;
    }
    s.overlay->set_visible(IMG_CLOCK, s.clock_valid && (layout.clock == ClockPlacement::CORNER));
    bool analog = s.clock_valid && (layout.clock == ClockPlacement::ANALOG) && s.middle_analog;
    s.overlay->set_visible(IMG_CENTER_CLOCK, s.clock_valid && (((layout.clock == ClockPlacement::CENTER) &&
                           !s.middle_analog) || analog));
    s.overlay->set_visible(IMG_MARKS, analog);
    if (s_sec.task == nullptr) {
        s.overlay->set_visible(IMG_SECONDS, analog);
    } else if (!analog) {
        seconds_hide(false);
    }
    s.overlay->set_visible(IMG_CAPTION, layout.title);
    s.overlay->set_visible(IMG_COMPARE_BADGE, s.compare);
}

void fade_cb(lv_timer_t *t)
{
    s.fade_level = std::min(32, s.fade_level + (int)(32 * FADE_STEP_MS / FADE_MS) + 1);
    s.overlay->set_fade(IMG_CAPTION, s.fade_level);
    if (s.fade_level >= 32) {
        lv_timer_pause(t);
    }
}

void show_caption_for(int index)
{
    if ((index < 0) || (index >= (int)s.videos.size()) || (s.overlay == nullptr)) {
        return;
    }
    const Video &v = s.videos[index];
    const char *place = str(v.place);
    ESP_UTILS_LOGI("Video: %s (%s%s%s)", str(v.name), str(v.title), (place[0] == '\0') ? "" : ", ", place);
    s.fade_level = 0;
    s.overlay->set_fade(IMG_CAPTION, 0);
    if (s.fade != nullptr) {
        lv_timer_pause(s.fade);
    }
    // Drawn by the next tick, outside the touch event, to keep the LVGL task's stack shallow.
    s.pending_caption = index;
}

void render_pending_caption(void)
{
    int index = s.pending_caption;
    if ((index < 0) || (index >= (int)s.videos.size()) || (s.overlay == nullptr) || !current_layout().title) {
        return;  // with the title hidden it waits for a text mode
    }
    s.pending_caption = -1;
    render_caption(s.videos[index]);
    if (s.fade != nullptr) {
        lv_timer_resume(s.fade);
    }
}

void update_clock(bool force)
{
    time_t now = time(nullptr);
    bool valid = now > CLOCK_VALID_AFTER;
    struct tm t = {};
    localtime_r(&now, &t);
    bool changed = force || (valid != s.clock_valid) || (valid && ((t.tm_min != s.clock_minute) || (t.tm_mday != s.clock_day)));
    if (!changed) {
        // The analog clock's seconds hand ticks once a second; nothing else changes within a minute.
        if (valid && s.analog && s.middle_analog && (s_sec.task == nullptr) && (t.tm_sec != s.clock_second)) {
            s.clock_second = t.tm_sec;
            render_analog_seconds(t);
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
        // Only the clock this mode shows is drawn: the other modes' pictures share its block.
        ClockPlacement place = current_layout().clock;
        if (place == ClockPlacement::CORNER) {
            share_text_parts();
            render_clock(t);
        } else if ((place == ClockPlacement::CENTER) || (place == ClockPlacement::ANALOG)) {
            render_middle(t);
        }
    }
    update_visibility();
}

/* ---------- the pin ---------- */

int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

// The pin works on the videos folder only, not in compare mode (its saved pin stays as it is).
bool pin_available(void)
{
    return s.playing && !s.compare && (s.overlay != nullptr);
}

// Reads the saved pin against the videos on the card; a pin whose file is gone is forgotten.
void load_pin(void)
{
    s.pin = VideoPin();
    if (s.compare) {
        return;
    }
    char saved[PIN_NAME_MAX];
    settings_get_str(NVS_NAMESPACE, NVS_KEY_PIN, saved, sizeof(saved));
    bool pinned = settings_get_u8(NVS_NAMESPACE, NVS_KEY_PINNED, 0) != 0;
    int index = s.pin.load(pinned, saved, (int)s.videos.size(), [](int i) {
        return str(s.videos[i].name);
    });
    if (index >= 0) {
        ESP_UTILS_LOGI("%s, opening on %s", pinned ? "Pinned" : "Not pinned", saved);
    } else if (s.pin.forgot()) {
        ESP_UTILS_LOGI("%s, but %s is not on the card: opening as usual", pinned ? "Pinned" : "Not pinned", saved);
    }
}

/* ---------- favorites ---------- */

// A picture of w x h at (x, y) laid out in the snapshot buffer, to draw in and then copy into a slot; false
// when the buffer is missing or too small.
bool scratch_picture(int x, int y, int w, int h, video::OverlayImage *img)
{
    lv_draw_buf_t *scratch = snapshot_scratch();
    if ((scratch == nullptr) || (video::overlay_block_bytes(w, h) > scratch->data_size)) {
        return false;
    }
    *img = video::overlay_layout(scratch->data, x, y, w, h);
    return true;
}

// The heart's look follows the video playing (filled for a favorite) and its corner follows the clock mode
// (bottom right beside the corner clock, else top right); a change redraws it, as the pin is redrawn. The
// heart shows with the pin.
void update_favorites_icons(bool pin_visible)
{
    if (s.overlay == nullptr) {
        return;
    }
    bool available = pin_available();
    if (available) {
        int filled = s.fav.is_favorite(s.current) ? 1 : 0;
        bool bottom = heart_at_bottom(current_layout());
        video::OverlayImage img;
        if ((filled != s.heart_drawn) || (bottom != s.heart_bottom)) {
            if (scratch_picture(HEART_CX - PIN_PIC / 2, heart_cy(bottom) - PIN_PIC / 2, PIN_PIC, PIN_PIC, &img)) {
                draw_fav_heart_overlay(filled == 1, img.color, img.alpha, img.span, video::OVERLAY_ALPHA_MAX);
                if (s.overlay->copy_image(IMG_HEART, img)) {
                    s.heart_drawn = filled;
                    s.heart_bottom = bottom;
                } else {
                    ESP_UTILS_LOGW("No PSRAM for the heart's overlay picture");
                }
            }
        }
    }
    bool heart = available && pin_visible && (s.heart_drawn >= 0);
    if (heart != s.heart_visible) {
        s.overlay->set_visible(IMG_HEART, heart);
        s.heart_visible = heart;
    }
}

// The mode's pill for FAV_PILL_SHOW_MS. Its picture is drawn again only when the text changes.
void show_pill(PillText which)
{
    if (s.overlay == nullptr) {
        return;
    }
    if (s.pill_drawn != (int)which) {
        video::OverlayImage img;
        if (!scratch_picture((SCREEN - PILL_PIC_W) / 2, PILL_TOP - PILL_MARGIN, PILL_PIC_W, PILL_PIC_H, &img)) {
            ESP_UTILS_LOGW("No snapshot buffer for the pill");
            return;
        }
        draw_fav_pill(which, img.color, img.alpha, img.span, video::OVERLAY_ALPHA_MAX);
        if (!s.overlay->copy_image(IMG_PILL, img)) {
            ESP_UTILS_LOGW("No PSRAM for the pill's overlay picture");
            s.pill_drawn = -1;
            return;
        }
        s.pill_drawn = (int)which;
    }
    s.overlay->set_visible(IMG_PILL, true);
    s.pill_until = now_ms() + FAV_PILL_SHOW_MS;
}

const char *video_name(int index)
{
    return str(s.videos[index].name);
}

// Reads favorites.txt (into the snapshot buffer, free between pictures) and the saved mode; favorites only with
// no favorite on the card goes back to all videos and says so. Compare mode has no favorites.
void load_favorites(void)
{
    s.fav.clear();
    s.fav_only = false;
    if (s.compare) {
        return;
    }
    lv_draw_buf_t *scratch = snapshot_scratch();
    if (scratch != nullptr) {
        s.fav.load(VIDEOS_DIR, (char *)scratch->data, std::min(FAV_FILE_MAX, (size_t)scratch->data_size));
    } else {
        ESP_UTILS_LOGW("No snapshot buffer to read favorites.txt into: no favorites");
    }
    s.fav.match((int)s.videos.size(), [](int i) {
        return video_name(i);
    });
    bool saved = settings_get_u8(FAV_NVS_NAMESPACE, FAV_NVS_KEY_ONLY, 0) != 0;
    bool fell_back = false;
    s.fav_only = fav_mode_at_open(saved, s.fav, &fell_back);
    ESP_UTILS_LOGI("Favorites: %d in the list, %d on the card, %s", s.fav.names(), s.fav.present(),
                   s.fav_only ? "favorites only" : "all videos");
    if (fell_back) {
        ESP_UTILS_LOGI("Favorites only with no favorite on the card: all videos");
        settings_save_u8_later(FAV_NVS_NAMESPACE, FAV_NVS_KEY_ONLY, 0);
        show_pill(PillText::ALL_VIDEOS);
    }
}

void set_fav_only(bool only)
{
    if (only != s.fav_only) {
        s.fav_only = only;
        settings_save_u8_later(FAV_NVS_NAMESPACE, FAV_NVS_KEY_ONLY, only ? 1 : 0);
    }
}

// A long press on the heart, or First and Last together: favorites only or all videos, with its pill.
void switch_fav_mode(void)
{
    if (!pin_available()) {
        return;
    }
    bool only = fav_mode_switch(s.fav_only, s.fav);
    ESP_UTILS_LOGI("Favorites mode: %s (%d favorites on the card)", only ? "favorites only" : "all videos",
                   s.fav.present());
    set_fav_only(only);
    show_pill(only ? PillText::FAVORITES_ONLY : PillText::ALL_VIDEOS);
}

// A tap on the showing heart: marks or unmarks the video playing and saves the list; the heart is then drawn
// filled or outlined, as a tap on the pin redraws the pin. The video keeps playing either way; the last
// favorite unmarked in favorites only goes back to all videos.
void toggle_favorite(void)
{
    if (!pin_available() || (s.current < 0)) {
        return;
    }
    const char *name = video_name(s.current);
    bool now_fav = s.fav.toggle(s.current, name);
    bool saved = s.fav.save(VIDEOS_DIR);
    ESP_UTILS_LOGI("%s %s: %d favorites on the card%s", now_fav ? "Favorite" : "Not a favorite any more:", name,
                   s.fav.present(), saved ? "" : " (favorites.txt could not be written)");
    bool fell_back = false;
    bool only = fav_mode_after_toggle(s.fav_only, s.fav, &fell_back);
    if (fell_back) {
        ESP_UTILS_LOGI("The last favorite was unmarked: all videos");
        set_fav_only(only);
        show_pill(PillText::ALL_VIDEOS);
    }
}

// The pill ends on time.
void fav_tick(void)
{
    if (s.overlay == nullptr) {
        return;
    }
    int64_t now = now_ms();
    if ((s.pill_until != 0) && (now >= s.pill_until)) {
        s.pill_until = 0;
        s.overlay->set_visible(IMG_PILL, false);
    }
}

// Draws the icon again when its look changes (filled on the pinned video, else outlined), and shows or
// hides it: showing it is only a visibility flip of its overlay picture.
void update_pin(void)
{
    bool available = pin_available();
    if (available) {
        int filled = s.pin.pinned() ? 1 : 0;
        if (filled != s.pin_drawn) {
            if (s.pin_block == nullptr) {
                s.pin_block = (uint8_t *)heap_caps_malloc(video::overlay_block_bytes(PIN_PIC, PIN_PIC),
                                                          MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            }
            if (s.pin_block == nullptr) {
                ESP_UTILS_LOGW("No PSRAM for the pin");
                available = false;
            } else {
                video::OverlayImage img = video::overlay_layout(s.pin_block, PIN_CX - PIN_PIC / 2, PIN_CY - PIN_PIC / 2,
                                                                PIN_PIC, PIN_PIC);
                draw_pin_overlay(filled == 1, img.color, img.alpha, img.span, video::OVERLAY_ALPHA_MAX);
                if (s.overlay->copy_image(IMG_PIN, img)) {
                    s.pin_drawn = filled;
                } else {
                    ESP_UTILS_LOGW("No PSRAM for the pin's overlay picture");
                    available = false;
                }
            }
        }
    }
    bool visible = available && s.reveal.shown(now_ms());
    if ((visible != s.pin_visible) && (s.overlay != nullptr)) {
        s.overlay->set_visible(IMG_PIN, visible);
        s.pin_visible = visible;
    }
    update_favorites_icons(visible);
}

// A tap on the showing pin: pins the app (on the video playing) or unpins it.
void tap_pin(void)
{
    if (!pin_available() || (s.current < 0)) {
        return;
    }
    const char *name = str(s.videos[s.current].name);
    switch (s.pin.tap(s.current)) {
    case PinTap::PINNED:
        ESP_UTILS_LOGI("Pinned on %s", name);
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

void play_index(int index)
{
    if ((index < 0) || (index >= (int)s.videos.size())) {
        return;
    }
    s.current = index;
    const char *path = str(s.videos[index].path);
    if (s.playing) {
        video::player_switch(path);
    } else {
        video::ClipInfo clip;
        clip.path = path;
        clip.loop = s.compare;  // compare mode: each file loops until next or previous
        clip.show_fps = false;
        char error[128] = "";
        s.playing = video::player_start(lv_display_get_default(), clip, error, sizeof(error));
        if (!s.playing) {
            ESP_UTILS_LOGE("Could not play %s: %s", path, error);
            if (s.message != nullptr) {
                lv_label_set_text(s.message, error);
                lv_obj_remove_flag(s.message, LV_OBJ_FLAG_HIDDEN);
            }
            return;
        }
        video::player_set_overlay(s.overlay);
    }
    show_caption_for(index);
    if (!s.compare) {
        const char *name = str(s.videos[index].name);
        if (s.pin.shown(index, name)) {
            settings_save_str_later(NVS_NAMESPACE, NVS_KEY_PIN, name);
        }
    }
}

// The play order: shuffled normally, file name order in compare mode.
// Outside compare mode next and previous honor favorites only.
int order_next(void)
{
    return s.compare ? s.steps.next() : fav_next(s.order, s.fav, s.fav_only);
}

int order_prev(void)
{
    return s.compare ? s.steps.prev() : fav_prev(s.order, s.fav, s.fav_only);
}

void play_next(void)
{
    play_index(order_next());
}

// Next and previous from a swipe or a key. One skip at a time: until the video it asked for shows a frame,
// further requests are dropped, so a touch that reaches here more than once still moves one video.
void skip(bool forward)
{
    if (!s.skips.try_skip(video::player_switch_pending(), lv_tick_get())) {
        ESP_UTILS_LOGI("%s dropped: the last skip has not shown a frame yet (%u dropped so far)",
                       forward ? "Next" : "Previous", (unsigned)s.skips.dropped());
        return;
    }
    play_index(forward ? order_next() : order_prev());
}

void start_playback(void);

void tick_cb(lv_timer_t *t)
{
    (void)t;
    int64_t now = esp_timer_get_time();
    if (s.tick_last_us != 0) {
        uint32_t gap = (uint32_t)(now - s.tick_last_us);
        if (gap > s.tick_gap_max_us.load()) {
            s.tick_gap_max_us.store(gap);
        }
        if (gap >= TICK_GAP_LOG_US) {
            ESP_UTILS_LOGI("The LVGL task ran Aerials' tick %u ms after the last one", (unsigned)(gap / 1000));
        }
    }
    s.tick_last_us = now;
    if (s.start_pending) {
        // Started here rather than in run() or resume(): a timer runs at the top of lv_timer_handler, while
        // run() sits under the launcher's click event, and the snapshots below need LVGL task stack.
        s.start_pending = false;
        start_playback();
        s.tick_last_us = 0;
        return;
    }
    update_clock(false);
    render_pending_caption();
    fav_tick();
    update_pin();
    if (!s.playing) {
        return;
    }
    if (video::player_ended()) {
        if (video::player_open_failed()) {
            if (++s.open_failures >= MAX_OPEN_FAILURES) {
                ESP_UTILS_LOGE("%d videos in a row did not open, stopping", s.open_failures);
                video::player_stop();
                video::player_set_overlay(nullptr);
                s.playing = false;
                lv_label_set_text(s.message, "The videos on the SD card could not be opened");
                lv_obj_remove_flag(s.message, LV_OBJ_FLAG_HIDDEN);
                return;
            }
        } else {
            s.open_failures = 0;
        }
        // Pinned, the video that ended plays again; nothing moves on by itself.
        play_index(video_after_end(s.pin, s.current, video::player_open_failed(), []() {
            return order_next();
        }));
    }
}

// The mode key: clock and title, clock only (centered), the analog clock, title only, nothing. No message.
void cycle_display_mode(void)
{
    DisplayMode m = next_display_mode({s.show_clock, s.show_title, s.analog});
    s.show_clock = m.show_clock;
    s.show_title = m.show_title;
    s.analog = m.analog;
    save_display_settings();
    ESP_UTILS_LOGI("Mode key: clock %s, title %s%s", m.show_clock ? "on" : "off", m.show_title ? "on" : "off",
                   m.analog ? ", analog" : "");
    // The pictures of the other modes share one block, so this mode's are drawn now: its clock, and its caption
    // when it shows the title.
    s.analog_log = s.analog;
    update_clock(true);
    render_pending_caption();
    // The heart moves between the top and bottom right with the corner clock, at once if it shows.
    update_pin();
}

void skip(bool forward);

void keys_start(void)
{
    uint64_t mask = 0;
    for (const KeyMap &k : KEYS) {
        mask |= 1ULL << k.gpio;
    }
    gpio_config_t cfg = {};
    cfg.pin_bit_mask = mask;
    cfg.mode = GPIO_MODE_INPUT;
    // GPIO0 and GPIO18 have 10K pull ups on the board. The internal pull up also keeps GPIO16 from floating
    // if the BSS138 only pulls it one way; it is weak enough not to fight a driven level.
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
    bool prev_down = false;
    bool next_down = false;
    for (int i = 0; i < KEY_COUNT; i++) {
        s.keys[i].update(gpio_get_level(KEYS[i].gpio));
        // Through screen_idle: a key pressed while the control panel is open reads as up until it is released
        // (Middle closes the panel there, and must not change the display mode too).
        bool down = screen_idle_key_level((int)KEYS[i].gpio, s.keys[i].pressed());
        bool pressed = down && !s.key_seen[i];
        s.key_seen[i] = down;
        if (pressed) {
            ESP_LOGI(KEYS_TAG, "GPIO%d pressed", (int)KEYS[i].gpio);
        }
        switch (KEYS[i].action) {
        case KeyAction::PREVIOUS:
            prev_down = down;
            break;
        case KeyAction::NEXT:
            next_down = down;
            break;
        case KeyAction::MODE:
            if (pressed) {
                cycle_display_mode();
            }
            break;
        }
    }
    // First and Last together switch the favorites mode; alone they act CHORD_MS late (KeyChord).
    uint32_t now = lv_tick_get();
    if (s.chord.update(prev_down, next_down, now)) {
        ESP_LOGI(KEYS_TAG, "First and Last together");
        switch_fav_mode();
        update_pin();
    }
    bool out[2] = {s.chord.first(), s.chord.last()};
    for (int k = 0; k < 2; k++) {
        if (out[k] && !s.chord_out[k] && s.playing) {
            skip(k == 1);
        }
        s.chord_out[k] = out[k];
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
        if (!s.taps.press(now)) {
            ESP_UTILS_LOGI("Touch bounce: press at (%d, %d) within %u ms of the last release, ignored", (int)p.x,
                           (int)p.y, (unsigned)TapFilter::BOUNCE_MS);
            return;
        }
        s.press = p;
        s.pressed = true;
        // The heart acts like the pin: only if it was showing as the finger went down.
        s.heart_press.press(pin_available() && s.reveal.shown(now_ms()) &&
                            on_heart(p.x, p.y, heart_at_bottom(current_layout())), now_ms());
        s.reveal.press(now_ms());
        return;
    }
    if (code == LV_EVENT_PRESSING) {
        // A long press on the heart switches the mode while the finger is still down.
        if (s.pressed && s.heart_press.hold(!is_plain_tap(p.x - s.press.x, p.y - s.press.y), now_ms())) {
            switch_fav_mode();
            update_pin();
        }
        return;
    }
    if (code != LV_EVENT_RELEASED) {
        return;
    }
    bool counts = s.taps.release(now) && s.pressed;
    bool heart_tap = s.heart_press.release(is_plain_tap(p.x - s.press.x, p.y - s.press.y), now_ms()) && counts;
    s.pressed = false;
    if (!counts) {
        return;
    }
    int dx = p.x - s.press.x;
    int dy = p.y - s.press.y;
    bool from_edge = (s.press.x < EDGE) || (s.press.x > SCREEN - EDGE);
    if (!is_plain_tap(dx, dy)) {
        s.reveal.swipe();
    }
    if ((abs(dx) >= SWIPE_MIN) && (abs(dx) > 2 * abs(dy))) {
        if (from_edge || !s.playing) {
            return;
        }
        skip(dx < 0);
        return;
    }
    // A plain tap shows the pin and the heart; a tap on the showing pin pins or unpins the video playing, one
    // on the showing heart marks or unmarks it as a favorite.
    if (is_plain_tap(dx, dy) && pin_available()) {
        if (s.reveal.tap(on_pin(s.press.x, s.press.y), now_ms())) {
            tap_pin();
        }
        if (heart_tap) {
            toggle_favorite();
        }
        update_pin();
    }
}

void build_ui(lv_obj_t *screen)
{
    s.screen = screen;
    lv_obj_set_style_bg_color(screen, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    lv_obj_remove_flag(screen, LV_OBJ_FLAG_SCROLLABLE);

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
    lv_obj_add_event_cb(input, input_cb, LV_EVENT_PRESSING, nullptr);
    lv_obj_add_event_cb(input, input_cb, LV_EVENT_RELEASED, nullptr);

    s.ov_screen = lv_obj_create(nullptr);
    lv_obj_remove_style_all(s.ov_screen);
    lv_obj_set_size(s.ov_screen, SCREEN, SCREEN);

    s.tick = lv_timer_create(tick_cb, 100, nullptr);
    s.fade = lv_timer_create(fade_cb, FADE_STEP_MS, nullptr);
    lv_timer_pause(s.fade);
    // The keys are read only while Aerials runs; the first poll takes each key's resting level.
    s.keys_started = false;
    s.keys_timer = lv_timer_create(keys_cb, KEY_POLL_MS, nullptr);
}

void start_playback(void)
{
    s.open_failures = 0;
    if (s.overlay == nullptr) {
        s.overlay = new (std::nothrow) Overlay();
    }
    if (s.overlay == nullptr) {
        lv_label_set_text(s.message, "Not enough memory");
        lv_obj_remove_flag(s.message, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    // One block for every picture that changes with the time or the video: the middle slot holds the center
    // clock, or the analog clock's hands with its marks and seconds after them, or in the text modes the corner
    // clock and the caption share it (aerials_analog_slots.hpp). Only one group shows at a time, so a mode, a
    // new minute or a new video never allocates, and Aerials keeps one block of about 290 KB, not one per
    // picture (the corner clock's 132 KB and the caption's 158 KB were kept apart before).
    size_t middle = shared_block_bytes(analog_marks_slot_bytes(), analog_seconds_slot_bytes());
    if (!s.overlay->reserve(IMG_CENTER_CLOCK, middle)) {
        ESP_UTILS_LOGW("Could not reserve %u bytes for the middle clock picture", (unsigned)middle);
    }
    // The seconds hand's task and its buffer now, while PSRAM has room, not when the analog mode first shows
    // (kept once made; tried again at each open if it could not start).
    s_sec.failed = false;
    seconds_ready();
    s.analog_log = s.analog;
    update_clock(true);
    const char *note = scan_videos();
    if (note != nullptr) {
        lv_label_set_text(s.message, note);
        lv_obj_remove_flag(s.message, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_obj_add_flag(s.message, LV_OBJ_FLAG_HIDDEN);
    size_t count = s.compare ? s.steps.count() : s.order.count();
    if ((count != s.videos.size()) || (s.compare != s.order_compare)) {
        s.order.reset(s.videos.size());
        s.steps.reset(s.videos.size());
        s.order_compare = s.compare;
        s.current = -1;
    }
    if (s.compare) {
        render_compare_badge();
    }
    load_pin();
    s.pin_drawn = -1;
    s.pin_visible = false;
    s.reveal.hide();
    s.overlay->set_visible(IMG_PIN, false);
    s.heart_drawn = -1;
    s.heart_visible = false;
    s.pill_until = 0;
    s.overlay->set_visible(IMG_HEART, false);
    s.overlay->set_visible(IMG_PILL, false);
    s.chord.reset();
    s.chord_out[0] = s.chord_out[1] = false;
    load_favorites();
    if (s.current >= 0) {
        // Resume: start again with the video that was playing.
        play_index(std::min(s.current, (int)s.videos.size() - 1));
    } else if (!s.compare) {
        // The video it was on (pinned, or a favorite in favorites only); previous and next browse from it.
        play_index(fav_first_video(s.pin, s.order, s.videos.size(), s.fav, s.fav_only));
    } else {
        play_next();
    }
    update_visibility();
    // The icon is drawn now, so the first tap only shows it.
    update_pin();
}

void stop_playback(void)
{
    if (s.playing) {
        video::player_stop();
        s.playing = false;
    }
    video::player_set_overlay(nullptr);
    stack_watch_note("after Aerials stopped");
}

void delete_timers(void)
{
    lv_timer_t **timers[] = {&s.tick, &s.fade, &s.keys_timer};
    for (lv_timer_t **t : timers) {
        if (*t != nullptr) {
            lv_timer_delete(*t);
            *t = nullptr;
        }
    }
}

} // namespace

Aerials *Aerials::_instance = nullptr;

Aerials *Aerials::requestInstance(bool use_status_bar, bool use_navigation_bar)
{
    if (_instance == nullptr) {
        _instance = new Aerials(use_status_bar, use_navigation_bar);
    }
    return _instance;
}

Aerials::Aerials(bool use_status_bar, bool use_navigation_bar):
    App(APP_LABEL, &esp_brookesia_app_icon_launcher_aerials_112_112, true, use_status_bar, use_navigation_bar)
{
}

Aerials::~Aerials()
{
}

bool Aerials::run(void)
{
    ESP_UTILS_LOGD("Run");
    s.order = ShuffleOrder(esp_random());
    s.order.reset(0);
    s.steps.reset(0);
    s.compare = false;
    s.order_compare = false;
    s.current = -1;
    load_display_settings(s.show_clock, s.show_title, s.analog);
    s.tick_last_us = 0;
    build_ui(lv_screen_active());
    s.start_pending = true;
    return true;
}

bool Aerials::back(void)
{
    ESP_UTILS_LOGD("Back");
    ESP_UTILS_CHECK_FALSE_RETURN(notifyCoreClosed(), false, "Notify core closed failed");
    return true;
}

bool Aerials::close(void)
{
    ESP_UTILS_LOGD("Close");
    stop_playback();
    seconds_hide(true);
    delete_timers();
    if (s.ov_screen != nullptr) {
        lv_obj_delete(s.ov_screen);
        s.ov_screen = nullptr;
    }
    delete s.overlay;
    s.overlay = nullptr;
    release_snapshot_scratch();
    heap_caps_free(s.pin_block);
    s.pin_block = nullptr;
    s.pin_drawn = -1;
    s.pin_visible = false;
    s.reveal.hide();
    s.fav = Favorites();
    s.fav_only = false;
    s.heart_drawn = -1;
    s.heart_visible = false;
    s.pill_drawn = -1;
    s.pill_until = 0;
    s.videos.clear();
    s.videos.shrink_to_fit();
    s.text.clear();
    s.text.shrink_to_fit();
    s.screen = nullptr;
    s.message = nullptr;
    s.current = -1;
    return true;
}

bool Aerials::pause(void)
{
    ESP_UTILS_LOGD("Pause");
    s.start_pending = false;
    stop_playback();
    seconds_hide(false);
    lv_timer_pause(s.tick);
    lv_timer_pause(s.fade);
    lv_timer_pause(s.keys_timer);
    return true;
}

bool Aerials::resume(void)
{
    ESP_UTILS_LOGD("Resume");
    s.start_pending = true;
    s.tick_last_us = 0;
    lv_timer_resume(s.tick);
    lv_timer_resume(s.keys_timer);
    return true;
}

ESP_UTILS_REGISTER_PLUGIN_WITH_CONSTRUCTOR(systems::base::App, Aerials, APP_NAME, []()
{
    return std::shared_ptr<Aerials>(Aerials::requestInstance(), [](Aerials * p) {});
})

} // namespace esp_brookesia::apps
