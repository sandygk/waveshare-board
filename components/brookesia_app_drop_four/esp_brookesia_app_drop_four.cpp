#include <cstdint>
#include <cstdio>
#include <cstring>
#include <new>
#include "lvgl.h"
#include "driver/gpio.h"
#include "esp_heap_caps.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_brookesia.hpp"
#ifdef ESP_UTILS_LOG_TAG
#   undef ESP_UTILS_LOG_TAG
#endif
#define ESP_UTILS_LOG_TAG "BS:DropFour"
#include "esp_lib_utils.h"
#include "aerials_keys.hpp"
#include "control_panel.hpp"
#include "orientation.hpp"
#include "screen_idle.hpp"
#include "settings_store.hpp"
#include "video_player.hpp"
#include "drop_logic.hpp"
#include "drop_paint.hpp"
#include "drop_ui.hpp"
#include "esp_brookesia_app_drop_four.hpp"

#define APP_NAME "4 in a Row"

// The launcher icon (112x112): assets/drop_four_icon.svg, made with tools/make_drop_four_icon.py.
LV_IMG_DECLARE(esp_brookesia_app_icon_launcher_drop_four_112_112);
// Lato (SIL Open Font License 1.1), made with tools/make_font.py.
LV_FONT_DECLARE(dropfour_font_bold_22);
LV_FONT_DECLARE(dropfour_font_bold_20);
LV_FONT_DECLARE(dropfour_font_regular_17);
LV_FONT_DECLARE(dropfour_font_title_46);

using esp_brookesia::apps::aerials::KeyDebounce;
using namespace drop4;

