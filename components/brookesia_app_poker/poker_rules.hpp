#pragma once

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

// Texas Hold'em heads up against one computer opponent: the cards, the hand evaluator, the table rules,
// the raise sizes, the opponent and the three keys. A port of the Poker prototype page (the design Sandy
// approved), kept in the same order and with the same random draws, so a seeded game here plays out
// exactly as the page does with ?seed=N (test/host/test_poker.cpp checks it against traces of the page).
// No LVGL and no ESP-IDF in here: the app (esp_brookesia_app_poker.cpp) draws and times it.
namespace poker {

constexpr int SB = 10;
constexpr int BB = 20;
constexpr int START = 500;
constexpr int TOTAL = 2 * START;     // chips on the table, always
constexpr int BOT_SAMPLES = 300;     // random finishes the opponent deals to estimate its chance
constexpr uint32_t LONG_MS = 500;    // a long press of First or Last
constexpr uint32_t RUNOUT_FIRST_MS = 900;
constexpr uint32_t RUNOUT_STEP_MS = 1100;

/* ---------- random numbers: the page's mulberry32 ---------- */

struct Rng {
    uint32_t a = 1;

    // A number in [0, 1), the same sequence as the page's seeded rng().
    double next()
    {
        a += 0x6D2B79F5u;
        uint32_t t = (a ^ (a >> 15)) * (1u | a);
        t = (t + ((t ^ (t >> 7)) * (61u | t))) ^ t;
        return (double)(t ^ (t >> 14)) / 4294967296.0;
    }

