// Host renders of the Poker victory tally as the app draws it (not part of `make test`): the table with each
// player's muted crown and count (poker_wins.hpp) in several states, and the menu (First and Last together) with
// its panel, closed and with Clear armed. Drawn with the app's own layout, pictures and fonts through
// poker_render.hpp. Each PNG is written at 480 and at 2x (NAME@2x.png, each pixel as 2x2).
//
//     make -C test/host poker-tally-mock && test/host/build/poker_tally_mock OUT_DIR [felt.rgb565]
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "poker_art.hpp"
#include "poker_menu.hpp"
#include "poker_wins.hpp"
#include "poker_layout.hpp"
#include "poker_pile.hpp"
#include "poker_rules.hpp"
#include "poker_view.hpp"
#include "poker_render.hpp"
#include "poker_reference.inc"

using namespace poker;

extern "C" const lv_font_t poker_font_bold_22, poker_font_bold_20, poker_font_bold_18, poker_font_black_20,
       poker_font_black_18, poker_font_black_28, poker_font_rank_34, poker_font_bold_24, poker_font_bold_26,
       poker_font_black_32;
extern "C" const lv_image_dsc_t poker_crown_60;

static Fonts fonts()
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

// A copy of test_poker.cpp's mock_game and its helpers: the page's mockState for one of its mockups.
static Phase phase_of(const char *s)
{
    if (!strcmp(s, "bot")) {
        return Phase::BOT;
    }
    if (!strcmp(s, "runout")) {
        return Phase::RUNOUT;
    }
    if (!strcmp(s, "over")) {
        return Phase::OVER;
    }
    return Phase::HERO;
}

static Result result_of(const char *s)
{
    for (int r = 1; r <= (int)Result::MATCH_LOST; r++) {
        if (!strcmp(s, result_text((Result)r))) {
            return (Result)r;
        }
    }
    return Result::NONE;
}

// The page's mockState for one of its mockups.
static Game mock_game(const RefMock &m)
{
    Game g;
    g.dealer = m.dealer;
    g.board_n = (m.board[0] != '\0') ? parse_cards(m.board, g.board, 5) : 0;
    g.pot = m.pot;
    g.phase = phase_of(m.phase);
    g.hand = m.hand;
    g.street = m.street;
    g.last_raise = m.last_raise;
    g.street_raises = 0;
    g.current_bet = m.current_bet;
    g.to_act = m.to_act;
    parse_cards(m.you, g.p[0].cards, 2);
    parse_cards(m.opp, g.p[1].cards, 2);
    g.p[0].chips = m.chips0;
    g.p[1].chips = m.chips1;
    g.p[0].bet = m.bet0;
    g.p[1].bet = m.bet1;
    g.p[0].acted = m.acted0;
    g.p[1].acted = m.acted1;
    g.p[0].folded = m.folded0;
    g.p[1].folded = m.folded1;
    g.fold_arm = m.fold_arm;
    g.reveal = m.reveal;
    g.match_over = m.match_over;
    snprintf(g.bot_move, sizeof(g.bot_move), "%s", m.bot_move);
    g.bot_move_street = m.bot_street;
    g.result = result_of(m.result);
    g.result_amt = m.result_amt;
    uint64_t used = 0;
    for (int i = 0; i < 2; i++) {
        used |= 1ull << ck(g.p[0].cards[i]);
        used |= 1ull << ck(g.p[1].cards[i]);
    }
    for (int k = 0; k < g.board_n; k++) {
        used |= 1ull << ck(g.board[k]);
    }
    g.deck_n = 0;
    for (int i = 0; i < 52; i++) {
        if (!(used & (1ull << ck(full_deck(i))))) {
            g.deck[g.deck_n++] = full_deck(i);
        }
    }
    if (m.showdown) {
        g.showdown = true;
        for (int i = 0; i < 2; i++) {
            Card seven[7] = {g.p[i].cards[0], g.p[i].cards[1]};
            for (int k = 0; k < g.board_n; k++) {
                seven[2 + k] = g.board[k];
            }
            g.hands[i] = evaluate_best(seven, 2 + g.board_n);
        }
        int w = (g.hands[0].score == g.hands[1].score) ? 2 : (g.hands[0].score > g.hands[1].score) ? 0 : 1;
        g.winners = (w == 2) ? 3 : (uint8_t)(1u << w);
        for (int i = 0; i < 2; i++) {
            if ((g.winners >> i) & 1) {
                for (const Card &c : g.hands[i].cards) {
                    g.win_cards |= 1ull << ck(c);
                }
            }
        }
    }
    if (m.picker >= 0) {
        g.opts = g.raise_options(0);
        g.picker = true;
        g.pick = (m.picker < g.opts.n - 1) ? m.picker : g.opts.n - 1;
    }
    return g;
}


/* ---------- drawing helpers (mockup only) ---------- */

static void mask_glass(render::Canvas &cv)
{
    for (int y = 0; y < cv.h; y++) {
        float from_edge = (y < cv.h / 2) ? y + 0.5f : cv.h - y - 0.5f;
        float inset = glass_inset(from_edge);
        for (int x = 0; x < cv.w; x++) {
            if ((x + 0.5f < inset) || (x + 0.5f > cv.w - inset)) {
                int i = y * cv.w + x;
                cv.r[i] = cv.g[i] = cv.b[i] = 0;
            }
        }
    }
}

static void dim(render::Canvas &cv, float a)
{
    for (int i = 0; i < cv.w * cv.h; i++) {
        cv.r[i] *= 1 - a;
        cv.g[i] *= 1 - a;
        cv.b[i] *= 1 - a;
    }
}

// An ARGB8888 picture (B, G, R, A) at x, y.
static void draw_bgra(render::Canvas &cv, const uint8_t *px, int w, int h, int x, int y)
{
    for (int yy = 0; yy < h; yy++) {
        for (int xx = 0; xx < w; xx++) {
            const uint8_t *p = px + ((size_t)yy * w + xx) * 4;
            cv.put(x + xx, y + yy, ((uint32_t)p[2] << 16) | ((uint32_t)p[1] << 8) | p[0], p[3] / 255.0f);
        }
    }
}

/* ---------- the table ---------- */

// Mockup 4 as the app shows it: the layout, the chip piles over each count's coin, tabs as given.
static void table(render::Canvas &cv, const Fonts &f, const render::Art &art, Layout L,
                  const std::vector<uint16_t> &texture, const View &v, bool tabs, int pile_dx = 0)
{
    if (!tabs) {
        for (TabBox &t : L.tabs) {
            t.shown = false;
        }
    }
    render::screen(cv, f, art, L, texture);
    for (int who = 0; who < 2; who++) {
        int n = pile_chips(v.chips[who]);
        for (int k = 1; k < n; k++) {
            render::image565a8(cv, art.coin_rgb.data(), art.coin_a.data(), CHIP_PIC, CHIP_PIC, CHIPS_X - CHIP_PAD + pile_dx,
                               pile_chip_top(who, k) - CHIP_PAD, 1);
        }
    }
}

static void tabs_only(render::Canvas &cv, const Fonts &f, const Layout &L)
{
    for (const TabBox &t : L.tabs) {
        if (!t.shown) {
            continue;
        }
        render::round_rect(cv, t.x, -TAB_RADIUS, t.w, t.h + TAB_RADIUS, TAB_RADIUS, t.bg, t.opa / 255.0f);
        render::text(cv, f, t.label);
    }
}

/* ---------- the tally and the menu, as the app draws them ---------- */

