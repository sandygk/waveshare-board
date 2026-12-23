#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>
#include "poker_layout.hpp"
#include "poker_pile.hpp"
#include "poker_rules.hpp"
#include "poker_view.hpp"

// The table's motion (Sandy's poker-animations page, 2026-12-03), as plain data and arithmetic: the timings, the
// easing curves, how many chips fly (one per pile chip, poker_pile.hpp) and how much each one carries, the chip path, and the plan of
// one change of the game as a list of timed steps (deal, flip, chips, bubbles, the banner). No LVGL here: the app
// plays a plan on its objects, the host tests check the plans (the counts end exact, the order of things).
namespace poker {

/* ---------- timings (ms) and sizes, the page's ---------- */

constexpr uint32_t DEAL_MS = 320;         // a card from the deal point to its place
constexpr uint32_t DEAL_GAP_MS = 120;     // between two cards
constexpr uint32_t FLIP_MS = 260;         // a card turning over
constexpr float FLIP_LIFT = 1.08f;        // it grows 8 % in the middle of the turn
// The new hand's sweep (Sandy, 2026-12-03): each card goes back to the deal point face down from its first
// frame, as a plain picture (no turn, no scaling), in COLLECT_MS with an ease in, COLLECT_GAP_MS after the one
// before it.
constexpr uint32_t COLLECT_GAP_MS = 25;
constexpr uint32_t COLLECT_MS = 240;
constexpr int ORIGIN_X = 208;             // the deal point, off the screen at the top center
constexpr int ORIGIN_Y = -110;
constexpr uint32_t BET_FLY_MS = 440;      // a chip from a stack to the pot
constexpr uint32_t BET_GAP_MS = 90;
constexpr uint32_t POT_FLY_MS = 480;      // a chip from the pot to a stack
constexpr uint32_t POT_GAP_MS = 110;
constexpr float BUMP = 1.15f;             // a count's bump
constexpr uint32_t BUMP_MS = 140;
constexpr uint32_t COUNT_FADE_MS = 150;   // a count at 0 fades out, and back in above 0
constexpr uint32_t BUBBLE_POP_MS = 160;   // a bubble grows from 0.85
constexpr float BUBBLE_POP_FROM = 0.85f;
constexpr uint32_t BUBBLE_FADE_MS = 200;
constexpr uint32_t BOT_SAY_MS = 800;      // the opponent's move that ends a street shows this long first
constexpr uint32_t TABS_SLIDE_MS = 220;
constexpr int TABS_HIDE = 44;             // how far up the tabs go when hidden
constexpr uint32_t PAYOUT_WAIT_MS = 500;  // the hand is over: a moment before the pot moves
constexpr uint32_t PLUS_IN_MS = 250;
constexpr uint32_t PLUS_HOLD_MS = 180 + 1400;  // from the last chip to the +N's fade
constexpr uint32_t PLUS_FADE_MS = 500;
constexpr uint32_t BANNER_IN_MS = 180;
constexpr float BANNER_FROM = 0.9f;
constexpr uint32_t BANNER_OUT_MS = 150;
constexpr uint32_t LOSS_BANNER_MS = 300;  // the match loss: the spotlight and the banner, after the last chip
// The match's end pays its pot like a hand's, after a shorter pause (Sandy, 2026-12-03).
constexpr uint32_t MATCH_PAYOUT_WAIT_MS = 300;
constexpr uint32_t SPOT_IN_MS = 800;      // the match loss's lights going down
constexpr uint32_t SPOT_OUT_MS = 300;
constexpr float SPOT_DIM = 0.27f;         // Sandy's Dim
constexpr float SPOT_RX = 204;            // Sandy's Light size; the page's ellipse is 0.73 as tall
constexpr float SPOT_RY = 149;
constexpr float SPOT_CX = SCREEN / 2.0f;  // over the opponent's cards
constexpr float SPOT_CY = OPP_CARD_Y + CARD_H / 2.0f;

/* ---------- easing ---------- */

inline float clamp01(float p)
{
    return (p < 0) ? 0 : (p > 1) ? 1 : p;
}

// The page's ease: in and out, quadratic.
inline float ease(float p)
{
    p = clamp01(p);
    return (p < 0.5f) ? 2 * p * p : 1 - (-2 * p + 2) * (-2 * p + 2) / 2;
}

inline float ease_out(float p)
{
    p = clamp01(p);
    return 1 - (1 - p) * (1 - p);
}

inline float ease_in(float p)
{
    p = clamp01(p);
    return p * p;
}

inline float ease_out3(float p)
{
    p = clamp01(p);
    return 1 - (1 - p) * (1 - p) * (1 - p);
}

/* ---------- chips ---------- */

// What chip k (1..n) of n carries of amount: the page's Math.round(amount * k / n) - Math.round(amount * (k - 1) / n).
// The n shares add up to amount exactly, so a count reaches its total with the last chip.
inline int share_of(int amount, int n, int k)
{
    auto round_div = [](long num, long den) { return (num >= 0) ? (2 * num + den) / (2 * den) : -((-2 * num + den) / (2 * den)); };
    return (int)(round_div((long)amount * k, n) - round_div((long)amount * (k - 1), n));
}

// A chip's path, the page's toStack and toPot (section 9, Bets): from the pot to a stack the sideways motion
// leads and the vertical follows, so it bends up or down into the stack; from a stack to the pot it is the same
// curve run backwards, the vertical motion leads (up from your stack, down from the opponent's) and the sideways
// follows (Sandy, 2026-12-03). p is the flight's linear progress, 0 to 1.
inline void chip_path(float sx, float sy, float ex, float ey, float p, bool to_pot, float *x, float *y)
{
    *x = sx + (ex - sx) * (to_pot ? ease_in(p) : ease_out(p));
    *y = sy + (ey - sy) * (to_pot ? ease_out(p) : ease_in(p));
}

/* ---------- the plan of one change ---------- */

enum class Cause : uint8_t { PRESS, BOT, RUNOUT };

enum class StepKind : uint8_t {
    TABS_UP,  // the tabs slide up out of view
    CLEAR,    // a new hand, a rematch or a new match: the banner, the +N, the spotlight, the crown, the halo and both bubbles go
    BUBBLE,   // bubble who (0 the opponent, 1 you) shows bubble, or fades when it is not shown
    COLLECT,  // card i flies to the deal point, turning face down
    COUNT,    // count who (a Spot) is set to amount (a rematch's 500)
    CHIP,     // a chip flies from to to, carrying amount; the target bumps when bump is set
    BUMP,     // count who bumps
    DEAL,     // card i comes from the deal point to its place and turns up when card is a face
    FLIP,     // card i turns over to card
    CARDS,    // every card takes its final look (the winning cards' gold ring)
    PLUS,     // the +amount by player who's count
    BANNER,   // the result banner comes in
    CROWN,    // the match end's crown drops onto player who's pile (poker_pile.hpp), then its glint
    HALO,     // the match win's halo behind the banner fades in
    SPOT,     // the match loss's spotlight
    END,      // the plan is over: the screen shows the game as it is
};

struct Step {
    StepKind kind = StepKind::END;
    uint32_t at = 0;    // ms from the plan's start
    uint32_t dur = 0;   // CHIP: its flight
    int8_t i = 0;       // a card (0, 1 the opponent's, 2 to 6 the board, 7, 8 yours), or who (a Spot)
    int8_t to = 0;      // CHIP: the target (a Spot)
    int8_t slot = -1;   // CHIP: the pile chip it leaves from or lands on (a player's end), -1 none
    int8_t pile = -1;   // CHIP: that player's pile after it left or landed, -1 none
    bool bump = false;
    int amount = 0;
    CardView card;
    BubbleView bubble;
    char word[24] = "";  // CLEAR: the pot's word for the new hand
};

// The pot's word the app shows after step st. The app keeps the word of the last screen with no result, so a
// hand or match that ended on a run out would leave "All in" under the next hand's blinds; a new hand's CLEAR
// puts the new hand's word there first (Sandy saw "All in" while the blinds of a rematch went in, 2026-12-03).
inline void pot_word_after(const Step &st, char *word, size_t len)
{
    if (st.kind == StepKind::CLEAR) {
        snprintf(word, len, "%s", st.word);
    }
}

constexpr int MAX_STEPS = 80;

struct Plan {
    Step steps[MAX_STEPS];
    int n = 0;
    uint32_t end = 0;

