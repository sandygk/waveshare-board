#pragma once

#include <cstdint>
#include <cstdio>
#include <cstring>
#include "lvgl.h"
#include "poker_art.hpp"
#include "poker_pile.hpp"
#include "poker_view.hpp"

// Where each piece of text and each box of a View goes, in board pixels: the page's CSS boxes (flex centering,
// line heights, padding, the text that shrinks to fit) worked out with the board's fonts. The app places LVGL
// objects at these spots; the host tests render the same layout and check it stays inside the glass.
namespace poker {

enum FontId : uint8_t {
    F_BOLD22,   // the key tabs
    F_BOLD20,
    F_BOLD18,   // also the bubble's second line
    F_BLACK20,  // the bubbles
    F_BLACK18,
    F_BLACK28,  // the chip counts and the pot
    F_RANK34,   // the card ranks
    F_BOLD24,   // the result banner
    F_BOLD26,   // the +N by the winner's count ("+" and digits only)
    F_BLACK32,  // a count's 1.15x bump (digits only)
    F_COUNT,
};

// The size each font is made at (tools/make_font.py, Lato Bold and Lato Black). None is under 18 px.
constexpr int FONT_PX[F_COUNT] = {22, 20, 18, 20, 18, 28, 34, 24, 26, 32};
constexpr int MIN_TEXT_PX = 18;

struct Fonts {
    const lv_font_t *f[F_COUNT] = {};
};

/* ---------- text measuring, as LVGL does it (no kerning, each glyph's advance rounded) ---------- */

inline uint32_t next_utf8(const char *&p)
{
    const unsigned char *u = (const unsigned char *)p;
    uint32_t c = u[0];
    int n = 1;
    if (c >= 0xF0) {
        c = ((u[0] & 7u) << 18) | ((u[1] & 63u) << 12) | ((u[2] & 63u) << 6) | (u[3] & 63u);
        n = 4;
    } else if (c >= 0xE0) {
        c = ((u[0] & 15u) << 12) | ((u[1] & 63u) << 6) | (u[2] & 63u);
        n = 3;
    } else if (c >= 0xC0) {
        c = ((u[0] & 31u) << 6) | (u[1] & 63u);
        n = 2;
    }
    p += n;
    return c;
}

// The glyph's index in a make_font.py font (its ranges), 0 when the font has no such character.
inline int glyph_index(const lv_font_t *font, uint32_t code)
{
    const lv_font_fmt_txt_dsc_t *d = (const lv_font_fmt_txt_dsc_t *)font->dsc;
    for (int i = 0; i < (int)d->cmap_num; i++) {
        const lv_font_fmt_txt_cmap_t &m = d->cmaps[i];
        if ((code >= m.range_start) && (code < m.range_start + m.range_length)) {
            return m.glyph_id_start + (int)(code - m.range_start);
        }
    }
    return 0;
}

inline int text_width(const lv_font_t *font, const char *text, int letter_space = 0)
{
    const lv_font_fmt_txt_dsc_t *d = (const lv_font_fmt_txt_dsc_t *)font->dsc;
    int w = 0;
    int n = 0;
    for (const char *p = text; *p;) {
        int g = glyph_index(font, next_utf8(p));
        if (g > 0) {
            w += ((int)d->glyph_dsc[g].adv_w + 8) >> 4;
            n++;
        }
    }
    return w + ((n > 1) ? letter_space * (n - 1) : 0);
}

// The top of an LVGL label whose line sits centered in a CSS line box (top, height): the same baseline.
inline int label_top(const lv_font_t *font, float box_top, float box_h)
{
    float t = box_top + (box_h - (float)font->line_height) / 2;
    return (int)((t >= 0) ? t + 0.5f : t - 0.5f);
}

// The box of a label's inked pixels, from its glyphs' boxes (text at x, y as LVGL draws it): l and top in,
// r and bot out.
inline void text_ink(const lv_font_t *font, const char *text, int x, int y, int *l, int *r, int *top, int *bot)
{
    const lv_font_fmt_txt_dsc_t *d = (const lv_font_fmt_txt_dsc_t *)font->dsc;
    int pen = x;
    int base = y + (font->line_height - font->base_line);
    *l = *top = 100000;
    *r = *bot = -100000;
    for (const char *p = text; *p;) {
        int gi = glyph_index(font, next_utf8(p));
        if (gi == 0) {
            continue;
        }
        const lv_font_fmt_txt_glyph_dsc_t &g = d->glyph_dsc[gi];
        if ((g.box_w > 0) && (g.box_h > 0)) {
            int gt = base - g.box_h - g.ofs_y;
            *l = (pen + g.ofs_x < *l) ? pen + g.ofs_x : *l;
            *r = (pen + g.ofs_x + g.box_w > *r) ? pen + g.ofs_x + g.box_w : *r;
            *top = (gt < *top) ? gt : *top;
            *bot = (gt + g.box_h > *bot) ? gt + g.box_h : *bot;
        }
        pen += ((int)g.adv_w + 8) >> 4;
    }
}

/* ---------- boxes ---------- */

struct TextBox {
    bool shown = false;
    FontId font = F_BOLD22;
    int x = 0;        // the label's left
    int y = 0;        // the label's top (font line height tall)
    int w = 0;        // the text's width
    int clip_w = 0;   // > 0: cut the text at this width
    char text[32] = "";
    uint32_t color = 0xffffff;
    uint8_t opa = 255;
};

struct TabBox {
    bool shown = false;
    int x = 0;
    int w = TAB_W;    // wider than TAB_W only for a label that does not fit at 18 px ("New match")
    int h = TAB_H;    // visible height from the top edge
    uint32_t bg = 0;
    uint8_t opa = 255;
    TextBox label;
};

struct RowBox {         // a coin and a number, with the number's shadow; for the pot, a word first
    bool coin = true;
    int coin_x = 0;
    int coin_y = 0;
    TextBox word;
    TextBox word_shadow;
    TextBox num;
    TextBox num_shadow;
};

struct BubbleBox {
    bool shown = false;
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
    uint32_t bg = 0xffffff;
    TextBox line[2];
    TextBox sub;
    bool dots = false;    // the thinking dots instead of text
};

// The top left of thinking dot i (at rest) in bubble b.
inline void dot_spot(const BubbleBox &b, int i, int *x, int *y)
{
    *x = b.x + BUBBLE_PAD_X + i * (DOT + DOT_GAP);
    *y = b.y + (b.h - DOT) / 2;
}

struct CardBox {
    CardView v;
    int x = 0;
    int y = 0;
    TextBox rank;
    int suit_x = 0;       // the suit picture's left, in the card
    int suit_w = 0;
};

// The gap between a chip and the text beside it, the same everywhere: ROW_GAP for the 30 px chip, scaled with
// a smaller chip (the result banner's).
inline int chip_gap(int chip_px)
{
    return (ROW_GAP * chip_px + COIN / 2) / COIN;
}

// The result banner, in place of the pot once a hand is over (Sandy, 2026-12-03): a pill 42 px tall sized to its
// words (28 px on each side), centered on the pot's row, gold with dark brown text when you win, red with white
// text when you lose, light gray with dark text on a split. No chip and no number: the +N by the count says it.
constexpr int BANNER_MAX_W = 340;
constexpr int BANNER_H = 42;
constexpr int BANNER_PAD_X = 28;
constexpr int BANNER_Y = POT_Y + CHIPS_H / 2 - BANNER_H / 2;
constexpr uint32_t SPLIT_BG = 0xf2f2f2;

struct BannerBox {
    bool shown = false;
    int x = 0;
    int y = BANNER_Y;
    int w = 0;
    int h = BANNER_H;
    uint32_t bg = GOLD;
    TextBox word;
};

// The +N line: the opponent's 38 px below the top of its coin, at the number's left; yours centered over your
// pile, its label PLUS_PILE_GAP px plus its line above the pile's top chip (Sandy, 2026-12-06: it rises straight
// up from the chips, option 1 of the +X spots, clear of the crown on the right).
constexpr int PLUS_UP = 38;
constexpr int PLUS_PILE_GAP = 6;
constexpr int PLUS_LINE = 26;  // its line box (26 px text, line height 1)
constexpr uint32_t PLUS_GOLD = 0xffd75e;

// The thinking dots in the opponent's bubble, "fading dots" (Sandy, 2026-12-03; section 15.2 of the page): three
// dark 9 px dots that do not move; each fades from DOT_DIM to full and back in turn (a sine over DOT_PULSE_MS),
// 150 ms apart, a 1.2 s loop.
constexpr uint32_t DOT_COLOR = 0x112233;
constexpr float DOT_DIM = 0.25f;
constexpr uint32_t DOT_STAGGER_MS = 150;
constexpr uint32_t DOT_LOOP_MS = 1200;
constexpr uint32_t DOT_PULSE_MS = 600;
constexpr uint32_t DOT_FRAME_MS = 50;  // 20 frames a second while it thinks

// How opaque dot i is t ms into the loop: DOT_DIM to 1.
inline float dot_opacity(int i, uint32_t t)
{
    uint32_t local = (t + DOT_LOOP_MS - (uint32_t)i * DOT_STAGGER_MS) % DOT_LOOP_MS;
    float p = 0;
    if (local < DOT_PULSE_MS) {
        p = sinf(3.14159265f * local / DOT_PULSE_MS);
    }
    return DOT_DIM + (1 - DOT_DIM) * p;
}

struct Layout {
    TabBox tabs[3];
    RowBox chips[2];      // 0 you, 1 the opponent
    RowBox pot;
    BannerBox banner;
    CardBox cards[9];     // the opponent's two, the five on the board, your two
    BubbleBox bubbles[2]; // 0 the opponent's, 1 yours
};

constexpr int TAB_PAD = 4;
constexpr int TAB_WIDE_PAD = 10;
constexpr uint8_t SHADOW_OPA = 110;  // the chips' and the pot's text shadow, black (CSS 0 2px 4px at .65)
constexpr int SHADOW_DY = 2;

// CSS filter brightness(k) on a color.
inline uint32_t brighten(uint32_t c, float k)
{
    auto ch = [&](int sh) {
        int v = (int)(((c >> sh) & 0xff) * k + 0.5f);
        return (uint32_t)((v > 255) ? 255 : v) << sh;
    };
    return ch(16) | ch(8) | ch(0);
}

// The largest of the fonts (largest first) that fits max_w; the last one when none does.
inline FontId fit_font(const Fonts &fonts, const char *text, int max_w, const FontId *choices, int n)
{
    for (int i = 0; i < n; i++) {
        if (text_width(fonts.f[choices[i]], text) <= max_w) {
            return choices[i];
        }
    }
    return choices[n - 1];
}

inline void set_text(TextBox &t, const Fonts &fonts, FontId f, const char *text)
{
    t.shown = true;
    t.font = f;
    snprintf(t.text, sizeof(t.text), "%.*s", (int)sizeof(t.text) - 1, text);
    t.w = text_width(fonts.f[f], t.text);
}

inline RowBox chip_row(const Fonts &fonts, int left, int top, const char *word, bool coin, int amount)
{
    RowBox r;
    const lv_font_t *f = fonts.f[F_BLACK28];
    float line = FONT_PX[F_BLACK28] * 1.15f;
    float box_top = top + (CHIPS_H - line) / 2;
    int x = left;
    if (word[0] != '\0') {
        set_text(r.word, fonts, F_BLACK28, word);
        r.word.x = x;
        r.word.y = label_top(f, box_top, line);
        x += r.word.w + chip_gap(COIN);
    }
    r.coin = coin;
    if (coin) {
        r.coin_x = x;
        r.coin_y = top + (CHIPS_H - COIN) / 2;
        x += COIN + chip_gap(COIN);
        char num[12];
        snprintf(num, sizeof(num), "%d", amount);
        set_text(r.num, fonts, F_BLACK28, num);
        r.num.x = x;
        r.num.y = label_top(f, box_top, line);
    }
    for (int k = 0; k < 2; k++) {
        TextBox &t = k ? r.num : r.word;
        TextBox &s = k ? r.num_shadow : r.word_shadow;
        if (t.shown) {
            s = t;
            s.y += SHADOW_DY;
            s.color = 0x000000;
            s.opa = SHADOW_OPA;
        }
    }
    return r;
}

inline int row_width(const RowBox &r)
{
    int w = 0;
    if (r.word.shown) {
        w += r.word.w;
    }
    if (r.coin) {
        w += (w ? chip_gap(COIN) : 0) + COIN + chip_gap(COIN) + r.num.w;
    }
    return w;
}

inline void shift_row(RowBox &r, int dx)
{
    r.coin_x += dx;
    TextBox *ts[4] = {&r.word, &r.word_shadow, &r.num, &r.num_shadow};
    for (TextBox *t : ts) {
        t->x += dx;
    }
}

// Greedy line breaking at spaces into at most two lines of max_w (CSS white-space normal).
inline int wrap_two(const lv_font_t *f, const char *text, int max_w, char out[2][32])
{
    out[0][0] = out[1][0] = '\0';
    if (text_width(f, text) <= max_w) {
        snprintf(out[0], 32, "%s", text);
        return 1;
    }
    const char *best = nullptr;
    for (const char *p = text; *p; p++) {
        if (*p != ' ') {
            continue;
        }
        char head[32];
        int n = (int)(p - text);
        if (n >= 32) {
            break;
        }
        memcpy(head, text, (size_t)n);
        head[n] = '\0';
        if (text_width(f, head) <= max_w) {
            best = p;
        }
    }
    if (best == nullptr) {
        snprintf(out[0], 32, "%s", text);
        return 1;
    }
    int n = (int)(best - text);
    memcpy(out[0], text, (size_t)n);
    out[0][n] = '\0';
    snprintf(out[1], 32, "%s", best + 1);
    return 2;
}

inline BubbleBox bubble_box(const Fonts &fonts, const BubbleView &b, bool mine)
{
    BubbleBox box;
    if (!b.shown) {
        return box;
    }
    box.shown = true;
    if (!strcmp(b.text, "\xE2\x80\xA6")) {
        // The opponent thinking: three dots in a white bubble, no text (the dots fade in turn, dot_opacity).
        box.dots = true;
        box.bg = 0xffffff;
        box.w = 3 * DOT + 2 * DOT_GAP + 2 * BUBBLE_PAD_X;
        box.h = (int)(2 * BUBBLE_PAD_Y + FONT_PX[F_BLACK20] * 1.15f + 0.5f);
        box.x = BUBBLE_X;
        box.y = mine ? (int)(ME_BUBBLE_MID - box.h / 2.0f + 0.5f) : OPP_BUBBLE_TOP;
        return box;
    }
    box.bg = ((b.style == BubbleStyle::GOLD) || (b.style == BubbleStyle::BET)) ? GOLD :
             (b.style == BubbleStyle::RED) ? FOLD_BG : 0xffffff;
    uint32_t ink = (b.style == BubbleStyle::RED) ? 0xffffff : (b.style == BubbleStyle::BET) ? BET_INK : INK;
    const int inner = BUBBLE_MAX_W - 2 * BUBBLE_PAD_X;
    int lines = 1;
    char text[2][32];
    FontId f = F_BLACK20;
    if (b.wrap) {
        lines = wrap_two(fonts.f[f], b.text, inner, text);
    } else {
        static const FontId CH[2] = {F_BLACK20, F_BLACK18};
        f = fit_font(fonts, b.text, inner, CH, 2);
        snprintf(text[0], 32, "%s", b.text);
    }
    float line_h = FONT_PX[f] * 1.15f;
    int text_w = 0;
    for (int i = 0; i < lines; i++) {
        set_text(box.line[i], fonts, f, text[i]);
        box.line[i].color = ink;
        if (box.line[i].w > inner) {
            box.line[i].clip_w = inner;
        }
        int w = (box.line[i].w > inner) ? inner : box.line[i].w;
        text_w = (w > text_w) ? w : text_w;
    }
    float sub_h = 0;
    if (b.sub[0] != '\0') {
        set_text(box.sub, fonts, F_BOLD18, b.sub);
        box.sub.color = ink;
        box.sub.opa = SUB_OPA;
        sub_h = FONT_PX[F_BOLD18] * 1.15f;
        text_w = (box.sub.w > text_w) ? box.sub.w : text_w;
    }
    // A wrapped name fills the bubble's full width, as CSS does when the text is wider than its box.
    if (lines == 2) {
        text_w = inner;
    }
    if (text_w > inner) {
        text_w = inner;
    }
    box.w = text_w + 2 * BUBBLE_PAD_X;
    float h = 2 * BUBBLE_PAD_Y + lines * line_h + sub_h;
    box.h = (int)(h + 0.5f);
    box.x = BUBBLE_X;
    box.y = mine ? (int)(ME_BUBBLE_MID - h / 2 + 0.5f) : OPP_BUBBLE_TOP;
    float top = box.y + BUBBLE_PAD_Y;
    for (int i = 0; i < lines; i++) {
        TextBox &t = box.line[i];
        int w = t.clip_w ? t.clip_w : t.w;
        t.x = box.x + (box.w - w) / 2;
        t.y = label_top(fonts.f[f], top, line_h);
        top += line_h;
    }
    if (box.sub.shown) {
        box.sub.x = box.x + (box.w - box.sub.w) / 2;
        box.sub.y = label_top(fonts.f[F_BOLD18], top, sub_h);
    }
    return box;
}

inline BannerBox banner_box(const Fonts &fonts, Result result)
{
    BannerBox b;
    b.shown = true;
    bool win = (result == Result::YOU_WIN) || (result == Result::MATCH_WON);
    bool lose = (result == Result::YOU_LOSE) || (result == Result::MATCH_LOST);
    b.bg = win ? GOLD : lose ? FOLD_BG : SPLIT_BG;
    set_text(b.word, fonts, F_BOLD24, banner_text(result));
    b.word.color = win ? BET_INK : lose ? 0xffffff : INK;
    b.w = b.word.w + 2 * BANNER_PAD_X;
    if (b.w > BANNER_MAX_W) {
        b.w = BANNER_MAX_W;
    }
    b.x = (SCREEN - b.w) / 2;
    b.word.x = b.x + (b.w - b.word.w) / 2;
    b.word.y = label_top(fonts.f[F_BOLD24], (float)b.y, (float)b.h);
    return b;
}

// The +N for player who: "+120" in bold 26. Yours centered over your pile of pile chips (its top chip, pile 0
// as 1), the opponent's at its number's left, below its coin.
inline TextBox plus_box(const Fonts &fonts, int who, int amount, int pile)
{
    TextBox t;
    char text[16];
    snprintf(text, sizeof(text), "+%d", amount);
    set_text(t, fonts, F_BOLD26, text);
    if (who == 0) {
        int top = pile_chip_top(0, (pile > 1) ? ((pile > PILE_MAX) ? PILE_MAX - 1 : pile - 1) : 0);
        t.x = CHIPS_X + COIN / 2 - t.w / 2;
        t.y = top - PLUS_PILE_GAP - PLUS_LINE;
        t.color = PLUS_GOLD;
        return t;
    }
    int coin_y = OPP_CHIPS_Y + (CHIPS_H - COIN) / 2;
    t.x = CHIPS_X + COIN + chip_gap(COIN);
    t.y = label_top(fonts.f[F_BOLD26], coin_y + PLUS_UP, PLUS_LINE);
    t.color = 0xffffff;
    return t;
}

// Bubble b moved by dx, dy with its text.
inline void shift_bubble(BubbleBox &b, int dx, int dy)
{
    b.x += dx;
    b.y += dy;
    for (TextBox &t : b.line) {
        t.x += dx;
        t.y += dy;
    }
    b.sub.x += dx;
    b.sub.y += dy;
}

// Tab i for its view (flash: the key was just pressed, the tab brightens and grows 4 px down).
inline TabBox tab_box(const Fonts &fonts, const TabView &t, int i, bool flash)
{
    TabBox b;
    // A key that does nothing now has no tab at all (Sandy, 2026-12-03; the page shows it faded).
    if (t.empty || t.off) {
        return b;
    }
    b.shown = true;
    b.x = TAB_X[i];
    b.h = flash ? TAB_FLASH_H : TAB_H;
    uint32_t bg = (t.style == TabStyle::FOLD) ? FOLD_BG : (t.style == TabStyle::RAISE) ? RAISE_BG : CALL_BG;
    uint32_t ink = (t.style == TabStyle::FOLD) ? 0xffffff : INK;
    if (flash) {
        bg = brighten(bg, 1.22f);
        ink = brighten(ink, 1.22f);
    }
    b.bg = bg;
    b.opa = t.off ? OFF_OPA : 255;
    static const FontId CH[3] = {F_BOLD22, F_BOLD20, F_BOLD18};
    const int inner = TAB_W - 2 * TAB_PAD;
    FontId f = fit_font(fonts, t.text, inner, CH, 3);
    set_text(b.label, fonts, f, t.text);
    if (b.label.w > inner) {
        // Too long even at 18 px: the tab grows around its key's middle to fit the label at 20 px.
        set_text(b.label, fonts, F_BOLD20, t.text);
        f = F_BOLD20;
        b.w = b.label.w + 2 * TAB_WIDE_PAD;
        b.x = TAB_X[i] + TAB_W / 2 - b.w / 2;
    }
    int w = b.label.w;
    b.label.x = b.x + (b.w - w) / 2;
    float line = FONT_PX[f] * 1.15f;
    b.label.y = label_top(fonts.f[f], (b.h - line) / 2, line);
    b.label.color = ink;
    b.label.opa = b.opa;
    return b;
}

// Where card i of the nine sits (0, 1 the opponent's, 2 to 6 the board, 7, 8 yours).
inline void card_spot(int i, int *x, int *y)
{
    if (i < 2) {
        *x = OPP_CARD_X[i];
        *y = OPP_CARD_Y;
    } else if (i < 7) {
        *x = BOARD_X0 + (i - 2) * BOARD_DX;
        *y = BOARD_Y;
    } else {
        *x = ME_CARD_X[i - 7];
        *y = ME_CARD_Y;
    }
}

// Card i showing v, at its place.
inline CardBox card_box(const Fonts &fonts, int i, const CardView &v)
{
    CardBox c;
    c.v = v;
    card_spot(i, &c.x, &c.y);
    if (c.v.kind == CardKind::FACE) {
        set_text(c.rank, fonts, F_RANK34, rank_text(c.v.c.r));
        // letter-spacing -1 px: the page squeezes "10" a little
        c.rank.w = text_width(fonts.f[F_RANK34], c.rank.text, -1);
        c.rank.x = (CARD_W - c.rank.w) / 2;
        c.rank.y = label_top(fonts.f[F_RANK34], RANK_TOP, FONT_PX[F_RANK34]);
        bool red = (c.v.c.s == HEARTS) || (c.v.c.s == DIAMONDS);
        c.rank.color = red ? RED_SUIT : INK;
        c.rank.opa = c.v.dim ? DIM_OPA : 255;
        c.suit_w = suit_width(c.v.c.s, SUIT_H);
        c.suit_x = (CARD_W - c.suit_w) / 2;
    }
    return c;
}

// The pot's row for an amount: centered on the screen.
inline RowBox pot_row(const Fonts &fonts, const char *word, bool coin, int amount)
{
    RowBox r = chip_row(fonts, 0, POT_Y, word, coin, amount);
    shift_row(r, (SCREEN - row_width(r)) / 2);
    return r;
}

inline Layout make_layout(const Fonts &fonts, const View &v, int flash_tab = -1)
{
    Layout L;
    for (int i = 0; i < 3; i++) {
        L.tabs[i] = tab_box(fonts, v.tabs[i], i, i == flash_tab);
    }
    L.chips[1] = chip_row(fonts, CHIPS_X, OPP_CHIPS_Y, "", true, v.chips[1]);
    L.chips[0] = chip_row(fonts, CHIPS_X, ME_CHIPS_Y, "", true, v.chips[0]);
    if (v.pot.result != Result::NONE) {
        L.pot.coin = false;
        L.banner = banner_box(fonts, v.pot.result);
    } else {
        L.pot = pot_row(fonts, v.pot.word, v.pot.coin, v.pot.amount);
    }
    for (int i = 0; i < 9; i++) {
        L.cards[i] = card_box(fonts, i, (i < 2) ? v.opp[i] : (i < 7) ? v.board[i - 2] : v.me[i - 7]);
    }
    L.bubbles[0] = bubble_box(fonts, v.opp_bubble, false);
    L.bubbles[1] = bubble_box(fonts, v.me_bubble, true);
    return L;
}

/* ---------- the glass ---------- */

// How far in from the side the glass starts at a distance from the top or bottom edge (references/board.md),
// straight lines between the measured rows.
inline float glass_inset(float from_edge)
{
    static const float T[][2] = {{0, 95}, {4, 54}, {8, 42}, {16, 29}, {24, 20}, {32, 14}, {48, 6}, {64, 2}, {80, 0}};
    if (from_edge <= 0) {
        return 95;
    }
    for (int i = 1; i < 9; i++) {
        if (from_edge <= T[i][0]) {
            float t = (from_edge - T[i - 1][0]) / (T[i][0] - T[i - 1][0]);
            return T[i - 1][1] + t * (T[i][1] - T[i - 1][1]);
        }
    }
    return 0;
}

// True when the rectangle (x, y, w, h) lies on the glass (its four corners inside the rounded outline).
inline bool on_glass(int x, int y, int w, int h)
{
    if ((x < 0) || (y < 0) || (x + w > SCREEN) || (y + h > SCREEN)) {
        return false;
    }
    const int xs[2] = {x, x + w};
    const int ys[2] = {y, y + h};
    for (int yi : ys) {
        float from_edge = (yi < SCREEN / 2) ? (float)yi : (float)(SCREEN - yi);
        float inset = glass_inset(from_edge);
        for (int xi : xs) {
            if ((xi < inset) || (xi > SCREEN - inset)) {
                return false;
            }
        }
    }
    return true;
}

} // namespace poker