    // The same step as next(), as the 32 bit integer (no double math, which the ESP32-S3 does in software).
    uint32_t bits()
    {
        a += 0x6D2B79F5u;
        uint32_t t = (a ^ (a >> 15)) * (1u | a);
        t = (t + ((t ^ (t >> 7)) * (61u | t))) ^ t;
        return t ^ (t >> 14);
    }
};

/* ---------- cards and the hand evaluator ---------- */

enum Suit : uint8_t { SPADES = 0, HEARTS = 1, DIAMONDS = 2, CLUBS = 3 };

struct Card {
    uint8_t r = 0;  // 2..14, 14 is the Ace; 0 means no card
    uint8_t s = 0;  // Suit
};

inline bool same(Card a, Card b)
{
    return (a.r == b.r) && (a.s == b.s);
}

inline int ck(Card c)
{
    return c.r * 4 + c.s;
}

inline bool valid(Card c)
{
    return (c.r >= 2) && (c.r <= 14) && (c.s <= 3);
}

inline const char *rank_text(int r)
{
    static const char *const RN[] = {"", "", "2", "3", "4", "5", "6", "7", "8", "9", "10", "J", "Q", "K", "A"};
    return ((r >= 2) && (r <= 14)) ? RN[r] : "";
}

inline const char *word_one(int r)
{
    static const char *const W[] = {"", "", "Two", "Three", "Four", "Five", "Six", "Seven", "Eight", "Nine", "Ten",
                                    "Jack", "Queen", "King", "Ace"};
    return ((r >= 2) && (r <= 14)) ? W[r] : "";
}

inline const char *word_many(int r)
{
    static const char *const W[] = {"", "", "Twos", "Threes", "Fours", "Fives", "Sixes", "Sevens", "Eights", "Nines",
                                    "Tens", "Jacks", "Queens", "Kings", "Aces"};
    return ((r >= 2) && (r <= 14)) ? W[r] : "";
}

// Parses "As Kd 10h 2c" (rank 2..9, 10 or T, J, Q, K, A; suit s h d c). Returns the count, -1 on a bad card.
inline int parse_cards(const char *str, Card *out, int max)
{
    int n = 0;
    const char *p = str;
    while (*p) {
        while (*p == ' ') {
            p++;
        }
        if (!*p) {
            break;
        }
        const char *q = p;
        while (*q && (*q != ' ')) {
            q++;
        }
        int len = (int)(q - p);
        if ((len < 2) || (n >= max)) {
            return -1;
        }
        const char *suits = "shdc";
        const char *sp = strchr(suits, p[len - 1]);
        int r = 0;
        if ((len == 3) && (p[0] == '1') && (p[1] == '0')) {
            r = 10;
        } else if (len == 2) {
            const char *ranks = "23456789TJQKA";
            const char *rp = strchr(ranks, p[0]);
            r = (rp != nullptr) ? (int)(rp - ranks) + 2 : 0;
        }
        if ((sp == nullptr) || (r < 2)) {
            return -1;
        }
        out[n].r = (uint8_t)r;
        out[n].s = (uint8_t)(sp - suits);
        n++;
        p = q;
    }
    return n;
}

enum Category : int {
    HIGH_CARD = 0,
    PAIR,
    TWO_PAIR,
    THREE,
    STRAIGHT,
    FLUSH,
    FULL_HOUSE,
    FOUR,
    STRAIGHT_FLUSH,
};

struct Hand {
    uint32_t score = 0;  // higher wins; equal scores split
    int cat = HIGH_CARD;
    int tb[5] = {};      // the ranks that break ties, in order (0 past the end)
    Card cards[5];       // the five cards that make it (evaluate_best only)
};

// The page's eval5: one five card hand.
inline Hand evaluate5(const Card c[5])
{
    int rs[5];
    for (int i = 0; i < 5; i++) {
        rs[i] = c[i].r;
    }
    for (int i = 1; i < 5; i++) {  // descending
        for (int j = i; (j > 0) && (rs[j - 1] < rs[j]); j--) {
            int t = rs[j];
            rs[j] = rs[j - 1];
            rs[j - 1] = t;
        }
    }
    bool flush = true;
    for (int i = 1; i < 5; i++) {
        flush = flush && (c[i].s == c[0].s);
    }
    int cnt[15] = {};
    for (int r : rs) {
        cnt[r]++;
    }
    // groups: the distinct ranks, most copies first, then the higher rank
    int groups[5];
    int ng = 0;
    for (int r : rs) {
        bool seen = false;
        for (int k = 0; k < ng; k++) {
            seen = seen || (groups[k] == r);
        }
        if (!seen) {
            groups[ng++] = r;
        }
    }
    for (int i = 1; i < ng; i++) {
        for (int j = i; j > 0; j--) {
            int a = groups[j - 1];
            int b = groups[j];
            bool swap = (cnt[b] > cnt[a]) || ((cnt[b] == cnt[a]) && (b > a));
            if (!swap) {
                break;
            }
            groups[j - 1] = b;
            groups[j] = a;
        }
    }
    int sh = 0;
    if (ng == 5) {
        if (rs[0] - rs[4] == 4) {
            sh = rs[0];
        } else if ((rs[0] == 14) && (rs[1] == 5)) {
            sh = 5;  // A 2 3 4 5, the wheel
        }
    }
    Hand h;
    auto take = [&](const int *src, int n) {
        for (int i = 0; i < 5; i++) {
            h.tb[i] = (i < n) ? src[i] : 0;
        }
    };
    if (sh && flush) {
        h.cat = STRAIGHT_FLUSH;
        take(&sh, 1);
    } else if (cnt[groups[0]] == 4) {
        h.cat = FOUR;
        take(groups, ng);
    } else if ((cnt[groups[0]] == 3) && (cnt[groups[1]] == 2)) {
        h.cat = FULL_HOUSE;
        take(groups, ng);
    } else if (flush) {
        h.cat = FLUSH;
        take(rs, 5);
    } else if (sh) {
        h.cat = STRAIGHT;
        take(&sh, 1);
    } else if (cnt[groups[0]] == 3) {
        h.cat = THREE;
        take(groups, ng);
    } else if ((cnt[groups[0]] == 2) && (cnt[groups[1]] == 2)) {
        h.cat = TWO_PAIR;
        take(groups, ng);
    } else if (cnt[groups[0]] == 2) {
        h.cat = PAIR;
        take(groups, ng);
    } else {
        h.cat = HIGH_CARD;
        take(rs, 5);
    }
    uint32_t score = (uint32_t)h.cat;
    for (int i = 0; i < 5; i++) {
        score = score * 16 + (uint32_t)h.tb[i];
    }
    h.score = score;
    return h;
}

// The page's evalBest: the best five of n cards (5 to 7), the first best in the page's combination order.
inline Hand evaluate_best(const Card *cards, int n)
{
    Hand best;
    bool have = false;
    int idx[5];
    Card five[5];
    for (idx[0] = 0; idx[0] < n; idx[0]++) {
        for (idx[1] = idx[0] + 1; idx[1] < n; idx[1]++) {
            for (idx[2] = idx[1] + 1; idx[2] < n; idx[2]++) {
                for (idx[3] = idx[2] + 1; idx[3] < n; idx[3]++) {
                    for (idx[4] = idx[3] + 1; idx[4] < n; idx[4]++) {
                        for (int k = 0; k < 5; k++) {
                            five[k] = cards[idx[k]];
                        }
                        Hand h = evaluate5(five);
                        if (!have || (h.score > best.score)) {
                            best = h;
                            memcpy(best.cards, five, sizeof(five));
                            have = true;
                        }
                    }
                }
            }
        }
    }
    return best;
}

// "Full house, Queens over Sevens": the page's handName.
inline void hand_name(const Hand &h, char *out, size_t len)
{
    const int *t = h.tb;
    switch (h.cat) {
    case STRAIGHT_FLUSH:
        if (t[0] == 14) {
            snprintf(out, len, "Royal flush");
        } else {
            snprintf(out, len, "Straight flush, %s high", word_one(t[0]));
        }
        break;
    case FOUR: snprintf(out, len, "Four %s", word_many(t[0])); break;
    case FULL_HOUSE: snprintf(out, len, "Full house, %s over %s", word_many(t[0]), word_many(t[1])); break;
    case FLUSH: snprintf(out, len, "Flush, %s high", word_one(t[0])); break;
    case STRAIGHT: snprintf(out, len, "Straight, %s high", word_one(t[0])); break;
    case THREE: snprintf(out, len, "Three %s", word_many(t[0])); break;
    case TWO_PAIR: snprintf(out, len, "Two pair, %s and %s", word_many(t[0]), word_many(t[1])); break;
    case PAIR: snprintf(out, len, "Pair of %s", word_many(t[0])); break;
    default: snprintf(out, len, "%s high", word_one(t[0])); break;
    }
}

// The short name a bubble shows at a showdown: the page's shortName.
inline void short_name(const Hand &h, char *out, size_t len)
{
    const int *t = h.tb;
    switch (h.cat) {
    case STRAIGHT_FLUSH: snprintf(out, len, "%s", (t[0] == 14) ? "Royal flush" : "Straight flush"); break;
    case FOUR: snprintf(out, len, "Four %s", word_many(t[0])); break;
    case FULL_HOUSE: snprintf(out, len, "Full house"); break;
    case FLUSH: snprintf(out, len, "Flush"); break;
    case STRAIGHT: snprintf(out, len, "Straight"); break;
    case THREE: snprintf(out, len, "Three %s", word_many(t[0])); break;
    case TWO_PAIR: snprintf(out, len, "Two pair"); break;
    case PAIR: snprintf(out, len, "Pair of %s", word_many(t[0])); break;
    default: snprintf(out, len, "%s high", word_one(t[0])); break;
    }
}

// The 52 cards in the page's order: spades 2 to A, hearts, diamonds, clubs.
inline Card full_deck(int i)
{
    Card c;
    c.s = (uint8_t)(i / 13);
    c.r = (uint8_t)(i % 13 + 2);
    return c;
}

/* ---------- the game ---------- */

enum class Phase : uint8_t {
    IDLE,    // before the first match
    HERO,    // your turn
    BOT,     // the opponent is thinking
    RUNOUT,  // all in and called: the board is dealt on its own
    OVER,    // the hand is over (Middle deals the next one, or a rematch)
};

enum class Key : uint8_t { FIRST = 0, MIDDLE = 1, LAST = 2 };

enum class Act : uint8_t { FOLD, CHECK, CALL, RAISE };

enum class Tag : uint8_t {
    NONE,
    MIN_RAISE,
    MIN_BET,
    HALF_POT,
    THREE_QUARTER_POT,
    POT,
    POT_AND_HALF,
    TWO_POT,
    ALL_IN,
    THEIR_ALL_IN,
};

inline const char *tag_text(Tag t)
{
    switch (t) {
    case Tag::MIN_RAISE: return "min raise";
    case Tag::MIN_BET: return "min bet";
    case Tag::HALF_POT: return "\xC2\xBD pot";            // ½ pot
    case Tag::THREE_QUARTER_POT: return "\xC2\xBE pot";   // ¾ pot
    case Tag::POT: return "pot";
    case Tag::POT_AND_HALF: return "1\xC2\xBD pot";       // 1½ pot
    case Tag::TWO_POT: return "2x pot";
    case Tag::ALL_IN: return "all in";
    case Tag::THEIR_ALL_IN: return "their all in";
    default: return "";
    }
}

struct RaiseOption {
    int to = 0;
    Tag tag = Tag::NONE;
};

constexpr int MAX_OPTIONS = 8;

struct RaiseOptions {
    RaiseOption o[MAX_OPTIONS];
    int n = 0;
};

struct Player {
    int chips = START;
    int bet = 0;
    Card cards[2];
    bool folded = false;
    bool acted = false;
};

// The pill in the middle once a hand is over.
enum class Result : uint8_t { NONE, YOU_WIN, YOU_LOSE, SPLIT, MATCH_WON, MATCH_LOST };

inline const char *result_text(Result r)
{
    switch (r) {
    case Result::YOU_WIN: return "You win";
    case Result::YOU_LOSE: return "You lose";
    case Result::SPLIT: return "Split pot";
    case Result::MATCH_WON: return "You won the match";
    case Result::MATCH_LOST: return "You lost the match";
    default: return "";
    }
}

// What the game waits for on its own: the opponent's move or the next street of an all in run out.
enum class Wait : uint8_t { NONE, BOT, RUNOUT };

// Where chips move from or to, for the board's chip flights: a player's stack or the pot.
enum class Spot : uint8_t { ME = 0, OPP = 1, POT = 2 };

// One move of chips the rules made: a blind, a call or raise, an uncalled bet coming back, a pot paid out. The app
// clears the list before each key press, opponent move or run out step and flies the chips in this order.
enum class FlowKind : uint8_t { BLIND, BET, REFUND, WIN };

struct Flow {
    Spot from = Spot::POT;
    Spot to = Spot::POT;
    int amount = 0;
    FlowKind kind = FlowKind::BET;
    bool all_in = false;  // the player has no chips left after it
};

constexpr int MAX_FLOWS = 8;

// How a player has bet this match: the opponent's read of how much a bet of yours means (poker_ai.hpp). Not
// part of the page's game and not saved (a reopened match starts it again). Halved now and then, so it follows
// how you play lately.
struct Tally {
    uint16_t acts = 0;    // moves
    uint16_t raises = 0;  // bets and raises among them
    uint16_t faced = 0;   // moves facing a bet
    uint16_t folds = 0;   // folds among those
};

struct Game {
    Player p[2];  // 0 you, 1 the opponent
    int dealer = 0;
    Card board[5];
    int board_n = 0;
    int pot = 0;
    Phase phase = Phase::IDLE;
    int hand = 0;
    Card deck[52];
    int deck_n = 0;
    int last_raise = BB;
    int street = 0;  // 0 preflop, 1 flop, 2 turn, 3 river
    int street_raises = 0;
    int current_bet = 0;
    int to_act = 0;