    Step &add(StepKind k, uint32_t at)
    {
        static Step spare;
        if (n >= MAX_STEPS) {
            spare = Step();
            return spare;
        }
        Step &s = steps[n++];
        s = Step();
        s.kind = k;
        s.at = at;
        return s;
    }
};

// The card views in the page's order of the nine: the opponent's two, the board's five, yours two.
inline CardView card_of(const View &v, int i)
{
    if (i < 2) {
        return v.opp[i];
    }
    if (i < 7) {
        return v.board[i - 2];
    }
    return v.me[i - 7];
}

inline bool card_on_table(const CardView &c)
{
    return (c.kind == CardKind::FACE) || (c.kind == CardKind::BACK);
}

// What the pot's count shows: the chips in the middle during a hand, nothing once it is over (the banner).
inline int pot_count(const Game &g)
{
    return (g.phase == Phase::OVER) ? 0 : g.pot_shown();
}

// Whether a change needs a plan at all: a key that only moves within your turn (the sizes, "Fold?", the note)
// just redraws.
inline bool needs_plan(const Game &a, const Game &b, bool fresh = false)
{
    return fresh || !((a.phase == Phase::HERO) && (b.phase == Phase::HERO) && (a.hand == b.hand) && (b.flow_n == 0) &&
             (a.board_n == b.board_n));
}

// Chips for one flow, from t: returns when the last one lands.
// Chips from a stack to the pot (count[who] is that stack's count before it, and after it once planned): one
// chip for every pile chip the stack loses, at least one; each takes the pile's top chip, so the pile shrinks as
// it leaves (section 17).
inline uint32_t plan_to_pot(Plan &p, int who, int amount, int count[2], uint32_t t, uint32_t gap, uint32_t fly)
{
    int n0 = pile_chips(count[who]);
    count[who] -= amount;
    int n1 = pile_chips(count[who]);
    int k = (n0 - n1 > 1) ? n0 - n1 : 1;
    for (int j = 1; j <= k; j++) {
        Step &s = p.add(StepKind::CHIP, t + (uint32_t)(j - 1) * gap);
        s.i = (int8_t)who;
        s.to = (int8_t)Spot::POT;
        s.amount = share_of(amount, k, j);
        s.dur = fly;
        bool shrinks = n0 > n1;
        int before = shrinks ? n0 - (j - 1) : n0;
        s.slot = (int8_t)((before > 0) ? before - 1 : 0);
        s.pile = (int8_t)(shrinks ? n0 - j : n0);
    }
    return t + (uint32_t)(k - 1) * gap + fly;
}

// Chips from the pot to a stack: one chip for every pile chip the stack gains, at least one; each lands on the
// pile's top, so the pile grows as they land.
inline uint32_t plan_to_stack(Plan &p, int who, int amount, int count[2], uint32_t t, uint32_t gap, uint32_t fly,
                              bool bump)
{
    int n0 = pile_chips(count[who]);
    count[who] += amount;
    int n1 = pile_chips(count[who]);
    int k = (n1 - n0 > 1) ? n1 - n0 : 1;
    for (int i = 0; i < k; i++) {
        Step &s = p.add(StepKind::CHIP, t + (uint32_t)i * gap);
        s.i = (int8_t)Spot::POT;
        s.to = (int8_t)who;
        s.amount = share_of(amount, k, i + 1);
        s.dur = fly;
        s.bump = bump;
        bool grows = n0 + i < n1;
        s.slot = (int8_t)(grows ? n0 + i : ((n0 > 0) ? n0 - 1 : 0));
        s.pile = (int8_t)(grows ? n0 + i + 1 : n0);
    }
    return t + (uint32_t)(k - 1) * gap + fly;
}

inline uint32_t plan_flow(Plan &p, const Flow &f, uint32_t t, int count[2])
{
    uint32_t end = (f.from == Spot::POT) ? plan_to_stack(p, (int)f.to, f.amount, count, t, POT_GAP_MS, POT_FLY_MS, false)
                                         : plan_to_pot(p, (int)f.from, f.amount, count, t, BET_GAP_MS, BET_FLY_MS);
    if (f.all_in && (f.kind == FlowKind::BET)) {
        p.add(StepKind::BUMP, end).i = (int8_t)Spot::POT;
    }
    return end;
}

// The plan from game a to game b (b's flows say which chips moved). cause PRESS: a key made the change (the tab's
// press shows for a moment before the tabs go up). fresh: b is a new match started from the choice (500 each
// again, whatever hand a was on).
inline void plan_change(const Game &a, const Game &b, Cause cause, Plan &p, bool fresh = false)
{
    p.n = 0;
    View va = make_view(a);
    View vb = make_view(b);
    uint32_t t = 0;
    bool tabs_a = (a.phase == Phase::HERO) || (a.phase == Phase::OVER);
    if (tabs_a) {
        p.add(StepKind::TABS_UP, (cause == Cause::PRESS) ? TAB_FLASH_MS : 0);
    }
    bool new_hand = fresh || ((a.phase == Phase::OVER) && (b.phase != Phase::OVER)) || (a.hand != b.hand) ||
                    (a.match_over && !b.match_over);
    int count[2] = {va.chips[0], va.chips[1]};  // what each stack shows as the chips fly (its pile follows)
    bool opp_shown = va.opp_bubble.shown;
    int fi = 0;
    if (new_hand) {
        Step &clear = p.add(StepKind::CLEAR, 0);
        snprintf(clear.word, sizeof(clear.word), "%s", vb.pot.word);
        for (int who = 0; who < 2; who++) {
            p.add(StepKind::BUBBLE, 0).i = (int8_t)who;  // an empty bubble: it fades
        }
        opp_shown = false;
        static const int ORDER[9] = {7, 8, 6, 5, 4, 3, 2, 1, 0};
        int k = 0;
        for (int i : ORDER) {
            if (card_on_table(card_of(va, i))) {
                p.add(StepKind::COLLECT, (uint32_t)k * COLLECT_GAP_MS).i = (int8_t)i;
                k++;
            }
        }
        uint32_t end = k ? (uint32_t)(k - 1) * COLLECT_GAP_MS + COLLECT_MS : 0;
        t = end + 150;
        if (fresh || a.match_over || (b.hand < a.hand)) {
            // A rematch: 500 each again, before the blinds.
            int before[2] = {b.p[0].chips, b.p[1].chips};
            for (int k2 = 0; k2 < b.flow_n; k2++) {
                const Flow &f = b.flows[k2];
                if ((f.kind == FlowKind::BLIND) && (f.from != Spot::POT)) {
                    before[(int)f.from] += f.amount;
                }
            }
            for (int who = 0; who < 2; who++) {
                Step &s = p.add(StepKind::COUNT, t);
                s.i = (int8_t)who;
                s.amount = before[who];
                count[who] = before[who];
            }
            // a match left in a hand: its pot goes with the cards
            Step &pot = p.add(StepKind::COUNT, 0);
            pot.i = (int8_t)Spot::POT;
            pot.amount = 0;
            t += COUNT_FADE_MS + 100;
        }
        for (; (fi < b.flow_n) && (b.flows[fi].kind == FlowKind::BLIND); fi++) {
            t = plan_flow(p, b.flows[fi], t, count) + 150;
        }
        static const int HOLE[4] = {7, 0, 8, 1};
        for (int k3 = 0; k3 < 4; k3++) {
            int i = HOLE[k3];
            Step &s = p.add(StepKind::DEAL, t + (uint32_t)k3 * DEAL_GAP_MS);
            s.i = (int8_t)i;
            s.card = card_of(vb, i);
            s.card.win = false;
            if (i < 2) {
                s.card.kind = CardKind::BACK;  // the opponent's come face down; a reveal turns them later
            }
        }
        t += 3 * DEAL_GAP_MS + DEAL_MS + FLIP_MS + 100;
    }
    // The move that made the change: the opponent says it, your fold says itself, your other moves close your
    // bubble (the sizes, "Fold?").
    if (cause == Cause::BOT) {
        Step &s = p.add(StepKind::BUBBLE, 0);
        s.i = 0;
        s.bubble = move_bubble(b.bot_move);
        opp_shown = true;
    } else if ((cause == Cause::PRESS) && !new_hand) {
        Step &s = p.add(StepKind::BUBBLE, 0);
        s.i = 1;
        if (b.p[0].folded && !a.p[0].folded) {
            s.bubble = move_bubble("Fold");
        }
    }
    // Calls, bets, raises and all ins, then an uncalled bet coming back.
    bool any = false;
    for (; (fi < b.flow_n) && (b.flows[fi].kind != FlowKind::WIN); fi++) {
        t = plan_flow(p, b.flows[fi], t, count);
        any = true;
    }
    if (any) {
        t += 100;
    }
    // A new street: the opponent's move on the last one goes, the opponent's cards turn up when it is all in,
    // the new cards come.
    int board_a = new_hand ? 0 : a.board_n;
    if ((b.board_n > board_a) && opp_shown) {
        if (cause == Cause::BOT) {
            t = (t > BOT_SAY_MS) ? t : BOT_SAY_MS;  // its move shows a moment before the street ends
        }
        p.add(StepKind::BUBBLE, t).i = 0;
        t += BUBBLE_FADE_MS;
        opp_shown = false;
    }
    bool rev_a = !new_hand && a.reveal;
    if (b.reveal && !rev_a && !b.p[1].folded) {
        for (int i = 0; i < 2; i++) {
            Step &s = p.add(StepKind::FLIP, t + (uint32_t)i * DEAL_GAP_MS);
            s.i = (int8_t)i;
            s.card = vb.opp[i];
            s.card.win = false;
        }
        t += DEAL_GAP_MS + FLIP_MS + 150;
    }
    if (b.board_n > board_a) {
        for (int k = board_a; k < b.board_n; k++) {
            Step &s = p.add(StepKind::DEAL, t + (uint32_t)(k - board_a) * DEAL_GAP_MS);
            s.i = (int8_t)(2 + k);
            s.card = vb.board[k];
            s.card.win = false;
        }
        t += (uint32_t)(b.board_n - board_a - 1) * DEAL_GAP_MS + DEAL_MS + FLIP_MS + 100;
    }
    // The hand is over: the winning cards, the hand names, then the pot to the winner, the +N and the banner.
    if ((b.phase == Phase::OVER) && !new_hand && (a.phase != Phase::OVER)) {
        p.add(StepKind::CARDS, t);
        for (int who = 0; who < 2; who++) {
            Step &s = p.add(StepKind::BUBBLE, t);
            s.i = (int8_t)who;
            s.bubble = who ? vb.me_bubble : vb.opp_bubble;
        }
        t += b.match_over ? MATCH_PAYOUT_WAIT_MS : PAYOUT_WAIT_MS;
        const Flow *wins[2] = {};
        int nw = 0;
        for (; fi < b.flow_n; fi++) {
            if ((b.flows[fi].kind == FlowKind::WIN) && (nw < 2)) {
                wins[nw++] = &b.flows[fi];
            }
        }
        if (nw > 0) {
            // onto the winner's pile, chip by chip (both piles at once for a split)
            uint32_t end = t;
            for (int w = 0; w < nw; w++) {
                uint32_t e = plan_to_stack(p, (int)wins[w]->to, wins[w]->amount, count, t, POT_GAP_MS, POT_FLY_MS, true);
                end = (e > end) ? e : end;
            }
            t = end;
            for (int w = 0; w < nw; w++) {
                Step &s = p.add(StepKind::PLUS, t);
                s.i = (int8_t)wins[w]->to;
                s.amount = wins[w]->amount;
            }
        }
        if (b.match_over) {
            // The crown drops onto the winner's pile; the win's banner comes once it is in, with its halo; the
            // loss's spotlight and banner come LOSS_BANNER_MS after the last chip (16.21 and 8.7).
            bool won = b.result == Result::MATCH_WON;
            p.add(StepKind::CROWN, t + CROWN_AFTER_CHIP_MS).i = (int8_t)(won ? Spot::ME : Spot::OPP);
            if (won) {
                t += CROWN_AFTER_CHIP_MS + CROWN_IN_MS;
                p.add(StepKind::HALO, t);
                p.add(StepKind::BANNER, t);
            } else {
                p.add(StepKind::SPOT, t + LOSS_BANNER_MS);
                p.add(StepKind::BANNER, t + LOSS_BANNER_MS);
                t += LOSS_BANNER_MS;
            }
        } else {
            p.add(StepKind::BANNER, t);
        }
        t += BANNER_IN_MS;
    }
    for (int i = 0; i < p.n; i++) {
        t = (p.steps[i].at > t) ? p.steps[i].at : t;
    }
    p.add(StepKind::END, t);
    p.end = t;
    // In time order (stable: steps at the same time keep the order they were planned in), as the app plays them.
    for (int i = 1; i < p.n; i++) {
        Step x = p.steps[i];
        int j = i - 1;
        while ((j >= 0) && (p.steps[j].at > x.at)) {
            p.steps[j + 1] = p.steps[j];
            j--;
        }
        p.steps[j + 1] = x;
    }
}

} // namespace poker
