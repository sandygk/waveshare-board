#include <cstdint>
#include <cstdio>
#include <cstring>
#include <new>
#include "lvgl.h"
#include "bsp/esp-bsp.h"
#include "driver/gpio.h"
#include "esp_heap_caps.h"
#include "esp_jpeg_dec.h"
#include "esp_log.h"
#include "esp_lv_adapter.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "esp_brookesia.hpp"
#ifdef ESP_UTILS_LOG_TAG
#   undef ESP_UTILS_LOG_TAG
#endif
#define ESP_UTILS_LOG_TAG "BS:Poker"
#include "esp_lib_utils.h"
#include "aerials_keys.hpp"
#include "control_panel.hpp"
#include "panel_levels.hpp"
#include "orientation.hpp"
#include "screen_idle.hpp"
#include "settings_store.hpp"
#include "stack_watch.hpp"
#include "video_player.hpp"
#include "poker_anim.hpp"
#include "poker_art.hpp"
#include "poker_bubble.hpp"
#include "poker_menu.hpp"
#include "poker_felt.hpp"
#include "poker_keys.hpp"
#include "poker_open.hpp"
#include "poker_layout.hpp"
#include "poker_rules.hpp"
#include "poker_ai.hpp"
#include "poker_pile.hpp"
#include "poker_save.hpp"
#include "poker_view.hpp"
#include "poker_wins.hpp"
#include "esp_brookesia_app_poker.hpp"

#define APP_NAME "Poker"

using esp_brookesia::apps::aerials::KeyDebounce;
using namespace poker;

LV_IMG_DECLARE(esp_brookesia_app_icon_launcher_poker_112_112);
LV_IMG_DECLARE(poker_crown_60);
LV_FONT_DECLARE(poker_font_bold_22);
LV_FONT_DECLARE(poker_font_bold_20);
LV_FONT_DECLARE(poker_font_bold_18);
LV_FONT_DECLARE(poker_font_black_20);
LV_FONT_DECLARE(poker_font_black_18);
LV_FONT_DECLARE(poker_font_black_28);
LV_FONT_DECLARE(poker_font_rank_34);
LV_FONT_DECLARE(poker_font_bold_24);
LV_FONT_DECLARE(poker_font_bold_26);
LV_FONT_DECLARE(poker_font_black_32);

