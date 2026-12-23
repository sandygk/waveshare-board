#pragma once

#include <cstdint>
#include <cstdio>
#include <cstring>
#include "poker_rules.hpp"

// What the board shows for a game, as plain data: the key tabs, the chips, the nine cards, the pot and the two
// bubbles. The page's keyMap and screenHTML, without the drawing. The app turns it into LVGL objects; the host
// tests check it against the page's own output for each of the 21 states.
namespace poker {

/* ---------- layout, in board pixels (the page's CSS) ---------- */

constexpr int SCREEN = 480;
constexpr int TAB_X[3] = {80, 194, 308};
constexpr int TAB_W = 92;
constexpr int TAB_H = 38;
constexpr int TAB_FLASH_H = 42;  // a pressed tab grows 4 px down; its top stays on the screen's top edge
constexpr int TAB_RADIUS = 12;
constexpr uint32_t TAB_FLASH_MS = 140;
constexpr int CARD_W = 64;
constexpr int CARD_H = 90;
constexpr int CARD_RADIUS = 8;
constexpr int OPP_CARD_X[2] = {172, 244};
constexpr int OPP_CARD_Y = 66;
constexpr int ME_CARD_X[2] = {172, 244};
constexpr int ME_CARD_Y = 350;
constexpr int BOARD_X0 = 64;
constexpr int BOARD_DX = 72;
constexpr int BOARD_Y = 238;
constexpr int CHIPS_X = 40;
constexpr int CHIPS_H = 32;
// The counts line up with the cards (Sandy, 2026-12-03): the opponent's coin's top with its cards' top, your
// coin's bottom with your cards' bottom; the +N sits on the line between the count and the pot.
// Both counts line up with the bottom of their player's cards (Sandy, 2026-12-03; section 17): the opponent's
// pile grows upward from there into the room above it. The coin (a pile's bottom chip) is 1 px down in its 32 px
// row, so the opponent's coin top is at 124 as on the page.
constexpr int OPP_CHIPS_Y = OPP_CARD_Y + CARD_H - CHIPS_H - 1;
constexpr int ME_CHIPS_Y = ME_CARD_Y + CARD_H - CHIPS_H + 1;
constexpr int POT_Y = 181;
constexpr int COIN = 30;        // the chip by each count and in the pot (Sandy's casino chip; the page's coin was 26)
constexpr int CHIP_PAD = 4;     // its picture's margin for the soft shadow
constexpr int CHIP_PIC = COIN + 2 * CHIP_PAD;
constexpr int DOT = 9;          // a thinking dot (poker_layout.hpp)
constexpr int DOT_GAP = 5;      // between two of them
constexpr int ROW_GAP = 8;  // between the chip and its text, for the 30 px chip (chip_gap scales it for others)
constexpr int BUBBLE_X = 324;
constexpr int BUBBLE_MAX_W = 142;
constexpr int BUBBLE_PAD_X = 12;
constexpr int BUBBLE_PAD_Y = 6;
constexpr int BUBBLE_RADIUS = 14;
constexpr int OPP_BUBBLE_TOP = 92;
constexpr int ME_BUBBLE_MID = 395;  // your bubble is centered on this row
constexpr int TAIL_W = 10;          // the bubble's tail, pointing left at the cards
constexpr int TAIL_H = 16;
constexpr int RANK_TOP = 9;         // the rank's line box (34 px, line height 1) in a card
constexpr int SUIT_TOP = 48;        // the suit's top in a card
constexpr int SUIT_H = 30;

/* ---------- colors ---------- */

constexpr uint32_t FOLD_BG = 0xc0392b;
constexpr uint32_t CALL_BG = 0xf2f2f2;
constexpr uint32_t RAISE_BG = 0xe8b923;
constexpr uint32_t INK = 0x1b1b1b;
constexpr uint32_t RED_SUIT = 0xc62828;
constexpr uint32_t GOLD = 0xe8b923;
constexpr uint32_t BET_INK = 0x2a1d00;  // the dark text on the opponent's gold move bubble
constexpr uint32_t COMM_SLOT = 0x000000;  // at 50 % over the felt
constexpr uint8_t OFF_OPA = 97;           // .38
constexpr uint8_t DIM_OPA = 97;           // .38
constexpr uint8_t SUB_OPA = 199;          // .78
constexpr uint8_t COMM_OPA = 128;         // .5
constexpr int WIN_OUTLINE = 3;  // the winning cards' gold ring, inside the card's edge

/* ---------- the keys ---------- */

enum class TabStyle : uint8_t { FOLD, CALL, RAISE };

struct TabView {
    char text[16] = "";
    TabStyle style = TabStyle::CALL;
    bool off = false;    // shown faded: the key does nothing
    bool empty = false;  // not shown at all
};

constexpr const char *NEVER = "Never: powers the board off";

// The page's keyMap: the tabs on the screen, and for each key what a press and a hold do (the page's legend).
struct KeyMap {
    TabView tabs[3];
    char rows[3][2][48] = {};  // [key][0 press, 1 hold]
};

inline void row(KeyMap &k, int key, const char *press, const char *hold)
{
    snprintf(k.rows[key][0], sizeof(k.rows[key][0]), "%s", press);
    snprintf(k.rows[key][1], sizeof(k.rows[key][1]), "%s", hold);
}

inline KeyMap key_map(const Game &g)
{
    KeyMap k;
    const Player &me = g.p[0];
    if (g.phase == Phase::OVER) {
        k.tabs[0].empty = true;
        k.tabs[2].empty = true;
        snprintf(k.tabs[1].text, sizeof(k.tabs[1].text), "Deal");
        k.tabs[1].style = TabStyle::CALL;
        row(k, 0, "Nothing", "Nothing");
        row(k, 1, g.match_over ? "New match" : "Deal the next hand", NEVER);
        row(k, 2, "Nothing", "Nothing");
        return k;
    }
    if (g.phase != Phase::HERO) {
        const char *t[3] = {"Fold", "Wait", "Raise"};
        const TabStyle st[3] = {TabStyle::FOLD, TabStyle::CALL, TabStyle::RAISE};
        for (int i = 0; i < 3; i++) {
            snprintf(k.tabs[i].text, sizeof(k.tabs[i].text), "%s", t[i]);
            k.tabs[i].style = st[i];
            k.tabs[i].off = true;
        }
        row(k, 0, "Nothing while the opponent acts", "Nothing");
        row(k, 1, "Nothing while the opponent acts", NEVER);
        row(k, 2, "Nothing while the opponent acts", "Nothing");
        return k;
    }
    char buf[24];  // a raise label: "Raise to 1000" at most
    if (g.picker) {
        const RaiseOption &o = g.opts.o[g.pick];
        bool top = (g.pick == g.opts.n - 1);
        snprintf(k.tabs[0].text, sizeof(k.tabs[0].text), "%s", (g.pick == 0) ? "Back" : "Less");
        k.tabs[0].style = TabStyle::CALL;
        g.raise_tab(0, o, k.tabs[1].text, sizeof(k.tabs[1].text));
        k.tabs[1].style = TabStyle::RAISE;
        snprintf(k.tabs[2].text, sizeof(k.tabs[2].text), "More");
        k.tabs[2].style = TabStyle::CALL;
        k.tabs[2].off = top;
        row(k, 0, (g.pick == 0) ? "Back out of the raise" : "Smaller size", "Back out of the raise");
        g.raise_label(0, o, buf, sizeof(buf));
        row(k, 1, buf, NEVER);
        char jump[48];
        g.raise_label(0, g.opts.o[g.opts.n - 1], buf, sizeof(buf));
        snprintf(jump, sizeof(jump), "Jump to %s", buf);
        row(k, 2, top ? "Nothing, this is the largest" : "Bigger size", jump);
        return k;
    }
    int tc = g.to_call(0);
    snprintf(k.tabs[0].text, sizeof(k.tabs[0].text), "%s", g.fold_arm ? "Fold?" : "Fold");
    k.tabs[0].style = TabStyle::FOLD;
    if (tc > 0) {
        if (tc >= me.chips) {
            snprintf(k.tabs[1].text, sizeof(k.tabs[1].text), "All in");
        } else {
            snprintf(k.tabs[1].text, sizeof(k.tabs[1].text), "Call %d", tc);
        }
    } else {
        snprintf(k.tabs[1].text, sizeof(k.tabs[1].text), "Check");
    }
    k.tabs[1].style = TabStyle::CALL;
    RaiseOptions opts = g.raise_options(0);
    const char *word = (g.current_bet == 0) ? "Bet" : "Raise";
    snprintf(k.tabs[2].text, sizeof(k.tabs[2].text), "%s", word);
    k.tabs[2].style = TabStyle::RAISE;
    k.tabs[2].off = (opts.n == 0);
    // Folding asks first only when checking is free (Game::press).
    row(k, 0, g.fold_arm ? "Fold (this press confirms)" : (tc > 0) ? "Fold" : "Fold, asks first since checking is free",
        "Nothing");
    char mid[48];
    if (tc > 0) {
        if (tc >= me.chips) {
            snprintf(mid, sizeof(mid), "Call all in for %d", tc);
        } else {
            snprintf(mid, sizeof(mid), "Call %d", tc);
        }
    } else {
        snprintf(mid, sizeof(mid), "Check");
    }
    row(k, 1, mid, NEVER);
    if (opts.n > 0) {
        char press[48];
        char lower[8];
        snprintf(lower, sizeof(lower), "%s", (g.current_bet == 0) ? "bet" : "raise");
        snprintf(press, sizeof(press), "Open the %s sizes at %d", lower, opts.o[0].to);
        g.raise_label(0, opts.o[opts.n - 1], buf, sizeof(buf));
        char hold[48];
        snprintf(hold, sizeof(hold), "Open the sizes at %s", buf);
        row(k, 2, press, hold);
    } else {
        row(k, 2, "Nothing, no raise possible", "Nothing");
    }
    return k;
}

/* ---------- the screen ---------- */

enum class CardKind : uint8_t { FACE, BACK, SLOT, COMM };

struct CardView {
    CardKind kind = CardKind::COMM;
    Card c;
    bool win = false;  // outlined in gold: one of the winning five
    bool dim = false;  // faded: the page fades cards; the board never does (Sandy, 2026-12-03), so always false
};

// WHITE: the opponent's Check, Call and "…", and a hand name. GOLD: your raise being picked. RED: your "Fold?",
// and the opponent's Fold. BET: the opponent's Bet, Raise or All in (gold with brown text). The page draws every
// opponent move white; Sandy chose the tab colors for them (2026-12-03).
enum class BubbleStyle : uint8_t { WHITE, GOLD, RED, BET };

struct BubbleView {
    bool shown = false;
    char text[32] = "";
    char sub[16] = "";
    BubbleStyle style = BubbleStyle::WHITE;
    bool wrap = false;   // a hand name: may take two lines
    bool won = false;    // its hand won (the page outlines it; the board does not, Sandy 2026-12-03)
};

struct PotView {
    char word[24] = "";  // "All in", "You win", "Split pot", "You won the match"
    bool coin = true;
    int amount = 0;      // shown when coin is true
    Result result = Result::NONE;  // the hand is over: the board shows it in the result banner
};

struct View {
    TabView tabs[3];
    int chips[2] = {};   // 0 you (bottom left), 1 the opponent (top left)
    int dealer = 0;      // who deals (0 you, 1 the opponent)
    CardView opp[2];
    CardView board[5];
    CardView me[2];
    PotView pot;
    BubbleView opp_bubble;
    BubbleView me_bubble;
};

// The opponent's move in its bubble, in the tabs' colors (Sandy, 2026-12-03): Fold red, Bet, Raise and All in
// gold, Check and Call white.
inline BubbleView move_bubble(const char *move)
{
    BubbleView b;
    b.shown = true;
    snprintf(b.text, sizeof(b.text), "%s", move);
    if (!strcmp(move, "Fold")) {
        b.style = BubbleStyle::RED;
    } else if (!strncmp(move, "Bet", 3) || !strncmp(move, "Raise", 5) || !strcmp(move, "All in")) {
        b.style = BubbleStyle::BET;
    }
    return b;
}

// The banner's words for a result: the page's, except the match's end in the present tense (Sandy, 2026-12-03).
inline const char *banner_text(Result r)
{
    switch (r) {
    case Result::MATCH_WON: return "You win the match";
    case Result::MATCH_LOST: return "You lose the match";
    default: return result_text(r);
    }
}

inline CardView face(const Game &g, Card c)
{
    CardView v;
    v.kind = CardKind::FACE;
    v.c = c;
    // The winning five get the gold outline; the page also fades the other cards, the board does not.
    if (g.win_cards != 0) {
        v.win = (g.win_cards >> ck(c)) & 1;
    }
    return v;
}

inline View make_view(const Game &g)
{
    View v;
    KeyMap k = key_map(g);
    for (int i = 0; i < 3; i++) {
        v.tabs[i] = k.tabs[i];
    }
    const Player &me = g.p[0];
    const Player &opp = g.p[1];
    v.chips[0] = me.chips;
    v.chips[1] = opp.chips;
    v.dealer = g.dealer;
    bool show_opp = g.reveal && !opp.folded;
    for (int i = 0; i < 2; i++) {
        if (show_opp) {
            v.opp[i] = face(g, opp.cards[i]);
        } else {
            v.opp[i].kind = CardKind::BACK;
        }
    }
    if ((g.phase == Phase::OVER) && (g.result != Result::NONE)) {
        snprintf(v.pot.word, sizeof(v.pot.word), "%s", result_text(g.result));
        v.pot.coin = (g.result_amt >= 0);
        v.pot.amount = g.result_amt;
        v.pot.result = g.result;
    } else {
        snprintf(v.pot.word, sizeof(v.pot.word), "%s", (g.phase == Phase::RUNOUT) ? "All in" : "");
        v.pot.coin = true;
        v.pot.amount = g.pot_shown();
    }
    for (int i = 0; i < 5; i++) {
        if (i < g.board_n) {
            v.board[i] = face(g, g.board[i]);
        } else {
            v.board[i].kind = CardKind::COMM;
        }
    }
    for (int i = 0; i < 2; i++) {
        if (!valid(me.cards[i])) {
            v.me[i].kind = CardKind::SLOT;
        } else if (me.folded) {
            v.me[i].kind = CardKind::FACE;
            v.me[i].c = me.cards[i];
        } else {
            v.me[i] = face(g, me.cards[i]);
        }
    }
    BubbleView &ob = v.opp_bubble;
    if (g.phase == Phase::BOT) {
        ob.shown = true;
        snprintf(ob.text, sizeof(ob.text), "\xE2\x80\xA6");  // …
    } else if ((g.phase == Phase::OVER) && g.showdown && show_opp) {
        ob.shown = true;
        short_name(g.hands[1], ob.text, sizeof(ob.text));
        ob.wrap = true;
        ob.won = (g.winners >> 1) & 1;
    } else if ((g.bot_move[0] != '\0') && (g.bot_move_street == g.street)) {
        // Its move on this street only. The page keeps an earlier street's move faded at 62 %; Sandy chose to
        // drop it when the next street starts (2026-12-03).
        ob = move_bubble(g.bot_move);
    }
    BubbleView &mb = v.me_bubble;
    if (g.picker) {
        const RaiseOption &o = g.opts.o[g.pick];
        mb.shown = true;
        g.raise_label(0, o, mb.text, sizeof(mb.text));
        // One line only: the page adds the size ("½ pot") under it; Sandy left that out (2026-12-03).
        mb.style = BubbleStyle::GOLD;
    } else if (g.fold_arm) {
        mb.shown = true;
        snprintf(mb.text, sizeof(mb.text), "Fold?");
        snprintf(mb.sub, sizeof(mb.sub), "Press again");
        mb.style = BubbleStyle::RED;
    } else if ((g.phase == Phase::OVER) && me.folded) {
        // You folded: a red "Fold" by your cards, as the opponent's says its fold (Sandy, 2026-12-03).
        mb = move_bubble("Fold");
    } else if (g.note[0] != '\0') {
        mb.shown = true;
        snprintf(mb.text, sizeof(mb.text), "%s", g.note);
    } else if ((g.phase == Phase::OVER) && g.showdown && !me.folded) {
        mb.shown = true;
        short_name(g.hands[0], mb.text, sizeof(mb.text));
        mb.wrap = true;
        mb.won = g.winners & 1;
    }
    return v;
}

} // namespace poker
