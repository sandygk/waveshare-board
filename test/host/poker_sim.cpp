// Poker opponent simulator: plays many seeded hands between two bots on the board's own rules (poker_rules.hpp)
// and prints big blinds won per 100 hands for the first bot, with its standard error.
//
//   make -C test/host poker-sim
//   test/host/build/poker_sim match <botA> <botB> [deals] [seed]   botA against botB, each deal twice, seats swapped
//   test/host/build/poker_sim all [deals] [seed]                  the before and after table
//   test/host/build/poker_sim table                               the starting hand table (poker_ai_preflop.inc)
//   test/host/build/poker_sim time                                the time a decision takes here
//
// Bots: old (the page's opponent, bot_decide), new (the board's, ai::decide), call (calls or checks
// everything), raise (raises about the pot whenever it may, else calls), random (a legal move at random),
// rock (tight and passive: plays the best fifth of hands, calls with a pair or better, raises only big hands).
//
// Every deal starts with 500 chips each (25 big blinds), the dealer alternates, and each deal is played twice
// with the same cards and the bots in swapped seats, so the cards' luck cancels out. Cards come from the game's
// own seeded shuffle; each bot has its own seeded random numbers, so a run with the same seed repeats exactly.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include "poker_ai.hpp"

using namespace poker;

static uint32_t mix32(uint32_t x)
{
    x ^= x >> 16;
    x *= 0x7feb352dU;
    x ^= x >> 15;
    x *= 0x846ca68bU;
    x ^= x >> 16;
    return x;
}

/* ---------- the bots ---------- */

enum class Bot { OLD, NEW, CALL, RAISE, RANDOM, ROCK };

static bool bot_of(const char *s, Bot *b)
{
    static const struct {
        const char *name;
        Bot bot;
    } NAMES[] = {{"old", Bot::OLD}, {"new", Bot::NEW}, {"call", Bot::CALL}, {"raise", Bot::RAISE},
        {"random", Bot::RANDOM}, {"rock", Bot::ROCK}
    };
    for (const auto &n : NAMES) {
        if (!strcmp(s, n.name)) {
            *b = n.bot;
            return true;
        }
    }
    return false;
}

static const char *bot_name(Bot b)
{
    switch (b) {
    case Bot::OLD: return "old";
    case Bot::NEW: return "new";
    case Bot::CALL: return "call";
    case Bot::RAISE: return "raise";
    case Bot::RANDOM: return "random";
    case Bot::ROCK: return "rock";
    }
    return "?";
}

// The decision of a bot sitting in seat 1 of view (the game as that bot sees it).
static Decision decide(Bot b, Game &view, Rng &rng)
{
    Decision d;
    int tc = view.to_call(1);
    RaiseOptions o = view.raise_options(1);
    bool can_raise = (o.n > 0) && (view.street_raises < 2);
    auto passive = [&]() {
        d.type = (tc > 0) ? Act::CALL : Act::CHECK;
        return d;
    };
    switch (b) {
    case Bot::OLD: {
        view.rng = rng;
        d = bot_decide(view);
        rng = view.rng;
        return d;
    }
    case Bot::NEW: {
        view.rng = rng;
        d = ai::decide(view);
        rng = view.rng;
        return d;
    }
    case Bot::CALL:
        return passive();
    case Bot::RAISE:
        if (can_raise) {
            int pot_now = view.pot + view.p[0].bet + view.p[1].bet;
            d.type = Act::RAISE;
            d.to = ai::nearest_to(o, view.current_bet + pot_now + tc);
            return d;
        }
        return passive();
    case Bot::RANDOM: {
        int n = 1 + (tc > 0) + (can_raise ? 1 : 0);
        int k = ai::below(rng, n);
        if ((tc > 0) && (k == 0)) {
            d.type = Act::FOLD;
            return d;
        }
        if (k == n - 1 && can_raise) {
            d.type = Act::RAISE;
            d.to = o.o[ai::below(rng, o.n)].to;
            return d;
        }
        return passive();
    }
    case Bot::ROCK: {
        const Card *h = view.p[1].cards;
        if (view.street == 0) {
            float top = ai::top_share(h[0], h[1]);
            if (can_raise && (top <= 0.03f)) {
                d.type = Act::RAISE;
                d.to = ai::nearest_to(o, view.current_bet * 3);
                return d;
            }
            if ((top <= 0.2f) || (tc == 0)) {
                return passive();
            }
            d.type = Act::FOLD;
            return d;
        }
        Card c[7] = {h[0], h[1]};
        for (int k = 0; k < view.board_n; k++) {
            c[2 + k] = view.board[k];
        }
        int cat = (int)(ai::score(c, 2 + view.board_n) >> 20);
        int board_cat = (int)(ai::score(view.board, view.board_n) >> 20);
        if (can_raise && (cat >= THREE) && (cat > board_cat)) {
            int pot_now = view.pot + view.p[0].bet + view.p[1].bet;
            d.type = Act::RAISE;
            d.to = ai::nearest_to(o, view.current_bet + (pot_now + tc) * 2 / 3);
            return d;
        }
        if ((tc == 0) || (cat > board_cat)) {
            return passive();
        }
        d.type = Act::FOLD;
        return d;
    }
    }
    return passive();
}