    bool picker = false;
    RaiseOptions opts;
    int pick = 0;
    bool fold_arm = false;
    char note[16] = "";  // "No raise", in your bubble

    uint64_t win_cards = 0;  // bit ck(c) for each outlined card at a showdown
    bool reveal = false;
    bool match_over = false;
    uint8_t winners = 0;     // bit 0 you, bit 1 the opponent
    Result result = Result::NONE;
    int result_amt = -1;     // -1: no amount in the pill
    bool showdown = false;   // both hands were compared (names show in the bubbles)
    Hand hands[2];

    // The opponent's last move, in its bubble; faded once a new street starts.
    char bot_move[16] = "";
    int bot_move_street = 0;

    Wait wait = Wait::NONE;
    uint32_t wait_ms = 0;
    uint32_t wait_id = 0;  // changes with every new wait, so a stale timer does nothing

    Rng rng;

    // The chips moved since the app last cleared the list (not part of the page's game, never saved).
    Flow flows[MAX_FLOWS];
    int flow_n = 0;

    Tally tally[2];

    /* --- helpers --- */

    void flow(Spot from, Spot to, int amount, FlowKind kind, bool all_in = false)
    {
        if ((amount <= 0) || (flow_n >= MAX_FLOWS)) {
            return;
        }
        Flow &f = flows[flow_n++];
        f.from = from;
        f.to = to;
        f.amount = amount;
        f.kind = kind;
        f.all_in = all_in;
    }