constexpr uint32_t WHITE = 0xffffff;

struct Crowns {
    std::vector<uint8_t> table = std::vector<uint8_t>((size_t)TALLY_CROWN_W * TALLY_CROWN_H * 4);
    std::vector<uint8_t> panel = std::vector<uint8_t>((size_t)PANEL_CROWN_W * PANEL_CROWN_H * 4);
    Crowns()
    {
        scale_crown(poker_crown_60.data, TALLY_CROWN_W, table.data());
        mute_crown(table.data(), TALLY_CROWN_W * TALLY_CROWN_H);
        scale_crown(poker_crown_60.data, PANEL_CROWN_W, panel.data());
    }
};

// Each player's crown and count left of their cards (paint_tally).
static void tally(render::Canvas &cv, const Fonts &f, const Crowns &c, const Wins &w)
{
    for (int who = 0; who < 2; who++) {
        TallyBox t = tally_box(f, who, w.n[who]);
        draw_bgra(cv, c.table.data(), TALLY_CROWN_W, TALLY_CROWN_H, t.crown_x, t.crown_y);
        render::text(cv, f, t.num);
        printf("tally %d: %d,%d %dx%d\n", who, t.x, t.y, t.w, t.h);
    }
}

// The table with the tally under the dim, the panel and the menu's tabs (paint_menu).
static void menu(render::Canvas &cv, const Fonts &f, const render::Art &art, const Layout &L,
                 const std::vector<uint16_t> &texture, const View &v, const Crowns &c, const Wins &w, bool armed)
{
    table(cv, f, art, L, texture, v, false);
    tally(cv, f, c, w);
    dim(cv, MENU_DIM_OPA / 255.0f);
    Menu m;
    menu_open(m);
    m.armed = armed;
    View mv = v;
    menu_tabs(m, mv.tabs);
    Layout ML = make_layout(f, mv);
    tabs_only(cv, f, ML);
    PanelBox b = panel_box(f, w, armed);
    render::round_rect(cv, b.x, b.y, b.w, b.h, PANEL_RADIUS, WHITE, 1);
    render::text(cv, f, b.title);
    for (int i = 0; i < 2; i++) {
        draw_bgra(cv, c.panel.data(), PANEL_CROWN_W, PANEL_CROWN_H, b.crown_x[i], b.crown_y);
        render::text(cv, f, b.num[i]);
        render::text(cv, f, b.name[i]);
    }
    for (int i = 0; i < 3; i++) {
        if (ML.tabs[i].shown) {
            printf("menu tab %d \"%s\": x %d w %d, label %d to %d\n", i, ML.tabs[i].label.text, ML.tabs[i].x, ML.tabs[i].w,
                   ML.tabs[i].label.x, ML.tabs[i].label.x + ML.tabs[i].label.w);
        }
    }
}

static bool save(render::Canvas &cv, const char *dir, const char *name)
{
    mask_glass(cv);
    char path[512];
    snprintf(path, sizeof(path), "%s/%s.png", dir, name);
    bool ok = render::save(cv, path);
    printf("%s %s\n", ok ? "wrote" : "FAILED", path);
    // and at 2x, each board pixel as 2x2 (for a page that shows it at about 300 px)
    render::Canvas big(cv.w * 2, cv.h * 2);
    for (int y = 0; y < big.h; y++) {
        for (int x = 0; x < big.w; x++) {
            int i = (y / 2) * cv.w + x / 2;
            int j = y * big.w + x;
            big.r[j] = cv.r[i];
            big.g[j] = cv.g[i];
            big.b[j] = cv.b[i];
        }
    }
    snprintf(path, sizeof(path), "%s/%s@2x.png", dir, name);
    bool ok2 = render::save(big, path);
    printf("%s %s\n", ok2 ? "wrote" : "FAILED", path);
    return ok && ok2;
}

// Option 2 and 3 tuning (mockup only): the gap right of the count, the line shift, option 3's place along the slide.
constexpr int PLUS2_GAP = 4;
constexpr int PLUS2_DY = 0;
constexpr int PLUS3_X = 66;
constexpr int PLUS3_SPAN = 0;
constexpr int PLUS3_FRAC_PX = 30;

// The +N where the app had it before the crown went right (by the count, 38 px up or down from the coin): the
// pictures below were drawn with it.
static TextBox old_plus_box(const Fonts &f, int who, int amount)
{
    TextBox t;
    char text[16];
    snprintf(text, sizeof(text), "+%d", amount);
    set_text(t, f, F_BOLD26, text);
    int coin_y = ((who == 0) ? ME_CHIPS_Y : OPP_CHIPS_Y) + (CHIPS_H - COIN) / 2;
    float top = (who == 0) ? coin_y - PLUS_UP : coin_y + PLUS_UP;
    t.x = CHIPS_X + COIN + chip_gap(COIN);
    t.y = label_top(f.f[F_BOLD26], top, PLUS_LINE);
    t.color = (who == 0) ? PLUS_GOLD : 0xffffff;
    return t;
}

/* ---------- the +N options for a win (three panels in one picture) ---------- */

// A +N as the app draws it (its shadow, then the text), at opacity a.
static void plus_text(render::Canvas &cv, const Fonts &f, TextBox t, float a)
{
    TextBox sh = t;
    sh.y += SHADOW_DY;
    sh.color = 0x000000;
    sh.opa = (uint8_t)(SHADOW_OPA * a + 0.5f);
    render::text(cv, f, sh);
    t.opa = (uint8_t)(255 * a + 0.5f);
    render::text(cv, f, t);
}

static void tally_one(render::Canvas &cv, const Fonts &f, const Crowns &c, const Wins &w, int who)
{
    TallyBox t = tally_box(f, who, w.n[who]);
    draw_bgra(cv, c.table.data(), TALLY_CROWN_W, TALLY_CROWN_H, t.crown_x, t.crown_y);
    render::text(cv, f, t.num);
}

// The moment right after you win +120: chips 540 against 340, your crown showing 7, the bot's showing 4.
// option 1: the tally steps aside while the +N rises from your count (the app's own +N place);
// option 2: the +N sits right of your count, fading, the crown stays; option 3: the +N slides from the pot toward
// your chips along the left of the table, a faint trail behind it, the crown stays.
static void plus_panel(render::Canvas &cv, const Fonts &f, const render::Art &art, const std::vector<uint16_t> &texture,
                       const Crowns &c, int option)
{
    Game g = mock_game(REF_MOCKS[17]);  // "Opponent folds": the hand is over, the pot is paid out
    g.p[0].chips = 540;
    g.p[1].chips = 340;
    View v = make_view(g);
    Layout L = make_layout(f, v);
    Wins w;
    w.n[0] = 7;
    w.n[1] = 4;
    table(cv, f, art, L, texture, v, true);
    tally_one(cv, f, c, w, 1);
    if (option != 1) {
        tally_one(cv, f, c, w, 0);
    }
    TextBox base = old_plus_box(f, 0, 120);
    if (option == 1) {
        plus_text(cv, f, base, 1.0f);
    } else if (option == 2) {
        TextBox t = base;
        const RowBox &r = L.chips[0];
        t.x = r.num.x + r.num.w + PLUS2_GAP;
        t.y = r.num.y + PLUS2_DY;
        printf("option 2: count %d to %d, +120 %d to %d, y %d, card left %d\n", r.num.x, r.num.x + r.num.w, t.x,
               t.x + t.w, t.y, ME_CARD_X[0]);
        plus_text(cv, f, t, 0.65f);
    } else {
        // from the pot's row (y of the pot) down the left of the table to the +N's place by your count
        const int sx = PLUS3_X;
        const int sy = base.y - PLUS3_SPAN;
        // the trail: a soft gold streak up the lane the +N came down, fading with distance
        const int trail_len = 120;
        for (int d = 0; d < trail_len; d += 3) {
            float a = 0.22f * (1.0f - (float)d / trail_len);
            render::round_rect(cv, sx + 8, base.y - PLUS3_FRAC_PX + 2 - d, 44, 3, 1.5f, PLUS_GOLD, a);
        }
        TextBox t = base;
        t.x = sx;
        t.y = base.y - PLUS3_FRAC_PX;
        (void)sy;
        plus_text(cv, f, t, 1.0f);
    }
}

