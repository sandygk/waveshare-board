#pragma once

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "poker_layout.hpp"
#include "poker_rules.hpp"

// The victory tally (Sandy, 2026-12-06): the matches you and the opponent have won, kept in NVS across closes
// and power offs (poker/wins, "W1 7 4"). On the table each player has a crown at the right, the chip block
// mirrored (Sandy picked crown_mirror): at that player's chip height, its ink ending as far from the right edge as
// the chip stack starts from the left, the count right aligned left of it in the chip count's font, color and
// shadow. The crown is toned down (a muted gold at part opacity) so it sits quietly on the felt. It never covers
// a count, a pile, a card, the +N or the pot, and a bubble that would meet it rises until it clears it by
// TALLY_BUBBLE_GAP (test_poker checks every state). The menu (First and Last together, poker_menu.hpp) shows both
// in one white panel, with the crown in its own colors.
namespace poker {

struct Wins {
    int n[2] = {0, 0};  // 0 you, 1 the opponent
};

constexpr int WINS_MAX = 999;
constexpr const char *WINS_VERSION = "W1";

// "W1 7 4": the text kept in NVS.
inline bool save_wins(const Wins &w, char *out, size_t len)
{
    int n = snprintf(out, len, "%s %d %d", WINS_VERSION, w.n[0], w.n[1]);
    return (n > 0) && ((size_t)n < len);
}

// False, with out unchanged, when the text is not one save_wins wrote.
inline bool load_wins(const char *text, Wins *out)
{
    if ((text == nullptr) || (strncmp(text, WINS_VERSION, 2) != 0) || (text[2] != ' ')) {
        return false;
    }
    Wins w;
    const char *p = text + 3;
    for (int i = 0; i < 2; i++) {
        char *end = nullptr;
        long v = strtol(p, &end, 10);
        if ((end == p) || (v < 0) || (v > WINS_MAX) || (*end != ((i == 0) ? ' ' : '\0'))) {
            return false;
        }
        w.n[i] = (int)v;
        p = end + 1;
    }
    *out = w;
    return true;
}

// Counts the match that ended between before and after (a key, the opponent's move or a run out step); true when
// one did. A match ends once: the next change from its end (Deal) starts a new one and counts nothing.
inline bool count_match_end(const Game &before, const Game &after, Wins &w)
{
    if (before.match_over || !after.match_over) {
        return false;
    }
    int who = (after.result == Result::MATCH_WON) ? 0 : (after.result == Result::MATCH_LOST) ? 1 : -1;
    if (who < 0) {
        return false;
    }
    if (w.n[who] < WINS_MAX) {
        w.n[who]++;
    }
    return true;
}

/* ---------- the crown pictures ---------- */

// The match end's crown (assets/poker_crown_60.c: 60 x 66, ARGB8888 stored B, G, R, A) has its ink in the box
// 5, 10 to 55, 61. A smaller crown is that box scaled to w px wide, by area averaging (alpha weighted).
constexpr int CROWN_SRC_W = 60;
constexpr int CROWN_INK_X0 = 5;
constexpr int CROWN_INK_Y0 = 10;
constexpr int CROWN_INK_W = 50;
constexpr int CROWN_INK_H = 51;

constexpr int crown_h_for(int w)
{
    return (CROWN_INK_H * w + CROWN_INK_W / 2) / CROWN_INK_W;
}

// The crown scaled into out (w x crown_h_for(w), B, G, R, A, not premultiplied, as LVGL's ARGB8888).
inline void scale_crown(const uint8_t *src, int w, uint8_t *out)
{
    int h = crown_h_for(w);
    float k = (float)CROWN_INK_W / w;
    const int SS = 6;
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            float sr = 0, sg = 0, sb = 0, sa = 0;
            for (int sy = 0; sy < SS; sy++) {
                for (int sx = 0; sx < SS; sx++) {
                    int X = CROWN_INK_X0 + (int)((x + (sx + 0.5f) / SS) * k);
                    int Y = CROWN_INK_Y0 + (int)((y + (sy + 0.5f) / SS) * k);
                    const uint8_t *p = src + ((size_t)Y * CROWN_SRC_W + X) * 4;
                    float al = p[3] / 255.0f;
                    sb += p[0] * al;
                    sg += p[1] * al;
                    sr += p[2] * al;
                    sa += al;
                }
            }
            uint8_t *o = out + ((size_t)y * w + x) * 4;
            o[0] = (sa > 0) ? (uint8_t)lroundf(sb / sa) : 0;
            o[1] = (sa > 0) ? (uint8_t)lroundf(sg / sa) : 0;
            o[2] = (sa > 0) ? (uint8_t)lroundf(sr / sa) : 0;
            o[3] = (uint8_t)lroundf(255 * sa / (SS * SS));
        }
    }
}

