#include <cmath>
#include <cstdint>
#include <cstdio>
#include <new>
#include "lvgl.h"
#include "lvgl_private.h"
#include "driver/gpio.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_brookesia.hpp"
#ifdef ESP_UTILS_LOG_TAG
#   undef ESP_UTILS_LOG_TAG
#endif
#define ESP_UTILS_LOG_TAG "BS:Orbit"
#include "esp_lib_utils.h"
#include "aerials_keys.hpp"
#include "control_panel.hpp"
#include "orientation.hpp"
#include "screen_idle.hpp"
#include "settings_store.hpp"
#include "orbit_audio.hpp"
#include "orbit_logic.hpp"
#include "orbit_save.hpp"
#include "orbit_sound.hpp"
#include "orbit_view.hpp"
#include "video_player.hpp"
#include "esp_brookesia_app_orbit.hpp"

#define APP_NAME "Orbit Duet"

// The launcher icon (112x112): assets/orbit_icon.svg, made with tools/make_orbit_icon.py.
LV_IMG_DECLARE(esp_brookesia_app_icon_launcher_orbit_112_112);
// The numbers in the original's Score font and the labels in its Now Medium (the menu's BEST at 14 px, the corner
// lists' LAST and BEST at 12 px), made by tools/make_orbit_assets.py into
// media/orbit-duet next to the repo (Sandy's fonts, kept out of git). The build stops when they are missing
// (CMakeLists.txt) unless ORBIT_ALLOW_STAND_IN_FONTS is set; then these stand ins are used.
#if ORBIT_HAVE_SCORE_FONT
LV_FONT_DECLARE(orbit_font_score_69);
LV_FONT_DECLARE(orbit_font_score_21);
LV_FONT_DECLARE(orbit_font_score_16);
LV_FONT_DECLARE(orbit_font_label_medium_14);
LV_FONT_DECLARE(orbit_font_label_medium_12);
#define ORBIT_SCORE_FONT orbit_font_score_69
#define ORBIT_SCORE_MID orbit_font_score_21
#define ORBIT_SCORE_SMALL orbit_font_score_16
#define ORBIT_LABEL_MENU orbit_font_label_medium_14
#define ORBIT_LABEL_QUIET orbit_font_label_medium_12
#else
LV_FONT_DECLARE(aerials_font_clock_80);
#define ORBIT_SCORE_FONT aerials_font_clock_80
#define ORBIT_SCORE_MID lv_font_montserrat_18
#define ORBIT_SCORE_SMALL lv_font_montserrat_16
#define ORBIT_LABEL_MENU lv_font_montserrat_14
#define ORBIT_LABEL_QUIET lv_font_montserrat_12
#endif

// The jump and death sounds, put in the image from media/orbit-duet when it is there at build time.
#if ORBIT_HAVE_SFX
extern const uint8_t orbit_jump_start[] asm("_binary_jump_oda_start");
extern const uint8_t orbit_jump_end[] asm("_binary_jump_oda_end");
extern const uint8_t orbit_death_start[] asm("_binary_death_oda_start");
extern const uint8_t orbit_death_end[] asm("_binary_death_oda_end");
#endif

using esp_brookesia::apps::aerials::KeyDebounce;
using namespace orbit;