    int to_call(int i) const
    {
        int t = current_bet - p[i].bet;
        return (t < p[i].chips) ? t : p[i].chips;
    }

    int pot_shown() const
    {
        return pot + p[0].bet + p[1].bet;
    }

    int chips_on_table() const
    {
        return p[0].chips + p[1].chips + p[0].bet + p[1].bet + pot;
    }

    void set_wait(Wait w, uint32_t ms)
    {
        wait = w;
        wait_ms = ms;
        wait_id++;
    }

    void shuffle()
    {
        for (int i = 0; i < 52; i++) {
            deck[i] = full_deck(i);
        }
        for (int i = 51; i > 0; i--) {
            int j = (int)floor(rng.next() * (i + 1));
            Card t = deck[i];
            deck[i] = deck[j];
            deck[j] = t;
        }
        deck_n = 52;
    }

    Card pop()
    {
        return (deck_n > 0) ? deck[--deck_n] : Card{};
    }

    /* --- the page's game functions, in the page's order --- */

    void new_match()
    {
        p[0] = Player();
        p[1] = Player();
        tally[0] = Tally();
        tally[1] = Tally();
        dealer = (rng.next() < 0.5) ? 0 : 1;
        board_n = 0;
        pot = 0;
        phase = Phase::IDLE;
        hand = 0;
        match_over = false;
        bot_move[0] = '\0';
        bot_move_street = 0;
        fold_arm = false;
        picker = false;
        result = Result::NONE;
        result_amt = -1;
        note[0] = '\0';
        start_hand(true);
    }