// Seat s's view of g: that player in seat 1.
static Game view_of(const Game &g, int s, int raises)
{
    Game v = g;
    if (s == 0) {
        std::swap(v.p[0], v.p[1]);
        std::swap(v.tally[0], v.tally[1]);
        v.dealer = 1 - g.dealer;
        v.to_act = 1 - g.to_act;
    }
    v.street_raises = raises;
    return v;
}

/* ---------- legality ---------- */

static bool legal(const Game &g, int s, int raises, const Decision &d)
{
    int tc = g.to_call(s);
    switch (d.type) {
    case Act::FOLD: return true;
    case Act::CHECK: return tc == 0;
    case Act::CALL: return tc > 0;
    case Act::RAISE: {
        if (raises >= 2) {
            return false;
        }
        RaiseOptions o = g.raise_options(s);
        for (int k = 0; k < o.n; k++) {
            if (o.o[k].to == d.to) {
                return true;
            }
        }
        return false;
    }
    }
    return false;
}

/* ---------- one hand ---------- */

struct HandResult {
    int net0 = 0;  // chips seat 0 won or lost
    bool showdown = false;
    bool folded[2] = {false, false};
    bool vpip[2] = {false, false};  // put money in before the flop by choice
    int raises[2] = {0, 0};
    int illegal = 0;
    int decisions[2] = {0, 0};
    int faced[2] = {0, 0};  // moves facing a bet
    int end_street = 0;
};

static HandResult play_hand(Bot seat0, Bot seat1, uint32_t deal_seed, int dealer, Rng rng0, Rng rng1, Tally *tally)
{
    HandResult hr;
    Game g;
    g.p[0] = Player();
    g.p[1] = Player();
    g.tally[0] = tally[0];
    g.tally[1] = tally[1];
    g.rng.a = deal_seed;
    g.dealer = dealer;
    g.start_hand(true);
    Bot bots[2] = {seat0, seat1};
    Rng rngs[2] = {rng0, rng1};
    int raises[2] = {0, 0};
    int street = g.street;
    for (int guard = 0; (g.phase != Phase::OVER) && (guard < 200); guard++) {
        if (g.phase == Phase::RUNOUT) {
            g.runout();
            continue;
        }
        if (g.street != street) {
            street = g.street;
            raises[0] = raises[1] = 0;
        }
        int s = (g.phase == Phase::BOT) ? 1 : 0;
        Game v = view_of(g, s, raises[s]);
        Decision d = decide(bots[s], v, rngs[s]);
        hr.decisions[s]++;
        hr.faced[s] += (g.to_call(s) > 0) ? 1 : 0;
        if (!legal(g, s, raises[s], d)) {
            hr.illegal++;
            d.type = (g.to_call(s) > 0) ? Act::CALL : Act::CHECK;
        }
        if (d.type == Act::RAISE) {
            raises[s]++;
            hr.raises[s]++;
        }
        if ((g.street == 0) && ((d.type == Act::RAISE) || (d.type == Act::CALL))) {
            hr.vpip[s] = true;
        }
        if (d.type == Act::FOLD) {
            hr.folded[s] = true;
        }
        g.act(s, d.type, d.to);
    }
    hr.showdown = g.showdown;
    hr.end_street = g.street;
    hr.net0 = g.p[0].chips - START;
    tally[0] = g.tally[0];
    tally[1] = g.tally[1];
    return hr;
}