namespace esp_brookesia::apps {

namespace {

constexpr const char *NVS_NAMESPACE = "orbit";
constexpr const char *NVS_KEY = "scores";
constexpr uint32_t TICK_MS = 15;      // the game's step (LVGL draws every 15 ms at most)
constexpr uint32_t KEY_POLL_MS = 10;  // two stable samples: a key counts 20 ms after it goes down
constexpr gpio_num_t KEY_GPIO[3] = {GPIO_NUM_0, GPIO_NUM_16, GPIO_NUM_18};
// The screen stays upright while Orbit Duet is open, however the board is tilted (Sandy, 2026-12-04): the menu's
// tabs sit under the keys on the top edge, and a turn mid run would move the ring under the player. Locked in run
// and resume, let go in pause and close, as Poker does (orientation.hpp).
constexpr orientation::Rotation UPRIGHT = orientation::ROT_0;
// The menu, as option A1 of the board mockup puts the original's corners on a square screen: LAST 3 in the top
// left, the top 3 (BEST) in the top right, each a small label and three rows that fade down; the mode's best in the center.
constexpr lv_opa_t LIST_LABEL_OPA = 123;                  // 0.48, the original's TOP and LAST headers
constexpr lv_opa_t LIST_ROW_OPA[3] = {255, 153, 89};      // rows 1 to 3: 100 %, 60 %, 35 % (Sandy's pick)
constexpr lv_opa_t MENU_BEST_LABEL_OPA = 140;  // 55 %

struct Stats {
    uint32_t frames = 0;
    int64_t render_sum = 0;
    int64_t render_worst = 0;
    int64_t step_sum = 0;
    uint32_t steps = 0;
    uint32_t areas = 0;
    uint32_t full = 0;
    uint32_t whole = 0;  // of them, sent in one frame
    int64_t since = 0;
};

// One death, from the hit until the last drop lands and the shake is over: what it cost to show, for the log.
struct DeathLog {
    bool on = false;
    int64_t since = 0;
    uint32_t frames = 0;        // LVGL frames and shake pushes
    uint32_t shake_frames = 0;
    uint32_t full_pushes = 0;   // whole screens sent during the shake
    uint32_t part_pushes = 0;   // shake frames that sent only their redraw areas
    int64_t shake_render = 0;   // us drawing into the kept frame
    int64_t shake_push = 0;     // us sending it
    int64_t lvgl = 0;           // us of LVGL's own frames (drawing and sending the small areas)
    int64_t worst = 0;          // the slowest frame, us
};

struct State {
    Game *game = nullptr;
    Snapshot drawn;
    lv_obj_t *screen = nullptr;
    lv_obj_t *field = nullptr;
    lv_display_t *disp = nullptr;
    lv_timer_t *tick = nullptr;
    lv_timer_t *keys_timer = nullptr;
    KeyDebounce debounce[3];
    bool key_down[3] = {};
    bool keys_started = false;
    ShortPress middle;
    int64_t last_us = 0;
    uint32_t flips_seen = 0;
    uint32_t bursts_seen = 0;
    bool muted = false;
    SoundIcon sound_icon;  // the sound indicator after a Middle press in a run
    bool redraw_all = false;
    // The video player's buffers, lent while Orbit Duet is open (no video plays): a whole frame is drawn into
    // frame 0 and sent to the panel in one go when everything changes (whole_frame).
    esp_brookesia::apps::video::LentBuffers buffers = {};
    bool have_buffers = false;
    int flash_tab = -1;        // the menu tab a key just flashed
    uint32_t flash_since = 0;  // ms
    uint32_t colors_logged = 0;  // the palette serial of the last whole frame's log line
    int hits_logged = 0;
    // The camera shake (plan_shake_step): the kept frame holds the picture without the shake; the panel shows it
    // moved by shown_ox, shown_oy while shake_shown.
    bool shake_shown = false;
    bool shake_failed = false;  // the kept frame could not be used: this death shakes no more
    int shown_ox = 0;
    int shown_oy = 0;
    DeathLog death;
    char score_text[12] = "0";
    Stats stats;
    int64_t render_start = 0;
};

State s;

lv_color_t color(Item item)
{
    return lv_color_hex(s.game->palette().rgb(item));
}

void invalidate(const Area &a);
bool whole_frame(bool log_it, const char *why);


/* ---------- saving ---------- */

void load_scores(void)
{
    char text[SETTINGS_STR_MAX];
    settings_get_str(NVS_NAMESPACE, NVS_KEY, text, sizeof(text));
    Mode mode = Mode::SYMMETRIC;
    bool muted = false;
    Scores sym, eq;
    if ((text[0] != '\0') && load_text(text, &mode, &muted, &sym, &eq)) {
        s.game->set_scores(Mode::SYMMETRIC, sym);
        s.game->set_scores(Mode::EQUIDISTANT, eq);
        s.game->set_mode(mode);
        s.muted = muted;
        ESP_UTILS_LOGI("Saved: %s", text);
    } else {
        s.game->set_mode(Mode::SYMMETRIC);
        s.muted = false;
        ESP_UTILS_LOGI("No saved scores%s", (text[0] != '\0') ? " (the saved line did not read)" : "");
    }
}

void save_scores(void)
{
    char text[SAVE_MAX];
    if (save_text(s.game->mode(), s.muted, s.game->scores(Mode::SYMMETRIC), s.game->scores(Mode::EQUIDISTANT), text,
                  sizeof(text)) && settings_save_str_later(NVS_NAMESPACE, NVS_KEY, text)) {
        ESP_UTILS_LOGI("Saving: %s", text);
    }
}

/* ---------- drawing ---------- */

void draw_radial(lv_layer_t *layer, const RadialBox &b, lv_color_t c, lv_opa_t opa, int ox, int oy)
{
    lv_draw_line_dsc_t d;
    lv_draw_line_dsc_init(&d);
    d.p1.x = (int32_t)std::lround(b.x1) + ox;
    d.p1.y = (int32_t)std::lround(b.y1) + oy;
    d.p2.x = (int32_t)std::lround(b.x2) + ox;
    d.p2.y = (int32_t)std::lround(b.y2) + oy;
    d.width = (int32_t)std::lround(b.width);
    d.color = c;
    d.opa = opa;
    lv_draw_line(layer, &d);
}

void draw_circle(lv_layer_t *layer, int x, int y, int r, lv_color_t c)
{
    if (r <= 0) {
        return;
    }
    lv_draw_rect_dsc_t d;
    lv_draw_rect_dsc_init(&d);
    d.bg_color = c;
    d.bg_opa = LV_OPA_COVER;
    d.radius = LV_RADIUS_CIRCLE;
    lv_area_t a = {x - r, y - r, x + r, y + r};
    lv_draw_rect(layer, &d, &a);
}

// Text centered on cy: across the screen (center), from x (left) or ending at x (right).
void draw_text_at(lv_layer_t *layer, const char *text, const lv_font_t *font, int cy, lv_color_t c, lv_opa_t opa,
                  lv_text_align_t align, int x, int ox, int oy)
{
    lv_draw_label_dsc_t d;
    lv_draw_label_dsc_init(&d);
    d.text = text;
    d.text_local = 1;
    d.font = font;
    d.color = c;
    d.opa = opa;
    d.align = align;
    int h = lv_font_get_line_height(font);
    int x1 = 0;
    int x2 = SCREEN - 1;
    if (align == LV_TEXT_ALIGN_LEFT) {
        x1 = x;
    } else if (align == LV_TEXT_ALIGN_RIGHT) {
        x2 = x;
    } else if (x > 0) {
        x1 = x - 100;  // centered on x
        x2 = x + 100;
    }
    lv_area_t a = {x1 + ox, cy - h / 2 + oy, x2 + ox, cy - h / 2 + h - 1 + oy};
    lv_draw_label(layer, &d, &a);
}

void draw_text(lv_layer_t *layer, const char *text, const lv_font_t *font, int cy, lv_color_t c, lv_opa_t opa, int ox,
               int oy)
{
    draw_text_at(layer, text, font, cy, c, opa, LV_TEXT_ALIGN_CENTER, 0, ox, oy);
}

// One corner list: its label, then three rows (an empty row where there is no score), placed by list_row_cy.
void draw_list(lv_layer_t *layer, const char *label, const int *rows, bool top_list, lv_text_align_t align, int x,
               lv_color_t c, int ox, int oy)
{
    draw_text_at(layer, label, &ORBIT_LABEL_QUIET, LIST_LABEL_CY, c, LIST_LABEL_OPA, align, x, ox, oy);
    for (int i = 0; i < 3; i++) {
        if ((rows[i] < 0) || (top_list && (rows[i] == 0))) {
            continue;
        }
        char n[12];
        snprintf(n, sizeof(n), "%d", rows[i]);
        const lv_font_t *f = (top_list && (i == 0)) ? &ORBIT_SCORE_MID : &ORBIT_SCORE_SMALL;
        draw_text_at(layer, n, f, list_row_cy(i, top_list), c, LIST_ROW_OPA[i], align, x, ox, oy);
    }
}

// The dashed best score line (orbit_view.hpp: line_deg, line_masks_for): each dash an exact rotated rectangle from
// its coverage mask, drawn as an A8 image in the notch color at LINE_OPA. The masks are made again only when the
// line's angle changes (a game step, never while LVGL draws), so the draw tasks of one frame all read the same
// pixels. Only one notch carries the line at a time.
void draw_best_line(lv_layer_t *layer, const Game &g, int i, lv_color_t c, int ox, int oy)
{
    static LineMasks masks;
    static lv_image_dsc_t img[LINE_DASHES] = {};
    bool remade = line_masks_for(masks, line_deg(g, i));
    for (int k = 0; k < LINE_DASHES; k++) {
        const DashMask &m = masks.dash[k];
        if (remade) {
            img[k].header.magic = LV_IMAGE_HEADER_MAGIC;
            img[k].header.cf = LV_COLOR_FORMAT_A8;
            img[k].header.w = (uint32_t)m.w;
            img[k].header.h = (uint32_t)m.h;
            img[k].header.stride = (uint32_t)m.w;
            img[k].data_size = (uint32_t)(m.w * m.h);
            img[k].data = m.a;
            lv_image_cache_drop(&img[k]);
        }
        lv_draw_image_dsc_t d;
        lv_draw_image_dsc_init(&d);
        d.src = &img[k];
        d.recolor = c;
        d.recolor_opa = LV_OPA_COVER;
        d.opa = LINE_OPA;
        lv_area_t a = {m.x + ox, m.y + oy, m.x + ox + m.w - 1, m.y + oy + m.h - 1};
        lv_draw_image(layer, &d, &a);
    }
}

// An icon mask (orbit_view.hpp: IconMask) as an A8 image: LVGL draws it in the image's recolor.
template <int W, int H>
void draw_mask(lv_layer_t *layer, const IconMask<W, H> &m, lv_image_dsc_t &img, int x, int y, lv_color_t ink,
               lv_opa_t opa)
{
    if (img.data == nullptr) {
        img.header.magic = LV_IMAGE_HEADER_MAGIC;
        img.header.cf = LV_COLOR_FORMAT_A8;
        img.header.w = W;
        img.header.h = H;
        img.header.stride = W;
        img.data_size = W * H;
        img.data = m.a;
    }
    lv_draw_image_dsc_t d;
    lv_draw_image_dsc_init(&d);
    d.src = &img;
    d.recolor = ink;
    d.recolor_opa = LV_OPA_COVER;
    d.opa = opa;
    lv_area_t a = {x, y, x + W - 1, y + H - 1};
    lv_draw_image(layer, &d, &a);
}

// The speaker (orbit_view.hpp: body_mask, cross_mask, SpeakerLook), its center pixel at cx0, cy0: the box and the
// cone, then two waves (sound on, LVGL arcs at k times WAVE_R) or the X (off).
void draw_speaker(lv_layer_t *layer, int cx0, int cy0, SpeakerLook look, lv_color_t ink, lv_opa_t opa, int ox, int oy,
                  float k = 1)
{
    cx0 += ox;
    cy0 += oy;
    static lv_image_dsc_t body = {};
    draw_mask(layer, body_mask(), body, cx0 + BODY_LEFT, cy0 + BODY_TOP, ink, opa);
    if (look == SpeakerLook::WAVES) {
        lv_draw_arc_dsc_t w;
        lv_draw_arc_dsc_init(&w);
        w.color = ink;
        w.opa = opa;
        w.width = WAVE_W;
        w.rounded = 1;
        w.center.x = cx0;
        w.center.y = cy0;
        w.start_angle = 310;
        w.end_angle = 50;
        for (int r : WAVE_R) {
            w.radius = (int32_t)std::lround(r * k);
            lv_draw_arc(layer, &w);
        }
    } else {
        static lv_image_dsc_t cross = {};
        draw_mask(layer, cross_mask(), cross, cx0 + CROSS_LEFT, cy0 + CROSS_TOP, ink, opa);
    }
}

// The mode on First's tab (orbit_view.hpp: mode_arrow_right, mode_icon_x and the MODE_ sizes): a filled ball and
// a bold arrow beside it. Outer lane: the ball on the left, the arrow pointing right (a flip goes inward); inner
// lane: mirrored.
void draw_mode_icon(lv_layer_t *layer, int cx, int cy, bool arrow_right, lv_color_t ink, int ox, int oy)
{
    cy += oy;
    ModeIconX m = mode_icon_x(cx + ox, arrow_right);
    int dir = arrow_right ? 1 : -1;
    lv_draw_rect_dsc_t ball;
    lv_draw_rect_dsc_init(&ball);
    ball.bg_color = ink;
    ball.bg_opa = LV_OPA_COVER;
    ball.radius = LV_RADIUS_CIRCLE;
    int r = MODE_BALL_PX / 2;
    lv_area_t a = {m.ball_x - r, cy - r, m.ball_x - r + MODE_BALL_PX - 1, cy - r + MODE_BALL_PX - 1};
    lv_draw_rect(layer, &ball, &a);
    lv_draw_line_dsc_t shaft;
    lv_draw_line_dsc_init(&shaft);
    shaft.color = ink;
    shaft.width = MODE_SHAFT_PX;
    shaft.p1.x = m.tail_x;
    shaft.p1.y = cy;
    shaft.p2.x = m.tip_x - dir * (MODE_HEAD_LEN_PX - 1);
    shaft.p2.y = cy;
    lv_draw_line(layer, &shaft);
    lv_draw_triangle_dsc_t head;
    lv_draw_triangle_dsc_init(&head);
    head.color = ink;
    head.opa = LV_OPA_COVER;
    head.p[0].x = m.tip_x;
    head.p[0].y = cy;
    head.p[1].x = m.tip_x - dir * MODE_HEAD_LEN_PX;
    head.p[1].y = cy - MODE_HEAD_H_PX / 2;
    head.p[2].x = m.tip_x - dir * MODE_HEAD_LEN_PX;
    head.p[2].y = cy + MODE_HEAD_H_PX / 2;
    lv_draw_triangle(layer, &head);
}

// The key tabs on the top edge (orbit_view.hpp): the mode, the speaker, the play triangle.
void draw_tabs(lv_layer_t *layer, int ox, int oy)
{
    const Palette &p = s.game->palette();
    lv_color_t ink = color(Item::BACKGROUND);
    uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
    for (int i = 0; i < 3; i++) {
        bool flash = (s.flash_tab == i) && tab_flashing(s.flash_since, now);
        Area b = tab_area(i, flash);
        lv_draw_rect_dsc_t d;
        lv_draw_rect_dsc_init(&d);
        d.bg_color = lv_color_hex(tab_rgb(p, flash));
        d.bg_opa = LV_OPA_COVER;
        d.radius = TAB_RADIUS;
        lv_area_t a = {b.x1 + ox, -TAB_RADIUS + oy, b.x2 + ox, b.y2 + oy};
        lv_draw_rect(layer, &d, &a);
        int cy = tab_icon_cy(flash);
        int cx = TAB_X[i] + TAB_W / 2;
        if (i == 0) {
            draw_mode_icon(layer, cx, cy, mode_arrow_right(*s.game), ink, ox, oy);
        } else if (i == 1) {
            draw_speaker(layer, cx + 1, cy, tab_speaker_look(s.muted), ink, LV_OPA_COVER, ox, oy, SPEAKER_K);
        } else {
            lv_draw_triangle_dsc_t tri;
            lv_draw_triangle_dsc_init(&tri);
            tri.color = ink;
            tri.opa = LV_OPA_COVER;
            tri.p[0].x = cx - PLAY_BACK + ox;
            tri.p[0].y = cy - PLAY_HALF_H + oy;
            tri.p[1].x = cx - PLAY_BACK + ox;
            tri.p[1].y = cy + PLAY_HALF_H + oy;
            tri.p[2].x = cx + PLAY_FRONT + ox;
            tri.p[2].y = cy + oy;
            lv_draw_triangle(layer, &tri);
        }
    }
}

// The menu (the key tabs are drawn in draw_cb): the mode's best large in the center with a small "BEST" over it,
// the last 3 (LAST) and the top 3 (BEST) in the top corners. The mode shows only by the balls on their lanes (both outer: Symmetric; one on each lane: Equidistant).
void draw_menu(lv_layer_t *layer, int ox, int oy)
{
    const Game &g = *s.game;
    lv_color_t text = color(Item::TEXT);
    const Scores &sc = g.scores();
    if (sc.top[0] > 0) {
        char n[12];
        snprintf(n, sizeof(n), "%d", sc.top[0]);
        draw_text(layer, n, &ORBIT_SCORE_FONT, MENU_BEST_CY, text, LV_OPA_COVER, ox, oy);
        draw_text(layer, MENU_BEST_LABEL, &ORBIT_LABEL_MENU, menu_best_label_cy(), text, MENU_BEST_LABEL_OPA, ox, oy);
    }
    draw_list(layer, LAST_LIST_LABEL, sc.last, false, LV_TEXT_ALIGN_LEFT, LIST_LEFT, text, ox, oy);
    draw_list(layer, TOP_LIST_LABEL, sc.top, true, LV_TEXT_ALIGN_RIGHT, LIST_RIGHT, text, ox, oy);
}

// During play: the menu's LAST and BEST lists in the top corners and, for a moment
// after a Middle press, the sound indicator under the Middle key (as the last snapshot has it, fading).
void draw_play_extras(lv_layer_t *layer, int ox, int oy)
{
    const Game &g = *s.game;
    lv_color_t text = color(Item::TEXT);
    const Scores &sc = g.scores();
    draw_list(layer, LAST_LIST_LABEL, sc.last, false, LV_TEXT_ALIGN_LEFT, LIST_LEFT, text, ox, oy);
    draw_list(layer, TOP_LIST_LABEL, sc.top, true, LV_TEXT_ALIGN_RIGHT, LIST_RIGHT, text, ox, oy);
    if ((g.screen() == Screen::GAME) && (s.drawn.sound_icon_opa > 0)) {
        draw_speaker(layer, MUTE_ICON_CX, MUTE_ICON_CY, s.drawn.sound_icon_look, text, s.drawn.sound_icon_opa, ox, oy,
                     SPEAKER_K);
    }
}

// The playfield's drawing, for the area LVGL redraws now: the track, the best line, the notches, the balls, the
// score (or the menu) and the burst's drops, in the original's order. LVGL clips each to the area.
void draw_cb(lv_event_t *e)
{
    if (s.game == nullptr) {
        return;
    }
    const Game &g = *s.game;
    lv_layer_t *layer = lv_event_get_layer(e);
    // The camera shake is not drawn here: the app sends a kept frame moved by it (shake_frame).
    const int ox = 0;
    const int oy = 0;
    // The background (the field draws its own, so a color change never restyles an object), then the ring.
    lv_draw_rect_dsc_t bg;
    lv_draw_rect_dsc_init(&bg);
    bg.bg_color = color(Item::BACKGROUND);
    bg.bg_opa = LV_OPA_COVER;
    lv_area_t all = {0, 0, SCREEN - 1, SCREEN - 1};
    lv_draw_rect(layer, &bg, &all);
    lv_draw_arc_dsc_t arc;
    lv_draw_arc_dsc_init(&arc);
    arc.center.x = (int32_t)CX + ox;
    arc.center.y = (int32_t)CY + oy;
    arc.opa = LV_OPA_COVER;
    arc.color = color(Item::TRACK);
    arc.width = RING_WIDTH_PX;
    arc.radius = RING_OUTER_PX;
    arc.start_angle = 0;
    arc.end_angle = 360;
    lv_draw_arc(layer, &arc);
    if (g.screen() == Screen::GAME) {
        for (int i = 0; i < MAX_NOTCHES; i++) {
            if (g.notch(i).on && g.notch(i).line) {
                draw_best_line(layer, g, i, color(Item::OBSTACLE), ox, oy);
            }
        }
        for (int i = 0; i < MAX_NOTCHES; i++) {
            if (g.notch(i).on) {
                draw_radial(layer, notch_box(g, i), color(Item::OBSTACLE), LV_OPA_COVER, ox, oy);
            }
        }
    }
    if (g.screen() == Screen::MENU) {
        draw_tabs(layer, ox, oy);
    }
    for (int i = 0; i < 2; i++) {
        int x, y, r;
        ball_px(g, i, &x, &y, &r);
        draw_circle(layer, x + ox, y + oy, r, color(Item::PLAYER));
    }
    lv_color_t player = color(Item::PLAYER);
    if (g.screen() == Screen::GAME) {
        snprintf(s.score_text, sizeof(s.score_text), "%d", g.score());
        draw_text(layer, s.score_text, &ORBIT_SCORE_FONT, SCORE_CY, color(Item::TEXT), LV_OPA_COVER, ox, oy);
        draw_play_extras(layer, ox, oy);
    } else {
        draw_menu(layer, ox, oy);
    }
    // The burst's drops, over everything, in the ball color (fading a little on the way back).
    lv_draw_rect_dsc_t drop;
    lv_draw_rect_dsc_init(&drop);
    drop.bg_color = player;
    drop.radius = LV_RADIUS_CIRCLE;
    for (int i = 0; i < 2; i++) {
        const Burst &b = g.burst(i);
        if (!b.on()) {
            continue;
        }
        for (int k = 0; k < death::DROPS; k++) {
            if (!b.shown(k)) {
                continue;
            }
            int x, y, n;
            drop_box(b.drop(k), &x, &y, &n);
            drop.bg_opa = drop_opa(b, k);
            lv_area_t a = {x + ox, y + oy, x + ox + n - 1, y + oy + n - 1};
            lv_draw_rect(layer, &drop, &a);
        }
    }
}

void display_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_RENDER_START) {
        s.render_start = esp_timer_get_time();
        return;
    }
    int64_t took = esp_timer_get_time() - s.render_start;
    if (s.death.on) {
        s.death.frames++;
        s.death.lvgl += took;
        s.death.worst = (took > s.death.worst) ? took : s.death.worst;
    }
    s.stats.frames++;
    s.stats.render_sum += took;
    s.stats.render_worst = (took > s.stats.render_worst) ? took : s.stats.render_worst;
}