    void post(int i, int amt)
    {
        Player &pl = p[i];
        int a = (amt < pl.chips) ? amt : pl.chips;
        pl.chips -= a;
        pl.bet += a;
        flow((Spot)i, Spot::POT, a, FlowKind::BLIND, pl.chips == 0);
    }

    void start_hand(bool first)
    {
        if (!first) {
            dealer = 1 - dealer;
        }
        hand++;
        shuffle();
        board_n = 0;
        pot = 0;
        picker = false;
        fold_arm = false;
        win_cards = 0;
        reveal = false;
        last_raise = BB;
        street = 0;
        street_raises = 0;
        winners = 0;
        result = Result::NONE;
        result_amt = -1;
        showdown = false;
        bot_move[0] = '\0';
        bot_move_street = 0;
        note[0] = '\0';
        for (Player &pl : p) {
            pl.bet = 0;
            pl.folded = false;
            pl.acted = false;
            pl.cards[0] = pop();
            pl.cards[1] = pop();
        }
        int d = dealer;
        post(d, SB);
        post(1 - d, BB);
        current_bet = (p[0].bet > p[1].bet) ? p[0].bet : p[1].bet;
        to_act = d;
        proceed();
    }

    bool needs_action(int i) const
    {
        const Player &pl = p[i];
        const Player &q = p[1 - i];
        if (pl.folded || (pl.chips == 0)) {
            return false;
        }
        if (pl.bet < current_bet) {
            return true;
        }
        if ((q.chips == 0) && (pl.bet >= q.bet)) {
            return false;
        }
        return !pl.acted;
    }

    void proceed()
    {
        if (p[0].folded || p[1].folded) {
            end_by_fold();
            return;
        }
        if (!needs_action(0) && !needs_action(1)) {
            end_street();
            return;
        }
        if (!needs_action(to_act)) {
            to_act = 1 - to_act;
        }
        if (to_act == 1) {
            phase = Phase::BOT;
            set_wait(Wait::BOT, (uint32_t)(650 + rng.next() * 500));
        } else {
            phase = Phase::HERO;
            wait = Wait::NONE;
        }
    }

    void act(int i, Act type, int to = 0)
    {
        Player &pl = p[i];
        Player &q = p[1 - i];
        int tc = to_call(i);
        char said[16] = "";
        Tally &t = tally[i];
        if (t.acts >= 200) {
            t.acts /= 2;
            t.raises /= 2;
            t.faced /= 2;
            t.folds /= 2;
        }
        t.acts++;
        t.raises += (type == Act::RAISE) ? 1 : 0;
        t.faced += (tc > 0) ? 1 : 0;
        t.folds += (type == Act::FOLD) ? 1 : 0;
        if (type == Act::FOLD) {
            pl.folded = true;
            snprintf(said, sizeof(said), "Fold");
        } else if (type == Act::CHECK) {
            snprintf(said, sizeof(said), "Check");
        } else if (type == Act::CALL) {
            pl.chips -= tc;
            pl.bet += tc;
            flow((Spot)i, Spot::POT, tc, FlowKind::BET, pl.chips == 0);
            snprintf(said, sizeof(said), "%s", (pl.chips == 0) ? "All in" : "Call");
        } else {
            bool was_open = (current_bet == 0);
            int inc = to - current_bet;
            pl.chips -= (to - pl.bet);
            flow((Spot)i, Spot::POT, to - pl.bet, FlowKind::BET, pl.chips == 0);
            pl.bet = to;
            if (inc >= last_raise) {
                last_raise = inc;
            }
            current_bet = to;
            q.acted = false;
            if (i == 1) {
                street_raises++;
            }
            if (pl.chips == 0) {
                snprintf(said, sizeof(said), "All in");
            } else if (was_open) {
                snprintf(said, sizeof(said), "Bet %d", to);
            } else {
                snprintf(said, sizeof(said), "Raise %d", to);
            }
        }
        pl.acted = true;
        to_act = 1 - i;
        picker = false;
        fold_arm = false;
        note[0] = '\0';
        if (i == 1) {
            snprintf(bot_move, sizeof(bot_move), "%s", said);
            bot_move_street = street;
        }
        proceed();
    }

    void collect()
    {
        Player &a = p[0];
        Player &b = p[1];
        if (!a.folded && !b.folded && (a.bet != b.bet)) {
            Player &hi = (a.bet > b.bet) ? a : b;
            Player &lo = (&hi == &a) ? b : a;
            if (lo.chips == 0) {
                int r = hi.bet - lo.bet;
                hi.bet -= r;
                hi.chips += r;
                flow(Spot::POT, (&hi == &a) ? Spot::ME : Spot::OPP, r, FlowKind::REFUND);
            }
        }
        pot += a.bet + b.bet;
        a.bet = 0;
        b.bet = 0;
    }

