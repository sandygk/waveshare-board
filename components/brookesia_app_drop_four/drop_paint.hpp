#pragma once

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "lvgl.h"
#include "drop_ui.hpp"

// Draws 4 in a Row's screens without LVGL into an RGB565 frame (LVGL's byte order), one rectangle at a time: the
// app keeps the whole screen in a lent video frame shown by one LVGL image and repaints only what changed. The
// host tests draw the same code into PNGs (the mockups) and check that a part repainted alone matches the whole.
//
// The look is our own: a graphite slab with round holes on the black AMOLED, Coral (#FF6F5E) and Ice (#56C6FF)
// discs, white text in Lato. Key tabs hang from the top edge under the three keys, as in Poker and Orbit Duet.
namespace drop4 {

/* ---------- colors ---------- */

constexpr uint32_t C_BG = 0x07080B;
constexpr uint32_t C_SLAB_TOP = 0x2A2E39;
constexpr uint32_t C_SLAB_BOTTOM = 0x1B1E26;
constexpr uint32_t C_SLAB_RIM = 0x474D5C;
constexpr uint32_t C_SLAB_BAND = 0x343947;   // the cursor's column on the slab
constexpr uint32_t C_HOLE = 0x050608;
constexpr uint32_t C_TEXT = 0xFFFFFF;
constexpr uint32_t C_TEXT2 = 0xA4A9B6;
constexpr uint32_t C_TEXT3 = 0x5F6474;
constexpr uint32_t C_TAB = 0xDADDE5;
constexpr uint32_t C_TAB_FLASH = 0xFFFFFF;
constexpr uint32_t C_TAB_INK = 0x0B0C10;
constexpr uint32_t C_PILL = 0x15171E;
constexpr uint32_t C_PILL_SEL = 0x262A35;
constexpr uint32_t C_RING = 0xFFFFFF;

struct DiscColors {
    uint32_t face;
    uint32_t light;
    uint32_t rim;
    uint32_t groove;
};

constexpr DiscColors DISC[2] = {
    {0xFF6F5E, 0xFFA497, 0xC4473A, 0xE65747},  // Coral
    {0x56C6FF, 0xA6E3FF, 0x2A8ACB, 0x3FAEEA},  // Ice
};

/* ---------- layout (beyond drop_ui.hpp's board) ---------- */

constexpr int TAB_X[3] = {126, 240, 354};  // under the keys, as Poker's and Orbit Duet's tabs
constexpr int TAB_W = 52;
constexpr int TAB_H = 30;
constexpr int TAB_FLASH_H = 34;
constexpr int TAB_R = 10;
constexpr int TAB_ICON_Y = 15;

constexpr int STATUS_Y = 48;   // the turn line's middle
constexpr int SUB_Y = 75;      // the mode line's middle
constexpr int STATUS_DISC_R = 9;
constexpr int BOARD_R = 20;    // the slab's corners

constexpr int TITLE_Y = 92;    // the menu's title, middle of its capitals
constexpr int MINI_Y = 136;
constexpr int MINI_R = 8;
constexpr int ROW_X = 80;
constexpr int ROW_W = 320;
constexpr int ROW_H = 48;
constexpr int ROW_GAP = 10;
constexpr int ROW_TOP = 166;
constexpr int FOOTER_Y = 420;

/* ---------- what the screen shows ---------- */

enum class Icon : uint8_t { NONE, LEFT, RIGHT, UP, DOWN, DROP, DOT, MENU };

struct Row {
    char label[16] = "";
    char value[16] = "";
    bool selected = false;
    bool disabled = false;

    bool operator==(const Row &o) const
    {
        return (strcmp(label, o.label) == 0) && (strcmp(value, o.value) == 0) && (selected == o.selected) &&
               (disabled == o.disabled);
    }
};

struct Scene {
    Screen screen = Screen::MENU;
    Icon tab[3] = {Icon::NONE, Icon::NONE, Icon::NONE};
    bool tabs_dim = false;
    int flash = -1;

    // The game.
    int8_t cells[COLS][ROWS] = {};
    uint64_t win = 0;
    int band = -1;          // the cursor's column, lit on the slab (-1: none)
    bool hover = false;     // the disc over the board
    int hover_col = 3;
    int hover_player = 0;
    bool hover_dim = false; // over a full column
    int ghost_row = -1;     // where it would land, as a faint ring
    bool fall = false;
    int fall_col = 0;
    int fall_y = HOVER_Y;
    int fall_player = 0;
    char status[32] = "";
    int status_disc = -1;   // the disc before the turn line: a player, 2 for both (a draw), -1 none
    char sub[32] = "";
    char hint[48] = "";     // under the turn line when the game is over

    // The menu.
    int rows = 0;
    Row row[4];
    char footer[64] = "";