// The screen behind the field, once at open: the field draws its own background (draw_cb) so a color change
// never restyles an object, which would redraw the whole screen.
void set_background(void)
{
    lv_obj_set_style_bg_color(s.screen, color(Item::BACKGROUND), 0);
}

/* ---------- the game's step ---------- */

float random_between(float lo, float hi)
{
    return lo + (hi - lo) * ((float)(esp_random() >> 8) / 16777216.0f);
}

void stats_log(int64_t now)
{
    Stats &st = s.stats;
    if (st.since == 0) {
        st = Stats();
        st.since = now;
        return;
    }
    int64_t span = now - st.since;
    if (span < 1000000) {
        return;
    }
    if (s.game->screen() == Screen::GAME) {
        ESP_UTILS_LOGI("Play: %.1f fps, frame %.1f ms average, %.1f ms worst, step %.2f ms, %.1f areas a frame, "
                       "%u full (%u in one frame), score %d, stage %d", (double)st.frames * 1e6 / (double)span,
                       st.frames ? (double)st.render_sum / st.frames / 1000.0 : 0.0, (double)st.render_worst / 1000.0,
                       st.steps ? (double)st.step_sum / st.steps / 1000.0 : 0.0,
                       st.steps ? (double)st.areas / st.steps : 0.0, (unsigned)st.full, (unsigned)st.whole, s.game->score(),
                       s.game->level());
    }
    st = Stats();
    st.since = now;
}