    void deal_street()
    {
        street++;
        if (street == 1) {
            board[board_n++] = pop();
            board[board_n++] = pop();
            board[board_n++] = pop();
        } else {
            board[board_n++] = pop();
        }
    }

    void end_street()
    {
        collect();
        for (Player &pl : p) {
            pl.acted = false;
        }
        current_bet = 0;
        last_raise = BB;
        street_raises = 0;
        if (street == 3) {
            do_showdown();
            return;
        }
        if ((p[0].chips == 0) || (p[1].chips == 0)) {
            reveal = true;
            phase = Phase::RUNOUT;
            set_wait(Wait::RUNOUT, RUNOUT_FIRST_MS);
            return;
        }
        deal_street();
        to_act = 1 - dealer;
        proceed();
    }

    // One step of the all in run out (the page's runout, when its timer fires).
    void runout()
    {
        if (street == 3) {
            do_showdown();
            return;
        }
        deal_street();
        set_wait(Wait::RUNOUT, RUNOUT_STEP_MS);
    }

    void match_check()
    {
        int out = (p[0].chips == 0) ? 0 : (p[1].chips == 0) ? 1 : -1;
        if (out < 0) {
            return;
        }
        match_over = true;
        result = (out == 1) ? Result::MATCH_WON : Result::MATCH_LOST;
        result_amt = -1;
    }

    void end_by_fold()
    {
        collect();
        int w = p[0].folded ? 1 : 0;
        p[w].chips += pot;
        flow(Spot::POT, (Spot)w, pot, FlowKind::WIN);
        result = (w == 0) ? Result::YOU_WIN : Result::YOU_LOSE;
        result_amt = pot;
        winners = (uint8_t)(1u << w);
        pot = 0;
        match_check();
        end_hand();
    }

    void do_showdown()
    {
        reveal = true;
        showdown = true;
        for (int i = 0; i < 2; i++) {
            Card seven[7] = {p[i].cards[0], p[i].cards[1]};
            for (int k = 0; k < board_n; k++) {
                seven[2 + k] = board[k];
            }
            hands[i] = evaluate_best(seven, 2 + board_n);
        }
        int amount = pot;
        win_cards = 0;
        if (hands[0].score == hands[1].score) {
            int half = (amount / 2 / 10) * 10;
            int odd = amount - 2 * half;
            p[0].chips += half;
            p[1].chips += half;
            p[1 - dealer].chips += odd;
            flow(Spot::POT, Spot::ME, half + ((dealer == 1) ? odd : 0), FlowKind::WIN);
            flow(Spot::POT, Spot::OPP, half + ((dealer == 0) ? odd : 0), FlowKind::WIN);
            result = Result::SPLIT;
            result_amt = half;
            winners = 3;
            for (int i = 0; i < 2; i++) {
                for (const Card &c : hands[i].cards) {
                    win_cards |= 1ull << ck(c);
                }
            }
        } else {
            int w = (hands[0].score > hands[1].score) ? 0 : 1;
            p[w].chips += amount;
            flow(Spot::POT, (Spot)w, amount, FlowKind::WIN);
            result = (w == 0) ? Result::YOU_WIN : Result::YOU_LOSE;
            result_amt = amount;
            winners = (uint8_t)(1u << w);
            for (const Card &c : hands[w].cards) {
                win_cards |= 1ull << ck(c);
            }
        }
        pot = 0;
        match_check();
        end_hand();
    }

    void end_hand()
    {
        phase = Phase::OVER;
        picker = false;
        fold_arm = false;
        note[0] = '\0';
        wait = Wait::NONE;
    }