/* ---------- a match ---------- */

struct Stats {
    long hands = 0;
    double bb100 = 0;
    double se = 0;
    double showdown = 0;  // share of hands that reached a showdown
    double fold = 0;      // share of hands bot A folded
    double vpip = 0;      // share of hands bot A put chips in before the flop by choice
    double raise = 0;     // bot A's bets and raises, a share of its moves
    double fold_bet = 0;  // bot A's folds, a share of the bets it faced
    // A's big blinds per 100 hands from each way a hand ended: A folded before the flop, A folded after it,
    // B folded before the flop, B folded after it, a showdown.
    double way[5] = {};
    long way_n[5] = {};
    long illegal = 0;
};

static Stats match(Bot a, Bot b, int deals, uint32_t seed)
{
    Stats st;
    double sum = 0;
    double sum2 = 0;
    long showdowns = 0;
    long folds = 0;
    long vpips = 0;
    long raises = 0;
    long moves = 0;
    long faced = 0;
    // How each player has bet so far, kept across the hands of each of the two runs (as in a match).
    Tally tx[2];
    Tally ty[2];
    for (int h = 0; h < deals; h++) {
        uint32_t deal_seed = mix32(seed * 0x9E3779B9u + (uint32_t)h * 2654435761u + 1);
        int dealer = h & 1;
        Rng ra;
        Rng rb;
        ra.a = mix32(deal_seed ^ 0xA5A5A5A5u);
        rb.a = mix32(deal_seed ^ 0x5A5A5A5Au);
        // A in seat 0, then A in seat 1 with the same cards in that seat (the bots swap seats, not the cards).
        HandResult x = play_hand(a, b, deal_seed, dealer, ra, rb, tx);
        HandResult y = play_hand(b, a, deal_seed, dealer, rb, ra, ty);
        double pair = (double)(x.net0 - y.net0) / BB;  // A's chips in both, in big blinds
        sum += pair;
        sum2 += pair * pair;
        showdowns += x.showdown + y.showdown;
        folds += x.folded[0] + y.folded[1];
        vpips += x.vpip[0] + y.vpip[1];
        raises += x.raises[0] + y.raises[1];
        moves += x.decisions[0] + y.decisions[1];
        faced += x.faced[0] + y.faced[1];
        st.illegal += x.illegal + y.illegal;
        auto add = [&](const HandResult &r, int seat_a, double net_a) {
            int k = r.showdown ? 4 : (r.folded[seat_a] ? 0 : 2) + ((r.end_street > 0) ? 1 : 0);
            st.way[k] += net_a;
            st.way_n[k]++;
        };
        add(x, 0, (double)x.net0 / BB);
        add(y, 1, (double)-y.net0 / BB);
    }
    double mean = sum / deals;
    double var = (sum2 / deals - mean * mean) * deals / (deals - 1);
    st.hands = 2L * deals;
    st.bb100 = mean / 2 * 100;
    st.se = sqrt(var / deals) / 2 * 100;
    st.showdown = (double)showdowns / st.hands;
    st.fold = (double)folds / st.hands;
    st.vpip = (double)vpips / st.hands;
    st.raise = moves ? (double)raises / moves : 0;
    st.fold_bet = faced ? (double)folds / faced : 0;
    for (double &w : st.way) {
        w = w / st.hands * 100;
    }
    return st;
}

static void print_row(Bot a, Bot b, const Stats &s, uint32_t seed)
{
    printf("| %-6s | %-6s | %+7.1f | %5.1f | %6ld | %4u | %5.1f%% | %5.1f%% | %5.1f%% | %5.1f%% | %5.1f%% | %ld |\n",
           bot_name(a), bot_name(b), s.bb100, s.se, s.hands, seed, s.showdown * 100, s.fold * 100, s.vpip * 100,
           s.raise * 100, s.fold_bet * 100, s.illegal);
    fflush(stdout);
}