/* ---------- the death's camera shake ---------- */

// Draws the given areas of the screen into the kept frame (the lent frame 0), the way lv_snapshot draws the whole
// screen but clipped to each area, so only what changed is drawn again.
bool render_areas(const Area *areas, int count)
{
    lv_display_t *disp = lv_obj_get_display(s.screen);
    lv_draw_buf_t buf;
    if (lv_draw_buf_init(&buf, SCREEN, SCREEN, LV_COLOR_FORMAT_RGB565, SCREEN * sizeof(uint16_t), s.buffers.frames[0],
                         (uint32_t)s.buffers.frame_bytes) != LV_RESULT_OK) {
        return false;
    }
    lv_display_enable_invalidation(disp, false);
    lv_layer_t layer;
    lv_layer_init(&layer);
    layer.draw_buf = &buf;
    layer.buf_area = {0, 0, SCREEN - 1, SCREEN - 1};
    layer.color_format = LV_COLOR_FORMAT_RGB565;
    lv_display_t *disp_old = lv_refr_get_disp_refreshing();
    lv_layer_t *layer_old = disp->layer_head;
    disp->layer_head = &layer;
    lv_refr_set_disp_refreshing(disp);
    for (int i = 0; i < count; i++) {
        lv_area_t a = {areas[i].x1, areas[i].y1, areas[i].x2, areas[i].y2};
        layer._clip_area = a;
        layer.phy_clip_area = a;
        lv_obj_redraw(&layer, s.screen);
    }
    while (layer.draw_task_head) {
        lv_draw_dispatch_wait_for_request();
        lv_draw_dispatch();
    }
    disp->layer_head = layer_old;
    lv_refr_set_disp_refreshing(disp_old);
    lv_display_enable_invalidation(disp, true);
    return true;
}