    // The raise sizes for player i, smallest first: the minimum raise, then half pot to 2x pot (counted after
    // the call), then all in. Sizes under the minimum or over what the other player can still call are left out.
    RaiseOptions raise_options(int i) const
    {
        RaiseOptions out;
        const Player &pl = p[i];
        const Player &q = p[1 - i];
        int tc = to_call(i);
        if ((q.chips == 0) || (pl.chips <= tc)) {
            return out;
        }
        int max_to = pl.bet + pl.chips;
        if (q.bet + q.chips < max_to) {
            max_to = q.bet + q.chips;
        }
        if (max_to <= current_bet) {
            return out;
        }
        int step = (last_raise > BB) ? last_raise : BB;
        int min_to = current_bet + step;
        if (min_to > max_to) {
            min_to = max_to;
        }
        int pot_after = pot + pl.bet + q.bet + tc;
        out.o[out.n++] = {min_to, Tag::MIN_RAISE};
        static const struct {
            double f;
            Tag tag;
        } SIZES[] = {{0.5, Tag::HALF_POT}, {0.75, Tag::THREE_QUARTER_POT}, {1, Tag::POT}, {1.5, Tag::POT_AND_HALF},
            {2, Tag::TWO_POT}
        };
        for (const auto &sz : SIZES) {
            int to = (int)floor((current_bet + sz.f * pot_after) / 10.0 + 0.5) * 10;  // Math.round
            if ((to > out.o[out.n - 1].to) && (to < max_to)) {
                out.o[out.n++] = {to, sz.tag};
            }
        }
        if (max_to > out.o[out.n - 1].to) {
            out.o[out.n++] = {max_to, Tag::NONE};
        }
        for (int k = 0; k < out.n; k++) {
            RaiseOption &o = out.o[k];
            if (o.to == pl.bet + pl.chips) {
                o.tag = Tag::ALL_IN;
            } else if ((o.to == max_to) && (o.tag == Tag::NONE)) {
                o.tag = Tag::THEIR_ALL_IN;
            }
        }
        if ((current_bet == 0) && (out.o[0].tag == Tag::MIN_RAISE)) {
            out.o[0].tag = Tag::MIN_BET;
        }
        return out;
    }

    // "Raise to 120", "Bet 40" or "All in 500": the gold bubble beside your cards.
    void raise_label(int i, const RaiseOption &o, char *out, size_t len) const
    {
        if (o.to == p[i].bet + p[i].chips) {
            snprintf(out, len, "All in %d", o.to);
        } else {
            snprintf(out, len, "%s%d", (current_bet == 0) ? "Bet " : "Raise to ", o.to);
        }
    }

    // The short form on the gold Middle tab: "To 120", "Bet 40" or "All in".
    void raise_tab(int i, const RaiseOption &o, char *out, size_t len) const
    {
        if (o.to == p[i].bet + p[i].chips) {
            snprintf(out, len, "All in");
        } else {
            snprintf(out, len, "%s%d", (current_bet == 0) ? "Bet " : "To ", o.to);
        }
    }

    // A key press: the page's press(). long_press is a hold of LONG_MS. A long Middle press never does
    // anything (on the board it powers off). True when the game changed.
    bool press(Key key, bool long_press)
    {
        if ((key == Key::MIDDLE) && long_press) {
            return false;
        }
        if (phase == Phase::OVER) {
            if (key == Key::MIDDLE) {
                if (match_over) {
                    new_match();
                } else {
                    start_hand(false);
                }
                return true;
            }
            return false;
        }
        if (phase != Phase::HERO) {
            return false;
        }
        int tc = to_call(0);
        if (picker) {
            if (key == Key::LAST) {
                int before = pick;
                pick = long_press ? opts.n - 1 : ((pick + 1 < opts.n) ? pick + 1 : opts.n - 1);
                return pick != before;
            }
            if (key == Key::FIRST) {
                if (long_press || (pick == 0)) {
                    picker = false;
                } else {
                    pick--;
                }
                return true;
            }
            act(0, Act::RAISE, opts.o[pick].to);
            return true;
        }
        bool had_note = (note[0] != '\0');
        note[0] = '\0';
        // Folding asks first only when checking is free (nothing to call, so a fold gives up the hand for nothing;
        // Sandy, 2026-12-03, as the page): the first First press shows "Fold?", the second folds, and any other
        // key only takes the question back. Facing a bet, one First press folds at once.
        if (key == Key::FIRST) {
            if (long_press) {
                return had_note;
            }
            if (fold_arm || (tc > 0)) {
                act(0, Act::FOLD);
            } else {
                fold_arm = true;
            }
            return true;
        }
        if (fold_arm) {
            fold_arm = false;
            return true;
        }
        if (key == Key::MIDDLE) {
            act(0, (tc > 0) ? Act::CALL : Act::CHECK);
            return true;
        }
        RaiseOptions o = raise_options(0);
        if (o.n == 0) {
            snprintf(note, sizeof(note), "No raise");
        } else {
            opts = o;
            picker = true;
            pick = long_press ? o.n - 1 : 0;
        }
        return true;
    }