// A label above each panel, in the app's bold type; the board's rounded corners left transparent over the page color.
// draw(cv, i) paints panel i. Writes NAME_1x.png and NAME.png (2x).
template <typename Draw>
static void compose_page(const Fonts &f, const std::vector<const char *> &names, Draw draw, const char *dir,
                         const char *base)
{
    const int N = (int)names.size();
    const int GAP = 24, TOP = 56, BOT = 24;
    const int W = N * SCREEN + (N + 1) * GAP;
    const int H = TOP + SCREEN + BOT;
    render::Canvas pg(W, H);
    for (int i = 0; i < W * H; i++) {
        pg.r[i] = 0.10f;
        pg.g[i] = 0.11f;
        pg.b[i] = 0.13f;
    }
    for (int o = 0; o < N; o++) {
        render::Canvas cv(SCREEN, SCREEN);
        draw(cv, o);
        int ox = GAP + o * (SCREEN + GAP);
        for (int y = 0; y < SCREEN; y++) {
            float from_edge = (y < SCREEN / 2) ? y + 0.5f : SCREEN - y - 0.5f;
            float inset = glass_inset(from_edge);
            for (int x = 0; x < SCREEN; x++) {
                if ((x + 0.5f >= inset) && (x + 0.5f <= SCREEN - inset)) {
                    int i = y * SCREEN + x;
                    int j = (TOP + y) * W + ox + x;
                    pg.r[j] = cv.r[i];
                    pg.g[j] = cv.g[i];
                    pg.b[j] = cv.b[i];
                }
            }
        }
        TextBox lb;
        set_text(lb, f, F_BOLD24, names[o]);
        lb.x = ox + (SCREEN - lb.w) / 2;
        lb.y = (TOP - f.f[F_BOLD24]->line_height) / 2;
        lb.color = 0xf2f2f2;
        render::text(pg, f, lb);
    }
    char path[512];
    snprintf(path, sizeof(path), "%s/%s_1x.png", dir, base);
    printf("%s %s\n", render::save(pg, path) ? "wrote" : "FAILED", path);
    render::Canvas big(W * 2, H * 2);
    for (int y = 0; y < big.h; y++) {
        for (int x = 0; x < big.w; x++) {
            int i = (y / 2) * W + x / 2;
            int j = y * big.w + x;
            big.r[j] = pg.r[i];
            big.g[j] = pg.g[i];
            big.b[j] = pg.b[i];
        }
    }
    snprintf(path, sizeof(path), "%s/%s.png", dir, base);
    printf("%s %s\n", render::save(big, path) ? "wrote" : "FAILED", path);
}

static void compose_plus_options(const Fonts &f, const render::Art &art, const std::vector<uint16_t> &texture,
                                 const Crowns &c, const char *dir)
{
    compose_page(f, {"1  Crown steps aside", "2  Beside the chips", "3  Slide from the pot"},
                 [&](render::Canvas &cv, int o) { plus_panel(cv, f, art, texture, c, o + 1); }, dir, "plus_n_options");
}

/* ---------- the amount in the result pill (two panels in one picture) ---------- */

// The result pill with the amount in its words ("You win +120"): the app's banner_box, its width grown to the words.
static BannerBox banner_amount(const Fonts &f, Result r, const char *text)
{
    BannerBox b = banner_box(f, r);
    set_text(b.word, f, F_BOLD24, text);
    b.word.color = (r == Result::YOU_WIN) ? BET_INK : 0xffffff;
    b.w = b.word.w + 2 * BANNER_PAD_X;
    if (b.w > BANNER_MAX_W) {
        b.w = BANNER_MAX_W;
    }
    b.x = (SCREEN - b.w) / 2;
    b.word.x = b.x + (b.w - b.word.w) / 2;
    b.word.y = label_top(f.f[F_BOLD24], (float)b.y, (float)b.h);
    return b;
}

// win: you win +120 (chips 660 against 220, a showdown); else the bot wins +120 (chips 420 against 460, a showdown).
[[maybe_unused]] static void pill_panel(render::Canvas &cv, const Fonts &f, const render::Art &art, const std::vector<uint16_t> &texture,
                       const Crowns &c, bool win)
{
    Game g = mock_game(REF_MOCKS[win ? 13 : 14]);  // "You win" / "You lose", both at a showdown
    g.p[0].chips = win ? 660 : 420;
    g.p[1].chips = win ? 220 : 460;
    View v = make_view(g);
    Layout L = make_layout(f, v);
    Result r = win ? Result::YOU_WIN : Result::YOU_LOSE;
    const BannerBox plain = L.banner;
    L.banner = banner_amount(f, r, win ? "You win +120" : "Bot wins +120");
    printf("%s: current pill \"%s\" w %d, new pill w %d x %d, text w %d, margins %d / %d\n", win ? "win" : "bot",
           plain.word.text, plain.w, L.banner.w, L.banner.x, L.banner.word.w, L.banner.word.x - L.banner.x,
           L.banner.x + L.banner.w - (L.banner.word.x + L.banner.word.w));
    Wins w;
    w.n[0] = 7;
    w.n[1] = 4;
    table(cv, f, art, L, texture, v, true);
    tally_one(cv, f, c, w, 1);
    tally_one(cv, f, c, w, 0);
}

/* ---------- where the +X can sit by his chips (six panels: three options at +120 and at +1000) ---------- */

struct Rect {
    int x0, y0, x1, y1;  // x1, y1 exclusive
};

// The inked pixels of a +N's text (its shadow left out), in screen pixels.
static Rect ink_of(const Fonts &f, const TextBox &t)
{
    render::Canvas c(160, 80);
    TextBox u = t;
    u.x = 20;
    u.y = 20;
    u.color = 0xffffff;
    u.opa = 255;
    render::text(c, f, u);
    Rect r{9999, 9999, -1, -1};
    for (int y = 0; y < c.h; y++) {
        for (int x = 0; x < c.w; x++) {
            if (c.r[y * c.w + x] > 0.3f) {
                r.x0 = std::min(r.x0, x);
                r.y0 = std::min(r.y0, y);
                r.x1 = std::max(r.x1, x + 1);
                r.y1 = std::max(r.y1, y + 1);
            }
        }
    }
    return {t.x + r.x0 - 20, t.y + r.y0 - 20, t.x + r.x1 - 20, t.y + r.y1 - 20};
}

// The empty pixels between two rectangles (0 when they touch, negative when they overlap).
static int gap_px(const Rect &a, const Rect &b)
{
    int dx = std::max(b.x0 - a.x1, a.x0 - b.x1);
    int dy = std::max(b.y0 - a.y1, a.y0 - b.y1);
    if (dx < 0 && dy < 0) {
        return std::max(dx, dy);
    }
    return (int)floorf(sqrtf((float)(std::max(dx, 0) * std::max(dx, 0) + std::max(dy, 0) * std::max(dy, 0))));
}