static void header()
{
    printf("| bot A | bot B | bb/100 A | error | hands | seed | showdown | A folds | A VPIP | A raises | A folds to a bet | "
           "illegal |\n");
    printf("|---|---|---|---|---|---|---|---|---|---|---|---|\n");
}

/* ---------- the starting hand table ---------- */

static void table()
{
    // Each of the 169 starting hands against one random hand, 40000 finishes each, a fixed seed.
    struct Cls {
        int hi, lo;
        bool suited;
        double eq;
        int combos;
    };
    std::vector<Cls> cls;
    for (int hi = 2; hi <= 14; hi++) {
        for (int lo = 2; lo <= hi; lo++) {
            if (hi == lo) {
                cls.push_back({hi, lo, false, 0, 6});
            } else {
                cls.push_back({hi, lo, true, 0, 4});
                cls.push_back({hi, lo, false, 0, 12});
            }
        }
    }
    Rng rng;
    rng.a = 20261206;
    ai::Range any;
    for (Cls &c : cls) {
        Card hole[2] = {{(uint8_t)c.hi, 0}, {(uint8_t)c.lo, (uint8_t)(c.suited ? 0 : 1)}};
        double e = 0;
        for (int k = 0; k < 40; k++) {
            e += ai::equity(hole, nullptr, 0, any, 1000, rng);
        }
        c.eq = e / 40;
    }
    std::vector<Cls> sorted = cls;
    std::sort(sorted.begin(), sorted.end(), [](const Cls &a, const Cls &b) {
        return a.eq > b.eq;
    });
    int t[13][13] = {};
    int above = 0;
    for (const Cls &c : sorted) {
        double mid = (above + c.combos / 2.0) / 1326.0;
        int v = (int)lround(mid * 200);
        if (c.hi == c.lo || c.suited) {
            t[c.hi - 2][c.lo - 2] = v;
        } else {
            t[c.lo - 2][c.hi - 2] = v;
        }
        above += c.combos;
    }
    printf("// Generated by test/host/poker_sim table (each starting hand against one random hand, 40000 finishes\n");
    printf("// each, seed 20261206). Do not edit.\n");
    printf("constexpr uint8_t PREFLOP_TOP[13][13] = {\n");
    for (int i = 0; i < 13; i++) {
        printf("    {");
        for (int j = 0; j < 13; j++) {
            printf("%3d%s", t[i][j], (j < 12) ? "," : "");
        }
        printf("},\n");
    }
    printf("};\n");
}

/* ---------- decision time ---------- */

// The fastest of three runs of the same decision (the same random numbers, so the same work): the work itself,
// without the other programs on the Mac.
template <typename F> static double time_us(const Game &v, const Rng &r, F f)
{
    double best = 1e9;
    for (int rep = 0; rep < 3; rep++) {
        Game x = v;
        x.rng = r;
        auto t0 = std::chrono::steady_clock::now();
        f(x);
        auto t1 = std::chrono::steady_clock::now();
        best = std::min(best, std::chrono::duration<double, std::micro>(t1 - t0).count());
    }
    return best;
}