    // The opponent's move, timed by the app: the decision (bot_decide on a copy of this game, off the LVGL
    // task) and the random state it ended with, so the game goes on exactly as the page's would.
    void apply_bot(Act type, int to, const Rng &after)
    {
        if (phase != Phase::BOT) {
            return;
        }
        rng = after;
        wait = Wait::NONE;
        act(1, type, to);
    }
};

/* ---------- the animation test ---------- */

// The animation test (CONFIG_POKER_ANIM_TEST): game g as if the match ended now, won or lost. The bets go into
// the pot, the loser's whole stack goes in after them (as a bet's few chips), and the pot goes to the winner. Only for the
// match end's animations: the app plays the change from g to this and then puts g back, so it is never saved
// and the stacks never change.
inline Game anim_test_match_end(const Game &g, bool won)
{
    Game b = g;
    b.flow_n = 0;
    int w = won ? 0 : 1;
    int l = 1 - w;
    b.pot += b.p[0].bet + b.p[1].bet;
    b.p[0].bet = 0;
    b.p[1].bet = 0;
    int stack = b.p[l].chips;
    b.flow((Spot)l, Spot::POT, stack, FlowKind::BET);  // a bet's few chips, not an all in's many: the test is quick
    b.pot += stack;
    b.p[l].chips = 0;
    b.flow(Spot::POT, (Spot)w, b.pot, FlowKind::WIN);
    b.p[w].chips += b.pot;
    b.pot = 0;
    b.winners = (uint8_t)(1u << w);
    b.match_over = true;
    b.result = won ? Result::MATCH_WON : Result::MATCH_LOST;
    b.result_amt = -1;
    b.showdown = false;
    b.reveal = false;
    b.win_cards = 0;
    b.phase = Phase::OVER;
    b.picker = false;
    b.fold_arm = false;
    b.note[0] = '\0';
    b.wait = Wait::NONE;
    return b;
}

/* ---------- the opponent ---------- */

// Its chance to win from 300 random finishes (the page's equity, with its partial shuffle kept across rounds).
inline double equity(const Card hole[2], const Card *board, int board_n, int n, Rng &rng)
{
    uint64_t known = 0;
    known |= 1ull << ck(hole[0]);
    known |= 1ull << ck(hole[1]);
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
    double w = 0;
    Card mine[7];
    Card theirs[7];
    for (int k = 0; k < n; k++) {
        for (int j = 0; j < need; j++) {
            int x = j + (int)floor(rng.next() * (rest_n - j));
            Card t = rest[j];
            rest[j] = rest[x];
            rest[x] = t;
        }
        mine[0] = hole[0];
        mine[1] = hole[1];
        theirs[0] = rest[0];
        theirs[1] = rest[1];
        int m = 2;
        for (int b = 0; b < board_n; b++, m++) {
            mine[m] = theirs[m] = board[b];
        }
        for (int b = 2; b < need; b++, m++) {
            mine[m] = theirs[m] = rest[b];
        }
        uint32_t me = evaluate_best(mine, 7).score;
        uint32_t op = evaluate_best(theirs, 7).score;
        w += (me > op) ? 1 : (me == op) ? 0.5 : 0;
    }
    return w / n;
}

struct Decision {
    Act type = Act::CHECK;
    int to = 0;
    double equity = 0;  // with the noise added, for the log
};

// The page's botAct on g (a copy of the game; its rng moves on as the page's would): the chance to win against
// the price of a call, a little randomness, a bluff now and then, at most two raises a street. The reference the
// page's traces check; the board plays ai_decide (poker_ai.hpp), which beats it (test/host/poker_sim.cpp).
inline Decision bot_decide(Game &g, int samples = BOT_SAMPLES)
{
    Decision d;
    const Player &pl = g.p[1];
    const Player &q = g.p[0];
    int tc = g.to_call(1);
    double e = equity(pl.cards, g.board, g.board_n, samples, g.rng) + (g.rng.next() - 0.5) * 0.12;
    d.equity = e;
    int pot_now = g.pot + pl.bet + q.bet;
    double odds = (tc > 0) ? (double)tc / (pot_now + tc) : 0;
    RaiseOptions opts = g.raise_options(1);
    auto near = [&](double frac) {
        double target = g.current_bet + frac * (pot_now + tc);
        RaiseOption best = opts.o[0];
        for (int k = 0; k < opts.n; k++) {
            if (fabs(opts.o[k].to - target) < fabs(best.to - target)) {
                best = opts.o[k];
            }
        }
        return best.to;
    };
    if ((opts.n > 0) && (g.street_raises < 2)) {
        if ((e > 0.72) || ((e > 0.6) && (g.rng.next() < 0.45))) {
            d.type = Act::RAISE;
            d.to = near((e > 0.85) ? 1 : 0.55 + g.rng.next() * 0.35);
            return d;
        }
        if ((tc == 0) && (g.rng.next() < 0.1)) {
            d.type = Act::RAISE;
            d.to = near(0.5);
            return d;
        }
    }
    if (tc == 0) {
        d.type = Act::CHECK;
    } else if ((e > odds + 0.05) || ((tc <= SB) && (e > 0.3))) {
        d.type = Act::CALL;
    } else {
        d.type = Act::FOLD;
    }
    return d;
}

} // namespace poker