constexpr int SPOT_OPT3_E = 3;    // option 3: the crown columns move right by this (the card is 7 px from the box now)
constexpr int SPOT_OPT3_MIN = 6;  // option 3: the least gap between the +1000 and the crown box

struct SpotOut {
    int crown, count, card;
    int dx;
};

static int opt3_shift(const Fonts &f)
{
    TextBox p = old_plus_box(f, 0, 1000);
    Rect ink = ink_of(f, p);
    TallyBox t = tally_box(f, 0, 7);
    int right_now = ink.x1;  // at CHIPS_X + COIN + gap
    int crown_left = t.crown_x + SPOT_OPT3_E;
    int d = right_now + SPOT_OPT3_MIN - crown_left;
    return d < 0 ? 0 : d;
}

static SpotOut spot_panel(render::Canvas &cv, const Fonts &f, const render::Art &art,
                          const std::vector<uint16_t> &texture, const Crowns &c, int option, int amount)
{
    Game g = mock_game(REF_MOCKS[17]);  // "Opponent folds": the hand is over, the pot is paid out
    g.p[0].chips = 540 + amount;
    g.p[1].chips = 340;
    View v = make_view(g);
    Layout L = make_layout(f, v);
    Wins w;
    w.n[0] = 7;
    w.n[1] = 4;
    int d = (option == 3) ? opt3_shift(f) : 0;
    int e = (option == 3) ? SPOT_OPT3_E : 0;
    for (int k = 0; k < 2; k++) {
        L.chips[k].coin_x -= d;
        L.chips[k].num.x -= d;
        L.chips[k].num_shadow.x -= d;
    }
    table(cv, f, art, L, texture, v, true, -d);
    TallyBox tb[2];
    for (int who = 0; who < 2; who++) {
        tb[who] = tally_box(f, who, w.n[who]);
        tb[who].crown_x += e;
        tb[who].num.x += e;
        tb[who].x += e;
        draw_bgra(cv, c.table.data(), TALLY_CROWN_W, TALLY_CROWN_H, tb[who].crown_x, tb[who].crown_y);
        render::text(cv, f, tb[who].num);
    }
    TextBox t = old_plus_box(f, 0, amount);
    float a = 1.0f;
    const int coin_y = ME_CHIPS_Y + (CHIPS_H - COIN) / 2;
    if (option == 1) {
        int n = pile_chips(v.chips[0]);
        int top = coin_y - (n - 1) * PILE_DY;  // the top chip of the pile
        t.x = CHIPS_X + COIN / 2 - t.w / 2;
        t.y = top - 6 - PLUS_LINE;
    } else if (option == 2) {
        const RowBox &r = L.chips[0];
        t.x = r.num.x;
        t.y = ME_CHIPS_Y + CHIPS_H - 4;
        a = 0.65f;
    } else {
        t.x -= d;
    }
    plus_text(cv, f, t, a);
    Rect ink = ink_of(f, t);
    Rect crown{tb[0].crown_x, tb[0].crown_y, tb[0].crown_x + TALLY_CROWN_W, tb[0].crown_y + TALLY_CROWN_H};
    Rect count{tb[0].num.x, tb[0].num.y, tb[0].num.x + tb[0].num.w, tb[0].num.y + f.f[tb[0].num.font]->line_height};
    Rect card{ME_CARD_X[0], ME_CARD_Y, ME_CARD_X[0] + CARD_W, ME_CARD_Y + CARD_H};
    SpotOut o{gap_px(ink, crown), gap_px(ink, count), gap_px(ink, card), d};
    // the edge of the glass: the ink must stay inside it
    float from_edge = (ink.y1 > SCREEN / 2) ? SCREEN - ink.y1 : ink.y0;
    printf("option %d +%d: ink %d,%d to %d,%d; gap crown %d, count %d, card %d; shift %d; glass inset at its foot %.0f\n",
           option, amount, ink.x0, ink.y0, ink.x1, ink.y1, o.crown, o.count, o.card, d, glass_inset(from_edge));
    return o;
}

static void compose_spots(const Fonts &f, const render::Art &art, const std::vector<uint16_t> &texture, const Crowns &c,
                          const char *dir)
{
    const char *names[3] = {"1  Up from the chips", "2  Under the count", "3  Wider gap"};
    const int amounts[2] = {120, 1000};
    const int GAP = 24, TOP = 56, ROWGAP = 72, CAP = 36;
    const int W = 3 * SCREEN + 4 * GAP;
    const int H = TOP + 2 * SCREEN + ROWGAP + CAP + 28;
    render::Canvas pg(W, H);
    for (int i = 0; i < W * H; i++) {
        pg.r[i] = 0.10f;
        pg.g[i] = 0.11f;
        pg.b[i] = 0.13f;
    }
    for (int row = 0; row < 2; row++) {
        for (int o = 0; o < 3; o++) {
            render::Canvas cv(SCREEN, SCREEN);
            SpotOut so = spot_panel(cv, f, art, texture, c, o + 1, amounts[row]);
            int ox = GAP + o * (SCREEN + GAP);
            int oy = TOP + row * (SCREEN + ROWGAP);
            for (int y = 0; y < SCREEN; y++) {
                float from_edge = (y < SCREEN / 2) ? y + 0.5f : SCREEN - y - 0.5f;
                float inset = glass_inset(from_edge);
                for (int x = 0; x < SCREEN; x++) {
                    if ((x + 0.5f >= inset) && (x + 0.5f <= SCREEN - inset)) {
                        int i = y * SCREEN + x;
                        int j = (oy + y) * W + ox + x;
                        pg.r[j] = cv.r[i];
                        pg.g[j] = cv.g[i];
                        pg.b[j] = cv.b[i];
                    }
                }
            }
            if (row == 0) {
                TextBox lb;
                set_text(lb, f, F_BOLD24, names[o]);
                lb.x = ox + (SCREEN - lb.w) / 2;
                lb.y = (TOP - f.f[F_BOLD24]->line_height) / 2;
                lb.color = 0xf2f2f2;
                render::text(pg, f, lb);
            }
            char cap[2][32];
            snprintf(cap[0], sizeof(cap[0]), "crown %d, count %d, card %d", so.crown, so.count, so.card);
            if (o == 2) {
                snprintf(cap[1], sizeof(cap[1]), "chips %d left, crown %d right", so.dx, SPOT_OPT3_E);
            } else {
                cap[1][0] = '\0';
            }
            for (int k = 0; k < 2; k++) {
                if (!cap[k][0]) {
                    continue;
                }
                TextBox cp;
                set_text(cp, f, F_BOLD18, cap[k]);
                cp.x = ox + (SCREEN - cp.w) / 2;
                cp.y = oy + SCREEN + 8 + k * (f.f[F_BOLD18]->line_height + 2);
                cp.color = 0xb8bcc4;
                render::text(pg, f, cp);
            }
        }
    }
    char path[512];
    snprintf(path, sizeof(path), "%s/plus_x_spots_1x.png", dir);
    printf("%s %s\n", render::save(pg, path) ? "wrote" : "FAILED", path);
    render::Canvas big(W * 2, H * 2);
    for (int y = 0; y < big.h; y++) {
        for (int x = 0; x < big.w; x++) {
            int i = (y / 2) * W + x / 2;
            int j = y * big.w + x;
            big.r[j] = pg.r[i];
            big.g[j] = pg.g[i];
            big.b[j] = pg.b[i];
        }
    }
    snprintf(path, sizeof(path), "%s/plus_x_spots.png", dir);
    printf("%s %s\n", render::save(big, path) ? "wrote" : "FAILED", path);
}