// The whole screen into the kept frame (as whole_frame draws it).
bool render_all(void)
{
    lv_display_t *disp = lv_obj_get_display(s.screen);
    lv_display_enable_invalidation(disp, false);
    lv_draw_buf_t buf;
    bool ok = lv_draw_buf_init(&buf, SCREEN, SCREEN, LV_COLOR_FORMAT_RGB565, SCREEN * sizeof(uint16_t),
                               s.buffers.frames[0], (uint32_t)s.buffers.frame_bytes) == LV_RESULT_OK;
    ok = ok && (lv_snapshot_take_to_draw_buf(s.screen, LV_COLOR_FORMAT_RGB565, &buf) == LV_RESULT_OK);
    lv_display_enable_invalidation(disp, true);
    return ok;
}

bool can_shake(void)
{
    return s.have_buffers && !s.shake_failed && (s.buffers.frame_bytes >= (size_t)SCREEN * SCREEN * sizeof(uint16_t));
}

// One frame while the screen shakes (and the frame after, which puts it back): the kept frame is brought up to date
// (all of it, or only the redraw areas) and sent moved by the shake's offset, the whole screen when the offset
// changed, else only the redraw areas (plan_shake_step). False when it failed: the caller has LVGL redraw it all.
bool shake_frame(const Game &g, const Redraw &r)
{
    if (control_panel_shown()) {
        return false;  // no frame of its own under the control panel: LVGL draws it, the panel over it
    }
    int64_t t0 = esp_timer_get_time();
    int ox = g.shake_x();
    int oy = g.shake_y();
    ShakeStep step = plan_shake_step(s.shake_shown, r.full || s.redraw_all, ox, oy, s.shown_ox, s.shown_oy);
    bool ok = step.render_all ? render_all() : render_areas(r.areas, r.count);
    int64_t t1 = esp_timer_get_time();
    int64_t panel_us = 0;
    int64_t rows_us = 0;
    int sent = 0;
    if (ok && step.push_all) {
        ok = esp_brookesia::apps::video::player_show_still_shifted(lv_obj_get_display(s.screen), s.buffers.frames[0],
                ox, oy, nullptr, 0, &panel_us, &rows_us);
        sent = 1;
    } else if (ok) {
        esp_brookesia::apps::video::StillRect rects[MAX_AREAS];
        for (int i = 0; i < r.count; i++) {
            Area w;
            if (shake_window(r.areas[i], ox, oy, &w)) {
                rects[sent++] = {w.x1, w.y1, w.x2, w.y2};
            }
        }
        if (sent > 0) {
            ok = esp_brookesia::apps::video::player_show_still_shifted(lv_obj_get_display(s.screen),
                    s.buffers.frames[0], ox, oy, rects, sent, &panel_us, &rows_us);
        }
    }
    int64_t t2 = esp_timer_get_time();
    if (!ok) {
        ESP_UTILS_LOGW("Shake: the kept frame failed, LVGL draws the rest without the shake");
        s.shake_failed = true;
        s.shake_shown = false;
        s.redraw_all = true;
        return false;
    }
    s.shake_shown = g.shaking();
    s.shown_ox = ox;
    s.shown_oy = oy;
    DeathLog &d = s.death;
    d.frames++;
    d.shake_frames++;
    if (step.push_all) {
        d.full_pushes++;
    } else {
        d.part_pushes++;
    }
    d.shake_render += t1 - t0;
    d.shake_push += t2 - t1;
    d.worst = (t2 - t0 > d.worst) ? t2 - t0 : d.worst;
    ESP_UTILS_LOGI("Shake frame %u: offset %+d,%+d, drew %s (%.1f ms), sent %s (%.1f ms, rows %.1f ms), %.1f ms in all",
                   (unsigned)d.shake_frames, ox, oy, step.render_all ? "the whole screen" : "the redraw areas",
                   (double)(t1 - t0) / 1000.0, step.push_all ? "the whole screen" : (sent ? "the redraw areas" : "nothing"),
                   (double)panel_us / 1000.0, (double)rows_us / 1000.0, (double)(t2 - t0) / 1000.0);
    return true;
}

