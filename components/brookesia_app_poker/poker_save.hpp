#pragma once

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "poker_rules.hpp"

// The match as one short line of text for NVS (a settings_store string, under 128 bytes), so closing and
// opening Poker, or a power off, keeps the chips and the hand in progress: the cards dealt and the ones still
// to come, the bets, whose turn it is and what the opponent said. Not kept: an open raise picker, a pending
// "Fold?" and the "No raise" note (a reopened hand shows its plain turn), and the random state (a new one is
// drawn). An opponent who was thinking, or an all in run out, starts again from its wait.
namespace poker {

constexpr int SAVE_MAX = 128;
constexpr const char *SAVE_VERSION = "P1";

inline char card_char(Card c)
{
    return (char)('A' + c.s * 13 + (c.r - 2));
}

inline Card char_card(char ch)
{
    Card c;
    int v = ch - 'A';
    if ((v < 0) || (v >= 52)) {
        return c;
    }
    c.s = (uint8_t)(v / 13);
    c.r = (uint8_t)(v % 13 + 2);
    return c;
}

inline int board_for_street(int street)
{
    static const int N[4] = {0, 3, 4, 5};
    return ((street >= 0) && (street <= 3)) ? N[street] : -1;
}

// False when there is nothing worth keeping (no match started).
inline bool save_game(const Game &g, char *out, size_t len)
{
    if (g.phase == Phase::IDLE) {
        return false;
    }
    char cards[10] = {};
    int n = 0;
    cards[n++] = card_char(g.p[0].cards[0]);
    cards[n++] = card_char(g.p[0].cards[1]);
    cards[n++] = card_char(g.p[1].cards[0]);
    cards[n++] = card_char(g.p[1].cards[1]);
    for (int k = 0; k < g.board_n; k++) {
        cards[n++] = card_char(g.board[k]);
    }
    for (int k = 0; k < 5 - g.board_n; k++) {
        cards[n++] = card_char(g.deck[g.deck_n - 1 - k]);
    }
    char move[16];
    snprintf(move, sizeof(move), "%s", (g.bot_move[0] != '\0') ? g.bot_move : "-");
    for (char *c = move; *c; c++) {
        if (*c == ' ') {
            *c = '_';
        }
    }
    int w = snprintf(out, len, "%s %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %s %s",
                     SAVE_VERSION, g.hand, g.dealer, (int)g.phase, g.street, g.to_act, g.pot, g.last_raise,
                     g.street_raises, g.current_bet, g.p[0].chips, g.p[0].bet, (int)g.p[0].folded, (int)g.p[0].acted,
                     g.p[1].chips, g.p[1].bet, (int)g.p[1].folded, (int)g.p[1].acted, (int)g.reveal,
                     (int)g.match_over, (int)g.winners, (int)g.result, g.result_amt, (int)g.showdown,
                     g.bot_move_street, move, cards);
    return (w > 0) && ((size_t)w < len);
}

// Restores a saved match into g (its rng is kept). False, with g unchanged, when the text is not a match this
// version wrote or does not add up (cards repeated, chips that are not 1000 in all).
inline bool load_game(const char *text, Game *out)
{
    if ((text == nullptr) || (strncmp(text, SAVE_VERSION, 2) != 0) || (text[2] != ' ')) {
        return false;
    }
    int v[24];
    const char *p = text + 3;
    for (int i = 0; i < 24; i++) {
        char *end = nullptr;
        long x = strtol(p, &end, 10);
        if ((end == p) || (*end != ' ')) {
            return false;
        }
        v[i] = (int)x;
        p = end + 1;
    }
    char move[16] = "";
    const char *sp = strchr(p, ' ');
    if ((sp == nullptr) || (sp - p) >= (int)sizeof(move) || (sp == p)) {
        return false;
    }
    memcpy(move, p, (size_t)(sp - p));
    const char *cards = sp + 1;
    if (strlen(cards) != 9) {
        return false;
    }
    Game g = *out;
    g.hand = v[0];
    g.dealer = v[1];
    int phase = v[2];
    g.street = v[3];
    g.to_act = v[4];
    g.pot = v[5];
    g.last_raise = v[6];
    g.street_raises = v[7];
    g.current_bet = v[8];
    for (int i = 0; i < 2; i++) {
        g.p[i].chips = v[9 + 4 * i];
        g.p[i].bet = v[10 + 4 * i];
        g.p[i].folded = v[11 + 4 * i] != 0;
        g.p[i].acted = v[12 + 4 * i] != 0;
    }
    g.reveal = v[17] != 0;
    g.match_over = v[18] != 0;
    g.winners = (uint8_t)v[19];
    int result = v[20];
    g.result_amt = v[21];
    g.showdown = v[22] != 0;
    g.bot_move_street = v[23];
    if ((phase < (int)Phase::HERO) || (phase > (int)Phase::OVER) || (result < 0) || (result > (int)Result::MATCH_LOST) ||
            (g.dealer < 0) || (g.dealer > 1) || (g.to_act < 0) || (g.to_act > 1) || (g.street < 0) || (g.street > 3) ||
            (g.hand < 1) || (g.winners > 3)) {
        return false;
    }
    g.phase = (Phase)phase;
    g.result = (Result)result;
    for (const Player &pl : g.p) {
        if ((pl.chips < 0) || (pl.bet < 0)) {
            return false;
        }
    }
    if ((g.pot < 0) || (g.chips_on_table() != TOTAL)) {
        return false;
    }
    Card c[9];
    uint64_t seen = 0;
    for (int i = 0; i < 9; i++) {
        c[i] = char_card(cards[i]);
        if (!valid(c[i]) || (seen & (1ull << ck(c[i])))) {
            return false;
        }
        seen |= 1ull << ck(c[i]);
    }
    g.p[0].cards[0] = c[0];
    g.p[0].cards[1] = c[1];
    g.p[1].cards[0] = c[2];
    g.p[1].cards[1] = c[3];
    g.board_n = board_for_street(g.street);
    for (int k = 0; k < g.board_n; k++) {
        g.board[k] = c[4 + k];
    }
    // The deck: every other card, then the ones still to come, so they are dealt in the saved order.
    g.deck_n = 0;
    for (int i = 0; i < 52; i++) {
        Card d = full_deck(i);
        if (!(seen & (1ull << ck(d)))) {
            g.deck[g.deck_n++] = d;
        }
    }
    for (int k = 4; k >= g.board_n; k--) {
        g.deck[g.deck_n++] = c[4 + k];
    }
    snprintf(g.bot_move, sizeof(g.bot_move), "%s", (strcmp(move, "-") == 0) ? "" : move);
    for (char *m = g.bot_move; *m; m++) {
        if (*m == '_') {
            *m = ' ';
        }
    }
    g.picker = false;
    g.pick = 0;
    g.fold_arm = false;
    g.note[0] = '\0';
    g.win_cards = 0;
    if (g.showdown) {
        for (int i = 0; i < 2; i++) {
            Card seven[7] = {g.p[i].cards[0], g.p[i].cards[1]};
            for (int k = 0; k < g.board_n; k++) {
                seven[2 + k] = g.board[k];
            }
            g.hands[i] = evaluate_best(seven, 2 + g.board_n);
            if ((g.winners >> i) & 1) {
                for (const Card &w : g.hands[i].cards) {
                    g.win_cards |= 1ull << ck(w);
                }
            }
        }
    }
    g.wait = Wait::NONE;
    if (g.phase == Phase::BOT) {
        g.set_wait(Wait::BOT, (uint32_t)(650 + g.rng.next() * 500));
    } else if (g.phase == Phase::RUNOUT) {
        g.set_wait(Wait::RUNOUT, RUNOUT_FIRST_MS);
    }
    *out = g;
    return true;
}

} // namespace poker