/* ---------- the crown right of the cards (eight panels: as asked, and three ways round the bubble) ---------- */

// The design Sandy asked for (2026-12-06): the chip block mirrored. The crown goes right of each player's cards
// at the height of that player's chip, the count right of the crown in the chip count's font, size and color.
constexpr int CR_GAP = 16;         // the crown's left from the right edge of the cards (x 324, BUBBLE_X)
constexpr int CR_BUBBLE_GAP = 8;   // (a) the bubble's bottom above the crown block; (b) the crown after the bubble
constexpr int SIDE_MARGIN = 32;    // the app's side margin for new screens

struct CrownRight {
    RowBox row;  // the chip row's math: coin_x and coin_y are the crown's place, num its count
    int crown_x = 0;
    int crown_y = 0;
    Rect box{};  // the crown and the count's ink (with its shadow)
};

static CrownRight crown_right(const Fonts &f, int who, int count, int x)
{
    CrownRight c;
    c.row = chip_row(f, x, (who == 0) ? ME_CHIPS_Y : OPP_CHIPS_Y, "", true, count);
    c.crown_x = c.row.coin_x;
    c.crown_y = c.row.coin_y + (COIN - TALLY_CROWN_H) / 2;
    Rect ink = ink_of(f, c.row.num);
    c.box = {c.crown_x, std::min(c.crown_y, ink.y0), ink.x1, std::max(c.crown_y + TALLY_CROWN_H, ink.y1 + SHADOW_DY)};
    return c;
}

static void draw_crown_right(render::Canvas &cv, const Fonts &f, const Crowns &cr, const CrownRight &c)
{
    draw_bgra(cv, cr.table.data(), TALLY_CROWN_W, TALLY_CROWN_H, c.crown_x, c.crown_y);
    render::text(cv, f, c.row.num_shadow);
    render::text(cv, f, c.row.num);
}

// The bubble's picture on the screen, its tail included (tail false: the box alone).
static Rect bubble_rect(const BubbleBox &b, bool tail)
{
    return {tail ? b.x - (TAIL_W - 1) : b.x, b.y, b.x + b.w, b.y + b.h};
}

// The bubble as the app draws it (box, tail and text in one picture).
static void app_bubble(render::Canvas &cv, const Fonts &f, const BubbleBox &b)
{
    std::vector<uint8_t> pic(BUBBLE_PIC_BYTES);
    BubblePic p = draw_bubble(f, b, pic.data());
    render::image565a8(cv, (const uint16_t *)pic.data(), pic.data() + (size_t)p.w * p.h * 2, p.w, p.h, p.x, p.y, 1);
}

// (c): the bubble on the cards needs no tail: the box and its text.
static void plain_bubble(render::Canvas &cv, const Fonts &f, const BubbleBox &b)
{
    render::round_rect(cv, b.x, b.y, b.w, b.h, BUBBLE_RADIUS, b.bg, 1);
    for (const TextBox &t : b.line) {
        render::text(cv, f, t);
    }
    render::text(cv, f, b.sub);
}

// The least room, in px, between the block's right side and the glass's rounded edge over the block's rows.
static int edge_room(const Rect &r)
{
    float best = 9999;
    for (int y = r.y0; y < r.y1; y++) {
        float from_edge = (y < SCREEN / 2) ? y + 0.5f : SCREEN - y - 0.5f;
        best = std::min(best, SCREEN - glass_inset(from_edge) - r.x1);
    }
    return (int)floorf(best);
}

struct CrownOut {
    bool bubble[2] = {};
    int bub[2] = {};      // the room to the bubble (negative: they overlap)
    int ov_w[2] = {};     // the overlap, when they overlap
    int ov_h[2] = {};
    int cards[2] = {};
    int edge[2] = {};
    int margin[2] = {};   // the room to the 32 px side margin
    int right[2] = {};    // the block's right side from the screen's right edge
};

enum CrownCase { CR_ASKED, CR_ABOVE, CR_AFTER, CR_ON_CARDS };

// scene 0: the bot folds and you win +120 (you 660, the bot 340), its red Fold bubble; scene 1: a showdown you win
// by +120 with the widest bubbles the app has, a two line hand name on both rows.
static Game crown_scene(int scene)
{
    if (scene == 0) {
        Game g = mock_game(REF_MOCKS[17]);  // "Opponent folds"
        g.p[0].chips = 660;
        g.p[1].chips = 340;
        return g;
    }
    RefMock m = REF_MOCKS[12];  // "Showdown"
    m.you = "Qh Qc";
    m.opp = "3c 3d";
    m.board = "Qs 8d 7h 2c 4s";
    m.chips0 = 660;
    m.chips1 = 340;
    m.result_amt = 120;
    return mock_game(m);
}

static CrownOut crown_panel(render::Canvas &cv, const Fonts &f, const render::Art &art,
                            const std::vector<uint16_t> &texture, const Crowns &cr, int scene, CrownCase cc,
                            const int counts[2])
{
    Game g = crown_scene(scene);
    View v = make_view(g);
    Layout L = make_layout(f, v);
    CrownOut o;
    const int x0 = ME_CARD_X[1] + CARD_W + CR_GAP;
    CrownRight c[2];
    BubbleBox b[2] = {L.bubbles[1], L.bubbles[0]};  // by who: 0 yours, 1 the bot's
    for (int who = 0; who < 2; who++) {
        c[who] = crown_right(f, who, counts[who], x0);
        if (!b[who].shown) {
            continue;
        }
        if (cc == CR_ABOVE) {
            int dy = (c[who].box.y0 - CR_BUBBLE_GAP) - (b[who].y + b[who].h);
            if (dy < 0) {
                shift_bubble(b[who], 0, dy);
            }
        } else if (cc == CR_AFTER) {
            c[who] = crown_right(f, who, counts[who], b[who].x + b[who].w + CR_BUBBLE_GAP);
        } else if (cc == CR_ON_CARDS) {
            int mid = (ME_CARD_X[0] + ME_CARD_X[1] + CARD_W) / 2;
            shift_bubble(b[who], mid - (b[who].x + b[who].w / 2), 0);
        }
    }
    L.bubbles[0].shown = L.bubbles[1].shown = false;
    table(cv, f, art, L, texture, v, true);
    for (int who = 0; who < 2; who++) {
        draw_crown_right(cv, f, cr, c[who]);
    }
    for (int who = 0; who < 2; who++) {
        if (b[who].shown) {
            if (cc == CR_ON_CARDS) {
                plain_bubble(cv, f, b[who]);
            } else {
                app_bubble(cv, f, b[who]);
            }
        }
    }
    // the +120 rises straight up from your pile (option 1 of plus_x_spots)
    TextBox t = old_plus_box(f, 0, 120);
    int n = pile_chips(v.chips[0]);
    int top = ME_CHIPS_Y + (CHIPS_H - COIN) / 2 - (n - 1) * PILE_DY;
    t.x = CHIPS_X + COIN / 2 - t.w / 2;
    t.y = top - 6 - PLUS_LINE;
    plus_text(cv, f, t, 1.0f);
    for (int who = 0; who < 2; who++) {
        const Rect &k = c[who].box;
        const int *cx = (who == 0) ? ME_CARD_X : OPP_CARD_X;
        int cy = (who == 0) ? ME_CARD_Y : OPP_CARD_Y;
        Rect card{cx[1], cy, cx[1] + CARD_W, cy + CARD_H};
        o.cards[who] = gap_px(card, k);
        o.edge[who] = edge_room(k);
        o.margin[who] = SCREEN - SIDE_MARGIN - k.x1;
        o.right[who] = SCREEN - k.x1;
        if (b[who].shown) {
            Rect br = bubble_rect(b[who], cc != CR_ON_CARDS);
            o.bubble[who] = true;
            o.bub[who] = gap_px(br, k);
            o.ov_w[who] = std::min(br.x1, k.x1) - std::max(br.x0, k.x0);
            o.ov_h[who] = std::min(br.y1, k.y1) - std::max(br.y0, k.y0);
            printf("  %s bubble \"%s%s%s\" %d,%d to %d,%d (glass room right %d, margin %d)\n", who ? "bot" : "you",
                   b[who].line[0].text, b[who].line[1].shown ? " / " : "", b[who].line[1].text, br.x0, br.y0, br.x1,
                   br.y1, edge_room(br), SCREEN - SIDE_MARGIN - br.x1);
        }
        printf("  %s crown block %d,%d to %d,%d: bubble %d (overlap %dx%d), cards %d, edge %d, margin %d\n",
               who ? "bot" : "you", k.x0, k.y0, k.x1, k.y1, o.bub[who], o.ov_w[who], o.ov_h[who], o.cards[who],
               o.edge[who], o.margin[who]);
    }
    return o;
}

