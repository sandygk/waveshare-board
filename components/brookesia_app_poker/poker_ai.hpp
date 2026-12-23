#pragma once

#include <cstdint>
#include "poker_rules.hpp"

// The opponent the board plays: its chance to win against the hands you would plausibly hold (a weighted range,
// from how much you put in and how hard you bet), position, the price of a call against that chance, bets sized
// to the pot, and bluffs at a set rate so that it is not predictable. The page's opponent (bot_decide in
// poker_rules.hpp) stays as the reference the page traces check. Integers and floats only (no doubles) in the
// inner loop, so it stays fast on the ESP32-S3. test/host/poker_sim.cpp measures both against simple bots.
namespace poker {
namespace ai {

constexpr int SAMPLES = 700;            // finishes dealt against the range
constexpr int MAX_TRIES = 6 * SAMPLES;  // hands drawn for the range before it settles for fewer finishes

/* ---------- random numbers without doubles ---------- */

inline int below(Rng &r, int n)
{
    return (int)(((uint64_t)r.bits() * (uint32_t)n) >> 32);
}

inline float unit(Rng &r)
{
    return (float)(r.bits() >> 8) * (1.0f / 16777216.0f);
}

/* ---------- a fast best of 5 to 7 cards, the same score as evaluate_best ---------- */

inline int straight_high(uint32_t m)
{
    m |= (m >> 13) & 2u;  // the Ace also plays low
    for (int h = 14; h >= 5; h--) {
        if (((m >> (h - 4)) & 0x1Fu) == 0x1Fu) {
            return h;
        }
    }
    return 0;
}

inline uint32_t pack(int cat, int a, int b = 0, int c = 0, int d = 0, int e = 0)
{
    return (((((uint32_t)cat * 16 + a) * 16 + b) * 16 + c) * 16 + d) * 16 + e;
}

inline int popcount16(uint32_t m)
{
    int n = 0;
    for (; m; m &= m - 1) {
        n++;
    }
    return n;
}

// The highest k ranks of mask, skipping the ranks in skip, into out.
inline void top_ranks(uint32_t mask, uint32_t skip, int k, int *out)
{
    int n = 0;
    for (int r = 14; (r >= 2) && (n < k); r--) {
        if ((mask & (1u << r)) && !(skip & (1u << r))) {
            out[n++] = r;
        }
    }
    for (; n < k; n++) {
        out[n] = 0;
    }
}

inline uint32_t score(const Card *c, int n)
{
    uint32_t sm[4] = {0, 0, 0, 0};
    uint8_t cnt[15] = {};
    uint32_t all = 0;
    for (int i = 0; i < n; i++) {
        sm[c[i].s & 3] |= 1u << c[i].r;
        cnt[c[i].r]++;
        all |= 1u << c[i].r;
    }
    int fs = -1;
    for (int s = 0; s < 4; s++) {
        if (popcount16(sm[s]) >= 5) {
            fs = s;
        }
    }
    if (fs >= 0) {
        int sf = straight_high(sm[fs]);
        if (sf) {
            return pack(STRAIGHT_FLUSH, sf);
        }
    }
    int quad = 0;
    int trips[2] = {0, 0};
    int nt = 0;
    int pairs[3] = {0, 0, 0};
    int np = 0;
    for (int r = 14; r >= 2; r--) {
        if (cnt[r] == 4) {
            quad = r;
        } else if (cnt[r] == 3) {
            if (nt < 2) {
                trips[nt++] = r;
            }
        } else if (cnt[r] == 2) {
            if (np < 3) {
                pairs[np++] = r;
            }
        }
    }
    int k[5];
    if (quad) {
        top_ranks(all, 1u << quad, 1, k);
        return pack(FOUR, quad, k[0]);
    }
    if (nt && ((nt > 1) || np)) {
        int p = (nt > 1) ? trips[1] : 0;
        if (np && (pairs[0] > p)) {
            p = pairs[0];
        }
        return pack(FULL_HOUSE, trips[0], p);
    }
    if (fs >= 0) {
        top_ranks(sm[fs], 0, 5, k);
        return pack(FLUSH, k[0], k[1], k[2], k[3], k[4]);
    }
    int st = straight_high(all);
    if (st) {
        return pack(STRAIGHT, st);
    }
    if (nt) {
        top_ranks(all, 1u << trips[0], 2, k);
        return pack(THREE, trips[0], k[0], k[1]);
    }
    if (np >= 2) {
        top_ranks(all, (1u << pairs[0]) | (1u << pairs[1]), 1, k);
        return pack(TWO_PAIR, pairs[0], pairs[1], k[0]);
    }
    if (np == 1) {
        top_ranks(all, 1u << pairs[0], 3, k);
        return pack(PAIR, pairs[0], k[0], k[1], k[2]);
    }
    top_ranks(all, 0, 5, k);
    return pack(HIGH_CARD, k[0], k[1], k[2], k[3], k[4]);
}

/* ---------- the starting hands ---------- */

// For each of the 169 starting hands, the share of all 1326 two card hands that are at least as strong (by the
// chance to win against one random hand, counted at the middle of its own combinations), in half percents:
// 0 is the best, 200 the worst. Row and column are the ranks 2..14 (index 0..12); the higher rank first is
// suited, the lower rank first offsuit, the diagonal pairs. Made by `test/host/poker_sim table`.
#include "poker_ai_preflop.inc"

// The share of hands at least as strong as hole (0 the best, 1 the worst).
inline float top_share(Card a, Card b)
{
    int hi = (a.r > b.r) ? a.r : b.r;
    int lo = (a.r > b.r) ? b.r : a.r;
    uint8_t v = (a.s == b.s) ? PREFLOP_TOP[hi - 2][lo - 2] : PREFLOP_TOP[lo - 2][hi - 2];
    return v * 0.005f;
}

/* ---------- the opponent's range ---------- */

// What the betting says about your hand: how much of all hands you would play this way (1 any two cards,
// 0.2 only the best fifth), and how hard you bet on this street.
enum class Read : uint8_t { NONE, CHECKED, BET };

struct Range {
    float play = 1.0f;   // the share of starting hands at full weight
    Read read = Read::NONE;
    float force = 0;     // 0..1, how big the bet was against the pot
};

constexpr float RANGE_FLOOR = 0.06f;  // a hand outside the range still turns up now and then (bluffs, odd plays)

inline float start_weight(float top, float play)
{
    if (top <= play) {
        return 1.0f;
    }
    float w = 1.0f - (top - play) * 3.0f;
    return (w < RANGE_FLOOR) ? RANGE_FLOOR : w;
}

// The hand's kind on this board: 0 nothing, 1 a draw, 2 a small pair, 3 top pair or better pair, 4 two pair or more.
inline int made_kind(Card h0, Card h1, const Card *board, int board_n)
{
    Card c[7] = {h0, h1};
    uint32_t board_ranks = 0;
    int top_board = 0;
    for (int k = 0; k < board_n; k++) {
        c[2 + k] = board[k];
        board_ranks |= 1u << board[k].r;
        if (board[k].r > top_board) {
            top_board = board[k].r;
        }
    }
    uint32_t s = score(c, 2 + board_n);
    int cat = (int)(s >> 20);
    uint32_t board_s = score(board, board_n);
    int board_cat = (int)(board_s >> 20);
    if ((cat >= TWO_PAIR) && (cat > board_cat)) {
        return 4;
    }
    if ((cat == PAIR) && (board_cat == HIGH_CARD)) {
        int pr = (int)((s >> 16) & 15);
        return (pr >= top_board) ? 3 : 2;
    }
    // draws: four to a flush with a hole card, or four in a row with a hole card
    if (board_n < 5) {
        uint32_t sm[4] = {0, 0, 0, 0};
        for (int k = 0; k < 2 + board_n; k++) {
            sm[c[k].s & 3] |= 1u << c[k].r;
        }
        for (int st = 0; st < 4; st++) {
            if ((popcount16(sm[st]) >= 4) && ((h0.s == st) || (h1.s == st))) {
                return 1;
            }
        }
        uint32_t all = board_ranks | (1u << h0.r) | (1u << h1.r);
        all |= (all >> 13) & 2u;
        for (int lo = 1; lo <= 11; lo++) {
            uint32_t win = (all >> lo) & 0xFu;
            if (win == 0xFu) {
                uint32_t mine = ((1u << h0.r) | (1u << h1.r)) >> lo;
                if (mine & 0xFu) {
                    return 1;
                }
            }
        }
    }
    return (cat > board_cat) ? 2 : 0;
}

// How likely you bet (or check) this way with each kind of hand, against a bet of full force.
inline float read_weight(const Range &r, int kind)
{
    static const float BET[5] = {0.30f, 0.75f, 0.70f, 1.0f, 1.0f};
    static const float CHECK[5] = {1.0f, 1.0f, 1.0f, 0.8f, 0.6f};
    if (r.read == Read::BET) {
        return 1.0f + r.force * (BET[kind] - 1.0f);
    }
    if (r.read == Read::CHECKED) {
        return CHECK[kind];
    }
    return 1.0f;
}

// The chance that hole beats a hand drawn from range r, finishing the board at random: hands are drawn and kept
// with their weight (rejection sampling), then each kept one gets a finish.
inline float equity(const Card hole[2], const Card *board, int board_n, const Range &r, int samples, Rng &rng,
                    int *kept_out = nullptr)
{
    uint64_t known = (1ull << ck(hole[0])) | (1ull << ck(hole[1]));
    for (int k = 0; k < board_n; k++) {
        known |= 1ull << ck(board[k]);
    }
    Card rest[52];
    int rest_n = 0;
    for (int i = 0; i < 52; i++) {
        Card c = full_deck(i);
        if (!(known & (1ull << ck(c)))) {
            rest[rest_n++] = c;
        }
    }
    int need = 2 + (5 - board_n);
    bool reads = (board_n >= 3) && (r.read != Read::NONE);
    float most = 1.0f;
    if (reads) {
        for (int kind = 0; kind < 5; kind++) {
            float w = read_weight(r, kind);
            most = (w > most) ? w : most;
        }
    }
    Card mine[7] = {hole[0], hole[1]};
    Card theirs[7];
    for (int b = 0; b < board_n; b++) {
        mine[2 + b] = board[b];
        theirs[2 + b] = board[b];
    }
    int won2 = 0;  // in halves
    int kept = 0;
    for (int t = 0; (t < MAX_TRIES) && (kept < samples); t++) {
        for (int j = 0; j < 2; j++) {
            int x = j + below(rng, rest_n - j);
            Card tmp = rest[j];
            rest[j] = rest[x];
            rest[x] = tmp;
        }
        float w = start_weight(top_share(rest[0], rest[1]), r.play);
        if (reads) {
            w *= read_weight(r, made_kind(rest[0], rest[1], board, board_n));
        }
        if (unit(rng) * most >= w) {
            continue;
        }
        for (int j = 2; j < need; j++) {
            int x = j + below(rng, rest_n - j);
            Card tmp = rest[j];
            rest[j] = rest[x];
            rest[x] = tmp;
        }
        theirs[0] = rest[0];
        theirs[1] = rest[1];
        for (int j = 2; j < need; j++) {
            mine[board_n + j] = rest[j];
            theirs[board_n + j] = rest[j];
        }
        uint32_t me = score(mine, 7);
        uint32_t op = score(theirs, 7);
        won2 += (me > op) ? 2 : (me == op) ? 1 : 0;
        kept++;
    }
    if (kept_out) {
        *kept_out = kept;
    }
    return kept ? (float)won2 / (2.0f * kept) : 0.5f;
}

/* ---------- the decision ---------- */

inline float clampf(float v, float lo, float hi)
{
    return (v < lo) ? lo : (v > hi) ? hi : v;
}

// How much your bets mean, from how often you bet or raise this match: 1 when it is a quarter of your moves or
// less (a bet means a good hand), 0 at 45 % or more (a bet means little).
inline float trust(const Game &g)
{
    const Tally &t = g.tally[0];
    float rate = ((float)t.raises + 2.0f) / ((float)t.acts + 8.0f);  // starts from 2 raises in 8 moves
    return clampf((0.45f - rate) / 0.2f, 0.0f, 1.0f);
}

// How rarely you fold to a bet this match: 0 when you fold 45 % of the time or more, 1 when you almost never fold
// (bluffs then lose, and thinner bets win).
inline float sticky(const Game &g)
{
    const Tally &t = g.tally[0];
    float rate = ((float)t.folds + 2.0f) / ((float)t.faced + 5.0f);  // starts from 2 folds in 5 bets faced
    return clampf((0.45f - rate) / 0.3f, 0.0f, 1.0f);
}

// The range the betting so far points to: before the flop from how much you put in, after it from the pot, and
// on each street from how hard you bet; all of it trusted as far as your raises have meant something so far.
inline Range read_range(const Game &g)
{
    const Player &you = g.p[0];
    const Player &me = g.p[1];
    float tr = trust(g);
    Range r;
    float in_bb = (g.street == 0) ? (float)you.bet / BB : (float)g.pot / 2.0f / BB;
    float tight = (in_bb <= 1.0f) ? 1.0f : clampf(2.0f / in_bb, (g.street == 0) ? 0.18f : 0.2f, 1.0f);
    r.play = 1.0f - tr * (1.0f - tight);
    if (g.street == 0) {
        return r;
    }
    int tc = g.to_call(1);
    if (tc > 0) {
        int before = g.pot + 2 * me.bet;  // the pot when you bet or raised
        float f = (float)(you.bet - me.bet) / (float)((before > 0) ? before : 1);
        r.read = Read::BET;
        r.force = tr * clampf(f / 1.2f, 0.25f, 1.0f);
    } else if (you.acted && (tr > 0.5f)) {
        r.read = Read::CHECKED;
    }
    return r;
}

// The raise size closest to `to` chips.
inline int nearest_to(const RaiseOptions &o, int to)
{
    int best = o.o[0].to;
    for (int k = 0; k < o.n; k++) {
        int d = o.o[k].to - to;
        int bd = best - to;
        if ((d < 0 ? -d : d) < (bd < 0 ? -bd : bd)) {
            best = o.o[k].to;
        }
    }
    return best;
}

// The opponent's move on g (a copy of the game; its rng moves on). Never a third raise in a street.
inline Decision decide(Game &g, int samples = SAMPLES)
{
    Decision d;
    Rng &rng = g.rng;
    const Player &me = g.p[1];
    const Player &you = g.p[0];
    int tc = g.to_call(1);
    int pot_now = g.pot + me.bet + you.bet;
    int stack = me.chips + me.bet;
    int their = you.chips + you.bet;
    int eff = (stack < their) ? stack : their;  // what can still be won or lost this hand, with the bets in
    float eff_bb = (float)eff / BB;
    int behind = me.chips - tc;
    if (you.chips < behind) {
        behind = you.chips;
    }
    RaiseOptions opts = g.raise_options(1);
    bool can_raise = (opts.n > 0) && (g.street_raises < 2);
    int all_in = can_raise ? opts.o[opts.n - 1].to : 0;
    // A raise that puts in most of the stack goes all in instead.
    auto sized = [&](int to) {
        int put = to - me.bet;
        if ((put * 100 >= me.chips * 45) || (all_in - to < BB * 2)) {
            return all_in;
        }
        return to;
    };
    auto pot_raise = [&](float frac) {
        return sized(nearest_to(opts, g.current_bet + (int)(frac * (pot_now + tc))));
    };
    auto raise_to = [&](int to) {
        d.type = Act::RAISE;
        d.to = to;
        return d;
    };
    auto passive = [&](bool call_ok) {
        if (tc == 0) {
            d.type = Act::CHECK;
        } else {
            d.type = call_ok ? Act::CALL : Act::FOLD;
        }
        return d;
    };
    float jitter = (unit(rng) - 0.5f) * 0.04f;
    float mix = unit(rng);  // one draw for the mixed choices, so the same spot plays the same mix
    bool in_position = (g.street == 0) ? (g.dealer == 0) : (g.dealer == 1);
    float tr = trust(g);
    float st = sticky(g);

    if (g.street == 0) {
        float top = top_share(me.cards[0], me.cards[1]) + jitter;
        d.equity = 1.0f - top;
        bool unopened = can_raise && (you.bet == BB) && (me.bet == SB) && (tc == SB);
        if (unopened) {
            // First in from the small blind.
            if (eff_bb <= 10.5f) {
                float shove = clampf(1.35f - 0.075f * eff_bb, 0.3f, 1.0f);
                if (top <= shove) {
                    return raise_to(all_in);
                }
                return passive(false);
            }
            if ((top <= 0.04f) && (mix < 0.15f)) {
                d.type = Act::CALL;  // a trap now and then, so a limp is not always weak
                return d;
            }
            if (top <= 0.80f) {
                return raise_to(sized(nearest_to(opts, BB * 5 / 2)));
            }
            if (mix < 0.6f) {
                d.type = Act::CALL;
                return d;
            }
            return passive(false);
        }
        if (tc == 0) {
            // The big blind after a limp.
            if (can_raise && ((top <= 0.35f) || ((top > 0.55f) && (top < 0.85f) && (mix < 0.12f)))) {
                return raise_to(sized(nearest_to(opts, BB * 4)));
            }
            d.type = Act::CHECK;
            return d;
        }
        // Facing a raise.
        Range r = read_range(g);
        float e = equity(me.cards, g.board, 0, r, samples, rng) + jitter;
        d.equity = e;
        float odds = (float)tc / (float)(pot_now + tc);
        float real = (behind <= 0) ? 1.0f : in_position ? 0.95f : 0.88f;
        if (can_raise && ((e >= 0.60f) || ((e >= 0.55f) && (mix < 0.3f)))) {
            if ((eff_bb <= 22.0f) || (g.current_bet * 3 * 100 >= stack * 40)) {
                return raise_to(all_in);
            }
            return raise_to(sized(nearest_to(opts, g.current_bet * (in_position ? 3 : 7) / 2)));
        }
        if (e * real >= odds) {
            return passive(true);
        }
        if (can_raise && (top <= 0.5f) && (mix < 0.04f) && (eff_bb > 22.0f)) {
            int to = nearest_to(opts, g.current_bet * 3);
            if (to < all_in) {
                return raise_to(to);
            }
        }
        return passive(tc <= SB && e > 0.3f);
    }

    Range r = read_range(g);
    float e = equity(me.cards, g.board, g.board_n, r, samples, rng) + jitter;
    d.equity = e;
    bool river = (g.street == 3);
    float spr = (float)behind / (float)(pot_now + tc);
    float real = (river || behind <= 0) ? 1.0f : in_position ? 1.0f : 0.92f;

    if (tc == 0) {
        if (!can_raise) {
            return passive(false);
        }
        if (e >= 0.68f - 0.1f * st) {
            if ((g.street == 1) && (e > 0.85f) && (mix < 0.15f)) {
                return passive(false);  // slow play now and then
            }
            if (spr <= 0.8f) {
                return raise_to(all_in);
            }
            return raise_to(pot_raise((e > 0.85f) ? 1.0f : 0.75f));
        }
        if (e >= 0.5f) {
            if (mix < (in_position ? 0.45f : 0.2f)) {
                return raise_to(pot_raise(0.5f));
            }
            return passive(false);
        }
        if (!river && (e >= 0.3f)) {
            if (mix < (in_position ? 0.3f : 0.2f) * (1.0f - 0.6f * st)) {
                return raise_to(pot_raise(0.6f));  // a semi bluff with a draw
            }
            return passive(false);
        }
        float bluff = river ? 0.18f : (g.street == 1) ? 0.22f : 0.15f;
        if (!in_position) {
            bluff *= 0.5f;
        }
        bluff *= 1.0f - 0.8f * st;
        if (mix < bluff) {
            return raise_to(pot_raise(river ? 0.75f : 0.6f));
        }
        return passive(false);
    }

    float odds = (float)tc / (float)(pot_now + tc);
    if (can_raise && (e >= (river ? 0.8f : 0.78f) - 0.13f * (1.0f - tr))) {
        if ((g.street == 1) && (e > 0.9f) && (spr > 2.0f) && (mix < 0.15f)) {
            return passive(true);  // slow play now and then
        }
        if (spr <= 1.5f) {
            return raise_to(all_in);
        }
        return raise_to(pot_raise(0.8f));
    }
    float f = (float)tc / (float)((pot_now - tc > 0) ? (pot_now - tc) : 1);
    if (can_raise && !river && (e >= 0.3f) && (e < 0.5f) && (f <= 0.75f) && (mix < 0.08f) && (spr > 1.5f)) {
        return raise_to(pot_raise(0.8f));  // a semi bluff raise
    }
    float margin = river ? 0.0f : 0.02f;
    return passive(e * real >= odds + margin);
}

} // namespace ai

// The board's opponent.
inline Decision ai_decide(Game &g)
{
    return ai::decide(g);
}

} // namespace poker