// A death's log line, once it is over (the last drop landed and the shake is done).
void death_log(const Game &g, int64_t now)
{
    DeathLog &d = s.death;
    if (!d.on && g.dying()) {
        d = DeathLog();
        d.on = true;
        d.since = now;
        return;
    }
    if (!d.on || g.dying() || s.shake_shown) {
        return;
    }
    double span = (double)(now - d.since) / 1e6;
    ESP_UTILS_LOGI("Death: %.2f s, %u frames (%.1f fps), slowest %.1f ms; shake %u frames (%u whole screens, %u areas "
                   "only): drawing %.1f ms, sending %.1f ms; the other frames (LVGL areas) %.1f ms; %.1f ms in all",
                   span, (unsigned)d.frames, span > 0 ? d.frames / span : 0.0, (double)d.worst / 1000.0,
                   (unsigned)d.shake_frames, (unsigned)d.full_pushes, (unsigned)d.part_pushes,
                   (double)d.shake_render / 1000.0, (double)d.shake_push / 1000.0, (double)d.lvgl / 1000.0,
                   (double)(d.shake_render + d.shake_push + d.lvgl) / 1000.0);
    d.on = false;
}

void tick_cb(lv_timer_t *t)
{
    (void)t;
    if (s.game == nullptr) {
        return;
    }
    // The control panel is on screen: the game stands still under it (no step, no frame of its own; the panel
    // draws over what LVGL has), and the first step after it starts from 0 s.
    if (control_panel_shown()) {
        s.last_us = 0;
        orbit_audio_poll();
        return;
    }
    Game &g = *s.game;
    if (g.end_run_if_screen_off(screen_idle_screen_off())) {
        ESP_UTILS_LOGI("The screen went off: the run ends (score %d), back to the menu", g.score());
    }
    int64_t now = esp_timer_get_time();
    float dt = (s.last_us == 0) ? 0 : (float)(now - s.last_us) / 1e6f;
    s.last_us = now;
    g.step(dt);
    if (g.flips() != s.flips_seen) {
        s.flips_seen = g.flips();
        orbit_audio_jump(random_between(JUMP_PITCH_MIN, JUMP_PITCH_MAX));
    }
    if (g.bursts() != s.bursts_seen) {
        s.bursts_seen = g.bursts();
        orbit_audio_death(random_between(DEATH_PITCH_MIN, DEATH_PITCH_MAX));
    }
    if (g.take_save()) {
        save_scores();
    }
    uint32_t now_ms = (uint32_t)(now / 1000);
    sound_icon_follow(s.sound_icon, g.screen(), now_ms);
    Snapshot next = snapshot(g, s.sound_icon, now_ms);
    Redraw r = plan_redraw(s.drawn, next);
    // The stand in digits (no Score font in the build) are larger than the score's area: redraw it all.
    if (!ORBIT_HAVE_SCORE_FONT && (next.score != s.drawn.score)) {
        r.full = true;
    }
    s.drawn = next;
    death_log(g, now);
    if (!g.dying()) {
        s.shake_failed = false;
    }
    // A tab's flash ends: its longer, brighter box goes back.
    if ((s.flash_tab >= 0) && !tab_flashing(s.flash_since, (uint32_t)(now / 1000))) {
        Area f = tab_area(s.flash_tab, true);
        lv_area_t fa = {f.x1, f.y1, f.x2, f.y2};
        lv_obj_invalidate_area(s.field, &fa);
        s.flash_tab = -1;
    }
    // The camera shake, and the frame after it that puts the picture back: from the kept frame (shake_frame).
    if ((g.shaking() || s.shake_shown) && can_shake() && shake_frame(g, r)) {
        s.redraw_all = false;
        s.colors_logged = next.palette;
        s.hits_logged = g.hits();
        s.stats.full++;
    } else if (r.full || s.redraw_all || s.shake_shown) {
        // A color change (a stage, a restart, the menu) redraws everything (plan_redraw), in one frame when it can.
        s.shake_shown = false;
        s.redraw_all = false;
        bool colors = next.palette != s.colors_logged;
        s.colors_logged = next.palette;
        const char *why = !colors ? "Redraw" : (g.screen() == Screen::MENU) ? "Menu colors" :
                          (g.hits() != s.hits_logged) ? "Restart colors" : "Stage colors";
        s.hits_logged = g.hits();
        if (!whole_frame(colors, why)) {
            lv_obj_invalidate(s.field);
        }
        s.stats.full++;
    } else {
        for (int i = 0; i < r.count; i++) {
            lv_area_t a = {r.areas[i].x1, r.areas[i].y1, r.areas[i].x2, r.areas[i].y2};
            lv_obj_invalidate_area(s.field, &a);
        }
        s.stats.areas += r.count;
    }
    s.stats.step_sum += esp_timer_get_time() - now;
    s.stats.steps++;
    stats_log(now);
    orbit_audio_poll();
}