// Every bubble text the bot can show and how wide its bubble gets (the widest one line, and the two line names).
static void crown_bubble_widths(const Fonts &f)
{
    std::vector<std::string> moves = {"Fold", "Check", "Call", "All in", "\xE2\x80\xA6"};
    for (int n = 20; n < 1000; n += 10) {
        moves.push_back("Bet " + std::to_string(n));
        moves.push_back("Raise " + std::to_string(n));
    }
    int best_w = 0;
    std::string best;
    for (const std::string &s : moves) {
        BubbleView bv = move_bubble(s.c_str());
        BubbleBox bb = bubble_box(f, bv, false);
        if (bb.w > best_w) {
            best_w = bb.w;
            best = s;
        }
    }
    printf("widest bot move: \"%s\" %d x %d\n", best.c_str(), best_w, bubble_box(f, move_bubble(best.c_str()), false).h);
    static const char *const names[] = {"Royal flush", "Straight flush", "Four Threes", "Four Queens", "Full house",
                                        "Flush", "Straight", "Three Sevens", "Three Queens", "Two pair",
                                        "Pair of Threes", "Pair of Kings", "Queen high", "Seven high"};
    for (const char *s : names) {
        BubbleView bv;
        bv.shown = true;
        snprintf(bv.text, sizeof(bv.text), "%s", s);
        bv.wrap = true;
        BubbleBox bb = bubble_box(f, bv, false);
        printf("hand name \"%s\": %d x %d, %s\n", s, bb.w, bb.h, bb.line[1].shown ? "two lines" : "one line");
    }
}

// Short texts (each under 32 characters, a TextBox's room) in one line, 18 px apart, from x or centered on it.
static void segments(render::Canvas &cv, const Fonts &f, FontId font, const std::vector<std::string> &parts, int x,
                     int y, uint32_t color, bool center)
{
    const int SEP = 18;
    std::vector<TextBox> ts;
    int w = 0;
    for (const std::string &p : parts) {
        TextBox t;
        set_text(t, f, font, p.c_str());
        t.color = color;
        w += (ts.empty() ? 0 : SEP) + t.w;
        ts.push_back(t);
    }
    int pen = center ? x - w / 2 : x;
    for (TextBox &t : ts) {
        t.x = pen;
        t.y = y;
        render::text(cv, f, t);
        pen += t.w + SEP;
    }
}

static void compose_crown_right(const Fonts &f, const render::Art &art, const std::vector<uint16_t> &texture,
                                const Crowns &cr, const char *dir)
{
    crown_bubble_widths(f);
    const char *names[4] = {"As asked", "a  Bubble above it", "b  Crown after it", "c  Bubble on the cards"};
    // (the label fonts have letters, digits and spaces only: no commas, colons or plus)
    const std::vector<std::string> heads[2] = {{"The bot folds and you win 120", "wins  you 7  bot 12"},
                                               {"Showdown", "the widest bubbles", "two line hand names",
                                                "wins  you 12  bot 12"}};
    const int counts[2][2] = {{7, 12}, {12, 12}};
    const int N = 4, GAP = 24, HEAD = 44, LABEL = 40, CAP = 58, ROWGAP = 16;
    const int W = N * SCREEN + (N + 1) * GAP;
    const int ROWH = HEAD + LABEL + SCREEN + CAP + ROWGAP;
    const int H = 2 * ROWH + 8;
    render::Canvas pg(W, H);
    for (int i = 0; i < W * H; i++) {
        pg.r[i] = 0.10f;
        pg.g[i] = 0.11f;
        pg.b[i] = 0.13f;
    }
    for (int row = 0; row < 2; row++) {
        int ry = 8 + row * ROWH;
        segments(pg, f, F_BOLD24, heads[row], GAP, ry + (HEAD - f.f[F_BOLD24]->line_height) / 2, 0xffd75e, false);
        for (int o = 0; o < N; o++) {
            printf("crown right, scene %d, %s:\n", row, names[o]);
            render::Canvas cv(SCREEN, SCREEN);
            CrownOut co = crown_panel(cv, f, art, texture, cr, row, (CrownCase)o, counts[row]);
            int ox = GAP + o * (SCREEN + GAP);
            int oy = ry + HEAD + LABEL;
            for (int y = 0; y < SCREEN; y++) {
                float from_edge = (y < SCREEN / 2) ? y + 0.5f : SCREEN - y - 0.5f;
                float inset = glass_inset(from_edge);
                for (int x = 0; x < SCREEN; x++) {
                    if ((x + 0.5f >= inset) && (x + 0.5f <= SCREEN - inset)) {
                        int i = y * SCREEN + x;
                        int j = (oy + y) * W + ox + x;
                        pg.r[j] = cv.r[i];
                        pg.g[j] = cv.g[i];
                        pg.b[j] = cv.b[i];
                    }
                }
            }
            TextBox lb;
            set_text(lb, f, F_BOLD24, names[o]);
            lb.x = ox + (SCREEN - lb.w) / 2;
            lb.y = ry + HEAD + (LABEL - f.f[F_BOLD24]->line_height) / 2;
            lb.color = 0xf2f2f2;
            render::text(pg, f, lb);
            for (int k = 0; k < 2; k++) {
                int who = 1 - k;  // the bot's line first, as its row is on top
                char bub[32];
                if (!co.bubble[who]) {
                    snprintf(bub, sizeof(bub), "no bubble");
                } else if (co.bub[who] < 0) {
                    snprintf(bub, sizeof(bub), "bubble overlaps %dx%d", co.ov_w[who], co.ov_h[who]);
                } else {
                    snprintf(bub, sizeof(bub), "bubble %d", co.bub[who]);
                }
                char card[32];
                snprintf(card, sizeof(card), "cards %d", co.cards[who]);
                char edge[32];
                if (co.edge[who] < 0) {
                    snprintf(edge, sizeof(edge), "off the glass by %d", -co.edge[who]);
                } else if (co.margin[who] < 0) {
                    snprintf(edge, sizeof(edge), "edge %d  margin short %d", co.edge[who], -co.margin[who]);
                } else {
                    snprintf(edge, sizeof(edge), "edge %d", co.edge[who]);
                }
                bool bad = (co.bubble[who] && (co.bub[who] < 0)) || (co.margin[who] < 0);
                segments(pg, f, F_BOLD18, {who ? "Bot" : "You", bub, card, edge}, ox + SCREEN / 2,
                         oy + SCREEN + 6 + k * (f.f[F_BOLD18]->line_height + 3), bad ? 0xf08a7e : 0xb8bcc4, true);
            }
        }
    }
    char path[512];
    snprintf(path, sizeof(path), "%s/crown_right_1x.png", dir);
    printf("%s %s\n", render::save(pg, path) ? "wrote" : "FAILED", path);
    render::Canvas big(W * 2, H * 2);
    for (int y = 0; y < big.h; y++) {
        for (int x = 0; x < big.w; x++) {
            int i = (y / 2) * W + x / 2;
            int j = y * big.w + x;
            big.r[j] = pg.r[i];
            big.g[j] = pg.g[i];
            big.b[j] = pg.b[i];
        }
    }
    snprintf(path, sizeof(path), "%s/crown_right.png", dir);
    printf("%s %s\n", render::save(big, path) ? "wrote" : "FAILED", path);
}