namespace esp_brookesia::apps {

namespace {

// Sandy's felt picture, kept on the card until it may go in the repo (a baseline JPEG, 480x480, under the
// player's 128 KB read slot). Without it the table is the base color with the vignette.
constexpr const char *FELT_PATH = BSP_SD_MOUNT_POINT "/poker/felt.jpg";
constexpr const char *NVS_NAMESPACE = "poker";
constexpr const char *NVS_KEY_MATCH = "match";
constexpr const char *NVS_KEY_WINS = "wins";
constexpr uint32_t KEY_POLL_MS = 20;
constexpr uint32_t TICK_MS = 15;  // the motion's frame (LVGL draws every 15 ms at most)
// The keys are on the top edge in the board's normal orientation: Poker holds the screen there, so the tabs
// stay under their keys whichever way the board is held.
constexpr orientation::Rotation KEYS_ON_TOP = orientation::ROT_0;
const char *KEYS_TAG = "Buttons";

struct KeyPin {
    gpio_num_t gpio;
    Key key;
};
// The same keys as Aerials and the Timer: GPIO0 and GPIO18 read 0 when pressed; GPIO16 is the power key,
// whose resting level is taken at the first poll.
constexpr KeyPin KEYS[3] = {
    {GPIO_NUM_0, Key::FIRST},
    {GPIO_NUM_16, Key::MIDDLE},
    {GPIO_NUM_18, Key::LAST},
};

/* ---------- the opponent's thinking, on a task of its own ---------- */

// The 300 random finishes take a while on the board, so they run here, off the LVGL task: the screen keeps
// drawing (the "…" bubble) while the opponent thinks. Started at the first open and kept, like the Timer's
// drawer; its stack is in PSRAM and it writes no flash.
constexpr uint32_t THINK_STACK = 6144;
constexpr UBaseType_t THINK_PRIORITY = 1;  // under the LVGL task

struct Thinker {
    TaskHandle_t task = nullptr;
    portMUX_TYPE lock = portMUX_INITIALIZER_UNLOCKED;
    // posted by the LVGL task
    Game job;
    uint32_t job_id = 0;
    bool has_job = false;
    // written by the task
    Game work;
    Decision result;
    Rng after;
    uint32_t done_id = 0;
    int64_t took_us = 0;
};

Thinker s_think;

void think_task(void *arg)
{
    (void)arg;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        for (;;) {
            uint32_t id = 0;
            taskENTER_CRITICAL(&s_think.lock);
            bool have = s_think.has_job;
            if (have) {
                s_think.work = s_think.job;
                id = s_think.job_id;
                s_think.has_job = false;
            }
            taskEXIT_CRITICAL(&s_think.lock);
            if (!have) {
                break;
            }
            int64_t t0 = esp_timer_get_time();
            Decision d = ai_decide(s_think.work);
            int64_t took = esp_timer_get_time() - t0;
            taskENTER_CRITICAL(&s_think.lock);
            s_think.result = d;
            s_think.after = s_think.work.rng;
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
    if (xTaskCreatePinnedToCoreWithCaps(think_task, "poker_think", THINK_STACK, nullptr, THINK_PRIORITY,
                                        &s_think.task, tskNO_AFFINITY, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        s_think.task = nullptr;
        ESP_UTILS_LOGW("Could not start the opponent's task: it thinks on the LVGL task");
        return false;
    }
    return true;
}

/* ---------- state ---------- */

struct TabObj {
    lv_obj_t *box = nullptr;
    lv_obj_t *label = nullptr;
};

struct RowObj {
    lv_obj_t *coin = nullptr;
    lv_obj_t *word_shadow = nullptr;
    lv_obj_t *word = nullptr;
    lv_obj_t *num_shadow = nullptr;
    lv_obj_t *num = nullptr;
};

// A card: its back picture and its face (a white box with the rank and the suit). Its motion: dealt from the deal
// point (then turned up), turned over in place, or collected back to the deal point at a new hand.
struct CardObj {
    lv_obj_t *box = nullptr;
    lv_obj_t *rank = nullptr;
    lv_obj_t *suit = nullptr;
    lv_obj_t *back = nullptr;
    enum Mode : uint8_t { REST, DEAL, COLLECT, FLIP } mode = REST;
    uint32_t t0 = 0;
    CardView rest;   // what it shows at its place (after its motion)
    CardView from;   // COLLECT, FLIP: what it showed before
    bool gone = false;  // collected, until it is dealt again
};

// A bubble is one picture (box, tail and text drawn together, poker_bubble.hpp): it grows in from its tail when
// it says something new and fades when it goes.
struct BubbleObj {
    lv_obj_t *img = nullptr;
    uint8_t *buf = nullptr;  // BUBBLE_PIC_BYTES of the lent slot
    lv_image_dsc_t dsc = {};
    BubbleBox drawn;         // what buf holds
    bool have = false;
    enum State : uint8_t { HIDDEN, POP, SHOWN, FADE } st = HIDDEN;
    uint32_t t0 = 0;
};

// A count (your stack, the opponent's, the pot): the number it shows moves with the chips; at 0 the coin and the
// number fade out, above 0 they fade back in; a bump makes it 1.15x for a moment.
struct CountShow {
    int value = 0;
    int last = 0;          // the last number above 0 (shown while it fades out)
    float opa = 0;         // 0 to 1
    uint32_t opa_ms = 0;   // when opa last moved
    uint32_t bump_until = 0;
    bool bumped = false;   // painted bumped
    bool dirty = true;
};

struct ChipFly {
    lv_obj_t *img = nullptr;
    bool on = false;
    uint8_t to = 0;
    int amount = 0;
    bool bump = false;
    uint32_t t0 = 0;
    uint32_t dur = 0;
    float sx = 0, sy = 0, ex = 0, ey = 0;
    int8_t pile = -1;  // the target's pile once it lands, -1: not a player's
};
constexpr int FLY_CHIPS = 12;

struct PlusObj {
    lv_obj_t *label = nullptr;
    lv_obj_t *shadow = nullptr;
    bool on = false;
    uint32_t t0 = 0;
    int opa = -1;  // painted
};

// Frame counts while something moves, for the log (frames, the worst gap between two, the render time).
struct FrameStats {
    bool on = false;
    uint32_t frames = 0;
    uint32_t first = 0;
    uint32_t last = 0;
    uint32_t worst = 0;
    int64_t render_start = 0;
    int64_t render_sum = 0;
    int64_t render_worst = 0;
};

// Read slot 3: the plan being played and the game the animation test puts back.
struct SlotThree {
    Plan plan;
    Game test_saved;
};
static_assert(sizeof(SlotThree) <= 128 * 1024, "the plan fits one read slot");

#ifdef CONFIG_POKER_ANIM_TEST
constexpr bool ANIM_TEST = true;
#else
constexpr bool ANIM_TEST = false;
#endif

enum BannerState : uint8_t { S_BANNER_OFF, S_BANNER_IN, S_BANNER_ON, S_BANNER_SWEEP, S_BANNER_OUT };

struct State {
    Game game;
    Fonts fonts;

    // The player's buffers, lent while Poker is open (no video plays): frame 0 holds the table, frame 1 the
    // spotlight (after the first frame), read slot 0 the JPEG while it decodes and then the banner, slot 1 the
    // small pictures, the two bubbles and the glint, slot 2 a line for the blur and then the halo, slot 3 the plan.
    video::LentBuffers buffers = {};
    bool have_buffers = false;
    lv_image_dsc_t felt = {};
    lv_image_dsc_t back = {};
    lv_image_dsc_t coin = {};
    lv_image_dsc_t suits[4] = {};
    bool art = false;
    SlotThree *three = nullptr;

    lv_obj_t *screen = nullptr;
    lv_obj_t *table = nullptr;
    lv_obj_t *slots[5] = {};
    TabObj tabs[3];
    RowObj rows[3];         // by Spot: 0 you, 1 the opponent, 2 the pot
    CountShow counts[3];
    char pot_word[24] = "";
    bool pot_word_shown = false;  // what the last pot row painted (pot_word_log)
    lv_obj_t *spot = nullptr;
    lv_image_dsc_t spot_dsc = {};
    enum SpotState : uint8_t { SPOT_OFF, SPOT_IN, SPOT_ON, SPOT_OUT } spot_st = SPOT_OFF;
    uint32_t spot_t0 = 0;
    PlusObj plus[2];
    CardObj cards[9];
    ChipFly fly[FLY_CHIPS];
    // The stacks' piles (poker_pile.hpp): PILE_MAX chips each, the first pile_n shown.
    lv_obj_t *pile[2][PILE_MAX] = {};
    int pile_n[2] = {};
    // The match end's crown on the winner's pile, its glint, and the match win's halo (poker_pile.hpp).
    lv_obj_t *crown = nullptr;
    lv_obj_t *glint = nullptr;
    lv_obj_t *halo = nullptr;
    lv_image_dsc_t glint_dsc = {};
    lv_image_dsc_t halo_dsc = {};
    bool crown_on = false;
    int crown_who = 0;
    uint32_t crown_t0 = 0;
    int crown_bx = 0;  // its base center when in
    int crown_by = 0;
    int crown_rot = -1;  // painted (0.1 degree)
    int crown_dy = -1;
    bool glint_on = false;
    bool halo_on = false;
    uint32_t halo_t0 = 0;
    FrameStats crown_stats;  // the crown's entrance and glint
    uint32_t tick_prev = 0;  // the last tick, to log when the LVGL task was held up
    lv_obj_t *banner = nullptr;
    BubbleObj bubbles[2];
    lv_obj_t *dots[3] = {};
    lv_image_dsc_t dot_dsc = {};
    bool dots_on = false;
    BubbleBox dots_box;
    uint32_t dots_since = 0;
    uint32_t dots_frame = 0;

    // The result banner in the pot's place (one picture, drawn into read slot 0 once the felt is decoded, with a
    // copy of its colors after it for the match win's sweep).
    uint8_t *banner_buf = nullptr;
    uint16_t *banner_orig = nullptr;
    lv_image_dsc_t banner_dsc = {};
    BannerBox banner_drawn;
    bool banner_have = false;
    BannerState banner_st = S_BANNER_OFF;
    uint32_t banner_t0 = 0;
    bool banner_sweep_next = false;

    // The tabs: shown while it is your move (and for Deal), slid up out of view otherwise.
    TabView tab_views[3];
    float tab_off = -TABS_HIDE;
    float tab_from = -TABS_HIDE;
    float tab_to = -TABS_HIDE;
    uint32_t tab_t0 = 0;

    // The plan being played (s.three->plan): keys wait and the game's timers hold until it ends.
    bool playing = false;
    uint32_t play_t0 = 0;
    int play_next = 0;
    bool new_hand_plan = false;
    FrameStats stats;
    FrameStats sweep_stats;  // the new hand's sweep
    uint32_t sweep_t0 = 0;
    int sweep_cards = 0;

    // The animation test (CONFIG_POKER_ANIM_TEST): a match end played from the table, then the real game back.
    bool test_on = false;
    bool test_won = false;
    FrameStats test_stats;

    // The victory tally (poker_wins.hpp): each player's crown and count on the table, and the menu over the
    // dimmed table (First and Last together) with its panel.
    Wins wins;
    char wins_saved[SAVE_MAX] = "";
    lv_image_dsc_t tally_dsc = {};
    lv_image_dsc_t panel_crown_dsc = {};
    lv_obj_t *tally_crown[2] = {};
    lv_obj_t *tally_shadow[2] = {};
    lv_obj_t *tally_num[2] = {};
    Menu menu;
    lv_obj_t *panel = nullptr;
    lv_obj_t *panel_title = nullptr;
    lv_obj_t *panel_crown[2] = {};
    lv_obj_t *panel_num[2] = {};
    lv_obj_t *panel_name[2] = {};
    lv_obj_t *dim = nullptr;
    float dim_opa = 0;     // 0 to 1 of MENU_DIM_OPA
    float dim_to = 0;
    uint32_t dim_ms = 0;

    KeyDebounce debounce[3];
    PokerKeys keys{ANIM_TEST};
    bool keys_started = false;
    lv_timer_t *tick = nullptr;
    lv_timer_t *keys_timer = nullptr;
    bool start_pending = false;
    bool started = false;

    int flash_tab = -1;
    uint32_t flash_until = 0;
    uint32_t wait_id = 0;      // the wait being timed
    uint32_t wait_since = 0;
    bool wait_posted = false;
    uint32_t job = 0;          // the thinker job for it; ids never repeat, so an old decision is never used
    uint32_t job_seq = 0;
    char saved[SAVE_MAX] = "";

    // The open: the panel keeps the screen before Poker (the launcher) until the whole table is ready, then the
    // first frame goes out in one step through the player's still path, as Album Clock's photos do.
    lv_display_t *disp = nullptr;
    bool held = false;       // LVGL's flushes are off (dummy draw) until the first frame is out
    int64_t open_us = 0;     // when run() started
    int64_t ui_us = 0;       // the objects made (in run())
    int64_t tick_us = 0;     // the first tick (start())
    int64_t lend_us = 0;     // the buffers lent
    int64_t felt_us = 0;     // the felt decoded and the table made
    int64_t art_us = 0;      // the small pictures drawn
    int64_t think_us = 0;    // the opponent's task ready
    int64_t match_us = 0;    // the match read from NVS
    int64_t render_us = 0;   // the table laid out
};

State s;

// Poker's clock: it stands still while the control panel is on screen, so the waits and the animations pick up
// where they were when it closes.
control_panel::PauseClock s_clock;

uint32_t now_ms(void)
{
    return s_clock.now(lv_tick_get(), control_panel_shown());
}

void log_memory(const char *when)
{
    ESP_UTILS_LOGI("Memory %s: PSRAM free %u (largest block %u), internal free %u (largest block %u)", when,
                   (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                   (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM),
                   (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                   (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
}

/* ---------- the table and the small pictures ---------- */

// Decodes the felt JPEG into out (480x480 RGB565). False when there is no file or it is not a 480x480 baseline
// JPEG that fits the read slot.
bool decode_felt(uint16_t *out)
{
    int64_t t0 = esp_timer_get_time();
    FILE *f = fopen(FELT_PATH, "rb");
    if (f == nullptr) {
        ESP_UTILS_LOGI("No %s: a plain table", FELT_PATH);
        return false;
    }
    long size = -1;
    if (fseek(f, 0, SEEK_END) == 0) {
        size = ftell(f);
        fseek(f, 0, SEEK_SET);
    }
    if ((size <= 0) || ((size_t)size > s.buffers.slot_bytes)) {
        ESP_UTILS_LOGW("Skipping %s: %ld bytes (the read slot holds %u)", FELT_PATH, size, (unsigned)s.buffers.slot_bytes);
        fclose(f);
        return false;
    }
    uint8_t *in = s.buffers.slots[0];
    size_t got = fread(in, 1, (size_t)size, f);
    fclose(f);
    int64_t t_read = esp_timer_get_time();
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
    if (ok && ((info.width != SCREEN) || (info.height != SCREEN))) {
        ok = false;
        why = "not 480x480";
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
    if (ok) {
        ESP_UTILS_LOGI("Felt %s (%ld bytes) read in %d ms, decoded in %d ms", FELT_PATH, size, (int)((t_read - t0) / 1000),
                       (int)((esp_timer_get_time() - t_read) / 1000));
    } else {
        ESP_UTILS_LOGW("Could not use %s: %s", FELT_PATH, why);
    }
    return ok;
}

void set_dsc(lv_image_dsc_t &d, lv_color_format_t cf, int w, int h, const uint8_t *data, uint32_t bytes, uint32_t stride)
{
    d = {};
    d.header.magic = LV_IMAGE_HEADER_MAGIC;
    d.header.cf = cf;
    d.header.w = w;
    d.header.h = h;
    d.header.stride = stride;
    d.data_size = bytes;
    d.data = data;
}

uint8_t *take(uint8_t *&p, size_t bytes)
{
    uint8_t *at = p;
    p += (bytes + 63) & ~(size_t)63;
    return at;
}

// The table into frame 0 and the small pictures into read slot 1, once per open. Nothing is allocated.
void draw_pictures(void)
{
    int64_t t0 = esp_timer_get_time();
    uint16_t *px = s.buffers.frames[0];
    bool texture = decode_felt(px);
    compose_felt(px, SCREEN, SCREEN, texture, FELT_LOOK, (uint16_t *)s.buffers.slots[2]);
    set_dsc(s.felt, LV_COLOR_FORMAT_RGB565, SCREEN, SCREEN, (const uint8_t *)px, SCREEN * SCREEN * 2, SCREEN * 2);
    int64_t t1 = esp_timer_get_time();
    s.felt_us = t1 - t0;

    uint8_t *p = s.buffers.slots[1];
    uint8_t *back = take(p, CARD_W * CARD_H * 3);
    draw_card_back((uint16_t *)back, back + CARD_W * CARD_H * 2);
    set_dsc(s.back, LV_COLOR_FORMAT_RGB565A8, CARD_W, CARD_H, back, CARD_W * CARD_H * 3, CARD_W * 2);
    uint8_t *coin = take(p, CHIP_PIC * CHIP_PIC * 3);
    draw_chip((uint16_t *)coin, coin + CHIP_PIC * CHIP_PIC * 2);
    set_dsc(s.coin, LV_COLOR_FORMAT_RGB565A8, CHIP_PIC, CHIP_PIC, coin, CHIP_PIC * CHIP_PIC * 3, CHIP_PIC * 2);
    for (int i = 0; i < 4; i++) {
        int w = suit_width(i, SUIT_H);
        uint8_t *a8 = take(p, (size_t)w * SUIT_H);
        draw_suit(i, SUIT_H, a8);
        set_dsc(s.suits[i], LV_COLOR_FORMAT_A8, w, SUIT_H, a8, w * SUIT_H, w);
    }
    for (BubbleObj &b : s.bubbles) {
        b.buf = take(p, BUBBLE_PIC_BYTES);
        b.have = false;
    }
    uint8_t *dot = take(p, DOT * DOT);
    draw_dot(dot);
    set_dsc(s.dot_dsc, LV_COLOR_FORMAT_A8, DOT, DOT, dot, DOT * DOT, DOT);
    // Read slot 0 held the JPEG only while it decoded: now the banner and the copy of its colors.
    s.banner_buf = s.buffers.slots[0];
    s.banner_orig = (uint16_t *)(s.buffers.slots[0] + ((BANNER_PIC_BYTES + 63) & ~(size_t)63));
    s.banner_have = false;
    s.three = new (s.buffers.slots[3]) SlotThree();
    uint8_t *tally = take(p, TALLY_CROWN_W * TALLY_CROWN_H * 4);
    scale_crown(poker_crown_60.data, TALLY_CROWN_W, tally);
    mute_crown(tally, TALLY_CROWN_W * TALLY_CROWN_H);
    set_dsc(s.tally_dsc, LV_COLOR_FORMAT_ARGB8888, TALLY_CROWN_W, TALLY_CROWN_H, tally, TALLY_CROWN_W * TALLY_CROWN_H * 4,
            TALLY_CROWN_W * 4);
    uint8_t *panel_crown = take(p, PANEL_CROWN_W * PANEL_CROWN_H * 4);
    scale_crown(poker_crown_60.data, PANEL_CROWN_W, panel_crown);
    set_dsc(s.panel_crown_dsc, LV_COLOR_FORMAT_ARGB8888, PANEL_CROWN_W, PANEL_CROWN_H, panel_crown,
            PANEL_CROWN_W * PANEL_CROWN_H * 4, PANEL_CROWN_W * 4);
    uint8_t *glint = take(p, GLINT_PIC * GLINT_PIC);
    draw_glint(glint);
    set_dsc(s.glint_dsc, LV_COLOR_FORMAT_A8, GLINT_PIC, GLINT_PIC, glint, GLINT_PIC * GLINT_PIC, GLINT_PIC);
    // Read slot 2 held a line of the felt's blur only while the felt was made: now the halo.
    static_assert(HALO_W * HALO_H <= 128 * 1024, "the halo fits one read slot");
    draw_halo(s.buffers.slots[2]);
    set_dsc(s.halo_dsc, LV_COLOR_FORMAT_A8, HALO_W, HALO_H, s.buffers.slots[2], HALO_W * HALO_H, HALO_W);
    s.art = true;
    s.art_us = esp_timer_get_time() - t1;
    ESP_UTILS_LOGI("Table %s in %d ms, cards, coin and suits in %d ms (%u bytes of the lent slot)",
                   texture ? "with the felt" : "plain", (int)((t1 - t0) / 1000),
                   (int)((esp_timer_get_time() - t1) / 1000), (unsigned)(p - s.buffers.slots[1]));
}

/* ---------- objects ---------- */

lv_obj_t *plain_obj(lv_obj_t *parent)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    return o;
}

lv_obj_t *plain_label(lv_obj_t *parent)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_remove_style_all(l);
    lv_label_set_text(l, "");
    lv_obj_add_flag(l, LV_OBJ_FLAG_HIDDEN);
    return l;
}

lv_obj_t *plain_image(lv_obj_t *parent)
{
    lv_obj_t *i = lv_image_create(parent);
    lv_obj_remove_style_all(i);
    lv_obj_add_flag(i, LV_OBJ_FLAG_HIDDEN);
    return i;
}

void show(lv_obj_t *o, bool on)
{
    if (on) {
        lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
    }
}

RowObj make_row(lv_obj_t *parent)
{
    RowObj r;
    r.coin = plain_image(parent);
    lv_image_set_pivot(r.coin, CHIP_PIC / 2, CHIP_PIC / 2);
    r.word_shadow = plain_label(parent);
    r.word = plain_label(parent);
    r.num_shadow = plain_label(parent);
    r.num = plain_label(parent);
    return r;
}


// The objects, back to front: the felt, the board's five slots, the counts and the piles, the spotlight,
// the tally, the halo, the cards, the crown and its glint, the +N, the bubbles, the dim, the menu panel, the tabs, the banner, the flying
// chips on top.
void build_ui(lv_obj_t *screen)
{
    s.screen = screen;
    lv_obj_set_style_bg_color(screen, lv_color_hex(FELT_BASE), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    lv_obj_remove_flag(screen, LV_OBJ_FLAG_SCROLLABLE);
    s.table = plain_image(screen);
    lv_obj_set_pos(s.table, 0, 0);
    for (int i = 0; i < 5; i++) {
        lv_obj_t *o = plain_obj(screen);
        int x;
        int y;
        card_spot(2 + i, &x, &y);
        lv_obj_set_pos(o, x, y);
        lv_obj_set_size(o, CARD_W, CARD_H);
        lv_obj_set_style_radius(o, CARD_RADIUS, 0);
        lv_obj_set_style_bg_color(o, lv_color_hex(COMM_SLOT), 0);
        lv_obj_set_style_bg_opa(o, COMM_OPA, 0);
        s.slots[i] = o;
    }
    // The counts under the cards (Sandy, 2026-12-03): a card in flight (a deal, the new hand's sweep) passes over
    // the pot and both stacks. At rest no card covers a count.
    s.rows[1] = make_row(screen);
    s.rows[0] = make_row(screen);
    s.rows[2] = make_row(screen);
    // The piles over the counts' rows, under the spotlight (the match loss dims the stacks).
    for (auto &pile : s.pile) {
        for (lv_obj_t *&c : pile) {
            c = plain_image(screen);
        }
    }
    // The tally at the right of each player's chips' row, under the spotlight and the dim like the stacks.
    for (int i = 0; i < 2; i++) {
        s.tally_crown[i] = plain_image(screen);
        s.tally_shadow[i] = plain_label(screen);
        s.tally_num[i] = plain_label(screen);
    }
    s.spot = plain_image(screen);
    lv_obj_set_pos(s.spot, 0, 0);
    lv_obj_set_style_image_recolor(s.spot, lv_color_hex(0x000000), 0);
    lv_obj_set_style_image_recolor_opa(s.spot, LV_OPA_COVER, 0);
    // The match win's halo behind the banner (over the felt and the counts, under the cards).
    s.halo = plain_image(screen);
    lv_obj_set_pos(s.halo, HALO_X, HALO_Y);
    lv_obj_set_style_image_recolor(s.halo, lv_color_hex(HALO_COLOR), 0);
    lv_obj_set_style_image_recolor_opa(s.halo, LV_OPA_COVER, 0);
    for (CardObj &c : s.cards) {
        c.back = plain_image(screen);
        lv_image_set_pivot(c.back, CARD_W / 2, CARD_H / 2);
        c.box = plain_obj(screen);
        lv_obj_set_size(c.box, CARD_W, CARD_H);
        lv_obj_set_style_radius(c.box, CARD_RADIUS, 0);
        // The winning cards' ring: 3 px of gold inside the card's edge (an outline pulled in by its width).
        lv_obj_set_style_outline_color(c.box, lv_color_hex(GOLD), 0);
        lv_obj_set_style_outline_pad(c.box, -WIN_OUTLINE, 0);
        lv_obj_set_style_transform_pivot_x(c.box, CARD_W / 2, 0);
        lv_obj_set_style_transform_pivot_y(c.box, CARD_H / 2, 0);
        c.rank = plain_label(c.box);
        lv_obj_set_style_text_letter_space(c.rank, -1, 0);
        c.suit = plain_image(c.box);
        lv_obj_set_style_image_recolor_opa(c.suit, LV_OPA_COVER, 0);
    }
    // The match end's crown over the cards and the spotlight (it stays bright), and its glint.
    s.crown = plain_image(screen);
    lv_image_set_pivot(s.crown, CROWN_BASE_X, CROWN_BASE_Y);
    s.glint = plain_image(screen);
    lv_image_set_pivot(s.glint, GLINT_PIC / 2, GLINT_PIC / 2);
    lv_obj_set_style_image_recolor(s.glint, lv_color_hex(0xffffff), 0);
    lv_obj_set_style_image_recolor_opa(s.glint, LV_OPA_COVER, 0);
    for (PlusObj &p : s.plus) {
        p.shadow = plain_label(screen);
        p.label = plain_label(screen);
    }
    for (BubbleObj &b : s.bubbles) {
        b.img = plain_image(screen);
    }
    for (lv_obj_t *&d : s.dots) {
        d = plain_image(screen);
        lv_obj_set_style_image_recolor_opa(d, LV_OPA_COVER, 0);
    }
    s.dim = plain_obj(screen);
    lv_obj_set_pos(s.dim, 0, 0);
    lv_obj_set_size(s.dim, SCREEN, SCREEN);
    lv_obj_set_style_bg_color(s.dim, lv_color_hex(0x000000), 0);
    s.panel = plain_obj(screen);
    lv_obj_set_pos(s.panel, PANEL_X, PANEL_Y);
    lv_obj_set_size(s.panel, PANEL_W, PANEL_H);
    lv_obj_set_style_radius(s.panel, PANEL_RADIUS, 0);
    lv_obj_set_style_bg_color(s.panel, lv_color_hex(0xffffff), 0);
    lv_obj_set_style_bg_opa(s.panel, LV_OPA_COVER, 0);
    s.panel_title = plain_label(screen);
    for (int i = 0; i < 2; i++) {
        s.panel_crown[i] = plain_image(screen);
        s.panel_num[i] = plain_label(screen);
        s.panel_name[i] = plain_label(screen);
    }
    for (TabObj &t : s.tabs) {
        t.box = plain_obj(screen);
        lv_obj_set_style_radius(t.box, TAB_RADIUS, 0);
        t.label = plain_label(screen);
    }
    // On top (Sandy, 2026-12-03): the result banner over everything else, the flying chips over it.
    s.banner = plain_image(screen);
    for (ChipFly &f : s.fly) {
        f.img = plain_image(screen);
    }
}

void apply_text(lv_obj_t *l, const TextBox &t, uint8_t opa_scale = 255)
{
    if (!t.shown || (opa_scale == 0)) {
        show(l, false);
        return;
    }
    if (strcmp(lv_label_get_text(l), t.text) != 0) {
        lv_label_set_text(l, t.text);
    }
    lv_obj_set_style_text_font(l, s.fonts.f[t.font], 0);
    lv_obj_set_style_text_color(l, lv_color_hex(t.color), 0);
    lv_obj_set_style_text_opa(l, (lv_opa_t)(t.opa * opa_scale / 255), 0);
    if (t.clip_w > 0) {
        lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_CLIP);
        lv_obj_set_width(l, t.clip_w);
    } else {
        lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_width(l, LV_SIZE_CONTENT);
    }
    lv_obj_set_pos(l, t.x, t.y);
    show(l, true);
}

bool same_text(const TextBox &a, const TextBox &b)
{
    return (a.shown == b.shown) && (a.font == b.font) && (a.x == b.x) && (a.y == b.y) && (a.clip_w == b.clip_w) &&
           (a.color == b.color) && (a.opa == b.opa) && (strcmp(a.text, b.text) == 0);
}

/* ---------- the tabs ---------- */

void paint_tabs(void)
{
    int off = (int)lroundf(s.tab_off);
    for (int i = 0; i < 3; i++) {
        TabBox t = tab_box(s.fonts, s.tab_views[i], i, s.flash_tab == i);
        if (!t.shown || (off <= -TABS_HIDE)) {
            show(s.tabs[i].box, false);
            show(s.tabs[i].label, false);
            continue;
        }
        // The tab hangs from the top edge: its rounded top corners sit above the screen, so the visible top is
        // flat on the edge in every frame, and a press only makes it longer at the bottom.
        lv_obj_set_pos(s.tabs[i].box, t.x, -TAB_RADIUS + off);
        lv_obj_set_size(s.tabs[i].box, t.w, t.h + TAB_RADIUS);
        lv_obj_set_style_bg_color(s.tabs[i].box, lv_color_hex(t.bg), 0);
        lv_obj_set_style_bg_opa(s.tabs[i].box, t.opa, 0);
        show(s.tabs[i].box, true);
        t.label.y += off;
        apply_text(s.tabs[i].label, t.label);
    }
}

// The tabs slide down into view (down) or up out of it, from where they are now.
void tabs_slide(bool down, uint32_t now)
{
    float to = down ? 0.0f : -(float)TABS_HIDE;
    if (s.tab_to == to) {
        return;
    }
    s.tab_from = s.tab_off;
    s.tab_to = to;
    s.tab_t0 = now;
}

void tabs_frame(uint32_t now)
{
    if (s.tab_off == s.tab_to) {
        return;
    }
    float p = (float)(now - s.tab_t0) / TABS_SLIDE_MS;
    s.tab_off = (p >= 1) ? s.tab_to : s.tab_from + (s.tab_to - s.tab_from) * ease(p);
    paint_tabs();
}

/* ---------- the counts ---------- */

// The top left of count k's coin picture (CHIP_PIC square, the coin CHIP_PAD inside).
void coin_spot(int k, float *x, float *y)
{
    if (k == (int)Spot::POT) {
        int v = s.counts[k].value > 0 ? s.counts[k].value : (s.counts[k].last > 0 ? s.counts[k].last : 0);
        RowBox r = pot_row(s.fonts, s.pot_word, true, v);
        *x = (float)(r.coin_x - CHIP_PAD);
        *y = (float)(r.coin_y - CHIP_PAD);
        return;
    }
    *x = (float)(CHIPS_X - CHIP_PAD);
    *y = (float)((k == 0 ? ME_CHIPS_Y : OPP_CHIPS_Y) + (CHIPS_H - COIN) / 2 - CHIP_PAD);
}

// The pot's word, the label in the middle of the table that can say "All in": every change of what it says and
// every time it shows or goes is logged with the game around it (Sandy, 2026-12-03: to find on the board where
// an "All in" after a rematch comes from).
void pot_word_log(const char *what, const char *caller)
{
    const Game &g = s.game;
    ESP_UTILS_LOGI("Pot word %s \"%s\" (%s): stacks you %d, opponent %d; bets %d and %d; pot %d; hand %d, phase %d%s",
                   what, s.pot_word, caller, g.p[0].chips, g.p[1].chips, g.p[0].bet, g.p[1].bet, g.pot, g.hand,
                   (int)g.phase, s.playing ? ", a plan plays" : "");
}

void pot_word_set(const char *word, const char *caller)
{
    if (strcmp(word, s.pot_word) == 0) {
        return;
    }
    snprintf(s.pot_word, sizeof(s.pot_word), "%s", word);
    pot_word_log("set to", caller);
}

void paint_count(int k, uint32_t now)
{
    CountShow &c = s.counts[k];
    RowObj &o = s.rows[k];
    int num = (c.value > 0) ? c.value : c.last;
    uint8_t opa = (uint8_t)(c.opa * 255 + 0.5f);
    bool bump = (int32_t)(c.bump_until - now) > 0;
    c.bumped = bump;
    c.dirty = false;
    if (k == (int)Spot::POT) {
        bool shown = (opa > 0) && s.art && (s.pot_word[0] != '\0');
        if (shown != s.pot_word_shown) {
            s.pot_word_shown = shown;
            pot_word_log(shown ? "shown," : "hidden, was", "the pot row");
        }
    }
    if ((opa == 0) || !s.art) {
        for (lv_obj_t *l : {o.coin, o.word_shadow, o.word, o.num_shadow, o.num}) {
            show(l, false);
        }
        return;
    }
    RowBox r = (k == (int)Spot::POT) ? pot_row(s.fonts, s.pot_word, true, num) :
               chip_row(s.fonts, CHIPS_X, (k == 0) ? ME_CHIPS_Y : OPP_CHIPS_Y, "", true, num);
    float kx = bump ? BUMP : 1.0f;
    // The bump grows the row from the coin's middle (a stack) or the row's middle (the pot), as the page does.
    float px = (k == (int)Spot::POT) ? SCREEN / 2.0f : (float)(r.coin_x + COIN / 2);
    float py = r.coin_y + COIN / 2.0f;
    auto sx = [&](int x) { return (int)lroundf(px + (x - px) * kx); };
    if (bump) {
        // the number in black 32, its line centered where black 28's is
        for (TextBox *t : {&r.num, &r.num_shadow}) {
            int dy = t->y - r.num.y;
            t->font = F_BLACK32;
            t->x = sx(t->x);
            t->y = label_top(s.fonts.f[F_BLACK32], py - FONT_PX[F_BLACK32] * 1.15f / 2, FONT_PX[F_BLACK32] * 1.15f) + dy;
        }
        for (TextBox *t : {&r.word, &r.word_shadow}) {
            t->x = sx(t->x);
        }
    }
    apply_text(o.word_shadow, r.word_shadow, opa);
    apply_text(o.word, r.word, opa);
    lv_image_set_src(o.coin, &s.coin);
    lv_image_set_scale(o.coin, (uint32_t)lroundf(256 * kx));
    lv_obj_set_style_image_opa(o.coin, opa, 0);
    lv_obj_set_pos(o.coin, sx(r.coin_x + COIN / 2) - CHIP_PIC / 2, r.coin_y - CHIP_PAD);
    show(o.coin, k == (int)Spot::POT);  // a stack's coin is its pile's bottom chip (pile_show)
    apply_text(o.num_shadow, r.num_shadow, opa);
    apply_text(o.num, r.num, opa);
}

void set_count(int k, int value, bool fade, uint32_t now)
{
    CountShow &c = s.counts[k];
    if (value > 0) {
        c.last = value;
    }
    if ((c.value != value) || !fade) {
        c.dirty = true;
    }
    c.value = value;
    if (!fade) {
        c.opa = (value > 0) ? 1.0f : 0.0f;
    }
    c.opa_ms = now;
}

void counts_frame(uint32_t now)
{
    for (int k = 0; k < 3; k++) {
        CountShow &c = s.counts[k];
        float target = (c.value > 0) ? 1.0f : 0.0f;
        if (c.opa != target) {
            float step = (float)(now - c.opa_ms) / COUNT_FADE_MS;
            c.opa = (target > c.opa) ? fminf(target, c.opa + step) : fmaxf(target, c.opa - step);
            c.dirty = true;
        }
        c.opa_ms = now;
        bool bump = (int32_t)(c.bump_until - now) > 0;
        if (bump != c.bumped) {
            c.dirty = true;
        }
        if (c.dirty) {
            paint_count(k, now);
        }
    }
}

/* ---------- the cards ---------- */

void paint_card(int i, const CardView &v, int x, int y, float scale_x, float scale_y)
{
    CardObj &o = s.cards[i];
    bool board = (i >= 2) && (i < 7);
    if (board && (v.kind == CardKind::COMM)) {
        // the empty place: the slot under it shows
        show(o.back, false);
        show(o.box, false);
        return;
    }
    CardBox c = card_box(s.fonts, i, v);
    int sx = (int)lroundf(256 * fmaxf(0.02f, scale_x));
    int sy = (int)lroundf(256 * scale_y);
    switch (c.v.kind) {
    case CardKind::BACK:
        show(o.box, false);
        if (s.art) {
            lv_image_set_src(o.back, &s.back);
            lv_image_set_scale_x(o.back, (uint32_t)sx);
            lv_image_set_scale_y(o.back, (uint32_t)sy);
            lv_obj_set_pos(o.back, x, y);
            show(o.back, true);
        } else {
            show(o.back, false);
            lv_obj_set_style_bg_color(o.box, lv_color_hex(BACK_RED), 0);
            lv_obj_set_style_bg_opa(o.box, LV_OPA_COVER, 0);
            lv_obj_set_style_outline_width(o.box, 0, 0);
            lv_obj_set_pos(o.box, x, y);
            show(o.rank, false);
            show(o.suit, false);
            show(o.box, true);
        }
        return;
    case CardKind::COMM:
    case CardKind::SLOT:
        show(o.back, false);
        lv_obj_set_style_bg_color(o.box, lv_color_hex((c.v.kind == CardKind::COMM) ? COMM_SLOT : 0xffffff), 0);
        lv_obj_set_style_bg_opa(o.box, (c.v.kind == CardKind::COMM) ? COMM_OPA : 77, 0);
        lv_obj_set_style_outline_width(o.box, 0, 0);
        lv_obj_set_style_transform_scale_x(o.box, 256, 0);
        lv_obj_set_style_transform_scale_y(o.box, 256, 0);
        lv_obj_set_pos(o.box, x, y);
        show(o.rank, false);
        show(o.suit, false);
        show(o.box, true);
        return;
    case CardKind::FACE:
        break;
    }
    show(o.back, false);
    lv_obj_set_style_bg_color(o.box, lv_color_hex(0xffffff), 0);
    lv_obj_set_style_bg_opa(o.box, LV_OPA_COVER, 0);
    lv_obj_set_style_outline_width(o.box, c.v.win ? WIN_OUTLINE : 0, 0);
    lv_obj_set_style_transform_scale_x(o.box, sx, 0);
    lv_obj_set_style_transform_scale_y(o.box, sy, 0);
    lv_obj_set_pos(o.box, x, y);
    apply_text(o.rank, c.rank);
    if (s.art) {
        int st = c.v.c.s;
        lv_image_set_src(o.suit, &s.suits[st]);
        lv_obj_set_style_image_recolor(o.suit, lv_color_hex((st == HEARTS || st == DIAMONDS) ? RED_SUIT : INK), 0);
        lv_obj_set_style_image_opa(o.suit, LV_OPA_COVER, 0);
        lv_obj_set_pos(o.suit, c.suit_x, SUIT_TOP);
        show(o.suit, true);
    } else {
        show(o.suit, false);
    }
    show(o.box, true);
}

void card_hide(int i)
{
    show(s.cards[i].back, false);
    show(s.cards[i].box, false);
}

void card_rest(int i, const CardView &v)
{
    CardObj &o = s.cards[i];
    o.mode = CardObj::REST;
    o.rest = v;
    o.gone = false;
    int x;
    int y;
    card_spot(i, &x, &y);
    paint_card(i, v, x, y, 1, 1);
}

// A turn over at p (0 to 1) of FLIP_MS: the side that shows, and how wide and tall it is drawn (the page's 3D
// turn about the card's middle, with the 8 % lift).
void flip_look(float p, float *scale_x, float *scale_y, bool *second_side)
{
    float e = ease(p);
    float lift = 1 + (FLIP_LIFT - 1) * sinf(3.14159265f * clamp01(p));
    *scale_x = fabsf(cosf(3.14159265f * e)) * lift;
    *scale_y = lift;
    *second_side = e >= 0.5f;
}

void stats_log(FrameStats &f, const char *what, int chips, int confetti);

// The new hand's sweep: its frame rate and how long it took, once the last card is back.
void sweep_landed(uint32_t now)
{
    for (const CardObj &c : s.cards) {
        if (c.mode == CardObj::COLLECT) {
            return;
        }
    }
    if (!s.sweep_stats.on) {
        return;
    }
    ESP_UTILS_LOGI("Sweep: %d cards back in %u ms", s.sweep_cards, (unsigned)(now - s.sweep_t0));
    stats_log(s.sweep_stats, "in the new hand sweep", 0, 0);
}

void cards_frame(uint32_t now)
{
    for (int i = 0; i < 9; i++) {
        CardObj &o = s.cards[i];
        if (o.mode == CardObj::REST) {
            continue;
        }
        uint32_t e = now - o.t0;
        int tx;
        int ty;
        card_spot(i, &tx, &ty);
        if (o.mode == CardObj::DEAL) {
            if (e < DEAL_MS) {
                float q = ease((float)e / DEAL_MS);
                CardView b = o.rest;
                b.kind = CardKind::BACK;
                paint_card(i, b, (int)lroundf(ORIGIN_X + (tx - ORIGIN_X) * q), (int)lroundf(ORIGIN_Y + (ty - ORIGIN_Y) * q), 1, 1);
                continue;
            }
            if (o.rest.kind != CardKind::FACE) {
                card_rest(i, o.rest);
                continue;
            }
            // landed: it turns up
            o.mode = CardObj::FLIP;
            o.from = o.rest;
            o.from.kind = CardKind::BACK;
            o.t0 += DEAL_MS;
            e -= DEAL_MS;
        }
        if (o.mode == CardObj::FLIP) {
            if (e >= FLIP_MS) {
                card_rest(i, o.rest);
                continue;
            }
            float sx;
            float sy;
            bool second;
            flip_look((float)e / FLIP_MS, &sx, &sy, &second);
            paint_card(i, second ? o.rest : o.from, tx, ty, sx, sy);
            continue;
        }
        // COLLECT: to the deal point face down, a plain picture moving with an ease in (poker_anim.hpp)
        if (e >= COLLECT_MS) {
            o.mode = CardObj::REST;
            o.gone = true;
            card_hide(i);
            sweep_landed(now);
            continue;
        }
        float q = ease_in((float)e / COLLECT_MS);
        int x = (int)lroundf(tx + (ORIGIN_X - tx) * q);
        int y = (int)lroundf(ty + (ORIGIN_Y - ty) * q);
        if (s.art) {
            if (e == 0 || o.from.kind != CardKind::BACK) {
                CardView b = o.from;
                b.kind = CardKind::BACK;
                b.win = false;
                o.from = b;
                paint_card(i, b, x, y, 1, 1);  // the back picture at full size, the face hidden
            } else {
                lv_obj_set_pos(o.back, x, y);
            }
        } else {
            CardView b = o.from;
            b.kind = CardKind::BACK;
            paint_card(i, b, x, y, 1, 1);
        }
    }
}

/* ---------- the flying chips ---------- */

// Player who's pile shows its first n chips (poker_pile.hpp), chip 0 where the coin was.
void pile_show(int who, int n)
{
    n = (n < 0) ? 0 : (n > PILE_MAX) ? PILE_MAX : n;
    if (!s.art) {
        n = 0;
    }
    for (int k = 0; k < PILE_MAX; k++) {
        lv_obj_t *c = s.pile[who][k];
        if (c == nullptr) {
            continue;
        }
        if (k < n) {
            lv_image_set_src(c, &s.coin);
            lv_obj_set_pos(c, CHIPS_X - CHIP_PAD, pile_chip_top(who, k) - CHIP_PAD);
        }
        show(c, k < n);
    }
    s.pile_n[who] = n;
}

void chip_land(ChipFly &f, uint32_t now)
{
    f.on = false;
    if (f.img != nullptr) {
        show(f.img, false);
    }
    if (f.pile >= 0) {
        pile_show(f.to, f.pile);  // it lands on the top of the pile
    }
    CountShow &c = s.counts[f.to];
    set_count(f.to, c.value + f.amount, true, now);
    if (f.bump) {
        c.bump_until = now + BUMP_MS;
    }
}

void chip_launch(const Step &st, uint32_t now)
{
    // the chip leaves: its share comes off the count it leaves, and a stack's top chip leaves its pile
    CountShow &from = s.counts[st.i];
    float sx;
    float sy;
    coin_spot(st.i, &sx, &sy);
    if ((st.i != (int8_t)Spot::POT) && (st.slot >= 0)) {
        sy -= st.slot * PILE_DY;
        if (st.pile >= 0) {
            pile_show(st.i, st.pile);
        }
    }
    set_count(st.i, from.value - st.amount, true, now);
    ChipFly *f = nullptr;
    for (ChipFly &c : s.fly) {
        if (!c.on) {
            f = &c;
            break;
        }
    }
    ChipFly spare;  // no picture: lands at once
    if ((f == nullptr) || !s.art) {
        f = &spare;  // every chip is in the air (or no pictures): this one lands at once
    }
    f->on = true;
    f->to = (uint8_t)st.to;
    f->amount = st.amount;
    f->bump = st.bump;
    f->t0 = now;
    f->dur = st.dur;
    f->sx = sx;
    f->sy = sy;
    coin_spot(st.to, &f->ex, &f->ey);
    f->pile = -1;
    if ((st.to != (int8_t)Spot::POT) && (st.slot >= 0)) {
        f->ey -= st.slot * PILE_DY;  // onto the top of the pile
        f->pile = st.pile;
    }
    if (f == &spare) {
        chip_land(*f, now);
        return;
    }
    lv_image_set_src(f->img, &s.coin);
    lv_obj_set_pos(f->img, (int)sx, (int)sy);
    show(f->img, true);
}

void chips_frame(uint32_t now)
{
    for (ChipFly &f : s.fly) {
        if (!f.on) {
            continue;
        }
        float p = (float)(now - f.t0) / f.dur;
        if (p >= 1) {
            chip_land(f, now);
            continue;
        }
        float x;
        float y;
        chip_path(f.sx, f.sy, f.ex, f.ey, p, f.to == (uint8_t)Spot::POT, &x, &y);
        lv_obj_set_pos(f.img, (int)lroundf(x), (int)lroundf(y));
    }
}

/* ---------- the bubbles ---------- */

bool same_bubble(const BubbleBox &a, const BubbleBox &b)
{
    return (a.x == b.x) && (a.y == b.y) && (a.w == b.w) && (a.h == b.h) && (a.bg == b.bg) && (a.dots == b.dots) &&
           same_text(a.line[0], b.line[0]) && same_text(a.line[1], b.line[1]) && same_text(a.sub, b.sub);
}

// The thinking dots: each fades in turn where it is (dot_opacity), about 20 times a second; LVGL redraws only
// the dots' areas inside the bubble.
void place_dots(uint32_t now)
{
    for (int i = 0; i < 3; i++) {
        int x;
        int y;
        dot_spot(s.dots_box, i, &x, &y);
        lv_obj_set_pos(s.dots[i], x, y);
        lv_obj_set_style_image_recolor(s.dots[i], lv_color_hex(DOT_COLOR), 0);
        lv_obj_set_style_image_opa(s.dots[i], (lv_opa_t)lroundf(255 * dot_opacity(i, now - s.dots_since)), 0);
    }
    s.dots_frame = now;
}

void apply_dots(bool on, const BubbleBox &b)
{
    on = on && b.dots && s.art;
    if (on && !s.dots_on) {
        s.dots_since = now_ms();
    }
    s.dots_on = on;
    s.dots_box = b;
    for (lv_obj_t *d : s.dots) {
        if (on) {
            lv_image_set_src(d, &s.dot_dsc);
        }
        show(d, on);
    }
    if (on) {
        place_dots(now_ms());
    }
}

// Bubble who (0 the opponent, 1 you) shows box asked, lifted over the tally where they would meet: drawn again
// and grown in from its tail when it says something new, faded out when it is not shown. animate false shows it
// as it is at once.
void bubble_target(int who, const BubbleBox &asked, bool animate, uint32_t now)
{
    BubbleObj &o = s.bubbles[who];
    // Over that player's tally it rises clear of it (lift_bubble; the tally's players: 0 you, 1 the opponent).
    BubbleBox b = (s.game.phase != Phase::IDLE) ? lift_bubble(s.fonts, asked, 1 - who, s.wins.n[1 - who]) : asked;
    if (!b.shown || !s.art || (o.buf == nullptr)) {
        if ((o.st == BubbleObj::POP) || (o.st == BubbleObj::SHOWN)) {
            o.st = animate ? BubbleObj::FADE : BubbleObj::HIDDEN;
            o.t0 = now;
            if (!animate) {
                show(o.img, false);
            }
        }
        if (who == 0) {
            apply_dots(false, b);
        }
        return;
    }
    bool same = o.have && same_bubble(o.drawn, b);
    if (same && ((o.st == BubbleObj::POP) || (o.st == BubbleObj::SHOWN))) {
        return;
    }
    if (!same) {
        lv_image_set_src(o.img, nullptr);
        lv_image_cache_drop(&o.dsc);
        BubblePic p = draw_bubble(s.fonts, b, o.buf);
        set_dsc(o.dsc, LV_COLOR_FORMAT_RGB565A8, p.w, p.h, o.buf, (uint32_t)p.w * p.h * 3, p.w * 2);
        lv_image_set_src(o.img, &o.dsc);
        lv_obj_set_pos(o.img, p.x, p.y);
        lv_image_set_pivot(o.img, 0, p.h / 2);
        o.drawn = b;
        o.have = true;
    }
    o.st = animate ? BubbleObj::POP : BubbleObj::SHOWN;
    o.t0 = now;
    lv_image_set_scale(o.img, animate ? (uint32_t)(256 * BUBBLE_POP_FROM) : 256);
    lv_obj_set_style_image_opa(o.img, animate ? LV_OPA_TRANSP : LV_OPA_COVER, 0);
    show(o.img, true);
    if (who == 0) {
        apply_dots(!animate, b);
    }
}

// A new hand, a rematch or a new match (the plan's CLEAR): both bubbles go whatever they show or are doing, and
// their pictures are forgotten, so nothing from the last hand or match can show again (Sandy saw the last
// match's "All in" after a rematch, 2026-12-03).
void bubbles_clear(uint32_t now)
{
    for (BubbleObj &o : s.bubbles) {
        if ((o.st == BubbleObj::POP) || (o.st == BubbleObj::SHOWN)) {
            o.st = BubbleObj::FADE;
            o.t0 = now;
        } else if (o.st != BubbleObj::FADE) {
            o.st = BubbleObj::HIDDEN;
            if (o.img != nullptr) {
                show(o.img, false);
            }
        }
        o.have = false;
    }
}

void bubbles_frame(uint32_t now)
{
    for (int who = 0; who < 2; who++) {
        BubbleObj &o = s.bubbles[who];
        if (o.st == BubbleObj::POP) {
            float p = (float)(now - o.t0) / BUBBLE_POP_MS;
            if (p >= 1) {
                o.st = BubbleObj::SHOWN;
                lv_image_set_scale(o.img, 256);
                lv_obj_set_style_image_opa(o.img, LV_OPA_COVER, 0);
                if (who == 0) {
                    apply_dots(true, o.drawn);
                }
            } else {
                lv_image_set_scale(o.img, (uint32_t)lroundf(256 * (BUBBLE_POP_FROM + (1 - BUBBLE_POP_FROM) * ease(p))));
                lv_obj_set_style_image_opa(o.img, (lv_opa_t)(255 * fminf(1, p * 1.6f)), 0);
            }
        } else if (o.st == BubbleObj::FADE) {
            float p = (float)(now - o.t0) / BUBBLE_FADE_MS;
            if (p >= 1) {
                o.st = BubbleObj::HIDDEN;
                show(o.img, false);
            } else {
                lv_obj_set_style_image_opa(o.img, (lv_opa_t)(255 * (1 - ease(p))), 0);
            }
        }
    }
    if (s.dots_on && ((uint32_t)(now - s.dots_frame) >= DOT_FRAME_MS)) {
        place_dots(now);
    }
}

/* ---------- the +N, the banner, the spotlight ---------- */

// The +N over your pile as it is now (the chips have landed) or by the opponent's count.
void plus_show(int who, int amount, uint32_t now)
{
    PlusObj &p = s.plus[who];
    TextBox t = plus_box(s.fonts, who, amount, s.pile_n[who]);
    TextBox sh = t;
    sh.y += SHADOW_DY;
    sh.color = 0x000000;
    sh.opa = SHADOW_OPA;
    apply_text(p.shadow, sh, 1);
    apply_text(p.label, t, 1);
    p.on = true;
    p.t0 = now;
    p.opa = -1;
}

void plus_hide(void)
{
    for (PlusObj &p : s.plus) {
        p.on = false;
        show(p.label, false);
        show(p.shadow, false);
    }
}

// The +N by player who starts its fade now if it is still holding (the match loss's banner would run over it).
void plus_fade_now(int who, uint32_t now)
{
    PlusObj &p = s.plus[who];
    if (p.on && ((uint32_t)(now - p.t0) < PLUS_HOLD_MS)) {
        p.t0 = now - PLUS_HOLD_MS;
    }
}

void plus_frame(uint32_t now)
{
    for (PlusObj &p : s.plus) {
        if (!p.on) {
            continue;
        }
        uint32_t e = now - p.t0;
        float a = (e < PLUS_IN_MS) ? (float)e / PLUS_IN_MS : (e < PLUS_HOLD_MS) ? 1.0f :
                  1.0f - (float)(e - PLUS_HOLD_MS) / PLUS_FADE_MS;
        if (a <= 0) {
            p.on = false;
            show(p.label, false);
            show(p.shadow, false);
            continue;
        }
        int opa = (int)(a * 255 + 0.5f);
        if (opa != p.opa) {
            p.opa = opa;
            lv_obj_set_style_text_opa(p.label, (lv_opa_t)opa, 0);
            lv_obj_set_style_text_opa(p.shadow, (lv_opa_t)(opa * SHADOW_OPA / 255), 0);
        }
    }
}

bool same_banner(const BannerBox &a, const BannerBox &b)
{
    return (a.bg == b.bg) && (a.w == b.w) && same_text(a.word, b.word);
}

// The banner comes in (animate: one move, 0.9 to full size and clear to solid in 180 ms, easing out) or shows at
// once. sweep: the match win's band of light crosses it once it is in.
void banner_show(const BannerBox &b, bool animate, bool sweep, uint32_t now)
{
    if (!b.shown || !s.art || (s.banner_buf == nullptr)) {
        show(s.banner, false);
        s.banner_st = S_BANNER_OFF;
        return;
    }
    bool on = (s.banner_st != S_BANNER_OFF) && (s.banner_st != S_BANNER_OUT);
    if (on && s.banner_have && same_banner(s.banner_drawn, b)) {
        return;
    }
    lv_image_set_src(s.banner, nullptr);
    lv_image_cache_drop(&s.banner_dsc);
    draw_banner(s.fonts, b, s.banner_buf);
    int w = banner_pic_w(b);
    memcpy(s.banner_orig, s.banner_buf, (size_t)w * BANNER_PIC_H * 2);
    set_dsc(s.banner_dsc, LV_COLOR_FORMAT_RGB565A8, w, BANNER_PIC_H, s.banner_buf, (uint32_t)w * BANNER_PIC_H * 3, w * 2);
    lv_image_set_src(s.banner, &s.banner_dsc);
    lv_image_set_pivot(s.banner, w / 2, BANNER_PIC_H / 2);
    lv_obj_set_pos(s.banner, b.x - BANNER_PAD, b.y - BANNER_PAD);
    s.banner_drawn = b;
    s.banner_have = true;
    s.banner_st = animate ? S_BANNER_IN : S_BANNER_ON;
    s.banner_t0 = now;
    s.banner_sweep_next = sweep;
    lv_image_set_scale(s.banner, animate ? (uint32_t)(256 * BANNER_FROM) : 256);
    lv_obj_set_style_image_opa(s.banner, animate ? LV_OPA_TRANSP : LV_OPA_COVER, 0);
    show(s.banner, true);
}

void banner_hide(bool animate, uint32_t now)
{
    if ((s.banner_st == S_BANNER_OFF) || (s.banner_st == S_BANNER_OUT)) {
        return;
    }
    if (s.banner_st == S_BANNER_SWEEP) {
        memcpy(s.banner_buf, s.banner_orig, (size_t)banner_pic_w(s.banner_drawn) * BANNER_PIC_H * 2);
    }
    s.banner_st = animate ? S_BANNER_OUT : S_BANNER_OFF;
    s.banner_t0 = now;
    if (!animate) {
        show(s.banner, false);
    }
}

void banner_frame(uint32_t now)
{
    uint32_t e = now - s.banner_t0;
    switch (s.banner_st) {
    case S_BANNER_IN: {
        float u = ease_out3((float)e / BANNER_IN_MS);
        lv_obj_set_style_image_opa(s.banner, (lv_opa_t)(255 * u), 0);
        lv_image_set_scale(s.banner, (uint32_t)lroundf(256 * (BANNER_FROM + (1 - BANNER_FROM) * u)));
        if (e >= BANNER_IN_MS) {
            s.banner_st = s.banner_sweep_next ? S_BANNER_SWEEP : S_BANNER_ON;
            s.banner_t0 = now;
        }
        break;
    }
    case S_BANNER_SWEEP: {
        // The band crosses from just left of the pill to just past its right end (the page's -70 to W + 10).
        const BannerBox &b = s.banner_drawn;
        float p = (float)e / SWEEP_MS;
        uint16_t *rgb = (uint16_t *)s.banner_buf;
        if (p >= 1) {
            memcpy(rgb, s.banner_orig, (size_t)banner_pic_w(b) * BANNER_PIC_H * 2);
            s.banner_st = S_BANNER_ON;
        } else {
            banner_sweep(b, s.banner_orig, rgb, -70 + (b.w + 80) * ease(p));
        }
        lv_image_cache_drop(&s.banner_dsc);
        lv_obj_invalidate(s.banner);
        break;
    }
    case S_BANNER_OUT: {
        float p = (float)e / BANNER_OUT_MS;
        if (p >= 1) {
            s.banner_st = S_BANNER_OFF;
            show(s.banner, false);
        } else {
            lv_obj_set_style_image_opa(s.banner, (lv_opa_t)(255 * (1 - p)), 0);
        }
        break;
    }
    default:
        break;
    }
}

// The match loss: the felt dims outside a pool of light over the opponent's cards (the mask in frame 1, drawn
// once), fading in with the banner.
void spot_on(uint32_t now)
{
    if (!s.art || (s.buffers.frames[1] == nullptr)) {
        return;
    }
    int64_t t0 = esp_timer_get_time();
    uint8_t *a8 = (uint8_t *)s.buffers.frames[1];
    draw_spotlight(a8, SCREEN, SCREEN, SPOT_DIM, SPOT_CX, SPOT_CY, SPOT_RX, SPOT_RY);
    lv_image_cache_drop(&s.spot_dsc);
    set_dsc(s.spot_dsc, LV_COLOR_FORMAT_A8, SCREEN, SCREEN, a8, SCREEN * SCREEN, SCREEN);
    lv_image_set_src(s.spot, &s.spot_dsc);
    lv_obj_set_style_image_opa(s.spot, LV_OPA_TRANSP, 0);
    show(s.spot, true);
    s.spot_st = State::SPOT_IN;
    s.spot_t0 = now;
    ESP_UTILS_LOGI("Spotlight drawn in %d ms", (int)((esp_timer_get_time() - t0) / 1000));
}

void spot_off(bool animate, uint32_t now)
{
    if (s.spot_st == State::SPOT_OFF) {
        return;
    }
    s.spot_st = animate ? State::SPOT_OUT : State::SPOT_OFF;
    s.spot_t0 = now;
    if (!animate) {
        show(s.spot, false);
        lv_image_set_src(s.spot, nullptr);
    }
}

void spot_frame(uint32_t now)
{
    if ((s.spot_st != State::SPOT_IN) && (s.spot_st != State::SPOT_OUT)) {
        return;
    }
    bool in = s.spot_st == State::SPOT_IN;
    float p = (float)(now - s.spot_t0) / (in ? SPOT_IN_MS : SPOT_OUT_MS);
    if (p >= 1) {
        if (in) {
            s.spot_st = State::SPOT_ON;
            lv_obj_set_style_image_opa(s.spot, LV_OPA_COVER, 0);
        } else {
            spot_off(false, now);
        }
        return;
    }
    float a = in ? ease(p) : 1 - p;
    lv_obj_set_style_image_opa(s.spot, (lv_opa_t)(255 * a), 0);
}

/* ---------- frame counts ---------- */

void stats_begin(FrameStats &f)
{
    f = FrameStats();
    f.on = true;
    f.first = now_ms();
}

void stats_log(FrameStats &f, const char *what, int chips, int confetti)
{
    if (!f.on) {
        return;
    }
    f.on = false;
    // no frame drawn, or one: no span (f.last is still 0 or is the only frame)
    uint32_t span = (f.frames > 1) ? f.last - f.first : 0;
    float fps = (span > 0) ? 1000.0f * (f.frames > 1 ? f.frames - 1 : 0) / span : 0;
    ESP_UTILS_LOGI("Frames %s: %u in %u ms (%.1f fps), worst gap %u ms, render %d ms on average, %d ms at most "
                   "(chips %d, confetti %d)", what, (unsigned)f.frames, (unsigned)span, fps, (unsigned)f.worst,
                   f.frames ? (int)(f.render_sum / f.frames / 1000) : 0, (int)(f.render_worst / 1000), chips, confetti);
}

void stats_frame(FrameStats &f, uint32_t now, int64_t took)
{
    if (!f.on) {
        return;
    }
    if (f.frames > 0) {
        uint32_t gap = now - f.last;
        f.worst = (gap > f.worst) ? gap : f.worst;
    }
    f.frames++;
    f.last = now;
    f.render_sum += took;
    f.render_worst = (took > f.render_worst) ? took : f.render_worst;
}

int64_t s_render_start = 0;

void display_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_RENDER_START) {
        s_render_start = esp_timer_get_time();
        return;
    }
    int64_t took = esp_timer_get_time() - s_render_start;
    uint32_t now = now_ms();
    stats_frame(s.stats, now, took);
    stats_frame(s.crown_stats, now, took);
    stats_frame(s.sweep_stats, now, took);
    stats_frame(s.test_stats, now, took);
}

/* ---------- the match end: the crown, its glint, the halo ---------- */

void glint_hide(void)
{
    s.glint_on = false;
    if (s.glint != nullptr) {
        show(s.glint, false);
    }
}

void crown_hide(void)
{
    if (s.crown_on) {
        stats_log(s.crown_stats, "the crown (cut short)", 0, 0);
    }
    s.crown_on = false;
    if (s.crown != nullptr) {
        show(s.crown, false);
        lv_image_set_rotation(s.crown, 0);
    }
    glint_hide();
}

// The crown drops onto player who's pile (its top chip as it is now) and bounces; its glint follows.
void crown_begin(int who, uint32_t now)
{
    if (!s.art || (s.crown == nullptr)) {
        return;
    }
    s.crown_on = true;
    s.crown_who = who;
    s.crown_t0 = now;
    crown_base(who, s.pile_n[who], &s.crown_bx, &s.crown_by);
    s.crown_rot = -1;
    s.crown_dy = -1;
    lv_image_set_src(s.crown, &poker_crown_60);
    show(s.crown, false);  // shown by its first frame, above the screen's top
    glint_hide();
    stats_begin(s.crown_stats);
    ESP_UTILS_LOGI("Crown: onto %s pile of %d chips (base at %d, %d)", who ? "the opponent's" : "your", s.pile_n[who],
                   s.crown_bx, s.crown_by);
}

void crown_frame(uint32_t now)
{
    if (!s.crown_on) {
        return;
    }
    uint32_t e = now - s.crown_t0;
    float up;
    float tilt;
    crown_motion(e, &up, &tilt);
    int dy = (int)lroundf(up);
    int rot = (int)lroundf(tilt * 10);
    int x = s.crown_bx - CROWN_BASE_X;
    int y = s.crown_by - CROWN_BASE_Y;
    if ((dy != s.crown_dy) || (rot != s.crown_rot)) {
        s.crown_dy = dy;
        s.crown_rot = rot;
        lv_obj_set_pos(s.crown, x, y - dy);
        lv_image_set_rotation(s.crown, rot);
        show(s.crown, y - dy + CROWN_H > 0);
    }
    // The glint once the crown is in (GLINT_DELAY_MS after), across its points in GLINT_MS.
    int32_t g = (int32_t)(e - CROWN_IN_MS - GLINT_DELAY_MS);
    if ((g >= 0) && (g < (int32_t)GLINT_MS) && (s.glint != nullptr)) {
        float gx;
        float gy;
        float scale;
        float turn;
        float opa;
        glint_motion((uint32_t)g, &gx, &gy, &scale, &turn, &opa);
        if (!s.glint_on) {
            s.glint_on = true;
            lv_image_set_src(s.glint, &s.glint_dsc);
        }
        lv_obj_set_pos(s.glint, x + (int)lroundf(gx) - GLINT_PIC / 2, y + (int)lroundf(gy) - GLINT_PIC / 2);
        lv_image_set_scale(s.glint, (uint32_t)lroundf(256 * scale));
        lv_image_set_rotation(s.glint, (int32_t)lroundf(turn * 10));
        lv_obj_set_style_image_opa(s.glint, (lv_opa_t)lroundf(255 * opa), 0);
        show(s.glint, true);
    } else if (s.glint_on && (g >= (int32_t)GLINT_MS)) {
        glint_hide();
        stats_log(s.crown_stats, "in the crown's entrance and glint", 0, 0);
    }
}

void halo_hide(void)
{
    s.halo_on = false;
    if (s.halo != nullptr) {
        show(s.halo, false);
    }
}

void halo_begin(uint32_t now)
{
    if (!s.art || (s.halo == nullptr)) {
        return;
    }
    s.halo_on = true;
    s.halo_t0 = now;
    lv_image_set_src(s.halo, &s.halo_dsc);
    lv_obj_set_style_image_opa(s.halo, LV_OPA_TRANSP, 0);
    show(s.halo, true);
}

// The halo fades in over HALO_IN_MS (the page's 1 - (1 - p) squared), then stays until the next hand.
void halo_frame(uint32_t now)
{
    if (!s.halo_on) {
        return;
    }
    uint32_t e = now - s.halo_t0;
    if (e > HALO_IN_MS + 50) {
        return;
    }
    float p = (e >= HALO_IN_MS) ? 1.0f : (float)e / HALO_IN_MS;
    lv_obj_set_style_image_opa(s.halo, (lv_opa_t)lroundf(255 * (1 - (1 - p) * (1 - p))), 0);
}

/* ---------- the plan and the static screen ---------- */

void paint_tally(void);
void paint_menu(void);

// The screen as the game is, with no motion left: what every plan ends on, and the open. animate: the tabs slide
// down, a new bubble grows in, a count fades (a plan's end); false: everything at once (the open).
void render_static(bool animate)
{
    if (!s.started) {
        return;
    }
    uint32_t now = now_ms();
    View v = make_view(s.game);
    Layout L = make_layout(s.fonts, v, -1);
    if (s.menu.up) {
        menu_tabs(s.menu, v.tabs);
    }
    bool any_tab = false;
    for (int i = 0; i < 3; i++) {
        s.tab_views[i] = v.tabs[i];
        any_tab = any_tab || tab_box(s.fonts, v.tabs[i], i, false).shown;
    }
    if (animate) {
        tabs_slide(any_tab, now);
    } else {
        s.tab_off = s.tab_from = s.tab_to = any_tab ? 0.0f : -(float)TABS_HIDE;
    }
    paint_tabs();
    if (v.pot.result == Result::NONE) {
        pot_word_set(v.pot.word, "render_static");
    }
    set_count(0, v.chips[0], animate, now);
    set_count(1, v.chips[1], animate, now);
    pile_show(0, pile_chips(v.chips[0]));
    pile_show(1, pile_chips(v.chips[1]));
    set_count(2, (v.pot.result != Result::NONE) ? 0 : v.pot.amount, animate, now);
    s.counts[2].dirty = true;  // the pot's word may have changed
    counts_frame(now);
    for (int i = 0; i < 9; i++) {
        card_rest(i, L.cards[i].v);
    }
    bubble_target(0, L.bubbles[0], animate, now);
    bubble_target(1, L.bubbles[1], animate, now);
    if (L.banner.shown) {
        banner_show(L.banner, false, false, now);
    } else {
        banner_hide(animate, now);
    }
    for (lv_obj_t *slot : s.slots) {
        show(slot, s.game.phase != Phase::IDLE);
    }
    paint_tally();
    paint_menu();
}

void plan_step(const Step &st, uint32_t now)
{
    switch (st.kind) {
    case StepKind::TABS_UP:
        tabs_slide(false, now);
        break;
    case StepKind::CLEAR:
        banner_hide(true, now);
        plus_hide();
        spot_off(true, now);
        crown_hide();
        halo_hide();
        bubbles_clear(now);
        {
            char word[24];
            snprintf(word, sizeof(word), "%s", s.pot_word);
            pot_word_after(st, word, sizeof(word));  // the new hand's word, not the last run out's "All in"
            pot_word_set(word, "the new hand's CLEAR");
        }
        s.counts[2].dirty = true;
        break;
    case StepKind::BUBBLE:
        bubble_target(st.i, bubble_box(s.fonts, st.bubble, st.i == 1), true, now);
        break;
    case StepKind::COLLECT: {
        if (!s.sweep_stats.on) {
            stats_begin(s.sweep_stats);
            s.sweep_t0 = now;
            s.sweep_cards = 0;
        }
        s.sweep_cards++;
        CardObj &o = s.cards[st.i];
        o.from = o.rest;
        o.mode = CardObj::COLLECT;
        o.t0 = now;
        break;
    }
    case StepKind::COUNT:
        set_count(st.i, st.amount, true, now);
        if (st.i != (int8_t)Spot::POT) {
            pile_show(st.i, pile_chips(st.amount));  // a rematch's 500: the pile as it is at once
        }
        break;
    case StepKind::CHIP:
        chip_launch(st, now);
        break;
    case StepKind::BUMP:
        s.counts[st.i].bump_until = now + BUMP_MS;
        break;
    case StepKind::DEAL: {
        CardObj &o = s.cards[st.i];
        o.rest = st.card;
        o.gone = false;
        o.mode = CardObj::DEAL;
        o.t0 = now;
        break;
    }
    case StepKind::FLIP: {
        CardObj &o = s.cards[st.i];
        o.from = o.rest;
        o.rest = st.card;
        o.mode = CardObj::FLIP;
        o.t0 = now;
        break;
    }
    case StepKind::CARDS: {
        View v = make_view(s.game);
        for (int i = 0; i < 9; i++) {
            if (s.cards[i].mode == CardObj::REST) {
                card_rest(i, card_of(v, i));
            }
        }
        break;
    }
    case StepKind::PLUS:
        plus_show(st.i, st.amount, now);
        break;
    case StepKind::BANNER: {
        View v = make_view(s.game);
        if (v.pot.result == Result::MATCH_LOST) {
            plus_fade_now(1, now);  // the opponent's +N runs under the banner's left end: it goes as the banner comes
        }
        banner_show(banner_box(s.fonts, v.pot.result), true, v.pot.result == Result::MATCH_WON, now);
        break;
    }
    case StepKind::CROWN:
        crown_begin(st.i, now);
        break;
    case StepKind::HALO:
        halo_begin(now);
        break;
    case StepKind::SPOT:
        spot_on(now);
        break;
    case StepKind::END:
        break;
    }
}

void plan_frame(uint32_t now)
{
    if (!s.playing) {
        return;
    }
    Plan &p = s.three->plan;
    uint32_t e = now - s.play_t0;
    while ((s.play_next < p.n) && (p.steps[s.play_next].at <= e)) {
        plan_step(p.steps[s.play_next], now);
        s.play_next++;
    }
    if (s.play_next < p.n) {
        return;
    }
    // The end: every card at rest, every chip landed, then the screen as the game is.
    s.playing = false;
    for (ChipFly &f : s.fly) {
        if (f.on) {
            chip_land(f, now);
        }
    }
    stats_log(s.stats, s.new_hand_plan ? "dealing a hand" : "a move", 0, 0);
    render_static(true);
    s.wait_since = now;  // the opponent's pause and the run out's steps count from here
}

void paint_dim(void)
{
    if (s.dim_opa <= 0) {
        show(s.dim, false);
        return;
    }
    lv_obj_set_style_bg_opa(s.dim, (lv_opa_t)lroundf(MENU_DIM_OPA * s.dim_opa), 0);
    show(s.dim, true);
}

void dim_frame(uint32_t now)
{
    if (s.dim_opa != s.dim_to) {
        float step = (float)(now - s.dim_ms) / MENU_FADE_MS;
        s.dim_opa = (s.dim_to > s.dim_opa) ? fminf(s.dim_to, s.dim_opa + step) : fmaxf(s.dim_to, s.dim_opa - step);
        paint_dim();
    }
    s.dim_ms = now;
}

/* ---------- the victory tally and the menu ---------- */

void game_changed(const Game &before, Cause cause, bool fresh = false);

// Each player's crown and count at the right of their chips' row (poker_wins.hpp).
void paint_tally(void)
{
    for (int i = 0; i < 2; i++) {
        TallyBox t = tally_box(s.fonts, i, s.wins.n[i]);
        bool on = s.art && (s.game.phase != Phase::IDLE);
        if (on) {
            if (lv_image_get_src(s.tally_crown[i]) != &s.tally_dsc) {
                lv_image_set_src(s.tally_crown[i], &s.tally_dsc);
            }
            lv_obj_set_pos(s.tally_crown[i], t.crown_x, t.crown_y);
        }
        show(s.tally_crown[i], on);
        if (on) {
            apply_text(s.tally_shadow[i], t.num_shadow);
            apply_text(s.tally_num[i], t.num);
        } else {
            show(s.tally_shadow[i], false);
            show(s.tally_num[i], false);
        }
    }
}

// The menu's panel, its tabs and the banner under it (the banner sits above the dim, so it hides while the menu
// shows and comes back as it was).
void paint_menu(void)
{
    bool up = s.menu.up;
    PanelBox b = panel_box(s.fonts, s.wins, s.menu.armed);
    show(s.panel, up);
    if (up) {
        apply_text(s.panel_title, b.title);
    } else {
        show(s.panel_title, false);
    }
    for (int i = 0; i < 2; i++) {
        bool crown = up && s.art;
        if (crown) {
            if (lv_image_get_src(s.panel_crown[i]) != &s.panel_crown_dsc) {
                lv_image_set_src(s.panel_crown[i], &s.panel_crown_dsc);
            }
            lv_obj_set_pos(s.panel_crown[i], b.crown_x[i], b.crown_y);
        }
        show(s.panel_crown[i], crown);
        if (up) {
            apply_text(s.panel_num[i], b.num[i]);
            apply_text(s.panel_name[i], b.name[i]);
        } else {
            show(s.panel_num[i], false);
            show(s.panel_name[i], false);
        }
    }
    bool banner = (s.banner_st != S_BANNER_OFF) && (s.banner_st != S_BANNER_OUT);
    show(s.banner, banner && !up);
    if (up) {
        TabView tabs[3];
        menu_tabs(s.menu, tabs);
        for (int i = 0; i < 3; i++) {
            s.tab_views[i] = tabs[i];
        }
        paint_tabs();
    }
}

// Keeps the tally in NVS when it changed (settings_store writes it from the esp_timer task).
void save_wins_now(void)
{
    char text[SAVE_MAX];
    if (!save_wins(s.wins, text, sizeof(text)) || (strcmp(text, s.wins_saved) == 0)) {
        return;
    }
    if (settings_save_str_later(NVS_NAMESPACE, NVS_KEY_WINS, text)) {
        snprintf(s.wins_saved, sizeof(s.wins_saved), "%s", text);
    }
}

// The menu comes up over the dimmed table (First and Last together during a match).
void menu_show(void)
{
    uint32_t now = now_ms();
    menu_open(s.menu);
    s.dim_to = 1;
    s.dim_ms = now;
    paint_dim();
    paint_menu();
    tabs_slide(true, now);
    paint_tabs();
    ESP_UTILS_LOGI("Menu: you %d, the opponent %d", s.wins.n[0], s.wins.n[1]);
}

// A key while the menu shows: Close, Clear (arm, then clear) or taking the question back.
void menu_key(Key key, bool long_press)
{
    MenuAct a = menu_press(s.menu, s.wins, key, long_press);
    if (a == MenuAct::NONE) {
        return;
    }
    if (a == MenuAct::CLEAR) {
        ESP_UTILS_LOGI("Wins cleared");
        save_wins_now();
        paint_tally();
    }
    if ((a == MenuAct::CLOSE) || (a == MenuAct::CLEAR)) {
        uint32_t now = now_ms();
        s.dim_to = 0;
        s.dim_ms = now;
        paint_menu();
        ESP_UTILS_LOGI("Menu closed");
        // the match as it was: its tabs (or none), and its timers from now
        render_static(true);
        s.wait_since = now;
        return;
    }
    paint_menu();
}

// Everything that moves, once a frame.
void anim_frame(uint32_t now)
{
    dim_frame(now);
    plan_frame(now);
    tabs_frame(now);
    cards_frame(now);
    chips_frame(now);
    counts_frame(now);
    bubbles_frame(now);
    plus_frame(now);
    banner_frame(now);
    spot_frame(now);
    crown_frame(now);
    halo_frame(now);
}

/* ---------- the match ---------- */

// Keeps the match in NVS when it changed (settings_store writes it from the esp_timer task).
void save_match(void)
{
    char text[SAVE_MAX];
    if (!save_game(s.game, text, sizeof(text)) || (strcmp(text, s.saved) == 0)) {
        return;
    }
    if (settings_save_str_later(NVS_NAMESPACE, NVS_KEY_MATCH, text)) {
        snprintf(s.saved, sizeof(s.saved), "%s", text);
    }
}

// The game changed from before (a key, the opponent's move or a run out step): the plan of the change plays, or
// the screen just redraws when nothing moves.
void play_change(const Game &before, Cause cause, bool fresh)
{
    Plan &p = s.three->plan;
    plan_change(before, s.game, cause, p, fresh);
    s.playing = true;
    s.play_t0 = now_ms();
    s.play_next = 0;
    s.new_hand_plan = fresh || (before.hand != s.game.hand) || (before.phase == Phase::OVER);
    stats_begin(s.stats);
    plan_frame(s.play_t0);
}

void game_changed(const Game &before, Cause cause, bool fresh)
{
    if (count_match_end(before, s.game, s.wins)) {
        ESP_UTILS_LOGI("Match won by %s: you %d, the opponent %d", (s.game.result == Result::MATCH_WON) ? "you" : "the opponent",
                       s.wins.n[0], s.wins.n[1]);
    }
    save_match();
    save_wins_now();
    if (!s.art || (s.three == nullptr) || !needs_plan(before, s.game, fresh)) {
        render_static(true);
        return;
    }
    play_change(before, cause, fresh);
}

/* ---------- the animation test (CONFIG_POKER_ANIM_TEST) ---------- */

// First and Middle together: the match win from the table as it is (the stacks into the pot, the pot to you,
// the crown and the banner); Middle and Last: the match loss. The real game is kept and comes back once it all
// stopped, so the saved match and the stacks never change.
// Its match end then stays like a real one (Sandy, 2026-12-03): the Deal tab once the banner landed, and
// Deal starts a real new match. It counts in no tally. Until a key acts on it the real game is what Poker
// saves and what comes back if Poker closes (stop).
void anim_test_start(bool won)
{
    if (!s.started || !s.art || (s.three == nullptr) || s.playing || s.menu.up || s.test_on) {
        return;
    }
    ESP_UTILS_LOGI("Animation test: the match %s, from the table as it is", won ? "win" : "loss");
    s.three->test_saved = s.game;
    Game before = s.game;
    if (before.phase == Phase::OVER) {
        before.phase = Phase::HERO;  // a hand that just ended still plays the match end
    }
    s.game = anim_test_match_end(s.game, won);
    s.test_on = true;
    s.test_won = won;
    stats_begin(s.test_stats);
    play_change(before, Cause::RUNOUT, false);
}

// The test's match end becomes the table's (a key acted on it once its plan was over, the banner landed): its
// Deal starts a real new match from it, as after a real match end.
void anim_test_accept(void)
{
    if (!s.test_on) {
        return;
    }
    s.test_on = false;
    stats_log(s.test_stats, s.test_won ? "in the match win test" : "in the match loss test", 0, 0);
    ESP_UTILS_LOGI("Animation test over: its match end is the table's now");
}

// The match at the open: the saved one still being played, or a new one; and the tally.
void start_match(void)
{
    s.game = Game();
    s.game.rng.a = esp_random();
    char text[SETTINGS_STR_MAX] = "";
    settings_get_str(NVS_NAMESPACE, NVS_KEY_MATCH, text, sizeof(text));
    bool loaded = (text[0] != '\0') && load_game(text, &s.game);
    if (keep_saved(loaded, s.game)) {
        ESP_UTILS_LOGI("Match kept: hand %d, you %d, the opponent %d", s.game.hand, s.game.p[0].chips + s.game.p[0].bet,
                       s.game.p[1].chips + s.game.p[1].bet);
        snprintf(s.saved, sizeof(s.saved), "%s", text);
    } else {
        if ((text[0] != '\0') && !loaded) {
            ESP_UTILS_LOGW("The saved match did not load, a new one starts");
        }
        uint32_t seed = s.game.rng.a;
        s.game = Game();
        s.game.rng.a = seed;
        s.game.new_match();
        ESP_UTILS_LOGI("New match: 500 chips each, blinds 10 and 20");
    }
    s.game.flow_n = 0;
    s.wait_id = s.game.wait_id - 1;  // the wait the game has now is new
    s.wins = Wins();
    char wins[SETTINGS_STR_MAX] = "";
    settings_get_str(NVS_NAMESPACE, NVS_KEY_WINS, wins, sizeof(wins));
    s.wins_saved[0] = '\0';
    if (load_wins(wins, &s.wins)) {
        snprintf(s.wins_saved, sizeof(s.wins_saved), "%s", wins);
    } else if (wins[0] != '\0') {
        ESP_UTILS_LOGW("The saved tally did not load: 0 and 0");
    }
    ESP_UTILS_LOGI("Tally: you %d, the opponent %d", s.wins.n[0], s.wins.n[1]);
}

// Lets LVGL draw to the panel again (after an open that could not send its first frame in one step, or a close
// before it was sent): the full redraw this asks for draws the screen as it is.
void poker_release_panel(void)
{
    if (s.held) {
        esp_lv_adapter_set_dummy_draw(s.disp, false);
        s.held = false;
    }
}

// The first frame of the open: the whole screen rendered into the lent frame the table does not use and sent to
// the panel at once, so the launcher gives way to the full table with the felt, never to a plain green screen.
void show_first_frame(void)
{
    int64_t t0 = esp_timer_get_time();
    int64_t t1 = t0;
    int64_t panel_us = 0;
    int64_t rows_us = 0;
    struct Ops {
        int64_t *t1;
        int64_t *panel_us;
        int64_t *rows_us;
        bool render_into_spare()
        {
            bool ok = s.have_buffers && (s.buffers.frames[1] != nullptr);
            lv_draw_buf_t buf;
            ok = ok && (lv_draw_buf_init(&buf, SCREEN, SCREEN, LV_COLOR_FORMAT_RGB565, SCREEN * sizeof(uint16_t),
                                         s.buffers.frames[1], (uint32_t)s.buffers.frame_bytes) == LV_RESULT_OK);
            if (ok) {
                lv_obj_update_layout(s.screen);
                ok = lv_snapshot_take_to_draw_buf(s.screen, LV_COLOR_FORMAT_RGB565, &buf) == LV_RESULT_OK;
            }
            *t1 = esp_timer_get_time();
            return ok;
        }
        bool send_spare()
        {
            // Takes the panel (LVGL's flushes are already off), sends the frame and gives the panel back.
            bool ok = video::player_show_still(s.disp, s.buffers.frames[1], panel_us, rows_us);
            if (ok) {
                s.held = false;
            }
            return ok;
        }
        void release_panel()
        {
            ESP_UTILS_LOGW("The first frame did not go out in one step: LVGL draws it");
            poker_release_panel();
        }
    } ops{&t1, &panel_us, &rows_us};
    if (!first_frame(ops, s.held)) {
        return;
    }
    int64_t now = esp_timer_get_time();
    auto ms = [](int64_t us) { return (int)(us / 1000); };
    ESP_UTILS_LOGI("Open: first frame on the panel %d ms after the tap: objects %d ms, wait for the first tick %d ms, "
                   "buffers %d ms, table %d ms, small pictures %d ms, opponent's task %d ms, match %d ms, layout %d ms, "
                   "render %d ms, panel %d ms", ms(now - s.open_us), ms(s.ui_us), ms(s.tick_us), ms(s.lend_us),
                   ms(s.felt_us), ms(s.art_us), ms(s.think_us), ms(s.match_us), ms(s.render_us), ms(t1 - t0), ms(panel_us));
}

void start(void)
{
    int64_t t0 = esp_timer_get_time();
    s.tick_us = t0 - s.open_us - s.ui_us;
    s.start_pending = false;
    s.tick_prev = 0;
    if (!s.have_buffers) {
        s.have_buffers = video::player_lend_buffers(&s.buffers);
    }
    s.lend_us = esp_timer_get_time() - t0;
    if (s.have_buffers && (s.buffers.slot_count >= 4) && (s.buffers.slot_bytes >= sizeof(SlotThree)) &&
        (s.buffers.slot_bytes >= ((BANNER_PIC_BYTES + 63) & ~(size_t)63) + BANNER_PIC_BYTES * 2 / 3)) {
        draw_pictures();
        lv_image_set_src(s.table, &s.felt);
        show(s.table, true);
    } else {
        ESP_UTILS_LOGW("No lent buffers: a plain table without pictures or motion");
    }
    int64_t t1 = esp_timer_get_time();
    think_ready();
    int64_t t2 = esp_timer_get_time();
    s.think_us = t2 - t1;
    s.started = true;
    s.menu = Menu();
    start_match();
    int64_t t3 = esp_timer_get_time();
    s.match_us = t3 - t2;
    render_static(false);
    s.dim_opa = s.dim_to = 0;
    paint_dim();
    s.render_us = esp_timer_get_time() - t3;
    if (s.disp != nullptr) {
        lv_display_add_event_cb(s.disp, display_cb, LV_EVENT_RENDER_START, nullptr);
        lv_display_add_event_cb(s.disp, display_cb, LV_EVENT_RENDER_READY, nullptr);
    }
    show_first_frame();
    log_memory("after open");
}

// Times what the game waits for: the opponent (its thinking starts at once on the thinker task, its move shows
// once the page's pause is over and the decision is in) and the streets of an all in run out. Both wait for the
// plan on the screen to finish.
void run_waits(void)
{
    Game &g = s.game;
    if (g.wait == Wait::NONE) {
        return;
    }
    uint32_t now = now_ms();
    if (g.wait_id != s.wait_id) {
        s.wait_id = g.wait_id;
        s.wait_since = now;
        s.wait_posted = false;
    }
    if ((g.wait == Wait::BOT) && !s.wait_posted) {
        s.wait_posted = true;
        if (s_think.task != nullptr) {
            taskENTER_CRITICAL(&s_think.lock);
            s.job = ++s.job_seq;
            s_think.job = g;
            s_think.job_id = s.job;
            s_think.has_job = true;
            taskEXIT_CRITICAL(&s_think.lock);
            xTaskNotifyGive(s_think.task);
        }
    }
    if (s.playing || s.menu.up) {
        s.wait_since = now;
        return;
    }
    if ((uint32_t)(now - s.wait_since) < g.wait_ms) {
        return;
    }
    if (g.wait == Wait::RUNOUT) {
        Game before = g;
        g.flow_n = 0;
        g.runout();
        game_changed(before, Cause::RUNOUT);
        return;
    }
    Decision d;
    Rng after;
    int64_t took = 0;
    if (s_think.task != nullptr) {
        bool done = false;
        taskENTER_CRITICAL(&s_think.lock);
        if (s_think.done_id == s.job) {
            d = s_think.result;
            after = s_think.after;
            took = s_think.took_us;
            done = true;
        }
        taskEXIT_CRITICAL(&s_think.lock);
        if (!done) {
            return;  // still thinking: the dots keep fading
        }
    } else {
        Game copy = g;
        int64_t t0 = esp_timer_get_time();
        d = ai_decide(copy);
        took = esp_timer_get_time() - t0;
        after = copy.rng;
    }
    static const char *const ACT[] = {"fold", "check", "call", "raise"};
    ESP_UTILS_LOGI("Opponent decided in %d us (%d finishes against your range, chance %.2f): %s%s", (int)took,
                   ai::SAMPLES, d.equity, ACT[(int)d.type], (d.type == Act::RAISE) ? " to" : "");
    if (d.type == Act::RAISE) {
        ESP_UTILS_LOGI("Opponent raises to %d", d.to);
    }
    Game before = g;
    g.flow_n = 0;
    g.apply_bot(d.type, d.to, after);
    game_changed(before, Cause::BOT);
}

void tick_cb(lv_timer_t *t)
{
    (void)t;
    // No control panel until the first frame is out (the panel still shows the launcher until then).
    control_panel_block(s.held || s.start_pending);
    if (control_panel_shown()) {
        // The table stands still under the panel: no waits, no animation frames, no opponent's move.
        s.tick_prev = 0;
        (void)now_ms();
        return;
    }
    if (s.start_pending) {
        // Started here rather than in run(), as the other apps do: run() sits under the launcher's click event.
        start();
        return;
    }
    if (!s.started) {
        return;
    }
    uint32_t now = now_ms();
    // A tick more than 100 ms after the last one: the LVGL task was held up (a frame gap with nothing to redraw
    // is not one of these).
    if ((s.tick_prev != 0) && ((uint32_t)(now - s.tick_prev) > 100)) {
        ESP_UTILS_LOGW("LVGL task held up %u ms between two ticks (%s%s%s%s)", (unsigned)(now - s.tick_prev),
                       s.playing ? "a plan plays" : "no plan", s.crown_on ? ", the crown" : "",
                       s.test_on ? ", the animation test" : "", "");
    }
    s.tick_prev = now;
    if ((s.flash_tab >= 0) && ((int32_t)(now - s.flash_until) >= 0)) {
        s.flash_tab = -1;
        paint_tabs();
    }
    anim_frame(now);
    run_waits();
}

/* ---------- keys ---------- */

void keys_start(void)
{
    uint64_t mask = 0;
    for (const KeyPin &k : KEYS) {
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
    for (int i = 0; i < 3; i++) {
        int level = gpio_get_level(KEYS[i].gpio);
        s.debounce[i].start(level);
    }
    s.keys.reset();
    s.keys_started = true;
}

void keys_cb(lv_timer_t *t)
{
    (void)t;
    if (!s.keys_started) {
        keys_start();
        return;
    }
    if (!s.started) {
        return;
    }
    uint32_t now = now_ms();
    bool down[3];
    for (int i = 0; i < 3; i++) {
        s.debounce[i].update(gpio_get_level(KEYS[i].gpio));
        // The key that turned the screen or the board on reads as up until it is released (screen_idle).
        down[i] = screen_idle_key_level((int)KEYS[i].gpio, s.debounce[i].pressed());
    }
    KeyEvents ev = s.keys.update(down, now);
    if (ev.test_win || ev.test_loss) {
        ESP_LOGI(KEYS_TAG, "%s together (animation test)", ev.test_win ? "First and Middle" : "Middle and Last");
        anim_test_start(ev.test_win);
    }
    if (s.test_on && !s.playing) {
        bool acts = ev.chord;
        for (Press p : ev.press) {
            acts = acts || (p != Press::NONE);
        }
        if (acts) {
            anim_test_accept();  // its match end is the table's now: Deal starts a real new match
        }
    }
    if (ev.chord) {
        ESP_LOGI(KEYS_TAG, "First and Last together");
        if (!s.playing && chord_opens_menu(s.game, s.menu)) {
            menu_show();
        }
    }
    for (int i = 0; i < 3; i++) {
        Press p = ev.press[i];
        if (p == Press::NONE) {
            continue;
        }
        bool long_press = (p == Press::LONG);
        ESP_LOGI(KEYS_TAG, "GPIO%d %s", (int)KEYS[i].gpio, long_press ? "held" : "pressed");
        if (s.playing) {
            continue;  // the table is still moving: keys wait for it
        }
        // The tab under the key lights up and grows down for a moment on every press, as on the page.
        s.flash_tab = i;
        s.flash_until = now + TAB_FLASH_MS;
        paint_tabs();
        if (s.menu.up) {
            menu_key(KEYS[i].key, long_press);
            continue;
        }
        Game before = s.game;
        s.game.flow_n = 0;
        if (s.game.press(KEYS[i].key, long_press)) {
            game_changed(before, Cause::PRESS);
        }
    }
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

// Lets go of the pictures and gives the buffers back. The objects stay (they go with the app's screen).
void stop(void)
{
    s.start_pending = false;
    poker_release_panel();
    control_panel_block(false);
    if (s.test_on && (s.three != nullptr)) {
        s.test_on = false;  // a test cut short: the real game is what stays
        s.game = s.three->test_saved;
    }
    if (s.started) {
        save_match();
        save_wins_now();
    }
    s.started = false;
    // A decision still being made is dropped: its id will not match the next wait.
    taskENTER_CRITICAL(&s_think.lock);
    s_think.has_job = false;
    taskEXIT_CRITICAL(&s_think.lock);
    s.playing = false;
    crown_hide();
    halo_hide();
    stats_log(s.stats, "a move (cut short)", 0, 0);
    if (s.disp != nullptr) {
        lv_display_remove_event_cb_with_user_data(s.disp, display_cb, nullptr);
    }
    if (s.screen != nullptr) {
        lv_image_set_src(s.table, nullptr);
        for (CardObj &c : s.cards) {
            lv_image_set_src(c.back, nullptr);
            lv_image_set_src(c.suit, nullptr);
            c.mode = CardObj::REST;
        }
        for (RowObj &r : s.rows) {
            lv_image_set_src(r.coin, nullptr);
        }
        for (ChipFly &f : s.fly) {
            f.on = false;
            lv_image_set_src(f.img, nullptr);
            show(f.img, false);
        }
        for (BubbleObj &b : s.bubbles) {
            lv_image_set_src(b.img, nullptr);
            b.st = BubbleObj::HIDDEN;
        }
        lv_image_set_src(s.banner, nullptr);
        lv_image_set_src(s.spot, nullptr);
        show(s.spot, false);
        for (lv_obj_t *d : s.dots) {
            lv_image_set_src(d, nullptr);
        }
        plus_hide();
    }
    s.dots_on = false;
    s.spot_st = State::SPOT_OFF;
    s.banner_st = S_BANNER_OFF;
    s.menu = Menu();
    if (s.art) {
        lv_image_cache_drop(&s.felt);
        lv_image_cache_drop(&s.back);
        lv_image_cache_drop(&s.coin);
        for (BubbleObj &b : s.bubbles) {
            lv_image_cache_drop(&b.dsc);
            b.buf = nullptr;
            b.have = false;
        }
        for (lv_image_dsc_t &d : s.suits) {
            lv_image_cache_drop(&d);
        }
        lv_image_cache_drop(&s.banner_dsc);
        lv_image_cache_drop(&s.dot_dsc);
        lv_image_cache_drop(&s.spot_dsc);
        lv_image_set_src(s.crown, nullptr);
        lv_image_set_src(s.glint, nullptr);
        for (int i = 0; i < 2; i++) {
            lv_image_set_src(s.tally_crown[i], nullptr);
            lv_image_set_src(s.panel_crown[i], nullptr);
        }
        lv_image_cache_drop(&s.tally_dsc);
        lv_image_cache_drop(&s.panel_crown_dsc);
        lv_image_set_src(s.halo, nullptr);
        lv_image_cache_drop(&s.glint_dsc);
        lv_image_cache_drop(&s.halo_dsc);
        for (auto &pile : s.pile) {
            for (lv_obj_t *c : pile) {
                lv_image_set_src(c, nullptr);
            }
        }
        s.pile_n[0] = s.pile_n[1] = 0;
        s.banner_buf = nullptr;
        s.banner_orig = nullptr;
        s.banner_have = false;
        s.three = nullptr;
        s.art = false;
    }
    if (s.have_buffers) {
        video::player_return_buffers();
        s.have_buffers = false;
        s.buffers = {};
    }
    stack_watch_note("after Poker stopped");
}

// Keeps what the panel shows now (the launcher) while Poker gets ready: LVGL's flushes are off until the
// first frame goes out (show_first_frame). The orientation lock comes first, while LVGL still owns the panel.
void hold_panel(void)
{
    s.disp = lv_display_get_default();
    s.held = (s.disp != nullptr) && (esp_lv_adapter_set_dummy_draw(s.disp, true) == ESP_OK);
    control_panel_block(true);
}

Fonts poker_fonts(void)
{
    Fonts f;
    f.f[F_BOLD22] = &poker_font_bold_22;
    f.f[F_BOLD20] = &poker_font_bold_20;
    f.f[F_BOLD18] = &poker_font_bold_18;
    f.f[F_BLACK20] = &poker_font_black_20;
    f.f[F_BLACK18] = &poker_font_black_18;
    f.f[F_BLACK28] = &poker_font_black_28;
    f.f[F_RANK34] = &poker_font_rank_34;
    f.f[F_BOLD24] = &poker_font_bold_24;
    f.f[F_BOLD26] = &poker_font_bold_26;
    f.f[F_BLACK32] = &poker_font_black_32;
    return f;
}

} // namespace

Poker *Poker::_instance = nullptr;

Poker *Poker::requestInstance(bool use_status_bar, bool use_navigation_bar)
{
    if (_instance == nullptr) {
        _instance = new Poker(use_status_bar, use_navigation_bar);
    }
    return _instance;
}

Poker::Poker(bool use_status_bar, bool use_navigation_bar):
    App(APP_NAME, &esp_brookesia_app_icon_launcher_poker_112_112, true, use_status_bar, use_navigation_bar)
{
}

Poker::~Poker()
{
}

bool Poker::run(void)
{
    ESP_UTILS_LOGD("Run");
    log_memory("before open");
    s.fonts = poker_fonts();
    s.flash_tab = -1;
    s.saved[0] = '\0';
    s.open_us = esp_timer_get_time();
    orientation_lock(KEYS_ON_TOP);
    hold_panel();
    build_ui(lv_screen_active());
    s.ui_us = esp_timer_get_time() - s.open_us;
    s.keys_started = false;
    s.tick = lv_timer_create(tick_cb, TICK_MS, nullptr);
    s.keys_timer = lv_timer_create(keys_cb, KEY_POLL_MS, nullptr);
    s.start_pending = true;
    return true;
}

bool Poker::back(void)
{
    ESP_UTILS_LOGD("Back");
    ESP_UTILS_CHECK_FALSE_RETURN(notifyCoreClosed(), false, "Notify core closed failed");
    return true;
}

bool Poker::close(void)
{
    ESP_UTILS_LOGD("Close");
    stop();
    delete_timers();
    orientation_unlock();
    s.screen = nullptr;
    s.table = nullptr;
    for (lv_obj_t *&o : s.slots) {
        o = nullptr;
    }
    s.tabs[0] = s.tabs[1] = s.tabs[2] = TabObj();
    s.rows[0] = s.rows[1] = s.rows[2] = RowObj();
    for (CountShow &c : s.counts) {
        c = CountShow();
    }
    for (CardObj &c : s.cards) {
        c = CardObj();
    }
    for (ChipFly &f : s.fly) {
        f = ChipFly();
    }
    s.plus[0] = s.plus[1] = PlusObj();
    s.bubbles[0] = s.bubbles[1] = BubbleObj();
    s.banner = nullptr;
    s.spot = nullptr;
    s.dim = nullptr;
    for (auto &pile : s.pile) {
        for (lv_obj_t *&c : pile) {
            c = nullptr;
        }
    }
    s.crown = nullptr;
    s.glint = nullptr;
    s.halo = nullptr;
    for (lv_obj_t *&d : s.dots) {
        d = nullptr;
    }
    // The screen and its objects go when Brookesia deletes the app's screen, after this returns.
    log_memory("after close");
    return true;
}

bool Poker::pause(void)
{
    ESP_UTILS_LOGD("Pause");
    stop();
    lv_timer_pause(s.tick);
    lv_timer_pause(s.keys_timer);
    orientation_unlock();
    return true;
}

bool Poker::resume(void)
{
    ESP_UTILS_LOGD("Resume");
    s.open_us = esp_timer_get_time();
    s.ui_us = 0;
    orientation_lock(KEYS_ON_TOP);
    hold_panel();
    s.keys_started = false;
    s.start_pending = true;
    lv_timer_resume(s.tick);
    lv_timer_resume(s.keys_timer);
    return true;
}

ESP_UTILS_REGISTER_PLUGIN_WITH_CONSTRUCTOR(systems::base::App, Poker, APP_NAME, []()
{
    return std::shared_ptr<Poker>(Poker::requestInstance(), [](Poker * p) {});
})

} // namespace esp_brookesia::apps