// The table's crown: the crown's own shading kept (its luminance), tinted to TALLY_GOLD, at TALLY_OPA.
constexpr uint32_t TALLY_GOLD = 0xd9bf78;  // a muted, softened gold
constexpr uint8_t TALLY_OPA = 185;          // about 72 %
// 33 px wide (Sandy, 2026-12-06: "keep the crown at 33"), 34 tall, made once at the open.
constexpr int TALLY_CROWN_W = 33;
constexpr int TALLY_CROWN_H = crown_h_for(TALLY_CROWN_W);
// The last column with ink (alpha at 50 % or more once muted), plus one: test_poker checks it on the picture.
constexpr int TALLY_CROWN_INK_X1 = 33;

inline void mute_crown(uint8_t *bgra, int pixels)
{
    const float tr = ((TALLY_GOLD >> 16) & 0xff) / 255.0f;
    const float tg = ((TALLY_GOLD >> 8) & 0xff) / 255.0f;
    const float tb = (TALLY_GOLD & 0xff) / 255.0f;
    for (int i = 0; i < pixels; i++) {
        uint8_t *p = bgra + (size_t)i * 4;
        float lum = (0.299f * p[2] + 0.587f * p[1] + 0.114f * p[0]) / 255.0f;
        // the crown's gold is about 0.7 bright: that maps to the tint, its shadows and highlights around it
        float k = fminf(1.25f, lum / 0.7f);
        p[2] = (uint8_t)fminf(255, lroundf(255 * tr * k));
        p[1] = (uint8_t)fminf(255, lroundf(255 * tg * k));
        p[0] = (uint8_t)fminf(255, lroundf(255 * tb * k));
        p[3] = (uint8_t)((p[3] * TALLY_OPA + 127) / 255);
    }
}

/* ---------- the tally on the table ---------- */

// The crown's ink ends TALLY_RIGHT px from the screen's right edge, as the chip stack's starts CHIPS_X px from the
// left; its middle on the middle of that player's coin. The count's right edge chip_gap(COIN) left of the crown.
constexpr int TALLY_RIGHT = CHIPS_X;
constexpr int TALLY_CROWN_X = SCREEN - TALLY_RIGHT - TALLY_CROWN_INK_X1;
constexpr int TALLY_BUBBLE_GAP = 8;  // a bubble lifted over a tally ends this far above it

struct TallyBox {
    int crown_x = 0;
    int crown_y = 0;
    TextBox num;
    TextBox num_shadow;
    int x = 0;  // the block: the count's ink (with its shadow) and the crown's
    int y = 0;
    int w = 0;
    int h = 0;
};

inline TallyBox tally_box(const Fonts &fonts, int who, int count)
{
    TallyBox t;
    RowBox r = chip_row(fonts, CHIPS_X, (who == 0) ? ME_CHIPS_Y : OPP_CHIPS_Y, "", true, count);
    t.crown_x = TALLY_CROWN_X;
    t.crown_y = r.coin_y + (COIN - TALLY_CROWN_H) / 2;
    t.num = r.num;
    t.num_shadow = r.num_shadow;
    int dx = (t.crown_x - chip_gap(COIN) - t.num.w) - t.num.x;
    t.num.x += dx;
    t.num_shadow.x += dx;
    int l, rr, top, bot;
    text_ink(fonts.f[t.num.font], t.num.text, t.num.x, t.num.y, &l, &rr, &top, &bot);
    int x1 = t.crown_x + TALLY_CROWN_INK_X1;
    int y1 = (t.crown_y + TALLY_CROWN_H > bot + SHADOW_DY) ? t.crown_y + TALLY_CROWN_H : bot + SHADOW_DY;
    t.x = l;
    t.y = (t.crown_y < top) ? t.crown_y : top;
    t.w = x1 - t.x;
    t.h = y1 - t.y;
    return t;
}