/* ---------- the crown mirrored from the chips (two panels a scene: Mirrored, and fix "a" from crown_right) ---------- */

// Sandy (2026-12-06): "the crown should be moved to the right of the number and closer to the edge, same distance
// the chips have to the left edge, with the number to the left of it, and a bit larger". The chip block mirrored
// about x 240: the crown's right edge as far from the right edge as the chip stack's left edge (CHIPS_X) is from
// the left, the count right aligned against it, chip_gap(COIN) away, in the chip count's font, size, color, shadow.
constexpr int MIRROR_W = 36;  // the crown's width: 6 px over the table's 30 (the chip is 30), 37 px tall
constexpr int MIRROR_H = crown_h_for(MIRROR_W);

struct CrownMirror {
    std::vector<uint8_t> px = std::vector<uint8_t>((size_t)MIRROR_W * MIRROR_H * 4);
    int ink_x1 = 0;  // the last column with ink, plus one
    CrownMirror()
    {
        scale_crown(poker_crown_60.data, MIRROR_W, px.data());
        mute_crown(px.data(), MIRROR_W * MIRROR_H);
        for (int x = 0; x < MIRROR_W; x++) {
            for (int y = 0; y < MIRROR_H; y++) {
                if (px[((size_t)y * MIRROR_W + x) * 4 + 3] >= 128) {
                    ink_x1 = x + 1;
                }
            }
        }
    }
};

// The chip stack's left ink from the screen's left edge (its alpha at 50 % or more, the soft shadow left out).
static int chip_ink_left(const render::Art &art)
{
    for (int x = 0; x < CHIP_PIC; x++) {
        for (int y = 0; y < CHIP_PIC; y++) {
            if (art.coin_a[(size_t)y * CHIP_PIC + x] >= 128) {
                return CHIPS_X - CHIP_PAD + x;
            }
        }
    }
    return -1;
}

static CrownRight crown_mirror(const Fonts &f, const CrownMirror &m, int who, int count)
{
    CrownRight c;
    c.row = chip_row(f, CHIPS_X, (who == 0) ? ME_CHIPS_Y : OPP_CHIPS_Y, "", true, count);
    int right_edge = SCREEN - CHIPS_X;  // the crown's last column
    c.crown_x = right_edge - m.ink_x1;
    c.crown_y = c.row.coin_y + (COIN - MIRROR_H) / 2;
    int dx = (c.crown_x - chip_gap(COIN) - c.row.num.w) - c.row.num.x;
    c.row.num.x += dx;
    c.row.num_shadow.x += dx;
    Rect ink = ink_of(f, c.row.num);
    c.box = {ink.x0, std::min(c.crown_y, ink.y0), c.crown_x + m.ink_x1,
             std::max(c.crown_y + MIRROR_H, ink.y1 + SHADOW_DY)};
    return c;
}

struct MirrorOut {
    CrownOut o;
    int left = 0;
    int right[2] = {};
};

static MirrorOut mirror_panel(render::Canvas &cv, const Fonts &f, const render::Art &art,
                              const std::vector<uint16_t> &texture, const CrownMirror &m, int scene,
                              const int counts[2])
{
    Game g = crown_scene(scene);
    View v = make_view(g);
    Layout L = make_layout(f, v);
    MirrorOut mo;
    CrownOut &o = mo.o;
    CrownRight c[2];
    BubbleBox b[2] = {L.bubbles[1], L.bubbles[0]};
    for (int who = 0; who < 2; who++) {
        c[who] = crown_mirror(f, m, who, counts[who]);
        if (b[who].shown) {
            Rect br = bubble_rect(b[who], true);
            if (gap_px(br, c[who].box) < 0) {
                shift_bubble(b[who], 0, (c[who].box.y0 - CR_BUBBLE_GAP) - (b[who].y + b[who].h));
            }
        }
    }
    L.bubbles[0].shown = L.bubbles[1].shown = false;
    table(cv, f, art, L, texture, v, true);
    for (int who = 0; who < 2; who++) {
        draw_bgra(cv, m.px.data(), MIRROR_W, MIRROR_H, c[who].crown_x, c[who].crown_y);
        render::text(cv, f, c[who].row.num_shadow);
        render::text(cv, f, c[who].row.num);
    }
    for (int who = 0; who < 2; who++) {
        if (b[who].shown) {
            app_bubble(cv, f, b[who]);
        }
    }
    TextBox t = old_plus_box(f, 0, 120);
    int n = pile_chips(v.chips[0]);
    int top = ME_CHIPS_Y + (CHIPS_H - COIN) / 2 - (n - 1) * PILE_DY;
    t.x = CHIPS_X + COIN / 2 - t.w / 2;
    t.y = top - 6 - PLUS_LINE;
    plus_text(cv, f, t, 1.0f);
    mo.left = chip_ink_left(art);
    for (int who = 0; who < 2; who++) {
        const Rect &k = c[who].box;
        const int *cx = (who == 0) ? ME_CARD_X : OPP_CARD_X;
        int cy = (who == 0) ? ME_CARD_Y : OPP_CARD_Y;
        Rect card{cx[1], cy, cx[1] + CARD_W, cy + CARD_H};
        o.cards[who] = gap_px(card, k);
        o.edge[who] = edge_room(k);
        mo.right[who] = SCREEN - (c[who].crown_x + m.ink_x1);
        if (b[who].shown) {
            Rect br = bubble_rect(b[who], true);
            o.bubble[who] = true;
            o.bub[who] = gap_px(br, k);
            printf("  %s bubble %d,%d to %d,%d (glass room right %d)\n", who ? "bot" : "you", br.x0, br.y0, br.x1, br.y1,
                   edge_room(br));
        }
        printf("  %s mirrored: crown %d,%d %dx%d, count %d..%d, block %d,%d to %d,%d: bubble %d, cards %d, edge %d; "
               "left %d right %d\n",
               who ? "bot" : "you", c[who].crown_x, c[who].crown_y, MIRROR_W, MIRROR_H, c[who].row.num.x,
               c[who].row.num.x + c[who].row.num.w, k.x0, k.y0, k.x1, k.y1, o.bub[who], o.cards[who], o.edge[who], mo.left,
               mo.right[who]);
    }
    return mo;
}

