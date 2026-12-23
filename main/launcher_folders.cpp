#include "launcher_folders.hpp"
#include <cstring>
#include <new>
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "launcher_gesture.hpp"
#include "launcher_layout.hpp"
#include "launcher_nav.hpp"
#include "status_bar_look.hpp"
#include "video_player.hpp"

using namespace esp_brookesia;
using namespace esp_brookesia::systems;
using phone::Gesture;
namespace L = launcher_layout;

// The wallpaper: "Night ridge" (photo by Filip Kvasnak on Unsplash, Unsplash License; README), 480 x 480, a 92 %
// baseline JPEG in flash (main/assets/night_ridge.jpg, about 50 KB), decoded into a lent video frame.
extern const uint8_t s_wallpaper_jpg[] asm("_binary_night_ridge_jpg_start");
extern const uint8_t s_wallpaper_jpg_end[] asm("_binary_night_ridge_jpg_end");

namespace {

const char *TAG = "Launcher";

constexpr int MAX_APPS = 16;

struct Tile {
    lv_obj_t *ring = nullptr;
    lv_obj_t *body = nullptr;  // an app's icon image, or a folder's grey square
    lv_obj_t *minis[L::MINI_MAX] = {};
    int mini_count = 0;
    lv_obj_t *label = nullptr;
    int icon_w = 112;          // the app icon's source size
    bool pressed = false;
    bool lost = false;
};

struct View {
    lv_obj_t *box = nullptr;    // the whole screen, shown while this view is
    lv_obj_t *title = nullptr;  // a folder's name
    lv_obj_t *panel = nullptr;  // a folder's panel
    Tile tiles[MAX_APPS];
    int count = 0;
};

// Made once at boot in PSRAM (the LVGL objects live in LVGL's heap, also PSRAM).
struct State {
    phone::Phone *phone = nullptr;
    lv_obj_t *root = nullptr;
    View home;
    View folders[launcher::GROUP_COUNT];
    launcher::Nav nav;
    launcher::Keys keys;
    int ids[MAX_APPS] = {};
    const char *labels[MAX_APPS] = {};
    const void *icons[MAX_APPS] = {};
    const lv_font_t *label_font = nullptr;
    const lv_font_t *title_font = nullptr;
    lv_color_t label_color = {};
    lv_opa_t label_opa = LV_OPA_COVER;
    launcher::GestureGate gesture_gate;
    // The wallpaper.
    lv_obj_t *wallpaper = nullptr;
    lv_image_dsc_t wallpaper_dsc = {};
    esp_brookesia::apps::video::LentBuffers lent = {};
    bool lent_held = false;
    bool wallpaper_failed = false;
};

State *s = nullptr;

lv_obj_t *plain(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    return o;
}

void set_box(lv_obj_t *o, const L::Box &b)
{
    lv_obj_set_pos(o, b.x, b.y);
    lv_obj_set_size(o, b.w, b.h);
}

void show(lv_obj_t *o, bool shown)
{
    if (shown) {
        lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    }
}

Tile &tile_at(int view, int i)
{
    return (view < 0) ? s->home.tiles[i] : s->folders[view].tiles[i];
}

void refresh(void);
void apply(launcher::Result r, const char *how);

// Gives the lent frame back (the wallpaper hides first, so LVGL never draws from a frame it no longer holds).
void wallpaper_give_back(void)
{
    if (!s->lent_held) {
        return;
    }
    lv_obj_add_flag(s->wallpaper, LV_OBJ_FLAG_HIDDEN);
    lv_image_set_src(s->wallpaper, nullptr);
    lv_image_cache_drop(&s->wallpaper_dsc);
    esp_brookesia::apps::video::player_return_buffers();
    s->lent_held = false;
}

// Borrows a frame (false while an app or a closing video still holds them) and decodes the wallpaper into it.
void wallpaper_take(void)
{
    namespace video = esp_brookesia::apps::video;
    if (s->lent_held || s->wallpaper_failed || !video::player_lend_buffers(&s->lent)) {
        return;
    }
    s->lent_held = true;
    size_t len = (size_t)(s_wallpaper_jpg_end - s_wallpaper_jpg);
    size_t frame = (size_t)L::SCREEN * L::SCREEN * sizeof(uint16_t);
    int64_t t0 = esp_timer_get_time();
    bool ok = (s->lent.slot_count > 0) && (len <= s->lent.slot_bytes) && (s->lent.frame_bytes >= frame);
    if (ok) {
        memcpy(s->lent.slots[0], s_wallpaper_jpg, len);
        ok = video::player_decode_jpeg_lvgl(s->lent.slots[0], len, s->lent.frames[0], s->lent.frame_bytes, L::SCREEN,
                                            L::SCREEN);
    }
    if (!ok) {
        ESP_LOGW(TAG, "Could not decode the wallpaper (%u bytes): the launcher stays black", (unsigned)len);
        s->wallpaper_failed = true;
        wallpaper_give_back();
        return;
    }
    // The status bar's shade, darkened into the top rows once per decode (status_bar_look.hpp).
    int64_t t1 = esp_timer_get_time();
    status_look::shade_565(s->lent.frames[0], L::SCREEN, L::SCREEN);
    int64_t t2 = esp_timer_get_time();
    lv_image_dsc_t &d = s->wallpaper_dsc;
    d = {};
    d.header.magic = LV_IMAGE_HEADER_MAGIC;
    d.header.cf = LV_COLOR_FORMAT_RGB565;
    d.header.w = L::SCREEN;
    d.header.h = L::SCREEN;
    d.header.stride = L::SCREEN * sizeof(uint16_t);
    d.data_size = frame;
    d.data = (const uint8_t *)s->lent.frames[0];
    lv_image_cache_drop(&d);
    lv_image_set_src(s->wallpaper, &d);
    lv_obj_remove_flag(s->wallpaper, LV_OBJ_FLAG_HIDDEN);
    static bool s_logged = false;
    if (!s_logged) {
        s_logged = true;
        ESP_LOGI(TAG, "Wallpaper decoded into a lent frame in %d ms (%u byte JPEG), status bar shade on rows 0 to %d "
                 "in %d us", (int)((t1 - t0) / 1000), (unsigned)len, status_look::SHADE_ROWS - 1, (int)(t2 - t1));
    }
}

// Before each frame LVGL draws (after close_on_home's check, which closed the app that went home): on the launcher the
// wallpaper is decoded before the frame, so the first frame after home already shows it, never the bare background.
void refr_start_cb(lv_event_t *e)
{
    (void)e;
    if (s->phone->getManager().getActiveApp() == nullptr) {
        wallpaper_take();
    }
}

void start_app(int app)
{
    const char *label = s->labels[app];
    // Before Brookesia runs the app, which may borrow the video buffers itself.
    wallpaper_give_back();
    ESP_LOGI(TAG, "Opening %s", label);
    systems::base::Context::AppEventData event = {
        .id = s->ids[app],
        .type = systems::base::Context::AppEventType::START,
        .data = nullptr,
    };
    if (!s->phone->sendAppEvent(&event)) {
        ESP_LOGE(TAG, "Could not open %s", label);
    }
}

void apply(launcher::Result r, const char *how)
{
    switch (r.act) {
    case launcher::Act::NONE:
        return;
    case launcher::Act::OPEN_FOLDER:
        ESP_LOGI(TAG, "%s folder open (%s)",
                 launcher::group_name(s->nav.folder_at(s->nav.open_folder()).group), how);
        break;
    case launcher::Act::CLOSE_FOLDER:
        ESP_LOGI(TAG, "%s folder closed (%s)",
                 launcher::group_name(s->nav.folder_at(s->nav.home_selection()).group), how);
        break;
    default:
        break;
    }
    refresh();
    if (r.act == launcher::Act::LAUNCH) {
        start_app(r.app);
    }
}

// Places one tile for its 98 px icon box: grown and ringed while highlighted, shrunk under a finger.
void place(Tile &t, const L::Box &icon, bool selected, bool folder)
{
    L::Box b = L::shown(icon, selected, t.pressed);
    set_box(t.body, b);
    if (folder) {
        lv_obj_set_style_radius(t.body, L::tile_radius(b), LV_PART_MAIN);
        for (int k = 0; k < t.mini_count; k++) {
            L::Box m = L::mini_icon(L::Box{0, 0, b.w, b.h}, k);
            set_box(t.minis[k], m);
            lv_image_set_scale(t.minis[k], L::scale_for(m.w, t.icon_w));
        }
    } else {
        lv_image_set_scale(t.body, L::scale_for(b.w, t.icon_w));
    }
    set_box(t.ring, L::ring(icon));
    show(t.ring, selected);
    set_box(t.label, L::label(icon));
}

void refresh(void)
{
    int open = s->nav.open_folder();
    show(s->home.box, open < 0);
    for (int f = 0; f < s->nav.folder_count(); f++) {
        show(s->folders[f].box, f == open);
    }
    View &v = (open < 0) ? s->home : s->folders[open];
    int per_page = (open < 0) ? L::HOME_PER_PAGE : L::FOLDER_PER_PAGE;
    int sel = (open < 0) ? s->nav.home_selection() : s->nav.folder_selection();
    int first = s->nav.page(per_page) * per_page;
    int on_page = v.count - first;
    if (on_page > per_page) {
        on_page = per_page;
    }
    if (open >= 0) {
        set_box(v.title, L::title(on_page));
        set_box(v.panel, L::panel(on_page));
    }
    for (int i = 0; i < v.count; i++) {
        Tile &t = v.tiles[i];
        bool here = (i >= first) && (i < first + on_page);
        show(t.body, here);
        show(t.label, here);
        show(t.ring, here);
        if (here) {
            L::Box icon = (open < 0) ? L::home_icon(i - first, on_page) : L::folder_icon(i - first, on_page);
            place(t, icon, (i == sel) && s->nav.lit(), open < 0);
        }
    }
}

// Press, release and tap on a tile: user data is (view + 1) * 256 + tile, view -1 the launcher.
void tile_event_cb(lv_event_t *e)
{
    int tag = (int)(intptr_t)lv_event_get_user_data(e);
    int view = tag / 256 - 1;
    int i = tag % 256;
    Tile &t = tile_at(view, i);
    switch (lv_event_get_code(e)) {
    case LV_EVENT_PRESSED:
        t.pressed = true;
        t.lost = false;
        refresh();
        break;
    case LV_EVENT_PRESS_LOST:
        t.lost = true;
        [[fallthrough]];
    case LV_EVENT_RELEASED:
        t.pressed = false;
        refresh();
        break;
    case LV_EVENT_CLICKED:
        if (t.lost) {
            break;
        }
        apply((view < 0) ? s->nav.tap_folder(i) : s->nav.tap_app(i), "tap");
        break;
    default:
        break;
    }
}

void listen(lv_obj_t *o, int view, int i)
{
    void *tag = (void *)(intptr_t)((view + 1) * 256 + i);
    lv_obj_add_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_PRESS_LOCK);
    lv_obj_add_event_cb(o, tile_event_cb, LV_EVENT_PRESSED, tag);
    lv_obj_add_event_cb(o, tile_event_cb, LV_EVENT_PRESS_LOST, tag);
    lv_obj_add_event_cb(o, tile_event_cb, LV_EVENT_RELEASED, tag);
    lv_obj_add_event_cb(o, tile_event_cb, LV_EVENT_CLICKED, tag);
}