// Bubble b (its tail included) of player who, with that player's tally showing count: where it would meet the
// tally's block it rises until its bottom is TALLY_BUBBLE_GAP above the block; otherwise it stays.
inline BubbleBox lift_bubble(const Fonts &fonts, BubbleBox b, int who, int count)
{
    if (!b.shown) {
        return b;
    }
    TallyBox t = tally_box(fonts, who, count);
    int bx = b.x - (TAIL_W - 1);
    bool meets = (bx < t.x + t.w) && (t.x < b.x + b.w) && (b.y < t.y + t.h) && (t.y < b.y + b.h);
    if (meets) {
        shift_bubble(b, 0, (t.y - TALLY_BUBBLE_GAP) - (b.y + b.h));
    }
    return b;
}

/* ---------- the menu's panel ---------- */

// One white panel in the middle of the dimmed table: "Matches won" on top (in red "Press again to clear" while
// Clear is armed), then two columns, You on the left and Bot on the right, each the crown in its own colors, the
// count under it and the name under that.
constexpr int PANEL_W = 280;
constexpr int PANEL_H = 150;
constexpr int PANEL_X = (SCREEN - PANEL_W) / 2;
constexpr int PANEL_Y = (SCREEN - PANEL_H) / 2;
constexpr int PANEL_RADIUS = 18;
constexpr int PANEL_COL_DX = 64;  // each column's middle from the screen's
constexpr int PANEL_CROWN_W = 40;
constexpr int PANEL_CROWN_H = crown_h_for(PANEL_CROWN_W);
constexpr uint8_t PANEL_SOFT_OPA = 150;  // the title and the names

struct PanelBox {
    int x = PANEL_X;
    int y = PANEL_Y;
    int w = PANEL_W;
    int h = PANEL_H;
    TextBox title;
    int crown_x[2] = {};
    int crown_y = 0;
    TextBox num[2];
    TextBox name[2];
};

inline PanelBox panel_box(const Fonts &fonts, const Wins &w, bool armed)
{
    PanelBox b;
    float tline = FONT_PX[F_BOLD18] * 1.15f;
    set_text(b.title, fonts, F_BOLD18, armed ? "Press again to clear wins" : "Wins");
    b.title.x = (SCREEN - b.title.w) / 2;
    b.title.y = label_top(fonts.f[F_BOLD18], b.y + 12, tline);
    b.title.color = armed ? FOLD_BG : INK;
    b.title.opa = armed ? 255 : PANEL_SOFT_OPA;
    b.crown_y = b.y + 42;
    float nline = FONT_PX[F_BLACK28] * 1.15f;
    float ntop = b.crown_y + PANEL_CROWN_H + 2;
    static const char *NAMES[2] = {"You", "Bot"};
    for (int i = 0; i < 2; i++) {
        int mid = SCREEN / 2 + ((i == 0) ? -PANEL_COL_DX : PANEL_COL_DX);
        b.crown_x[i] = mid - PANEL_CROWN_W / 2;
        char text[8];
        snprintf(text, sizeof(text), "%d", w.n[i]);
        set_text(b.num[i], fonts, F_BLACK28, text);
        b.num[i].x = mid - b.num[i].w / 2;
        b.num[i].y = label_top(fonts.f[F_BLACK28], ntop, nline);
        b.num[i].color = INK;
        set_text(b.name[i], fonts, F_BOLD18, NAMES[i]);
        b.name[i].x = mid - b.name[i].w / 2;
        b.name[i].y = label_top(fonts.f[F_BOLD18], ntop + nline, tline);
        b.name[i].color = INK;
        b.name[i].opa = PANEL_SOFT_OPA;
    }
    return b;
}

} // namespace poker
