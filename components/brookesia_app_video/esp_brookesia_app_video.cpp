#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <dirent.h>
#include <string>
#include <strings.h>
#include <sys/stat.h>
#include <vector>
#include "lvgl.h"
#include "bsp/esp-bsp.h"
#include "esp_vfs_fat.h"
#include "esp_brookesia.hpp"
#ifdef ESP_UTILS_LOG_TAG
#   undef ESP_UTILS_LOG_TAG
#endif
#define ESP_UTILS_LOG_TAG "BS:Video"
#include "esp_lib_utils.h"
#include "video_player.hpp"
#include "esp_brookesia_app_video.hpp"

#define APP_NAME "Video"

using namespace std;
using namespace esp_brookesia::gui;
using namespace esp_brookesia::systems;

LV_IMG_DECLARE(esp_brookesia_app_icon_launcher_video_112_112);

namespace esp_brookesia::apps {

namespace {

constexpr const char *VIDEOS_DIR = BSP_SD_MOUNT_POINT "/videos";
constexpr int SIDE_PAD = 28;
constexpr uint32_t COLOR_BG = 0x000000;
constexpr uint32_t COLOR_ITEM = 0x1C1F26;
constexpr uint32_t COLOR_ITEM_PRESSED = 0x2F6BFF;
constexpr uint32_t COLOR_TEXT = 0xFFFFFF;
constexpr uint32_t COLOR_DIM = 0x9AA0AA;
constexpr uint32_t COLOR_ERROR = 0xFF6B6B;

struct Entry {
    string path;
    string label;
};

vector<Entry> s_entries;
lv_obj_t *s_list_view = nullptr;
lv_obj_t *s_list = nullptr;
lv_obj_t *s_status = nullptr;
lv_obj_t *s_player_view = nullptr;

bool has_video_ext(const char *name)
{
    const char *dot = strrchr(name, '.');
    if (dot == nullptr) {
        return false;
    }
    return (strcasecmp(dot, ".mjpeg") == 0) || (strcasecmp(dot, ".mjpg") == 0) || (strcasecmp(dot, ".avi") == 0);
}

bool sd_mounted(void)
{
    uint64_t total = 0;
    uint64_t free_bytes = 0;
    return esp_vfs_fat_info(BSP_SD_MOUNT_POINT, &total, &free_bytes) == ESP_OK;
}

void set_status(const char *text, uint32_t color)
{
    if (s_status == nullptr) {
        return;
    }
    lv_label_set_text(s_status, text);
    lv_obj_set_style_text_color(s_status, lv_color_hex(color), 0);
}

const char *scan_entries(void)
{
    s_entries.clear();
    if (!sd_mounted()) {
        return "No SD card mounted";
    }
    DIR *dir = opendir(VIDEOS_DIR);
    if (dir == nullptr) {
        return "No /sdcard/videos folder";
    }
    vector<Entry> found;
    struct dirent *de = nullptr;
    while ((de = readdir(dir)) != nullptr) {
        if ((de->d_name[0] == '.') || !has_video_ext(de->d_name)) {
            continue;
        }
        string path = string(VIDEOS_DIR) + "/" + de->d_name;
        struct stat st = {};
        if ((stat(path.c_str(), &st) != 0) || !S_ISREG(st.st_mode)) {
            continue;
        }
        unsigned tenths = (unsigned)((st.st_size * 10 + 512 * 1024) / (1024 * 1024));
        char size_text[24];
        snprintf(size_text, sizeof(size_text), "  (%u.%u MB)", tenths / 10, tenths % 10);
        found.push_back({path, string(de->d_name) + size_text});
    }
    closedir(dir);
    sort(found.begin(), found.end(), [](const Entry & a, const Entry & b) {
        return strcasecmp(a.path.c_str(), b.path.c_str()) < 0;
    });
    s_entries.insert(s_entries.end(), found.begin(), found.end());
    return found.empty() ? "No .mjpeg or .avi files in /sdcard/videos" : nullptr;
}

void show_list(const char *error);
void show_list_view(void);

void item_clicked_cb(lv_event_t *e)
{
    size_t index = (size_t)(uintptr_t)lv_event_get_user_data(e);
    if (index >= s_entries.size()) {
        return;
    }
    const Entry &entry = s_entries[index];
    video::ClipInfo clip = {};
    clip.path = entry.path.c_str();
    ESP_UTILS_LOGI("Play %s", entry.path.c_str());

    lv_obj_add_flag(s_list_view, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(s_player_view, LV_OBJ_FLAG_HIDDEN);
    char error[128] = "";
    if (!video::player_start(lv_display_get_default(), clip, error, sizeof(error))) {
        show_list_view();
        set_status(error, COLOR_ERROR);
    }
}

void refresh_clicked_cb(lv_event_t *e)
{
    (void)e;
    show_list(nullptr);
}

void player_clicked_cb(lv_event_t *e)
{
    (void)e;
    video::player_toggle_pause();
}

void style_item(lv_obj_t *btn)
{
    lv_obj_set_style_bg_color(btn, lv_color_hex(COLOR_ITEM), 0);
    lv_obj_set_style_bg_color(btn, lv_color_hex(COLOR_ITEM_PRESSED), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(btn, LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(btn, lv_color_hex(COLOR_TEXT), 0);
    lv_obj_set_style_text_font(btn, &lv_font_montserrat_20, 0);
    lv_obj_set_style_radius(btn, 12, 0);
    lv_obj_set_style_border_width(btn, 0, 0);
    lv_obj_set_style_pad_ver(btn, 14, 0);
}

void show_list(const char *error)
{
    if (s_list_view == nullptr) {
        return;
    }
    const char *note = scan_entries();
    lv_obj_clean(s_list);
    for (size_t i = 0; i < s_entries.size(); i++) {
        lv_obj_t *btn = lv_list_add_button(s_list, LV_SYMBOL_PLAY, s_entries[i].label.c_str());
        style_item(btn);
        lv_obj_add_event_cb(btn, item_clicked_cb, LV_EVENT_CLICKED, (void *)(uintptr_t)i);
    }
    if (error != nullptr) {
        set_status(error, COLOR_ERROR);
    } else {
        set_status((note != nullptr) ? note : "Tap a video to play. Tap again to pause.", COLOR_DIM);
    }
    lv_obj_add_flag(s_player_view, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(s_list_view, LV_OBJ_FLAG_HIDDEN);
}

void build_ui(lv_obj_t *screen, int w, int h)
{
    lv_obj_set_style_bg_color(screen, lv_color_hex(COLOR_BG), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    lv_obj_remove_flag(screen, LV_OBJ_FLAG_SCROLLABLE);

    s_list_view = lv_obj_create(screen);
    lv_obj_remove_style_all(s_list_view);
    lv_obj_set_size(s_list_view, w, h);
    lv_obj_align(s_list_view, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_obj_set_flex_flow(s_list_view, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_hor(s_list_view, SIDE_PAD, 0);
    lv_obj_set_style_pad_top(s_list_view, 22, 0);
    lv_obj_set_style_pad_bottom(s_list_view, 18, 0);
    lv_obj_set_style_pad_row(s_list_view, 10, 0);
    lv_obj_remove_flag(s_list_view, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *header = lv_obj_create(s_list_view);
    lv_obj_remove_style_all(header);
    lv_obj_set_size(header, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_remove_flag(header, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title = lv_label_create(header);
    lv_label_set_text(title, "Video");
    lv_obj_set_style_text_font(title, &lv_font_montserrat_32, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(COLOR_TEXT), 0);
    lv_obj_align(title, LV_ALIGN_LEFT_MID, 0, 0);

    lv_obj_t *refresh = lv_button_create(header);
    lv_obj_set_style_bg_color(refresh, lv_color_hex(COLOR_ITEM), 0);
    lv_obj_set_style_bg_color(refresh, lv_color_hex(COLOR_ITEM_PRESSED), LV_STATE_PRESSED);
    lv_obj_set_style_shadow_width(refresh, 0, 0);
    lv_obj_set_style_radius(refresh, 12, 0);
    lv_obj_align(refresh, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_t *refresh_label = lv_label_create(refresh);
    lv_label_set_text(refresh_label, LV_SYMBOL_REFRESH);
    lv_obj_set_style_text_font(refresh_label, &lv_font_montserrat_20, 0);
    lv_obj_set_style_text_color(refresh_label, lv_color_hex(COLOR_TEXT), 0);
    lv_obj_center(refresh_label);
    lv_obj_add_event_cb(refresh, refresh_clicked_cb, LV_EVENT_CLICKED, nullptr);

    s_list = lv_list_create(s_list_view);
    lv_obj_set_width(s_list, LV_PCT(100));
    lv_obj_set_flex_grow(s_list, 1);
    lv_obj_set_style_bg_opa(s_list, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(s_list, 0, 0);
    lv_obj_set_style_pad_all(s_list, 0, 0);
    lv_obj_set_style_pad_row(s_list, 8, 0);

    s_status = lv_label_create(s_list_view);
    lv_obj_set_width(s_status, LV_PCT(100));
    lv_label_set_long_mode(s_status, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_font(s_status, &lv_font_montserrat_16, 0);
    lv_label_set_text(s_status, "");

    s_player_view = lv_obj_create(screen);
    lv_obj_remove_style_all(s_player_view);
    lv_obj_set_size(s_player_view, w, h);
    lv_obj_align(s_player_view, LV_ALIGN_TOP_LEFT, 0, 0);
    lv_obj_set_style_bg_color(s_player_view, lv_color_hex(COLOR_BG), 0);
    lv_obj_set_style_bg_opa(s_player_view, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_player_view, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_player_view, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(s_player_view, player_clicked_cb, LV_EVENT_CLICKED, nullptr);
    lv_obj_add_flag(s_player_view, LV_OBJ_FLAG_HIDDEN);
}

void show_list_view(void)
{
    if ((s_list_view == nullptr) || (s_player_view == nullptr)) {
        return;
    }
    set_status("Tap a video to play. Tap again to pause.", COLOR_DIM);
    lv_obj_add_flag(s_player_view, LV_OBJ_FLAG_HIDDEN);
    lv_obj_remove_flag(s_list_view, LV_OBJ_FLAG_HIDDEN);
}

void stop_and_show_list_view(void)
{
    if (video::player_running()) {
        video::player_stop();
    }
    show_list_view();
}

} // namespace

Video *Video::_instance = nullptr;

Video *Video::requestInstance(bool use_status_bar, bool use_navigation_bar)
{
    if (_instance == nullptr) {
        _instance = new Video(use_status_bar, use_navigation_bar);
    }
    return _instance;
}

Video::Video(bool use_status_bar, bool use_navigation_bar):
    App(APP_NAME, &esp_brookesia_app_icon_launcher_video_112_112, true, use_status_bar, use_navigation_bar)
{
}

Video::~Video()
{
}

bool Video::run(void)
{
    ESP_UTILS_LOGD("Run");

    const lv_area_t &area = getVisualArea();
    int w = lv_area_get_width(&area);
    int h = lv_area_get_height(&area);
    ESP_UTILS_CHECK_FALSE_RETURN(w > 0 && h > 0, false, "Invalid visual area");

    build_ui(lv_screen_active(), w, h);
    show_list(nullptr);

    return true;
}

bool Video::back(void)
{
    ESP_UTILS_LOGD("Back");

    if (video::player_running()) {
        stop_and_show_list_view();
        return true;
    }
    ESP_UTILS_CHECK_FALSE_RETURN(notifyCoreClosed(), false, "Notify core closed failed");

    return true;
}

bool Video::close(void)
{
    ESP_UTILS_LOGD("Close");

    video::player_stop();
    s_entries.clear();
    s_list_view = nullptr;
    s_list = nullptr;
    s_status = nullptr;
    s_player_view = nullptr;

    return true;
}

bool Video::pause(void)
{
    ESP_UTILS_LOGD("Pause");

    stop_and_show_list_view();

    return true;
}

bool Video::resume(void)
{
    ESP_UTILS_LOGD("Resume");

    show_list(nullptr);

    return true;
}

ESP_UTILS_REGISTER_PLUGIN_WITH_CONSTRUCTOR(systems::base::App, Video, APP_NAME, []()
{
    return std::shared_ptr<Video>(Video::requestInstance(), [](Video * p) {});
})

} // namespace esp_brookesia::apps