static void timing()
{
    // Decisions from 3000 seeded hands of new against new: the mean, the 99th percentile and the slowest, per
    // street, and the old opponent's mean on the same spots.
    std::vector<double> t[4];
    double old_total = 0;
    long old_n = 0;
    Tally tally[2];
    for (int h = 0; h < 3000; h++) {
        Game g;
        g.tally[0] = tally[0];
        g.tally[1] = tally[1];
        g.rng.a = mix32(h + 1);
        g.dealer = h & 1;
        g.start_hand(true);
        Rng r0;
        Rng r1;
        r0.a = mix32(h * 7 + 3);
        r1.a = mix32(h * 7 + 5);
        int raises[2] = {0, 0};
        int street = 0;
        for (int guard = 0; (g.phase != Phase::OVER) && (guard < 200); guard++) {
            if (g.phase == Phase::RUNOUT) {
                g.runout();
                continue;
            }
            if (g.street != street) {
                street = g.street;
                raises[0] = raises[1] = 0;
            }
            int s = (g.phase == Phase::BOT) ? 1 : 0;
            Rng &rr = s ? r1 : r0;
            Game v = view_of(g, s, raises[s]);
            old_total += time_us(v, rr, [](Game &x) {
                bot_decide(x);
            });
            old_n++;
            t[g.street].push_back(time_us(v, rr, [](Game &x) {
                ai::decide(x);
            }));
            v.rng = rr;
            Decision d = ai::decide(v);
            rr = v.rng;
            if (!legal(g, s, raises[s], d)) {
                d.type = (g.to_call(s) > 0) ? Act::CALL : Act::CHECK;
            }
            if (d.type == Act::RAISE) {
                raises[s]++;
            }
            g.act(s, d.type, d.to);
        }
        tally[0] = g.tally[0];
        tally[1] = g.tally[1];
    }
    static const char *NAMES[4] = {"preflop", "flop", "turn", "river"};
    std::vector<double> all;
    for (int s = 0; s < 4; s++) {
        std::vector<double> &v = t[s];
        std::sort(v.begin(), v.end());
        double sum = 0;
        for (double x : v) {
            sum += x;
        }
        printf("new %-7s %6zu decisions, mean %6.1f us, 99th percentile %6.1f us, slowest %6.1f us\n", NAMES[s],
               v.size(), v.empty() ? 0 : sum / v.size(), v.empty() ? 0 : v[v.size() * 99 / 100],
               v.empty() ? 0 : v.back());
        all.insert(all.end(), v.begin(), v.end());
    }
    std::sort(all.begin(), all.end());
    double sum = 0;
    for (double x : all) {
        sum += x;
    }
    printf("new all     %6zu decisions, mean %6.1f us, 99th percentile %6.1f us, slowest %6.1f us\n", all.size(),
           sum / all.size(), all[all.size() * 99 / 100], all.back());
    printf("old all     %6ld decisions, mean %6.1f us (the same spots)\n", old_n, old_total / old_n);
}

int main(int argc, char **argv)
{
    if ((argc >= 2) && !strcmp(argv[1], "table")) {
        table();
        return 0;
    }
    if ((argc >= 2) && !strcmp(argv[1], "time")) {
        timing();
        return 0;
    }
    if ((argc >= 4) && !strcmp(argv[1], "match")) {
        Bot a;
        Bot b;
        if (!bot_of(argv[2], &a) || !bot_of(argv[3], &b)) {
            fprintf(stderr, "unknown bot\n");
            return 2;
        }
        int deals = (argc > 4) ? atoi(argv[4]) : 10000;
        uint32_t seed = (argc > 5) ? (uint32_t)strtoul(argv[5], nullptr, 10) : 1;
        header();
        Stats st = match(a, b, deals, seed);
        print_row(a, b, st, seed);
        static const char *WAYS[5] = {"A folds preflop", "A folds later", "B folds preflop", "B folds later",
            "showdown"};
        for (int k = 0; k < 5; k++) {
            printf("  %-16s %5.1f%% of hands, %+7.1f bb/100\n", WAYS[k], 100.0 * st.way_n[k] / st.hands, st.way[k]);
        }
        return 0;
    }
    if ((argc >= 2) && !strcmp(argv[1], "all")) {
        int deals = (argc > 2) ? atoi(argv[2]) : 10000;
        uint32_t seed = (argc > 3) ? (uint32_t)strtoul(argv[3], nullptr, 10) : 1;
        static const Bot BASE[] = {Bot::CALL, Bot::RAISE, Bot::RANDOM, Bot::ROCK};
        header();
        for (Bot who : {Bot::OLD, Bot::NEW}) {
            for (Bot b : BASE) {
                print_row(who, b, match(who, b, deals, seed), seed);
            }
            print_row(who, who, match(who, who, deals, seed), seed);
        }
        print_row(Bot::NEW, Bot::OLD, match(Bot::NEW, Bot::OLD, deals, seed), seed);
        return 0;
    }
    fprintf(stderr, "usage: poker_sim match <a> <b> [deals] [seed] | all [deals] [seed] | table | time\n");
    return 2;
}