static void compose_crown_mirror(const Fonts &f, const render::Art &art, const std::vector<uint16_t> &texture,
                                 const Crowns &cr, const char *dir)
{
    CrownMirror m;
    const char *names[2] = {"Mirrored", "a  Bubble above it"};
    const std::vector<std::string> heads[2] = {{"The bot folds and you win 120", "wins  you 7  bot 12"},
                                               {"Showdown", "the widest bubbles", "two line hand names",
                                                "wins  you 12  bot 12"}};
    const int counts[2][2] = {{7, 12}, {12, 12}};
    const int N = 2, GAP = 24, HEAD = 44, LABEL = 40, CAP = 84, ROWGAP = 16;
    const int W = N * SCREEN + (N + 1) * GAP;
    const int ROWH = HEAD + LABEL + SCREEN + CAP + ROWGAP;
    const int H = 2 * ROWH + 8;
    render::Canvas pg(W, H);
    for (int i = 0; i < W * H; i++) {
        pg.r[i] = 0.10f;
        pg.g[i] = 0.11f;
        pg.b[i] = 0.13f;
    }
    for (int row = 0; row < 2; row++) {
        int ry = 8 + row * ROWH;
        segments(pg, f, F_BOLD24, heads[row], GAP, ry + (HEAD - f.f[F_BOLD24]->line_height) / 2, 0xffd75e, false);
        for (int o = 0; o < N; o++) {
            printf("crown mirror, scene %d, %s:\n", row, names[o]);
            render::Canvas cv(SCREEN, SCREEN);
            CrownOut co;
            int left, right[2];
            if (o == 0) {
                MirrorOut mo = mirror_panel(cv, f, art, texture, m, row, counts[row]);
                co = mo.o;
                left = mo.left;
                right[0] = mo.right[0];
                right[1] = mo.right[1];
            } else {
                co = crown_panel(cv, f, art, texture, cr, row, CR_ABOVE, counts[row]);
                left = chip_ink_left(art);
                right[0] = co.right[0];
                right[1] = co.right[1];
            }
            int ox = GAP + o * (SCREEN + GAP);
            int oy = ry + HEAD + LABEL;
            for (int y = 0; y < SCREEN; y++) {
                float from_edge = (y < SCREEN / 2) ? y + 0.5f : SCREEN - y - 0.5f;
                float inset = glass_inset(from_edge);
                for (int x = 0; x < SCREEN; x++) {
                    if ((x + 0.5f >= inset) && (x + 0.5f <= SCREEN - inset)) {
                        int i = y * SCREEN + x;
                        int j = (oy + y) * W + ox + x;
                        pg.r[j] = cv.r[i];
                        pg.g[j] = cv.g[i];
                        pg.b[j] = cv.b[i];
                    }
                }
            }
            TextBox lb;
            set_text(lb, f, F_BOLD24, names[o]);
            lb.x = ox + (SCREEN - lb.w) / 2;
            lb.y = ry + HEAD + (LABEL - f.f[F_BOLD24]->line_height) / 2;
            lb.color = 0xf2f2f2;
            render::text(pg, f, lb);
            const int LH = f.f[F_BOLD18]->line_height + 3;
            for (int k = 0; k < 2; k++) {
                int who = 1 - k;
                char bub[32];
                if (!co.bubble[who]) {
                    snprintf(bub, sizeof(bub), "no bubble");
                } else {
                    snprintf(bub, sizeof(bub), "bubble %d", co.bub[who]);
                }
                char card[32];
                snprintf(card, sizeof(card), "cards %d", co.cards[who]);
                char edge[32];
                snprintf(edge, sizeof(edge), "glass %d", co.edge[who]);
                bool bad = (co.bubble[who] && (co.bub[who] < 0)) || (co.edge[who] < 0) || (co.cards[who] < 0);
                segments(pg, f, F_BOLD18, {who ? "Bot" : "You", bub, card, edge}, ox + SCREEN / 2,
                         oy + SCREEN + 6 + k * LH, bad ? 0xf08a7e : 0xb8bcc4, true);
            }
            char mg[64];
            snprintf(mg, sizeof(mg), "left margin %d", left);
            char mg2[64];
            snprintf(mg2, sizeof(mg2), "right margin bot %d  you %d", right[1], right[0]);
            segments(pg, f, F_BOLD18, {mg, mg2}, ox + SCREEN / 2, oy + SCREEN + 6 + 2 * LH, 0xb8bcc4, true);
        }
    }
    char path[512];
    snprintf(path, sizeof(path), "%s/crown_mirror_1x.png", dir);
    printf("%s %s\n", render::save(pg, path) ? "wrote" : "FAILED", path);
    render::Canvas big(W * 2, H * 2);
    for (int y = 0; y < big.h; y++) {
        for (int x = 0; x < big.w; x++) {
            int i = (y / 2) * W + x / 2;
            int j = y * big.w + x;
            big.r[j] = pg.r[i];
            big.g[j] = pg.g[i];
            big.b[j] = pg.b[i];
        }
    }
    snprintf(path, sizeof(path), "%s/crown_mirror.png", dir);
    printf("%s %s\n", render::save(big, path) ? "wrote" : "FAILED", path);
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: %s OUT_DIR [felt.rgb565]\n", argv[0]);
        return 2;
    }
    const char *dir = argv[1];
    std::vector<uint16_t> texture;
    if (argc > 2) {
        texture = render::load_rgb565(argv[2], SCREEN, SCREEN);
    }
    Fonts f = fonts();
    render::Art art;
    Crowns crowns;
    Wins w;
    w.n[0] = 7;
    w.n[1] = 4;
    bool ok = true;
    // The table in the states with the most around the tally: facing a bet (its Bet bubble), the raise picker,
    // the fold question, both all in, a showdown with both hand names, and the match end.
    struct Shot {
        int mock;
        const char *name;
    };
    const Shot shots[] = {{3, "table_bet"}, {4, "table_picker"}, {5, "table_fold_question"}, {11, "table_all_in"},
                          {12, "table_showdown"}, {19, "table_match_won"}};
    for (const Shot &sh : shots) {
        Game g = mock_game(REF_MOCKS[sh.mock]);
        View v = make_view(g);
        Layout L = make_layout(f, v);
        render::Canvas cv(SCREEN, SCREEN);
        table(cv, f, art, L, texture, v, true);
        tally(cv, f, crowns, w);
        printf("%s: %s\n", sh.name, REF_MOCKS[sh.mock].name);
        ok &= save(cv, dir, sh.name);
    }
    const RefMock &m = REF_MOCKS[3];  // "Your turn, facing a bet"
    Game g = mock_game(m);
    View v = make_view(g);
    Layout L = make_layout(f, v);
    {
        render::Canvas cv(SCREEN, SCREEN);
        menu(cv, f, art, L, texture, v, crowns, w, false);
        ok &= save(cv, dir, "menu");
    }
    {
        render::Canvas cv(SCREEN, SCREEN);
        menu(cv, f, art, L, texture, v, crowns, w, true);
        ok &= save(cv, dir, "menu_clear_armed");
    }
    compose_plus_options(f, art, texture, crowns, dir);
    compose_spots(f, art, texture, crowns, dir);
    compose_crown_right(f, art, texture, crowns, dir);
    compose_crown_mirror(f, art, texture, crowns, dir);
    (void)pill_panel;  // the result pill idea (pill_amount) is not drawn: Sandy kept the +X
    return ok ? 0 : 1;
}