namespace esp_brookesia::apps {

namespace {

constexpr const char *NVS_NAMESPACE = "dropfour";
constexpr const char *NVS_KEY = "game";
constexpr uint32_t TICK_MS = 15;      // the fall and the board's slide
constexpr uint32_t KEY_POLL_MS = 10;  // two stable samples: a key counts 20 ms after it goes down
constexpr gpio_num_t KEY_GPIO[3] = {GPIO_NUM_0, GPIO_NUM_16, GPIO_NUM_18};
// The keys sit on the top edge over the tabs, so the screen stays upright while 4 in a Row is open, however the
// board is held (as Poker and Orbit Duet).
constexpr orientation::Rotation UPRIGHT = orientation::ROT_0;
// The board's player stops looking deeper at this many ms, whatever its level's node budget says, so a move is
// never much over a second.
constexpr uint32_t THINK_BUDGET_MS = 800;
// Its task: the search runs off the LVGL task so the screen keeps drawing. The stack is in PSRAM (the task writes
// no flash); started at the first open and kept.
constexpr uint32_t THINK_STACK = 6144;
constexpr UBaseType_t THINK_PRIORITY = 1;  // under the LVGL task

/* ---------- the board's player ---------- */

struct Thinker {
    TaskHandle_t task = nullptr;
    portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
    // posted by the LVGL task
    Board job;
    Level level = Level::MEDIUM;
    uint32_t seed = 1;
    uint32_t job_id = 0;
    bool has_job = false;
    // written by the task
    Board work;
    AiResult result;
    uint32_t done_id = 0;
    int64_t took_us = 0;
};

Thinker s_think;

uint32_t clock_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

void think_task(void *arg)
{
    (void)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        for (;;) {
            uint32_t id = 0;
            Level level;
            uint32_t seed;
            taskENTER_CRITICAL(&s_think.lock);
            bool have = s_think.has_job;
            if (have) {
                s_think.work = s_think.job;
                level = s_think.level;
                seed = s_think.seed;
                id = s_think.job_id;
                s_think.has_job = false;
            }
            taskEXIT_CRITICAL(&s_think.lock);
            if (!have) {
                break;
            }
            int64_t t0 = esp_timer_get_time();
            Rng rng(seed);
            AiResult r = choose_move(s_think.work, level, rng, clock_ms, THINK_BUDGET_MS);
            int64_t took = esp_timer_get_time() - t0;
            taskENTER_CRITICAL(&s_think.lock);
            s_think.result = r;
            s_think.done_id = id;
            s_think.took_us = took;
            taskEXIT_CRITICAL(&s_think.lock);
        }
    }
}

bool think_ready(void)
{
    if (s_think.task != nullptr) {
        return true;
    }
    if (xTaskCreatePinnedToCoreWithCaps(think_task, "drop4_think", THINK_STACK, nullptr, THINK_PRIORITY,
                                        &s_think.task, tskNO_AFFINITY, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        s_think.task = nullptr;
        ESP_UTILS_LOGW("Could not start the board's task: it thinks on the LVGL task");
        return false;
    }
    return true;
}

/* ---------- state ---------- */

// Made once in PSRAM at the first open and kept (a few KB), started fresh on each open.
struct State {
    Ui ui;
    Keys keys;
    Scene shown;
    KeyDebounce debounce[3];
    bool keys_started = false;
    uint32_t saved_changes = 0;
    bool logged_over = false;
};

State *s = nullptr;
lv_obj_t *s_screen = nullptr;
lv_obj_t *s_image = nullptr;
lv_image_dsc_t s_dsc = {};
lv_timer_t *s_tick = nullptr;
lv_timer_t *s_keys_timer = nullptr;
esp_brookesia::apps::video::LentBuffers s_buffers = {};
bool s_have_buffers = false;
uint16_t *s_frame = nullptr;  // the whole screen, RGB565: lent frame 0

Fonts fonts()
{
    Fonts f;
    f.status = &dropfour_font_bold_22;
    f.item = &dropfour_font_bold_20;
    f.small = &dropfour_font_regular_17;
    f.title = &dropfour_font_title_46;
    return f;
}

/* ---------- drawing ---------- */

// The whole frame straight to the panel in one go (as Album Clock and Orbit Duet do), so a new screen does not
// come down in LVGL's strips. False when it could not: then LVGL redraws it.
bool whole_frame(void)
{
    if (control_panel_shown() || (s_screen == nullptr)) {
        return false;  // under the control panel LVGL draws it, the panel over it
    }
    lv_display_t *disp = lv_obj_get_display(s_screen);
    int64_t panel_us = 0;
    int64_t rows_us = 0;
    lv_display_enable_invalidation(disp, false);
    bool ok = esp_brookesia::apps::video::player_show_still(disp, s_frame, &panel_us, &rows_us);
    lv_display_enable_invalidation(disp, true);
    return ok;
}

// Repaints what changed since the last frame into the kept frame and has it shown. A new screen (the menu, the
// game) goes to the panel in one frame, except at open and resume, where LVGL draws the app's screen itself.
void refresh(bool all = false, bool still = true)
{
    if ((s == nullptr) || (s_frame == nullptr) || (s_image == nullptr)) {
        return;
    }
    Scene next = build_scene(s->ui);
    Rect rects[8];
    int n;
    if (all) {
        rects[0] = FULL_RECT;
        n = 1;
    } else {
        n = changed_rects(s->shown, next, rects);
    }
    s->shown = next;
    if (n == 0) {
        return;
    }
    Fonts f = fonts();
    int64_t t0 = esp_timer_get_time();
    bool full = false;
    for (int i = 0; i < n; i++) {
        paint(next, f, s_frame, SCREEN, rects[i]);
        Rect r = clip_rect(rects[i]);
        full = full || ((r.x0 == 0) && (r.y0 == 0) && (r.x1 == SCREEN) && (r.y1 == SCREEN));
    }
    int64_t took = esp_timer_get_time() - t0;
    lv_image_cache_drop(&s_dsc);
    if (full) {
        ESP_UTILS_LOGI("Whole screen painted in %d ms", (int)(took / 1000));
        if (still && whole_frame()) {
            return;
        }
        lv_obj_invalidate(s_image);
        return;
    }
    for (int i = 0; i < n; i++) {
        Rect r = clip_rect(rects[i]);
        if (r.empty()) {
            continue;
        }
        lv_area_t a = {(int32_t)r.x0, (int32_t)r.y0, (int32_t)(r.x1 - 1), (int32_t)(r.y1 - 1)};
        lv_obj_invalidate_area(s_image, &a);
    }
}

/* ---------- saving ---------- */

void save_now(void)
{
    if (s == nullptr) {
        return;
    }
    char text[SAVE_MAX];
    save_text(s->ui, text, sizeof(text));
    if (!settings_save_str_later(NVS_NAMESPACE, NVS_KEY, text)) {
        ESP_UTILS_LOGW("Could not save the game");
    }
    s->saved_changes = s->ui.changes;
}

/* ---------- the step ---------- */

void post_job(void)
{
    Ui &ui = s->ui;
    ui.asked();
    if (think_ready()) {
        taskENTER_CRITICAL(&s_think.lock);
        s_think.job = ui.game.board;
        s_think.level = ui.level;
        s_think.seed = esp_random();
        s_think.job_id = ui.job;
        s_think.has_job = true;
        taskEXIT_CRITICAL(&s_think.lock);
        xTaskNotifyGive(s_think.task);
        return;
    }
    int64_t t0 = esp_timer_get_time();
    Rng rng(esp_random());
    AiResult r = choose_move(ui.game.board, ui.level, rng, clock_ms, THINK_BUDGET_MS);
    ESP_UTILS_LOGI("Board (%s, on the LVGL task) chose column %d in %d ms: depth %d, %u positions%s",
                   level_name(ui.level), r.col, (int)((esp_timer_get_time() - t0) / 1000), r.depth,
                   (unsigned)r.nodes, r.forced ? ", a win or a block" : "");
    ui.answer(ui.job, r.col);
}

void take_answer(void)
{
    Ui &ui = s->ui;
    if (!ui.job_asked || ui.job_answered || (s_think.task == nullptr)) {
        return;
    }
    taskENTER_CRITICAL(&s_think.lock);
    uint32_t id = s_think.done_id;
    AiResult r = s_think.result;
    int64_t took = s_think.took_us;
    taskEXIT_CRITICAL(&s_think.lock);
    if (id != ui.job) {
        return;
    }
    if (ui.answer(id, r.col)) {
        ESP_UTILS_LOGI("Board (%s) chose column %d in %d ms: depth %d, %u positions%s", level_name(ui.level), r.col,
                       (int)(took / 1000), r.depth, (unsigned)r.nodes, r.forced ? ", a win or a block" : "");
    }
}

void log_game_over(void)
{
    const Game &g = s->ui.game;
    if (!g.over()) {
        s->logged_over = false;
        return;
    }
    if (s->logged_over) {
        return;
    }
    s->logged_over = true;
    if (g.result == Result::DRAW) {
        ESP_UTILS_LOGI("Game over: a draw after %d moves", g.count());
    } else {
        ESP_UTILS_LOGI("Game over: %s wins after %d moves (%d discs in the line)", player_name(g.winner), g.count(),
                       popcount(g.win_cells));
    }
}

void tick_cb(lv_timer_t *t)
{
    (void)t;
    if (s == nullptr) {
        return;
    }
    // Under the control panel the game stands still and draws nothing of its own.
    if (control_panel_shown()) {
        return;
    }
    uint32_t now = clock_ms();
    take_answer();
    s->ui.tick(now);
    if (s->ui.wants_move()) {
        post_job();
    }
    refresh();
    log_game_over();
    if (s->ui.changes != s->saved_changes) {
        save_now();
    }
}

void keys_cb(lv_timer_t *t)
{
    (void)t;
    if (s == nullptr) {
        return;
    }
    if (!s->keys_started) {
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
        // The level each key has now counts as released (the power key's resting level depends on the board).
        for (int i = 0; i < 3; i++) {
            s->debounce[i].start(gpio_get_level(KEY_GPIO[i]));
        }
        s->keys.reset();
        s->keys_started = true;
        return;
    }
    uint32_t now = clock_ms();
    bool down[3];
    for (int i = 0; i < 3; i++) {
        s->debounce[i].update(gpio_get_level(KEY_GPIO[i]));
        // The key that turned the screen or the board on reads as up until it is released, and every key reads
        // as up while the control panel is open (screen_idle).
        down[i] = screen_idle_key_level((int)KEY_GPIO[i], s->debounce[i].pressed());
    }
    KeyOut o = s->keys.update(down, now);
    if (!o.left && !o.right && !o.select && !o.menu) {
        return;
    }
    Screen before = s->ui.screen;
    s->ui.keys(o, now);
    if (s->ui.screen != before) {
        ESP_UTILS_LOGI("%s", (s->ui.screen == Screen::MENU) ? "The menu" : "The game");
    }
    refresh();
    if (s->ui.changes != s->saved_changes) {
        save_now();
    }
}

/* ---------- open and close ---------- */

void stop_timers(void)
{
    lv_timer_t **timers[] = {&s_tick, &s_keys_timer};
    for (lv_timer_t **t : timers) {
        if (*t != nullptr) {
            lv_timer_delete(*t);
            *t = nullptr;
        }
    }
}

bool build_ui(lv_obj_t *screen)
{
    s_screen = screen;
    lv_obj_set_style_bg_color(screen, lv_color_hex(C_BG), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    lv_obj_remove_flag(screen, LV_OBJ_FLAG_SCROLLABLE);
    if (!s_have_buffers) {
        s_have_buffers = esp_brookesia::apps::video::player_lend_buffers(&s_buffers);
    }
    if (!s_have_buffers || (s_buffers.frames[0] == nullptr) ||
        (s_buffers.frame_bytes < (size_t)SCREEN * SCREEN * sizeof(uint16_t))) {
        ESP_UTILS_LOGE("No lent frame for the screen: 4 in a Row cannot draw");
        lv_obj_t *label = lv_label_create(screen);
        lv_label_set_text(label, "4 in a Row needs the video memory.\nClose the video and open it again.");
        lv_obj_set_style_text_color(label, lv_color_white(), 0);
        lv_obj_center(label);
        return false;
    }
    s_frame = s_buffers.frames[0];
    s_dsc = {};
    s_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    s_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    s_dsc.header.w = SCREEN;
    s_dsc.header.h = SCREEN;
    s_dsc.header.stride = SCREEN * sizeof(uint16_t);
    s_dsc.data_size = SCREEN * SCREEN * sizeof(uint16_t);
    s_dsc.data = (const uint8_t *)s_frame;
    s_image = lv_image_create(screen);
    lv_obj_set_pos(s_image, 0, 0);
    lv_obj_set_size(s_image, SCREEN, SCREEN);
    lv_image_set_src(s_image, &s_dsc);
    return true;
}

} // namespace

DropFour *DropFour::_instance = nullptr;

DropFour *DropFour::requestInstance(bool use_status_bar, bool use_navigation_bar)
{
    if (_instance == nullptr) {
        _instance = new DropFour(use_status_bar, use_navigation_bar);
    }
    return _instance;
}

DropFour::DropFour(bool use_status_bar, bool use_navigation_bar):
    App(APP_NAME, &esp_brookesia_app_icon_launcher_drop_four_112_112, true, use_status_bar, use_navigation_bar)
{
}

DropFour::~DropFour()
{
}

bool DropFour::run(void)
{
    orientation_lock(UPRIGHT);
    if (s == nullptr) {
        void *mem = heap_caps_calloc(1, sizeof(State), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        ESP_UTILS_CHECK_NULL_RETURN(mem, false, "No memory for the game");
        s = new (mem) State();
    } else {
        s->~State();
        new (s) State();
    }
    char text[SETTINGS_STR_MAX];
    settings_get_str(NVS_NAMESPACE, NVS_KEY, text, sizeof(text));
    Mode mode;
    Level level;
    Game game;
    bool had = load_text(text, &mode, &level, &game);
    uint32_t now = clock_ms();
    s->ui.begin(mode, level, game, now);
    s->saved_changes = s->ui.changes;
    bool drawn = build_ui(lv_screen_active());
    think_ready();
    s_tick = lv_timer_create(tick_cb, TICK_MS, nullptr);
    s_keys_timer = lv_timer_create(keys_cb, KEY_POLL_MS, nullptr);
    if (drawn) {
        s->shown = build_scene(s->ui);
        refresh(true, false);
    }
    ESP_UTILS_LOGI("Open: %s, %s, %s (PSRAM free %u, largest block %u, internal free %u)",
                   (mode == Mode::VS_BOARD) ? "vs Board" : "two players", level_name(level),
                   had ? (game.count() ? "a game in progress" : "no game in progress") : "nothing saved",
                   (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                   (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM),
                   (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    return true;
}

bool DropFour::back(void)
{
    ESP_UTILS_CHECK_FALSE_RETURN(notifyCoreClosed(), false, "Notify core closed failed");
    return true;
}

bool DropFour::close(void)
{
    stop_timers();
    orientation_unlock();
    if (s != nullptr) {
        s->ui.settle(clock_ms());
        save_now();
    }
    if (s_have_buffers) {
        esp_brookesia::apps::video::player_return_buffers();
        s_have_buffers = false;
    }
    s_frame = nullptr;
    // The objects go with the app's screen, which Brookesia deletes after this returns.
    s_screen = nullptr;
    s_image = nullptr;
    ESP_UTILS_LOGI("Close (PSRAM free %u, largest block %u)", (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                   (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
    return true;
}

bool DropFour::pause(void)
{
    // A disc still falling lands now, so nothing is half done when the app comes back.
    if (s != nullptr) {
        s->ui.settle(clock_ms());
        save_now();
    }
    if (s_tick != nullptr) {
        lv_timer_pause(s_tick);
    }
    if (s_keys_timer != nullptr) {
        lv_timer_pause(s_keys_timer);
    }
    orientation_unlock();
    return true;
}

bool DropFour::resume(void)
{
    orientation_lock(UPRIGHT);
    if (s != nullptr) {
        s->keys_started = false;
        refresh(true, false);
    }
    if (s_tick != nullptr) {
        lv_timer_resume(s_tick);
    }
    if (s_keys_timer != nullptr) {
        lv_timer_resume(s_keys_timer);
    }
    return true;
}

ESP_UTILS_REGISTER_PLUGIN_WITH_CONSTRUCTOR(systems::base::App, DropFour, APP_NAME, []()
{
    return std::shared_ptr<DropFour>(DropFour::requestInstance(), [](DropFour * p) {});
})

} // namespace esp_brookesia::apps