/* ---------- input ---------- */

void toggle_sound(void)
{
    s.muted = !s.muted;
    orbit_audio_set_muted(s.muted);
    // During a run the new state shows under the Middle key for a moment (orbit_view.hpp: SoundIcon).
    if (s.game->screen() == Screen::GAME) {
        s.sound_icon = sound_icon_pressed(s.muted, (uint32_t)(esp_timer_get_time() / 1000));
    }
    save_scores();
    ESP_UTILS_LOGI("Sound %s", s.muted ? "off" : "on");
}

void invalidate(const Area &a)
{
    lv_area_t la = {a.x1, a.y1, a.x2, a.y2};
    lv_obj_invalidate_area(s.field, &la);
}

// A frame where everything changes (a color change, the shake, the screen or the mode): LVGL's own redraw sends
// the screen in 50 row strips, each drawn and then flushed, about 100 ms from the top to the bottom, so a color
// change showed as a wipe down the screen over several panel refreshes, the old colors under the new. Here the
// whole frame is drawn first into a lent frame buffer (lv_snapshot), and only then sent to the panel top to bottom
// with nothing in between (player_show_still, as Album Clock does), so the panel gets it at the bus speed. False
// when it could not (no lent buffers, the snapshot or the panel failed): the caller has LVGL redraw it.
bool whole_frame(bool log_it, const char *why)
{
    if (control_panel_shown()) {
        return false;  // under the control panel LVGL draws it, the panel over it
    }
    if (!s.have_buffers || (s.buffers.frame_bytes < (size_t)SCREEN * SCREEN * sizeof(uint16_t))) {
        return false;
    }
    lv_display_t *disp = lv_obj_get_display(s.screen);
    int64_t t0 = esp_timer_get_time();
    lv_display_enable_invalidation(disp, false);
    lv_draw_buf_t buf;
    bool ok = lv_draw_buf_init(&buf, SCREEN, SCREEN, LV_COLOR_FORMAT_RGB565, SCREEN * sizeof(uint16_t),
                               s.buffers.frames[0], (uint32_t)s.buffers.frame_bytes) == LV_RESULT_OK;
    ok = ok && (lv_snapshot_take_to_draw_buf(s.screen, LV_COLOR_FORMAT_RGB565, &buf) == LV_RESULT_OK);
    int64_t t_render = esp_timer_get_time();
    int64_t panel_us = 0;
    int64_t rows_us = 0;
    ok = ok && esp_brookesia::apps::video::player_show_still(disp, s.buffers.frames[0], &panel_us, &rows_us);
    lv_display_enable_invalidation(disp, true);
    if (!ok) {
        ESP_UTILS_LOGW("%s: not sent in one frame, LVGL draws it", why);
        return false;
    }
    s.stats.whole++;
    if (log_it) {
        ESP_UTILS_LOGI("%s in one frame: %d ms (render %d ms, panel %d ms, of which the rows %d ms)", why,
                       (int)((esp_timer_get_time() - t0) / 1000), (int)((t_render - t0) / 1000),
                       (int)(panel_us / 1000), (int)(rows_us / 1000));
    }
    return true;
}

// A key press (Middle's short press counts on its release), by key_action (orbit_view.hpp).
void on_key(int i)
{
    Game &g = *s.game;
    uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
    if (g.screen() == Screen::MENU) {
        s.flash_tab = i;
        s.flash_since = now;
    }
    switch (key_action(g.screen(), i)) {
    case KeyAction::FLIP:
        g.press();
        break;
    case KeyAction::MENU:
        ESP_UTILS_LOGI("First: the menu (score %d), both balls burst", g.score());
        g.to_menu();
        break;
    case KeyAction::SOUND:
        toggle_sound();
        if (g.screen() != Screen::GAME) {
            s.redraw_all = true;
        }
        break;
    case KeyAction::MODE:
        g.toggle_mode();
        ESP_UTILS_LOGI("First: %s", (g.mode() == Mode::SYMMETRIC) ? "Symmetric" : "Equidistant");
        break;
    case KeyAction::START:
        ESP_UTILS_LOGI("Last: play%s", g.dying() ? " (the menu's death ends)" : "");
        g.start();
        break;
    case KeyAction::NONE:
        break;
    }
}

void on_middle(void)
{
    on_key(1);
}

void keys_cb(lv_timer_t *t)
{
    (void)t;
    if (s.game == nullptr) {
        return;
    }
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
        // The level each key has now counts as released (the power key's resting level depends on the board).
        for (int i = 0; i < 3; i++) {
            s.debounce[i].start(gpio_get_level(KEY_GPIO[i]));
            s.key_down[i] = false;
        }
        s.middle.reset();
        s.keys_started = true;
        return;
    }
    uint32_t now = (uint32_t)(esp_timer_get_time() / 1000);
    for (int i = 0; i < 3; i++) {
        s.debounce[i].update(gpio_get_level(KEY_GPIO[i]));
        // The key that turned the screen or the board on reads as up until it is released (screen_idle).
        bool down = screen_idle_key_level((int)KEY_GPIO[i], s.debounce[i].pressed());
        if (i == 1) {
            if (s.middle.update(down, now)) {
                on_middle();
            }
            continue;
        }
        if (down == s.key_down[i]) {
            continue;
        }
        s.key_down[i] = down;
        if (down) {
            on_key(i);
        }
    }
}

/* ---------- open and close ---------- */