    bool same_cells(const Scene &o) const
    {
        return memcmp(cells, o.cells, sizeof(cells)) == 0;
    }
};

inline Scene build_scene(const Ui &ui)
{
    Scene s;
    s.screen = ui.screen;
    s.flash = ui.flash;
    if (ui.screen == Screen::MENU) {
        s.tab[0] = Icon::UP;
        s.tab[1] = Icon::DOT;
        s.tab[2] = Icon::DOWN;
        Item list[4];
        s.rows = ui.items(list);
        for (int i = 0; i < s.rows; i++) {
            Row &r = s.row[i];
            switch (list[i]) {
            case Item::CONTINUE:
                snprintf(r.label, sizeof(r.label), "Continue");
                break;
            case Item::NEW_GAME:
                snprintf(r.label, sizeof(r.label), "New game");
                break;
            case Item::PLAYERS:
                snprintf(r.label, sizeof(r.label), "Players");
                snprintf(r.value, sizeof(r.value), "%s", (ui.mode == Mode::VS_BOARD) ? "vs Board" : "Two players");
                break;
            case Item::LEVEL:
                snprintf(r.label, sizeof(r.label), "Level");
                snprintf(r.value, sizeof(r.value), "%s", level_name(ui.level));
                break;
            }
            r.selected = (i == ui.sel);
            r.disabled = !ui.item_enabled(list[i]);
        }
        snprintf(s.footer, sizeof(s.footer), "In a game, press both side keys for this menu");
        return s;
    }
    const Game &g = ui.game;
    for (int c = 0; c < COLS; c++) {
        for (int r = 0; r < ROWS; r++) {
            s.cells[c][r] = (int8_t)g.board.cell(c, r);
        }
    }
    s.win = g.win_cells;
    bool vs = (ui.mode == Mode::VS_BOARD);
    if (g.over()) {
        s.tab[1] = Icon::MENU;
        if (g.result == Result::DRAW) {
            snprintf(s.status, sizeof(s.status), "Draw");
            s.status_disc = 2;
        } else {
            s.status_disc = g.winner;
            if (vs) {
                snprintf(s.status, sizeof(s.status), "%s", (g.winner == BOARD_SIDE) ? "Board wins" : "You win");
            } else {
                snprintf(s.status, sizeof(s.status), "%s wins", player_name(g.winner));
            }
        }
        snprintf(s.hint, sizeof(s.hint), "Press the middle key for the menu");
    } else {
        s.tab[0] = Icon::LEFT;
        s.tab[1] = Icon::DROP;
        s.tab[2] = Icon::RIGHT;
        int mover = ui.falling ? ui.fall_player : g.turn();
        bool board = vs && (mover == BOARD_SIDE);
        s.tabs_dim = board || ui.falling;
        s.status_disc = mover;
        if (vs) {
            snprintf(s.status, sizeof(s.status), "%s", board ? "Board is thinking" : "Your turn");
        } else {
            snprintf(s.status, sizeof(s.status), "%s to play", player_name(mover));
        }
        if (ui.falling) {
            s.fall = true;
            s.fall_col = ui.fall_col;
            s.fall_y = ui.fall_now_y;
            s.fall_player = ui.fall_player;
        } else {
            s.hover = true;
            s.hover_col = ui.cursor;
            s.hover_player = g.turn();
            s.band = ui.cursor;
            if (g.can_drop(ui.cursor)) {
                s.ghost_row = g.board.height[ui.cursor];
            } else {
                s.hover_dim = true;
            }
        }
    }
    if (vs) {
        snprintf(s.sub, sizeof(s.sub), "vs Board \xC2\xB7 %s", level_name(ui.level));
    } else {
        snprintf(s.sub, sizeof(s.sub), "Two players");
    }
    return s;
}

/* ---------- rectangles ---------- */

struct Rect {
    int x0 = 0;
    int y0 = 0;
    int x1 = 0;  // exclusive
    int y1 = 0;