void make_ring(Tile &t, lv_obj_t *parent)
{
    t.ring = plain(parent);
    lv_obj_set_style_radius(t.ring, L::RING_RADIUS, LV_PART_MAIN);
    lv_obj_set_style_border_width(t.ring, L::RING_WIDTH, LV_PART_MAIN);
    lv_obj_set_style_border_color(t.ring, lv_color_hex(L::RING_COLOR), LV_PART_MAIN);
    lv_obj_set_style_border_opa(t.ring, L::RING_OPA, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(t.ring, LV_OPA_TRANSP, LV_PART_MAIN);
}

void make_label(Tile &t, lv_obj_t *parent, const char *text)
{
    t.label = lv_label_create(parent);
    lv_obj_clear_flag(t.label, LV_OBJ_FLAG_CLICKABLE);
    lv_label_set_text_static(t.label, text);
    lv_label_set_long_mode(t.label, LV_LABEL_LONG_MODE_CLIP);
    lv_obj_set_style_text_align(t.label, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_style_text_font(t.label, s->label_font, LV_PART_MAIN);
    lv_obj_set_style_text_color(t.label, s->label_color, LV_PART_MAIN);
    lv_obj_set_style_text_opa(t.label, s->label_opa, LV_PART_MAIN);
}

lv_obj_t *make_image(lv_obj_t *parent, const void *src)
{
    lv_obj_t *img = lv_image_create(parent);
    lv_image_set_src(img, src);
    lv_image_set_inner_align(img, LV_IMAGE_ALIGN_CENTER);
    lv_obj_clear_flag(img, LV_OBJ_FLAG_CLICKABLE);
    return img;
}

int icon_width(const void *src)
{
    int w = (int)((const lv_image_dsc_t *)src)->header.w;
    return (w > 0) ? w : 112;
}

void make_app_tile(Tile &t, lv_obj_t *parent, int app, int view, int i)
{
    make_ring(t, parent);
    t.body = make_image(parent, s->icons[app]);
    t.icon_w = icon_width(s->icons[app]);
    listen(t.body, view, i);
    make_label(t, parent, s->labels[app]);
}

void make_folder_tile(Tile &t, lv_obj_t *parent, const launcher::Folder &f, int i)
{
    make_ring(t, parent);
    t.body = plain(parent);
    lv_obj_set_style_bg_opa(t.body, L::TILE_OPA, LV_PART_MAIN);
    lv_obj_set_style_bg_color(t.body, lv_color_hex(L::TILE_COLOR), LV_PART_MAIN);
    lv_obj_set_style_bg_color(t.body, lv_color_hex(L::TILE_PRESSED_COLOR), LV_STATE_PRESSED);
    t.mini_count = 0;
    for (int app : f.apps) {
        if (t.mini_count >= L::MINI_MAX) {
            break;
        }
        t.minis[t.mini_count++] = make_image(t.body, s->icons[app]);
        t.icon_w = icon_width(s->icons[app]);
    }
    listen(t.body, -1, i);
    make_label(t, parent, launcher::group_name(f.group));
}

lv_obj_t *make_view_box(void)
{
    lv_obj_t *box = plain(s->root);
    lv_obj_set_pos(box, 0, 0);
    lv_obj_set_size(box, L::SCREEN, L::SCREEN);
    return box;
}

void root_click_cb(lv_event_t *e)
{
    (void)e;
    apply(s->nav.back(), "tap outside");
}

// Brookesia's gestures, before Brookesia's own handlers (LV_EVENT_PREPROCESS): a gesture from the bottom edge on the
// launcher or in an open folder stops here, in an app it goes on to Brookesia marked short so it goes home and never
// opens the recents screen (launcher_gesture.hpp), and a swipe left or right turns a folder's pages.
void gesture_cb(lv_event_t *e)
{
    Gesture *gesture = s->phone->getManager().getGesture();
    lv_event_code_t code = lv_event_get_code(e);
    Gesture::Info *info = (Gesture::Info *)lv_event_get_param(e);
    if (info == nullptr) {
        return;
    }
    launcher::GesturePhase phase = launcher::GesturePhase::PRESSING;
    if (code == gesture->getPressEventCode()) {
        phase = launcher::GesturePhase::PRESS;
    } else if (code == gesture->getReleaseEventCode()) {
        phase = launcher::GesturePhase::RELEASE;
    }
    bool on_launcher = (s->phone->getManager().getActiveApp() == nullptr);
    launcher::GestureCall call = s->gesture_gate.on(phase, on_launcher, (info->start_area & Gesture::AREA_BOTTOM_EDGE) != 0,
                                                    (info->direction & Gesture::DIR_LEFT) != 0,
                                                    (info->direction & Gesture::DIR_RIGHT) != 0, s->nav.in_folder());
    if (call.page != 0) {
        apply(s->nav.page_turn(call.page, L::FOLDER_PER_PAGE), "swipe");
    }
    if (call.short_swipe) {
        // Brookesia opens the recents screen on a long swipe up and goes home only on a short one: every one is short.
        info->flags.short_duration = 1;
    }
    if (call.block) {
        lv_event_stop_processing(e);
    }
}

// Brookesia's launcher (the main screen's first child: its page table and page dots) stays, hidden.
bool hide_brookesia_launcher(lv_obj_t *main_screen)
{
    lv_obj_t *launcher = (main_screen != nullptr) ? lv_obj_get_child(main_screen, 0) : nullptr;
    if ((launcher == nullptr) || (lv_obj_get_child_count(launcher) != 2)) {
        ESP_LOGW(TAG, "Brookesia's launcher not found where expected: the folders stay off");
        return false;
    }
    lv_obj_add_flag(launcher, LV_OBJ_FLAG_HIDDEN);
    return true;
}

} // namespace

bool launcher_folders_start(phone::Phone *phone, const std::vector<std::string> &apps, const std::vector<int> &ids)
{
    if ((phone == nullptr) || apps.empty() || (apps.size() != ids.size()) || ((int)apps.size() > MAX_APPS)) {
        ESP_LOGW(TAG, "No apps for the folders: Brookesia's launcher stays");
        return false;
    }
    systems::base::Display &display = static_cast<systems::base::Context *>(phone)->getDisplay();
    lv_obj_t *main_screen = display.getMainScreenObject();
    void *mem = heap_caps_calloc(1, sizeof(State), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if ((main_screen == nullptr) || (mem == nullptr)) {
        heap_caps_free(mem);
        ESP_LOGW(TAG, "No main screen or memory: Brookesia's launcher stays");
        return false;
    }
    s = new (mem) State();
    s->phone = phone;
    for (size_t i = 0; i < apps.size(); i++) {
        systems::base::App *app = phone->getManager().getInstalledApp(ids[i]);
        s->ids[i] = ids[i];
        s->labels[i] = (app != nullptr) ? app->getName() : apps[i].c_str();
        s->icons[i] = (app != nullptr) ? app->getLauncherIcon().resource : nullptr;
        if (s->icons[i] == nullptr) {
            s->icons[i] = phone->getDisplay().getData().app_launcher.default_image.resource;
        }
    }
    const phone::AppLauncherIcon::Data &icon_data = phone->getDisplay().getData().app_launcher.data.icon;
    s->label_font = (const lv_font_t *)icon_data.label.text_font.font_resource;
    if (s->label_font == nullptr) {
        s->label_font = LV_FONT_DEFAULT;
    }
    s->label_color = lv_color_hex(icon_data.label.text_color.color);
    s->label_opa = icon_data.label.text_color.opacity;
    gui::StyleFont title = gui::StyleFont::SIZE(24);
    s->title_font = (display.calibrateCoreFont(nullptr, title) && (title.font_resource != nullptr)) ?
                    (const lv_font_t *)title.font_resource : s->label_font;

    if (!hide_brookesia_launcher(main_screen)) {
        s->~State();
        heap_caps_free(mem);
        s = nullptr;
        return false;
    }
    std::vector<launcher::Folder> folders = launcher::make_folders(apps);
    s->nav.set(folders);
    s->keys.reset();

    s->root = plain(main_screen);
    lv_obj_set_pos(s->root, 0, 0);
    lv_obj_set_size(s->root, L::SCREEN, L::SCREEN);
    lv_obj_add_flag(s->root, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s->root, root_click_cb, LV_EVENT_CLICKED, nullptr);
    // Under everything, on the launcher and in an open folder; shown once a frame is lent and decoded.
    s->wallpaper = lv_image_create(s->root);
    lv_obj_clear_flag(s->wallpaper, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_pos(s->wallpaper, 0, 0);
    lv_obj_set_size(s->wallpaper, L::SCREEN, L::SCREEN);
    lv_obj_add_flag(s->wallpaper, LV_OBJ_FLAG_HIDDEN);

    s->home.box = make_view_box();
    s->home.count = (int)folders.size();
    for (int f = 0; f < (int)folders.size(); f++) {
        make_folder_tile(s->home.tiles[f], s->home.box, folders[f], f);
    }
    for (int f = 0; f < (int)folders.size(); f++) {
        View &v = s->folders[f];
        v.box = make_view_box();
        v.title = lv_label_create(v.box);
        lv_label_set_text_static(v.title, launcher::group_name(folders[f].group));
        lv_obj_set_style_text_font(v.title, s->title_font, LV_PART_MAIN);
        lv_obj_set_style_text_color(v.title, s->label_color, LV_PART_MAIN);
        lv_obj_set_style_text_align(v.title, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
        v.panel = plain(v.box);
        lv_obj_add_flag(v.panel, LV_OBJ_FLAG_CLICKABLE);  // a tap on the panel between tiles does nothing
        lv_obj_set_style_bg_opa(v.panel, L::PANEL_OPA, LV_PART_MAIN);
        lv_obj_set_style_bg_color(v.panel, lv_color_hex(L::PANEL_COLOR), LV_PART_MAIN);
        lv_obj_set_style_radius(v.panel, L::PANEL_RADIUS, LV_PART_MAIN);
        v.count = (int)folders[f].apps.size();
        for (int i = 0; i < v.count; i++) {
            make_app_tile(v.tiles[i], v.box, folders[f].apps[i], f, i);
        }
    }
    refresh();

    lv_display_t *disp = lv_display_get_default();
    if (disp != nullptr) {
        lv_display_add_event_cb(disp, refr_start_cb, LV_EVENT_REFR_START, nullptr);
    }
    Gesture *gesture = phone->getManager().getGesture();
    if (gesture != nullptr) {
        // Preprocess: before the handlers Brookesia added at begin, so a bottom gesture can stop there.
        lv_obj_t *events = gesture->getEventObj();
        for (lv_event_code_t code : {gesture->getPressEventCode(), gesture->getPressingEventCode(),
                                     gesture->getReleaseEventCode()}) {
            lv_obj_add_event_cb(events, gesture_cb, (lv_event_code_t)(code | LV_EVENT_PREPROCESS), nullptr);
        }
    } else {
        ESP_LOGW(TAG, "No gesture: no page swipes in a folder, Brookesia's own bottom gestures");
    }
    for (int f = 0; f < (int)folders.size(); f++) {
        ESP_LOGI(TAG, "%s folder: %d app(s)", launcher::group_name(folders[f].group), (int)folders[f].apps.size());
    }
    ESP_LOGI(TAG, "Folders on the launcher: First and Last move the highlight, a short Middle press opens; no bottom "
             "gesture here, a folder closes by the keys or a tap outside it");
    return true;
}

void launcher_folders_before_app(void)
{
    if (s != nullptr) {
        wallpaper_give_back();
    }
}

void launcher_folders_keys(void *ctx, bool on_launcher, const bool down[3], uint32_t now)
{
    (void)ctx;
    if (s == nullptr) {
        return;
    }
    if (!on_launcher) {
        s->keys.reset();
        s->nav.hide();
        // An app opened some other way: give the frame back as soon as it shows.
        wallpaper_give_back();
        return;
    }
    wallpaper_take();
    launcher::KeyActs a = s->keys.update(down, now);
    if (s->nav.tick(now)) {
        refresh();
    }
    int per_page = s->nav.in_folder() ? L::FOLDER_PER_PAGE : L::HOME_PER_PAGE;
    if (a.prev) {
        apply(s->nav.key_prev(now, per_page), "First");
    }
    if (a.next) {
        apply(s->nav.key_next(now, per_page), "Last");
    }
    if (a.select) {
        apply(s->nav.key_select(now, per_page), "Middle");
    }
}