void build_ui(lv_obj_t *screen)
{
    s.screen = screen;
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    lv_obj_remove_flag(screen, LV_OBJ_FLAG_SCROLLABLE);
    s.field = lv_obj_create(screen);
    lv_obj_remove_style_all(s.field);
    lv_obj_set_pos(s.field, 0, 0);
    lv_obj_set_size(s.field, SCREEN, SCREEN);
    lv_obj_set_style_bg_opa(s.field, LV_OPA_TRANSP, 0);
    lv_obj_remove_flag(s.field, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_remove_flag(s.field, LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_add_event_cb(s.field, draw_cb, LV_EVENT_DRAW_MAIN, nullptr);
    set_background();
}

void stop_timers(void)
{
    lv_timer_t **timers[] = {&s.tick, &s.keys_timer};
    for (lv_timer_t **t : timers) {
        if (*t != nullptr) {
            lv_timer_delete(*t);
            *t = nullptr;
        }
    }
}

void start_audio(void)
{
#if ORBIT_HAVE_SFX
    orbit_audio_open(orbit_jump_start, (size_t)(orbit_jump_end - orbit_jump_start), orbit_death_start,
                     (size_t)(orbit_death_end - orbit_death_start), s.muted);
#else
    orbit_audio_open(nullptr, 0, nullptr, 0, s.muted);
#endif
}

} // namespace

OrbitDuet *OrbitDuet::_instance = nullptr;

OrbitDuet *OrbitDuet::requestInstance(bool use_status_bar, bool use_navigation_bar)
{
    if (_instance == nullptr) {
        _instance = new OrbitDuet(use_status_bar, use_navigation_bar);
    }
    return _instance;
}

OrbitDuet::OrbitDuet(bool use_status_bar, bool use_navigation_bar):
    App(APP_NAME, &esp_brookesia_app_icon_launcher_orbit_112_112, true, use_status_bar, use_navigation_bar)
{
}

OrbitDuet::~OrbitDuet()
{
}

bool OrbitDuet::run(void)
{
    orientation_lock(UPRIGHT);
    void *mem = heap_caps_malloc(sizeof(Game), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    ESP_UTILS_CHECK_NULL_RETURN(mem, false, "No memory for the game");
    s.game = new (mem) Game(esp_random());
    load_scores();
    s.flips_seen = s.game->flips();
    s.bursts_seen = s.game->bursts();
    build_ui(lv_screen_active());
    s.sound_icon = SoundIcon();
    s.drawn = snapshot(*s.game, s.sound_icon, (uint32_t)(esp_timer_get_time() / 1000));
    s.colors_logged = s.drawn.palette;
    s.hits_logged = s.game->hits();
    if (!s.have_buffers) {
        s.have_buffers = esp_brookesia::apps::video::player_lend_buffers(&s.buffers);
    }
    ESP_UTILS_LOGI("Whole frames: %s", s.have_buffers ? "in a lent frame" : "no lent frame, LVGL strips");
    s.last_us = 0;
    s.stats = Stats();
    s.keys_started = false;
    s.disp = lv_display_get_default();
    if (s.disp != nullptr) {
        lv_display_add_event_cb(s.disp, display_cb, LV_EVENT_RENDER_START, nullptr);
        lv_display_add_event_cb(s.disp, display_cb, LV_EVENT_RENDER_READY, nullptr);
    }
    s.tick = lv_timer_create(tick_cb, TICK_MS, nullptr);
    s.keys_timer = lv_timer_create(keys_cb, KEY_POLL_MS, nullptr);
    start_audio();
    ESP_UTILS_LOGI("Open: %s, sound %s, score font %s, effects %s (PSRAM free %u, internal free %u)",
                   (s.game->mode() == Mode::SYMMETRIC) ? "Symmetric" : "Equidistant", s.muted ? "off" : "on",
                   ORBIT_HAVE_SCORE_FONT ? "Score" : "Lato (no media/orbit-duet at build)",
                   ORBIT_HAVE_SFX ? "in the image" : "none (no media/orbit-duet at build)",
                   (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                   (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    return true;
}

bool OrbitDuet::back(void)
{
    ESP_UTILS_CHECK_FALSE_RETURN(notifyCoreClosed(), false, "Notify core closed failed");
    return true;
}

bool OrbitDuet::close(void)
{
    stop_timers();
    orientation_unlock();
    orbit_audio_close();
    if (s.disp != nullptr) {
        lv_display_remove_event_cb_with_user_data(s.disp, display_cb, nullptr);
        s.disp = nullptr;
    }
    if (s.game != nullptr) {
        if (s.game->screen() == Screen::GAME) {
            s.game->to_menu(false);  // keeps the last score and a top 3 reached, no burst
        }
        save_scores();
        s.game->~Game();
        heap_caps_free(s.game);
        s.game = nullptr;
    }
    if (s.have_buffers) {
        esp_brookesia::apps::video::player_return_buffers();
        s.have_buffers = false;
    }
    // The objects go with the app's screen, which Brookesia deletes after this returns.
    s.screen = nullptr;
    s.field = nullptr;
    return true;
}

bool OrbitDuet::pause(void)
{
    // A death still playing ends here, so nothing of it is left half done when the app comes back.
    if ((s.game != nullptr) && s.game->dying()) {
        s.game->end_death();
        s.death.on = false;
        ESP_UTILS_LOGI("Pause: the death ends (drops gone, the ball whole)");
    }
    if (s.tick != nullptr) {
        lv_timer_pause(s.tick);
    }
    if (s.keys_timer != nullptr) {
        lv_timer_pause(s.keys_timer);
    }
    orbit_audio_close();
    orientation_unlock();
    if (s.game != nullptr) {
        save_scores();
    }
    return true;
}

bool OrbitDuet::resume(void)
{
    orientation_lock(UPRIGHT);
    s.keys_started = false;
    s.last_us = 0;
    s.redraw_all = true;
    if (s.tick != nullptr) {
        lv_timer_resume(s.tick);
    }
    if (s.keys_timer != nullptr) {
        lv_timer_resume(s.keys_timer);
    }
    start_audio();
    return true;
}

ESP_UTILS_REGISTER_PLUGIN_WITH_CONSTRUCTOR(systems::base::App, OrbitDuet, APP_NAME, []()
{
    return std::shared_ptr<OrbitDuet>(OrbitDuet::requestInstance(), [](OrbitDuet * p) {});
})

} // namespace esp_brookesia::apps