    bool empty() const
    {
        return (x1 <= x0) || (y1 <= y0);
    }
};

inline Rect clip_rect(Rect r)
{
    r.x0 = r.x0 < 0 ? 0 : r.x0;
    r.y0 = r.y0 < 0 ? 0 : r.y0;
    r.x1 = r.x1 > SCREEN ? SCREEN : r.x1;
    r.y1 = r.y1 > SCREEN ? SCREEN : r.y1;
    return r;
}

inline Rect unite(const Rect &a, const Rect &b)
{
    if (a.empty()) {
        return b;
    }
    if (b.empty()) {
        return a;
    }
    Rect r;
    r.x0 = a.x0 < b.x0 ? a.x0 : b.x0;
    r.y0 = a.y0 < b.y0 ? a.y0 : b.y0;
    r.x1 = a.x1 > b.x1 ? a.x1 : b.x1;
    r.y1 = a.y1 > b.y1 ? a.y1 : b.y1;
    return r;
}

constexpr Rect FULL_RECT = {0, 0, SCREEN, SCREEN};
constexpr Rect TABS_RECT = {0, 0, SCREEN, TAB_FLASH_H + 2};
constexpr Rect STATUS_RECT = {0, STATUS_Y - 16, SCREEN, SUB_Y + 13};
constexpr Rect HOVER_RECT = {0, HOVER_Y - DISC_R - 4, SCREEN, HOVER_Y + DISC_R + 5};
constexpr Rect BOARD_RECT = {BOARD_X - 4, BOARD_Y - 4, BOARD_X + BOARD_W + 4, BOARD_BOTTOM + 4};
constexpr Rect MENU_ROWS_RECT = {ROW_X - 6, ROW_TOP - 6, ROW_X + ROW_W + 6, ROW_TOP + 4 * (ROW_H + ROW_GAP) + 6};

// A column of the board, from the hover row down (the fall) or the slab only.
inline Rect column_rect(int col, bool from_hover)
{
    Rect r;
    r.x0 = cell_x(col) - CELL / 2 - 3;
    r.x1 = cell_x(col) + CELL / 2 + 3;
    r.y0 = from_hover ? HOVER_RECT.y0 : BOARD_RECT.y0;
    r.y1 = BOARD_RECT.y1;
    return r;
}

// The parts of the screen that differ between two scenes. Returns how many rectangles went in out (at most 8).
inline int changed_rects(const Scene &a, const Scene &b, Rect out[8])
{
    int n = 0;
    auto add = [&](Rect r) {
        if (n < 8) {
            out[n++] = r;
        } else {
            out[7] = unite(out[7], r);
        }
    };
    if (a.screen != b.screen) {
        out[0] = FULL_RECT;
        return 1;
    }
    if ((memcmp(a.tab, b.tab, sizeof(a.tab)) != 0) || (a.tabs_dim != b.tabs_dim) || (a.flash != b.flash)) {
        add(TABS_RECT);
    }
    if (a.screen == Screen::MENU) {
        bool rows = (a.rows != b.rows);
        for (int i = 0; !rows && (i < a.rows); i++) {
            rows = !(a.row[i] == b.row[i]);
        }
        if (rows) {
            add(MENU_ROWS_RECT);
        }
        if (strcmp(a.footer, b.footer) != 0) {
            add(Rect{0, FOOTER_Y - 16, SCREEN, FOOTER_Y + 16});
        }
        return n;
    }
    if ((strcmp(a.status, b.status) != 0) || (strcmp(a.sub, b.sub) != 0) || (a.status_disc != b.status_disc)) {
        add(STATUS_RECT);
    }
    bool hover_changed = (a.hover != b.hover) || (a.hover_col != b.hover_col) || (a.hover_player != b.hover_player) ||
                         (a.hover_dim != b.hover_dim) || (strcmp(a.hint, b.hint) != 0);
    if (hover_changed) {
        add(HOVER_RECT);
    }
    if (a.win != b.win) {
        add(BOARD_RECT);
        return n;
    }
    // The columns that change: the cursor's band and ghost, the fall, a disc that landed.
    bool col[COLS] = {};
    for (int c = 0; c < COLS; c++) {
        for (int r = 0; r < ROWS; r++) {
            if (a.cells[c][r] != b.cells[c][r]) {
                col[c] = true;
            }
        }
    }
    if ((a.band != b.band) || (a.ghost_row != b.ghost_row) || (a.hover_player != b.hover_player) ||
        (a.hover_col != b.hover_col)) {
        if (a.band >= 0) {
            col[a.band] = true;
        }
        if (b.band >= 0) {
            col[b.band] = true;
        }
    }
    bool fall_changed = (a.fall != b.fall) || (a.fall && (a.fall_y != b.fall_y || a.fall_col != b.fall_col));
    for (int c = 0; c < COLS; c++) {
        bool falls_here = fall_changed && ((a.fall && a.fall_col == c) || (b.fall && b.fall_col == c));
        if (falls_here) {
            Rect r = column_rect(c, true);
            // Only the rows the disc left or reached, plus the hole it may sit in.
            int lo = 0;
            int hi = 0;
            if (a.fall && b.fall && (a.fall_col == b.fall_col)) {
                lo = (a.fall_y < b.fall_y ? a.fall_y : b.fall_y) - DISC_R - 3;
                hi = (a.fall_y > b.fall_y ? a.fall_y : b.fall_y) + DISC_R + 3;
                r.y0 = lo < r.y0 ? r.y0 : lo;
                r.y1 = hi > r.y1 ? r.y1 : hi;
            }
            if (col[c]) {
                r = unite(r, column_rect(c, false));
            }
            add(r);
        } else if (col[c]) {
            add(column_rect(c, false));
        }
    }
    return n;
}

/* ---------- pixels ---------- */

constexpr uint16_t rgb565(uint32_t rgb)
{
    return (uint16_t)((((rgb >> 19) & 0x1F) << 11) | (((rgb >> 10) & 0x3F) << 5) | ((rgb >> 3) & 0x1F));
}

// With a 4x4 ordered dither, for the slab's soft gradient: plain RGB565 shows it as bands a few rows apart. The
// pattern hangs on the screen's pixels, so a part painted alone matches the whole.
inline uint16_t rgb565_dither(uint32_t rgb, int x, int y)
{
    static constexpr uint8_t BAYER[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
    int m = BAYER[y & 3][x & 3];
    int r = (int)((rgb >> 16) & 0xFF) + m / 2;
    int g = (int)((rgb >> 8) & 0xFF) + m / 4;
    int b = (int)(rgb & 0xFF) + m / 2;
    r = r > 255 ? 255 : r;
    g = g > 255 ? 255 : g;
    b = b > 255 ? 255 : b;
    return (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

inline uint32_t rgb888(uint16_t c)
{
    uint32_t r = (c >> 11) & 0x1F;
    uint32_t g = (c >> 5) & 0x3F;
    uint32_t b = c & 0x1F;
    return (((r << 3) | (r >> 2)) << 16) | (((g << 2) | (g >> 4)) << 8) | ((b << 3) | (b >> 2));
}

// a in 0..1: 0 leaves a, 1 gives b.
inline uint32_t mix(uint32_t a, uint32_t b, float t)
{
    if (t <= 0) {
        return a;
    }
    if (t >= 1) {
        return b;
    }
    int k = (int)(t * 256.0f + 0.5f);
    uint32_t out = 0;
    for (int sh = 0; sh <= 16; sh += 8) {
        int ca = (int)((a >> sh) & 0xFF);
        int cb = (int)((b >> sh) & 0xFF);
        out |= (uint32_t)((ca + (((cb - ca) * k) >> 8)) & 0xFF) << sh;
    }
    return out;
}

inline float clamp01(float v)
{
    return v < 0 ? 0 : (v > 1 ? 1 : v);
}

// Coverage of a pixel by a shape from its signed distance (negative inside), with a one pixel soft edge.
inline float cover(float sd)
{
    return clamp01(0.5f - sd);
}

// Signed distance to a rounded box centered at (cx, cy) with half sizes hw, hh and corner radius r.
inline float sd_round_box(float px, float py, float cx, float cy, float hw, float hh, float r)
{
    float qx = std::fabs(px - cx) - (hw - r);
    float qy = std::fabs(py - cy) - (hh - r);
    float ox = qx > 0 ? qx : 0;
    float oy = qy > 0 ? qy : 0;
    float outside = std::sqrt(ox * ox + oy * oy);
    float inside = (qx > qy ? qx : qy);
    return outside + (inside < 0 ? inside : 0) - r;
}

// Signed distance to a segment from (ax, ay) to (bx, by) of half width w (round ends).
inline float sd_segment(float px, float py, float ax, float ay, float bx, float by, float w)
{
    float pax = px - ax;
    float pay = py - ay;
    float bax = bx - ax;
    float bay = by - ay;
    float h = clamp01((pax * bax + pay * bay) / (bax * bax + bay * bay));
    float dx = pax - bax * h;
    float dy = pay - bay * h;
    return std::sqrt(dx * dx + dy * dy) - w;
}

// One disc's color at (dx, dy) from its middle, radius r: a darker rim, a groove two thirds out, a light from the
// top left. cov gets its coverage.
inline uint32_t disc_px(int player, float dx, float dy, float r, float *cov)
{
    const DiscColors &k = DISC[player & 1];
    float d = std::sqrt(dx * dx + dy * dy);
    *cov = clamp01(r + 0.5f - d);
    if (*cov <= 0) {
        return 0;
    }
    float t = d / r;
    uint32_t c = k.face;
    float light = clamp01((-0.55f * dx - 0.83f * dy) / r) * (1.0f - clamp01((t - 0.55f) / 0.3f));
    c = mix(c, k.light, light * 0.55f);
    float groove = clamp01(1.0f - std::fabs(d - 0.64f * r) / 1.3f);
    c = mix(c, k.groove, groove * 0.85f);
    float rim = clamp01((t - 0.80f) / 0.14f);
    c = mix(c, k.rim, rim * 0.9f);
    return c;
}

/* ---------- text ---------- */

struct Fonts {
    const lv_font_t *status = nullptr;  // Lato Bold 22: the turn line
    const lv_font_t *item = nullptr;    // Lato Bold 20: the menu rows
    const lv_font_t *small = nullptr;   // Lato Regular 17: the mode line, values, hints
    const lv_font_t *title = nullptr;   // Lato Black 46: "4 in a Row"
};

struct GlyphRef {
    const lv_font_fmt_txt_glyph_dsc_t *dsc = nullptr;
    const uint8_t *bitmap = nullptr;
};

inline GlyphRef find_glyph(const lv_font_t *font, uint32_t code)
{
    GlyphRef g;
    if (font == nullptr) {
        return g;
    }
    const lv_font_fmt_txt_dsc_t *f = (const lv_font_fmt_txt_dsc_t *)font->dsc;
    for (uint32_t i = 0; i < f->cmap_num; i++) {
        const lv_font_fmt_txt_cmap_t &m = f->cmaps[i];
        if ((code >= m.range_start) && (code < m.range_start + m.range_length)) {
            uint32_t id = m.glyph_id_start + (code - m.range_start);
            g.dsc = &f->glyph_dsc[id];
            g.bitmap = f->glyph_bitmap + g.dsc->bitmap_index;
            return g;
        }
    }
    return g;
}

// The next character of a UTF-8 string (two byte sequences are enough here).
inline uint32_t next_char(const char *&p)
{
    uint8_t c = (uint8_t)*p++;
    if ((c >= 0xC0) && (c < 0xE0) && (*p != 0)) {
        return ((uint32_t)(c & 0x1F) << 6) | ((uint8_t)*p++ & 0x3F);
    }
    return c;
}

inline int text_width(const lv_font_t *font, const char *text)
{
    int w16 = 0;
    for (const char *p = text; *p;) {
        GlyphRef g = find_glyph(font, next_char(p));
        if (g.dsc != nullptr) {
            w16 += (int)g.dsc->adv_w;
        }
    }
    return (w16 + 8) / 16;
}

// The height of the capitals (H), for centering a line on a y.
inline int cap_height(const lv_font_t *font)
{
    GlyphRef g = find_glyph(font, 'H');
    if (g.dsc == nullptr) {
        g = find_glyph(font, 'D');
    }
    return (g.dsc != nullptr) ? (int)g.dsc->box_h : 12;
}

struct Target {
    uint16_t *fb;
    int stride;
    Rect clip;

    uint16_t &at(int x, int y) const
    {
        return fb[(size_t)y * stride + x];
    }
    void blend(int x, int y, uint32_t rgb, float a) const
    {
        if ((x < clip.x0) || (x >= clip.x1) || (y < clip.y0) || (y >= clip.y1) || (a <= 0)) {
            return;
        }
        uint16_t &p = at(x, y);
        p = rgb565(mix(rgb888(p), rgb, a));
    }
};

// Draws text with its left end at x and its baseline at y.
inline void draw_text(const Target &t, const lv_font_t *font, const char *text, int x, int baseline, uint32_t rgb,
                      float opa = 1.0f)
{
    int pen16 = x * 16;
    for (const char *p = text; *p;) {
        GlyphRef g = find_glyph(font, next_char(p));
        if (g.dsc == nullptr) {
            continue;
        }
        int gx = (pen16 + 8) / 16 + g.dsc->ofs_x;
        int gy = baseline - (g.dsc->ofs_y + (int)g.dsc->box_h);
        int w = g.dsc->box_w;
        int h = g.dsc->box_h;
        if ((gx < t.clip.x1) && (gx + w > t.clip.x0) && (gy < t.clip.y1) && (gy + h > t.clip.y0)) {
            for (int j = 0; j < h; j++) {
                for (int i = 0; i < w; i++) {
                    int n = j * w + i;
                    uint8_t byte = g.bitmap[n >> 1];
                    int v = (n & 1) ? (byte & 0x0F) : (byte >> 4);
                    if (v) {
                        t.blend(gx + i, gy + j, rgb, opa * (float)(v * 17) / 255.0f);
                    }
                }
            }
        }
        pen16 += (int)g.dsc->adv_w;
    }
}

inline void draw_text_centered(const Target &t, const lv_font_t *font, const char *text, int cx, int cy,
                               uint32_t rgb, float opa = 1.0f)
{
    int w = text_width(font, text);
    draw_text(t, font, text, cx - w / 2, cy + cap_height(font) / 2, rgb, opa);
}

/* ---------- shapes ---------- */

// A disc (or a ring) drawn over what is there.
inline void draw_disc(const Target &t, int player, float cx, float cy, float r, float opa = 1.0f)
{
    int x0 = (int)std::floor(cx - r - 1);
    int x1 = (int)std::ceil(cx + r + 1);
    int y0 = (int)std::floor(cy - r - 1);
    int y1 = (int)std::ceil(cy + r + 1);
    x0 = x0 < t.clip.x0 ? t.clip.x0 : x0;
    y0 = y0 < t.clip.y0 ? t.clip.y0 : y0;
    x1 = x1 > t.clip.x1 ? t.clip.x1 : x1;
    y1 = y1 > t.clip.y1 ? t.clip.y1 : y1;
    for (int y = y0; y < y1; y++) {
        for (int x = x0; x < x1; x++) {
            float cov;
            uint32_t c = disc_px(player, (float)x + 0.5f - cx, (float)y + 0.5f - cy, r, &cov);
            if (cov > 0) {
                t.blend(x, y, c, cov * opa);
            }
        }
    }
}

// A shape given by its signed distance, filled with one color, inside a box.
template <typename F>
inline void fill_sd(const Target &t, Rect box, uint32_t rgb, float opa, F sd)
{
    box = clip_rect(box);
    int x0 = box.x0 < t.clip.x0 ? t.clip.x0 : box.x0;
    int y0 = box.y0 < t.clip.y0 ? t.clip.y0 : box.y0;
    int x1 = box.x1 > t.clip.x1 ? t.clip.x1 : box.x1;
    int y1 = box.y1 > t.clip.y1 ? t.clip.y1 : box.y1;
    for (int y = y0; y < y1; y++) {
        for (int x = x0; x < x1; x++) {
            float c = cover(sd((float)x + 0.5f, (float)y + 0.5f));
            if (c > 0) {
                t.blend(x, y, rgb, c * opa);
            }
        }
    }
}

inline void draw_icon(const Target &t, Icon icon, float cx, float cy, uint32_t ink)
{
    const float w = 1.6f;  // half the stroke
    Rect box = {(int)cx - 12, (int)cy - 12, (int)cx + 13, (int)cy + 13};
    switch (icon) {
    case Icon::NONE:
        return;
    case Icon::LEFT:
    case Icon::RIGHT: {
        float s = (icon == Icon::LEFT) ? 1.0f : -1.0f;
        fill_sd(t, box, ink, 1.0f, [&](float x, float y) {
            float a = sd_segment(x, y, cx + 3 * s, cy - 6, cx - 3 * s, cy, w);
            float b = sd_segment(x, y, cx - 3 * s, cy, cx + 3 * s, cy + 6, w);
            return a < b ? a : b;
        });
        return;
    }
    case Icon::UP:
    case Icon::DOWN: {
        float s = (icon == Icon::UP) ? 1.0f : -1.0f;
        fill_sd(t, box, ink, 1.0f, [&](float x, float y) {
            float a = sd_segment(x, y, cx - 6, cy + 3 * s, cx, cy - 3 * s, w);
            float b = sd_segment(x, y, cx, cy - 3 * s, cx + 6, cy + 3 * s, w);
            return a < b ? a : b;
        });
        return;
    }
    case Icon::DROP:
        // A down arrow: a stem and a head.
        fill_sd(t, box, ink, 1.0f, [&](float x, float y) {
            float a = sd_segment(x, y, cx, cy - 7, cx, cy + 6, w);
            float b = sd_segment(x, y, cx - 5, cy + 1, cx, cy + 6, w);
            float c = sd_segment(x, y, cx + 5, cy + 1, cx, cy + 6, w);
            float m = a < b ? a : b;
            return m < c ? m : c;
        });
        return;
    case Icon::DOT:
        fill_sd(t, box, ink, 1.0f, [&](float x, float y) {
            float dx = x - cx;
            float dy = y - cy;
            return std::sqrt(dx * dx + dy * dy) - 5.0f;
        });
        return;
    case Icon::MENU:
        fill_sd(t, box, ink, 1.0f, [&](float x, float y) {
            float m = 1e9f;
            for (int i = -1; i <= 1; i++) {
                float d = sd_segment(x, y, cx - 7, cy + 5 * i, cx + 7, cy + 5 * i, 1.3f);
                m = d < m ? d : m;
            }
            return m;
        });
        return;
    }
}

inline void draw_tabs(const Target &t, const Scene &s)
{
    for (int i = 0; i < 3; i++) {
        if (s.tab[i] == Icon::NONE) {
            continue;
        }
        bool lit = (s.flash == i);
        float h = (float)(lit ? TAB_FLASH_H : TAB_H);
        float cx = (float)TAB_X[i];
        uint32_t fill = lit ? C_TAB_FLASH : C_TAB;
        float opa = s.tabs_dim ? 0.35f : 1.0f;
        Rect box = {TAB_X[i] - TAB_W / 2 - 1, 0, TAB_X[i] + TAB_W / 2 + 1, (int)h + 1};
        // The top corners lie above the screen, so the tab hangs from the edge.
        fill_sd(t, box, fill, opa, [&](float x, float y) {
            return sd_round_box(x, y, cx, (h - 12) / 2, TAB_W / 2.0f, (h + 12) / 2, (float)TAB_R);
        });
        // On a dimmed tab (the board's turn, a disc falling) the ink is near the black under it.
        uint32_t ink = s.tabs_dim ? mix(C_BG, C_TAB, 0.12f) : C_TAB_INK;
        draw_icon(t, s.tab[i], cx, (float)TAB_ICON_Y + (lit ? 2 : 0), ink);
    }
}

/* ---------- the board ---------- */

// One pixel of the board area: the slab, its holes, the discs in them and the falling disc, which passes behind
// the slab and shows through the holes.
inline uint32_t board_px(const Scene &s, int x, int y, uint32_t under)
{
    float px = (float)x + 0.5f;
    float py = (float)y + 0.5f;
    const float hw = BOARD_W / 2.0f;
    const float hh = BOARD_H / 2.0f;
    const float bcx = BOARD_X + hw;
    const float bcy = BOARD_Y + hh;
    float slab_cov = cover(sd_round_box(px, py, bcx, bcy, hw, hh, (float)BOARD_R));
    // The falling disc where nothing covers it.
    float fall_cov = 0;
    uint32_t fall_c = 0;
    if (s.fall) {
        fall_c = disc_px(s.fall_player, px - (float)cell_x(s.fall_col), py - (float)s.fall_y, (float)DISC_R, &fall_cov);
    }
    uint32_t out = under;
    if (fall_cov > 0) {
        out = mix(out, fall_c, fall_cov);
    }
    if (slab_cov <= 0) {
        return out;
    }
    int col = (x - BOARD_X - PAD) / CELL;
    int rtop = (y - BOARD_Y - PAD) / CELL;
    col = col < 0 ? 0 : (col >= COLS ? COLS - 1 : col);
    rtop = rtop < 0 ? 0 : (rtop >= ROWS ? ROWS - 1 : rtop);
    int row = ROWS - 1 - rtop;
    float hx = (float)cell_x(col);
    float hy = (float)cell_y(row);
    float dx = px - hx;
    float dy = py - hy;
    float d = std::sqrt(dx * dx + dy * dy);

    // The slab: lighter at the top, a light rim along its top edge, the cursor's column a little lighter.
    float gy = clamp01((py - BOARD_Y) / (float)BOARD_H);
    uint32_t slab = mix(C_SLAB_TOP, C_SLAB_BOTTOM, gy);
    if ((s.band == col) && (std::fabs(px - hx) <= CELL / 2.0f)) {
        float edge = clamp01(CELL / 2.0f + 0.5f - std::fabs(px - hx));
        slab = mix(slab, C_SLAB_BAND, edge);
    }
    float rim = clamp01(1.0f - std::fabs(sd_round_box(px, py, bcx, bcy, hw, hh, (float)BOARD_R) + 1.0f) / 1.2f);
    if (py < bcy) {
        slab = mix(slab, C_SLAB_RIM, rim * clamp01((bcy - py) / hh) * 0.9f);
    }

    // The hole: dark, with the slab's shadow inside its top edge.
    float hole_cov = clamp01(HOLE_R + 0.5f - d);
    uint32_t inside = C_HOLE;
    if (hole_cov > 0) {
        float shade = clamp01((d - (HOLE_R - 5.0f)) / 5.0f) * clamp01(-dy / HOLE_R + 0.3f);
        inside = mix(C_HOLE, 0x000000, shade);
        int who = s.cells[col][row];
        bool won = (s.win & bit(col, row)) != 0;
        if (who >= 0) {
            float cov;
            uint32_t c = disc_px(who, dx, dy, (float)DISC_R, &cov);
            if ((s.win != 0) && !won) {
                c = mix(c, C_HOLE, 0.62f);  // the others step back once there is a four
            }
            inside = mix(inside, c, cov);
        } else if ((s.ghost_row == row) && (s.hover_col == col)) {
            // Where the hover disc would land: a faint ring in its color.
            float ring = clamp01(1.6f - std::fabs(d - (DISC_R - 2.0f)) / 1.0f);
            inside = mix(inside, DISC[s.hover_player & 1].face, ring * 0.7f);
        }
        if (fall_cov > 0) {
            inside = mix(inside, fall_c, fall_cov);
        }
    }
    uint32_t c = mix(slab, inside, hole_cov);
    // A winning disc: a white ring round its hole.
    if ((s.win & bit(col, row)) != 0) {
        float ring = clamp01(1.6f - std::fabs(d - (HOLE_R + 0.5f)) / 1.0f);
        c = mix(c, C_RING, ring);
    }
    return mix(out, c, slab_cov);
}

/* ---------- the screens ---------- */

inline void paint_game(const Target &t, const Scene &s, const Fonts &f)
{
    const Rect &r = t.clip;
    // The board and the fall through it, pixel by pixel.
    Rect b = BOARD_RECT;
    int bx0 = r.x0 > b.x0 ? r.x0 : b.x0;
    int by0 = r.y0 > b.y0 ? r.y0 : b.y0;
    int bx1 = r.x1 < b.x1 ? r.x1 : b.x1;
    int by1 = r.y1 < b.y1 ? r.y1 : b.y1;
    for (int y = by0; y < by1; y++) {
        for (int x = bx0; x < bx1; x++) {
            uint32_t c = board_px(s, x, y, C_BG);
            t.at(x, y) = (c == C_BG) ? rgb565(C_BG) : rgb565_dither(c, x, y);
        }
    }
    // The falling disc above the board area.
    if (s.fall) {
        Target above = t;
        above.clip.y1 = above.clip.y1 < BOARD_RECT.y0 ? above.clip.y1 : BOARD_RECT.y0;
        if (!above.clip.empty()) {
            draw_disc(above, s.fall_player, (float)cell_x(s.fall_col), (float)s.fall_y, (float)DISC_R);
        }
    }
    if (s.hover) {
        draw_disc(t, s.hover_player, (float)cell_x(s.hover_col), (float)HOVER_Y, (float)DISC_R,
                  s.hover_dim ? 0.3f : 1.0f);
    }
    if (s.hint[0]) {
        draw_text_centered(t, f.small, s.hint, SCREEN / 2, HOVER_Y, C_TEXT2);
    }
    // The turn line: a small disc and the words, centered together; the mode under it.
    if (s.status[0]) {
        int tw = text_width(f.status, s.status);
        int discs = (s.status_disc < 0) ? 0 : ((s.status_disc == 2) ? 2 : 1);
        int dw = discs * (2 * STATUS_DISC_R) + ((discs == 2) ? 4 : 0);
        int gap = discs ? 10 : 0;
        int x = SCREEN / 2 - (dw + gap + tw) / 2;
        for (int i = 0; i < discs; i++) {
            int who = (discs == 2) ? i : s.status_disc;
            draw_disc(t, who, (float)(x + STATUS_DISC_R + i * (2 * STATUS_DISC_R + 4)), (float)STATUS_Y,
                      (float)STATUS_DISC_R);
        }
        draw_text(t, f.status, s.status, x + dw + gap, STATUS_Y + cap_height(f.status) / 2, C_TEXT);
    }
    if (s.sub[0]) {
        draw_text_centered(t, f.small, s.sub, SCREEN / 2, SUB_Y, C_TEXT2);
    }
}

inline void paint_menu(const Target &t, const Scene &s, const Fonts &f)
{
    draw_text_centered(t, f.title, "4 in a Row", SCREEN / 2, TITLE_Y, C_TEXT);
    // Four small discs under the title, Coral and Ice in turn.
    for (int i = 0; i < 4; i++) {
        float cx = SCREEN / 2.0f + (i - 1.5f) * 24.0f;
        draw_disc(t, i & 1, cx, (float)MINI_Y, (float)MINI_R);
    }
    for (int i = 0; i < s.rows; i++) {
        const Row &row = s.row[i];
        float top = (float)(ROW_TOP + i * (ROW_H + ROW_GAP));
        float cx = ROW_X + ROW_W / 2.0f;
        float cy = top + ROW_H / 2.0f;
        Rect box = {ROW_X - 3, (int)top - 3, ROW_X + ROW_W + 3, (int)top + ROW_H + 3};
        fill_sd(t, box, row.selected ? C_PILL_SEL : C_PILL, 1.0f, [&](float x, float y) {
            return sd_round_box(x, y, cx, cy, ROW_W / 2.0f, ROW_H / 2.0f, ROW_H / 2.0f);
        });
        if (row.selected) {
            fill_sd(t, box, C_RING, 0.9f, [&](float x, float y) {
                return std::fabs(sd_round_box(x, y, cx, cy, ROW_W / 2.0f - 1, ROW_H / 2.0f - 1, ROW_H / 2.0f - 1)) -
                       1.0f;
            });
        }
        uint32_t ink = row.disabled ? C_TEXT3 : C_TEXT;
        int base = (int)cy + cap_height(f.item) / 2;
        if (row.value[0]) {
            draw_text(t, f.item, row.label, ROW_X + 26, base, ink);
            int vw = text_width(f.item, row.value);
            uint32_t vink = row.disabled ? C_TEXT3 : (row.selected ? DISC[CORAL].light : C_TEXT2);
            draw_text(t, f.item, row.value, ROW_X + ROW_W - 26 - vw, base, vink);
        } else {
            int w = text_width(f.item, row.label);
            draw_text(t, f.item, row.label, (int)cx - w / 2, base, ink);
        }
    }
    if (s.footer[0]) {
        draw_text_centered(t, f.small, s.footer, SCREEN / 2, FOOTER_Y, C_TEXT3);
    }
}

// Paints the rectangle r of the scene into fb (the whole screen, stride pixels a row). Only pixels in r change.
inline void paint(const Scene &s, const Fonts &f, uint16_t *fb, int stride, Rect r)
{
    r = clip_rect(r);
    if (r.empty()) {
        return;
    }
    Target t = {fb, stride, r};
    uint16_t bg = rgb565(C_BG);
    for (int y = r.y0; y < r.y1; y++) {
        for (int x = r.x0; x < r.x1; x++) {
            t.at(x, y) = bg;
        }
    }
    if (s.screen == Screen::GAME) {
        paint_game(t, s, f);
    } else {
        paint_menu(t, s, f);
    }
    draw_tabs(t, s);
}

} // namespace drop4
