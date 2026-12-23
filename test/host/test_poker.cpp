// Poker: the hand evaluator, the table rules, the raise sizes, the opponent, the states and keys, the screen,
// the saved match, the pictures and the layout. Most checks compare with what the Poker prototype page itself
// does (poker_reference.inc, made from the page by poker_reference.js), so a port that drifts from the design
// fails here. With a folder argument it also saves each of the page's 21 states as a PNG, and the club; with a
// second argument, a raw 480x480 RGB565 felt picture (tools/felt_to_rgb565.py makes one from Sandy's felt, which
// stays out of git), the PNGs show the table with the felt as the board makes it.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include "poker_ai.hpp"
#include "poker_anim.hpp"
#include "poker_art.hpp"
#include "poker_bubble.hpp"
#include "poker_menu.hpp"
#include "poker_felt.hpp"
#include "poker_keys.hpp"
#include "poker_open.hpp"
#include "poker_layout.hpp"
#include "poker_rules.hpp"
#include "poker_save.hpp"
#include "poker_pile.hpp"
#include "poker_view.hpp"
#include "poker_wins.hpp"
#include "poker_render.hpp"
#include "poker_reference.inc"

using namespace poker;

static std::string app_source();

static int s_failures = 0;
static int s_checks = 0;

#define CHECK(cond, ...) do { s_checks++; if (!(cond)) { s_failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

extern "C" const lv_image_dsc_t poker_crown_60;
extern "C" const lv_font_t poker_font_bold_22, poker_font_bold_20, poker_font_bold_18, poker_font_black_20,
       poker_font_black_18, poker_font_black_28, poker_font_rank_34, poker_font_bold_24, poker_font_bold_26,
       poker_font_black_32;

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

/* ---------- helpers ---------- */

static Hand E(const char *s)
{
    Card c[7];
    int n = parse_cards(s, c, 7);
    if (n < 5) {
        printf("bad cards in a test: %s\n", s);
        return Hand();
    }
    return evaluate_best(c, n);
}

static std::string name_of(const char *s)
{
    char buf[64];
    hand_name(E(s), buf, sizeof(buf));
    return buf;
}

static std::string cards_text(const Card *c, int n)
{
    std::string s;
    for (int i = 0; i < n; i++) {
        if (i) {
            s += ' ';
        }
        s += rank_text(c[i].r);
        s += "shdc"[c[i].s];
    }
    return s;
}

static const char *phase_text(Phase p)
{
    switch (p) {
    case Phase::HERO: return "hero";
    case Phase::BOT: return "bot";
    case Phase::RUNOUT: return "runout";
    case Phase::OVER: return "over";
    default: return "idle";
    }
}

static std::string tab_class(const TabView &t)
{
    if (t.empty) {
        return "empty";
    }
    std::string c = (t.style == TabStyle::FOLD) ? "fold" : (t.style == TabStyle::RAISE) ? "raise" : "call";
    return t.off ? c + " off" : c;
}

// The same line as poker_reference.js's digest().
static std::string digest(const Game &g)
{
    char buf[512];
    const Player &a = g.p[0];
    const Player &b = g.p[1];
    std::string pk = "-";
    if (g.picker) {
        pk = std::to_string(g.pick) + "/";
        for (int i = 0; i < g.opts.n; i++) {
            pk += (i ? "," : "") + std::to_string(g.opts.o[i].to) + ":" + tag_text(g.opts.o[i].tag);
        }
    }
    std::string res = "-";
    if (g.result != Result::NONE) {
        res = result_text(g.result);
        if (g.result_amt >= 0) {
            res += " " + std::to_string(g.result_amt);
        }
    }
    std::string bm = g.bot_move[0] ? std::string(g.bot_move) + "@" + std::to_string(g.bot_move_street) : "-";
    KeyMap k = key_map(g);
    std::string tabs;
    for (int i = 0; i < 3; i++) {
        tabs += (i ? "," : "") + tab_class(k.tabs[i]) + ":" + (k.tabs[i].empty ? "" : k.tabs[i].text);
    }
    snprintf(buf, sizeof(buf), "%s|h%d|d%d|%d/%d|%d/%d|pot%d|cb%d|lr%d|st%d|%s|%s|%s|%s%s|%s|%s|%s|%s|%s|%s|%s",
             phase_text(g.phase), g.hand, g.dealer, a.chips, b.chips, a.bet, b.bet, g.pot, g.current_bet, g.last_raise,
             g.street, cards_text(g.board, g.board_n).c_str(), cards_text(a.cards, 2).c_str(),
             cards_text(b.cards, 2).c_str(), a.folded ? "F" : "", b.folded ? "f" : "", bm.c_str(), pk.c_str(),
             g.fold_arm ? "arm" : "", g.note, res.c_str(), g.match_over ? "over" : "", tabs.c_str());
    return buf;
}

// The page's tabs as the board shows them: after a match the board says Deal, like after a hand (Sandy,
// 2026-12-06: a finished match rolls straight into the next), where the page says Rematch.
static std::string board_deal(std::string s)
{
    for (size_t p = s.find("call:Rematch"); p != std::string::npos; p = s.find("call:Rematch")) {
        s.replace(p, strlen("call:Rematch"), "call:Deal");
    }
    return s;
}

static std::string card_view_text(const CardView &c)
{
    std::string s;
    if (c.kind == CardKind::BACK) {
        s = "back";
    } else if (c.kind == CardKind::COMM) {
        s = "comm";
    } else if (c.kind == CardKind::SLOT) {
        s = "slot";
    } else {
        s = std::string(rank_text(c.c.r)) + "shdc"[c.c.s];
    }
    if (c.win) {
        s += "+win";
    }
    if (c.dim) {
        s += "-dim";
    }
    return s;
}

static std::string bubble_text(const BubbleView &b)
{
    if (!b.shown) {
        return "-";
    }
    std::vector<std::string> cls;
    if (b.style == BubbleStyle::GOLD) {
        cls.push_back("gold");
    }
    if (b.style == BubbleStyle::RED) {
        cls.push_back("red");
    }
    if (b.style == BubbleStyle::BET) {
        cls.push_back("bet");
    }
    if (b.won) {
        cls.push_back("won");
    }
    if (b.wrap) {
        cls.push_back("wrap");
    }
    std::sort(cls.begin(), cls.end());
    std::string c;
    for (size_t i = 0; i < cls.size(); i++) {
        c += (i ? "." : "") + cls[i];
    }
    if (c.empty()) {
        c = "white";
    }
    return c + ":" + b.text + (b.sub[0] ? std::string("/") + b.sub : "");
}

// The same line as poker_reference.js's screenLine(), from the View.
static std::string screen_line(const View &v)
{
    std::string s = "tabs=";
    for (int i = 0; i < 3; i++) {
        std::string c = tab_class(v.tabs[i]);
        for (char &ch : c) {
            if (ch == ' ') {
                ch = '.';
            }
        }
        s += (i ? "," : "") + c + ":" + (v.tabs[i].empty ? "" : v.tabs[i].text);
    }
    s += ";chips=" + std::to_string(v.chips[1]) + "," + std::to_string(v.chips[0]) + ";cards=";
    std::vector<const CardView *> all = {&v.opp[0], &v.opp[1]};
    for (const CardView &c : v.board) {
        all.push_back(&c);
    }
    all.push_back(&v.me[0]);
    all.push_back(&v.me[1]);
    for (size_t i = 0; i < all.size(); i++) {
        s += (i ? "," : "") + card_view_text(*all[i]);
    }
    std::string pot = v.pot.word;
    if (v.pot.coin) {
        pot += std::string(pot.empty() ? "" : " ") + "(coin) " + std::to_string(v.pot.amount);
    }
    s += ";pot=" + pot;
    s += ";opp=" + bubble_text(v.opp_bubble);
    s += ";me=" + bubble_text(v.me_bubble);
    return s;
}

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

// Fires what the game waits for, as the app's timers do: the opponent's move, or the next street.
static void fire(Game &g)
{
    if (g.wait == Wait::BOT) {
        Game copy = g;
        Decision d = bot_decide(copy);
        g.apply_bot(d.type, d.to, copy.rng);
    } else if (g.wait == Wait::RUNOUT) {
        g.runout();
    }
}

// A key of the page's traces on the board's rules. Both fold at once facing a bet and ask first when checking is
// free; on the board a key other than First only takes the question back (Sandy, 2026-12-03), while the page
// lets Middle or Last act while it asks. So a page Middle or Last while it asks is that key twice here (the
// first takes the question back).
static bool page_press(Game &g, char k)
{
    Key key = (k == 'F' || k == 'f') ? Key::FIRST : (k == 'M' || k == 'm') ? Key::MIDDLE : Key::LAST;
    bool lp = k >= 'a';
    bool turn = (g.phase == Phase::HERO) && !g.picker;
    if (turn && g.fold_arm && (key != Key::FIRST) && !((key == Key::MIDDLE) && lp)) {
        g.press(key, lp);
        return g.press(key, lp);
    }
    return g.press(key, lp);
}

static Game seeded_match(uint32_t seed)
{
    Game g;
    g.rng.a = seed;
    g.new_match();
    return g;
}

/* ---------- 1. the hand evaluator ---------- */

static void test_evaluator()
{
    // Every category, lowest to highest, and its name.
    struct {
        const char *cards;
        int cat;
        const char *name;
    } CATS[] = {
        {"Ah Jd 9c 6s 3h", HIGH_CARD, "Ace high"},
        {"Ah Ad 9c 6s 3h", PAIR, "Pair of Aces"},
        {"Ah Ad 9c 9s 3h", TWO_PAIR, "Two pair, Aces and Nines"},
        {"7h 7d 7c 6s 3h", THREE, "Three Sevens"},
        {"5h 6d 7c 8s 9h", STRAIGHT, "Straight, Nine high"},
        {"2h 7h 9h Jh Kh", FLUSH, "Flush, King high"},
        {"Qh Qd Qc 7s 7h", FULL_HOUSE, "Full house, Queens over Sevens"},
        {"3h 3d 3c 3s 2h", FOUR, "Four Threes"},
        {"5c 6c 7c 8c 9c", STRAIGHT_FLUSH, "Straight flush, Nine high"},
        {"As Ks Qs Js 10s", STRAIGHT_FLUSH, "Royal flush"},
    };
    uint32_t last = 0;
    for (const auto &c : CATS) {
        Hand h = E(c.cards);
        CHECK(h.cat == c.cat, "%s is category %d, got %d", c.cards, c.cat, h.cat);
        CHECK(name_of(c.cards) == c.name, "%s is named \"%s\", got \"%s\"", c.cards, c.name, name_of(c.cards).c_str());
        CHECK(h.score >= last, "%s ranks at or above the category before it", c.cards);
        last = h.score;
    }
    // The page's own self check, case by case.
    auto gt = [](const char *a, const char *b) { return E(a).score > E(b).score; };
    int page = 0;
    page += gt("As Ks Qs Js 10s", "Kh Qh Jh 10h 9h");
    page += name_of("As Ks Qs Js 10s") == "Royal flush";
    page += (E("Ah 2d 3c 4s 5h").cat == STRAIGHT) && (E("Ah 2d 3c 4s 5h").tb[0] == 5);
    page += gt("2h 3d 4c 5s 6h", "Ah 2d 3c 4s 5h");
    page += E("Kh Ad 2c 3s 4h").cat == HIGH_CARD;
    page += gt("2h 7h 9h Jh Kh", "9c 10d Jh Qs Kc");
    page += gt("Qh Qd Qc 7s 7h", "Ah Kh 9h 5h 2h");
    page += gt("3h 3d 3c 3s 2h", "Ah Ad Ac Ks Kh");
    page += gt("5h 5d 5c 2s 9h", "Ah Ad Kc Ks Qh");
    page += gt("Kh Kd 7c 7s Ah", "Ks Kc 7h 7d Qh");
    page += gt("Ah Ad 4c 6s 9h", "Kh Kd Qc Js 9d");
    page += name_of("Qh Qd Qc 7s 7h") == "Full house, Queens over Sevens";
    page += E("9h 10d Jh Qh Kc 2h 5h").cat == FLUSH;
    page += (name_of("Ah Ad Kc Ks Qh Qd 2c") == "Two pair, Aces and Kings") && (E("Ah Ad Kc Ks Qh Qd 2c").tb[2] == 12);
    page += E("2c 3d 10h Jh Qs Kd Ac").score == E("4c 5d 10h Jh Qs Kd Ac").score;
    CHECK(page == REF_SELF_CHECK, "the page's %d self checks pass, %d did", REF_SELF_CHECK, page);

    // Kickers.
    CHECK(gt("Ah Ad Kc 6s 3h", "As Ac Qc 6d 3d"), "pair of Aces: a King kicker beats a Queen");
    CHECK(gt("Ah Ad Kc 7s 3h", "As Ac Kd 6d 3d"), "pair of Aces, King: the third kicker decides");
    CHECK(gt("Ah Kd 9c 6s 4h", "As Kc 9d 6d 3d"), "high card goes to the fifth card");
    CHECK(gt("Kh Kd Kc Ah 2s", "Ks Kd Kc Qh Js"), "three Kings: the Ace kicker wins");
    CHECK(gt("9h 9d 9c 9s Ah", "9h 9d 9c 9s Kh"), "four of a kind: the kicker decides");
    CHECK(gt("Ah Jh 9h 6h 3h", "Ad Jd 9d 6d 2d"), "flush against flush: the lowest card decides");
    CHECK(gt("Kh Kd Kc 2s 2h", "Qh Qd Qc As Ah"), "full house: the three decide first");
    CHECK(gt("Kh Kd Qc Qs 3h", "Kc Ks Jc Js Ah"), "two pair: the second pair before the kicker");

    // Ties and splits.
    CHECK(E("Ah Kd 9c 6s 3h").score == E("As Kc 9d 6d 3c").score, "the same ranks in other suits tie");
    CHECK(E("2c 3d As Ks Qs Js 10s").score == E("4h 6c As Ks Qs Js 10s").score, "a royal flush on the board splits");
    CHECK(E("2c 2d Ah Kh Qh Jh 9c").score < E("3c 3d Ah Kh Qh Jh 9c").score, "a pocket pair plays: no split");

    // The wheel.
    Hand wheel = E("Ah 2d 3c 4s 5h");
    CHECK((wheel.cat == STRAIGHT) && (wheel.tb[0] == 5), "A 2 3 4 5 is a Five high straight");
    CHECK(name_of("Ah 2d 3c 4s 5h") == "Straight, Five high", "the wheel's name");
    CHECK(gt("2h 3d 4c 5s 6h", "Ah 2d 3c 4s 5h"), "a Six high straight beats the wheel");
    CHECK(gt("Ah 2d 3c 4s 5h", "Ah Kd 9c 6s 3h"), "the wheel beats Ace high");
    CHECK(E("Ah 2h 3h 4h 5h").cat == STRAIGHT_FLUSH, "a suited wheel is a straight flush");
    CHECK(name_of("Ah 2h 3h 4h 5h") == "Straight flush, Five high", "the steel wheel's name");
    CHECK(E("Kh Ad 2c 3s 4h").cat == HIGH_CARD, "K A 2 3 4 does not wrap around");
    CHECK(E("Qh Kd Ac 2s 3h").cat == HIGH_CARD, "Q K A 2 3 does not wrap around");
    CHECK(E("Ac 2d 3h 4s 5c 6d Kh").tb[0] == 6, "seven cards: the higher straight beats the wheel");

    // Seven cards: the best five, and which five.
    Hand seven = E("9h 10d Jh Qh Kc 2h 5h");
    CHECK(seven.cat == FLUSH, "the flush is found over the straight");
    int hearts = 0;
    for (const Card &c : seven.cards) {
        hearts += (c.s == HEARTS);
    }
    CHECK(hearts == 5, "the five cards are the five hearts");
    char sn[32];
    short_name(E("Qh Qd Qc 7s 7h"), sn, sizeof(sn));
    CHECK(!strcmp(sn, "Full house"), "short name: Full house");
    short_name(E("As Ks Qs Js 10s"), sn, sizeof(sn));
    CHECK(!strcmp(sn, "Royal flush"), "short name: Royal flush");
    short_name(E("Ah Ad 9c 6s 3h"), sn, sizeof(sn));
    CHECK(!strcmp(sn, "Pair of Aces"), "short name: Pair of Aces");
    printf("ok   evaluator: every category and name, kickers, ties and splits, the wheel, seven cards\n");
}

/* ---------- 2. the table rules ---------- */

static void test_betting()
{
    // Blinds: the button posts 10 and acts first before the flop; the other player posts 20.
    for (uint32_t seed = 1; seed <= 20; seed++) {
        Game g = seeded_match(seed);
        int d = g.dealer;
        CHECK((g.p[d].bet == SB) && (g.p[1 - d].bet == BB), "seed %u: the button posts 10, the other 20", seed);
        CHECK((g.p[d].chips == START - SB) && (g.p[1 - d].chips == START - BB), "seed %u: 500 each before the blinds", seed);
        CHECK(g.to_act == d, "seed %u: the button acts first before the flop", seed);
        CHECK(g.phase == ((d == 0) ? Phase::HERO : Phase::BOT), "seed %u: your turn or the opponent's", seed);
        CHECK(g.chips_on_table() == TOTAL, "seed %u: 1000 chips on the table", seed);
    }
    // After the flop the player off the button acts first, and the button changes every hand.
    {
        Game g = seeded_match(5);
        while (g.dealer != 0) {
            g = seeded_match(g.rng.a + 1);
        }
        CHECK(g.phase == Phase::HERO, "you have the button: you act first");
        g.press(Key::MIDDLE, false);  // call 10
        CHECK(g.phase == Phase::BOT, "the big blind gets its option");
        g.apply_bot(Act::CHECK, 0, g.rng);
        CHECK((g.street == 1) && (g.board_n == 3), "both matched: the flop");
        CHECK(g.to_act == 1 && g.phase == Phase::BOT, "the player off the button acts first after the flop");
        CHECK((g.pot == 40) && (g.current_bet == 0) && (g.p[0].bet == 0), "the bets go into the pot");
        int dealer = g.dealer;
        g.apply_bot(Act::RAISE, 40, g.rng);
        g.press(Key::FIRST, false);  // facing a bet, one First folds at once
        CHECK((g.phase == Phase::OVER) && (g.result == Result::YOU_LOSE) && (g.result_amt == 80),
              "you fold: the opponent takes the 80 pot (40 and its bet of 40)");
        g.press(Key::MIDDLE, false);
        CHECK(g.dealer == 1 - dealer, "the next hand moves the button");
        CHECK(g.hand == 2, "hand 2");
    }
    // The minimum raise: the last raise's size, never under the big blind; a re-raise must match it.
    {
        Game g;
        g.phase = Phase::HERO;
        g.street = 1;
        g.pot = 40;
        g.p[0].chips = 480;
        g.p[1].chips = 400;
        g.p[1].bet = 80;
        g.current_bet = 80;
        g.last_raise = 80;
        RaiseOptions o = g.raise_options(0);
        CHECK(o.o[0].to == 160 && o.o[0].tag == Tag::MIN_RAISE, "facing a bet of 80: the minimum raise is to 160, got %d",
              o.o[0].to);
        g.last_raise = 10;
        o = g.raise_options(0);
        CHECK(o.o[0].to == 100, "a raise is never smaller than the big blind: to 100, got %d", o.o[0].to);
        g.last_raise = 80;
        g.act(0, Act::RAISE, 200);
        CHECK(g.last_raise == 120 && g.current_bet == 200, "raising 80 to 200 makes 120 the size to match");
        CHECK(!g.p[1].acted, "a raise reopens the action for the other player");
    }
    // A short stack: the blinds and calls are capped at what a player has.
    {
        Game g;
        g.p[0].chips = 15;
        g.p[1].chips = TOTAL - 15;
        g.hand = 3;
        g.dealer = 1;  // you are the big blind with 15 chips
        g.start_hand(true);
        CHECK(g.p[0].bet == 15 && g.p[0].chips == 0, "a 15 chip stack posts all of it as the big blind");
        // The button (10 in) only needs to call 5; it is then all in against an all in player: run out.
        CHECK(g.to_call(1) == 5, "the button calls 5 more, got %d", g.to_call(1));
        g.apply_bot(Act::CALL, 0, g.rng);
        CHECK(g.phase == Phase::RUNOUT && g.reveal, "all in and called: both hands turn up and the board runs out");
        int steps = 0;
        while (g.phase == Phase::RUNOUT && steps++ < 10) {
            CHECK(g.wait == Wait::RUNOUT, "the run out waits between streets");
            g.runout();
        }
        CHECK(g.phase == Phase::OVER && g.board_n == 5 && g.showdown, "the run out ends in a showdown");
        CHECK(g.chips_on_table() == TOTAL, "no chips made or lost in a run out");
    }
    // Uncalled chips go back: an all in for more than the other player has.
    {
        Game g;
        g.phase = Phase::HERO;
        g.street = 1;
        g.board_n = 3;
        parse_cards("2c 7d 9h", g.board, 3);
        parse_cards("Ah Ad", g.p[0].cards, 2);
        parse_cards("Kh Kd", g.p[1].cards, 2);
        g.deck_n = 0;
        for (int i = 0; i < 52; i++) {
            Card c = full_deck(i);
            bool used = false;
            for (const Card &u : {g.board[0], g.board[1], g.board[2], g.p[0].cards[0], g.p[0].cards[1],
                                  g.p[1].cards[0], g.p[1].cards[1]}) {
                used = used || same(u, c);
            }
            if (!used) {
                g.deck[g.deck_n++] = c;
            }
        }
        g.pot = 100;
        g.p[0].chips = 600;
        g.p[1].chips = 300;
        g.dealer = 1;
        g.to_act = 0;
        RaiseOptions o = g.raise_options(0);
        CHECK(o.o[o.n - 1].to == 300 && o.o[o.n - 1].tag == Tag::THEIR_ALL_IN,
              "with 600 against 300 the biggest raise is their all in, 300");
        g.act(0, Act::RAISE, 300);
        g.apply_bot(Act::CALL, 0, g.rng);
        CHECK(g.phase == Phase::RUNOUT, "their all in called: run out");
        CHECK(g.pot == 700 && g.p[0].chips == 300, "the pot is 700 and you keep 300");
        // A call for more than a player has goes all in for less, and the rest comes back.
        Game h;
        h.phase = Phase::BOT;
        h.street = 1;
        h.pot = 40;
        h.p[0].chips = 0;
        h.p[0].bet = 460;
        h.p[1].chips = 200;
        h.current_bet = 460;
        h.board_n = 3;
        h.board[0] = full_deck(0);
        h.board[1] = full_deck(1);
        h.board[2] = full_deck(2);
        h.p[0].cards[0] = full_deck(3);
        h.p[0].cards[1] = full_deck(4);
        h.p[1].cards[0] = full_deck(5);
        h.p[1].cards[1] = full_deck(6);
        h.deck_n = 0;
        for (int i = 7; i < 52; i++) {
            h.deck[h.deck_n++] = full_deck(i);
        }
        CHECK(h.to_call(1) == 200, "the call is capped at the 200 the opponent has");
        h.apply_bot(Act::CALL, 0, h.rng);
        CHECK(h.p[0].chips == 260 && h.pot == 440, "the 260 nobody could call go back: you have 260, the pot 440 (got %d, %d)",
              h.p[0].chips, h.pot);
    }
    // A split pot: half each in tens, the odd chips to the player off the button.
    {
        Game g;
        g.dealer = 0;
        g.pot = 130;
        g.street = 3;
        g.board_n = 5;
        parse_cards("As Ks Qs Js 10s", g.board, 5);
        parse_cards("2c 3d", g.p[0].cards, 2);
        parse_cards("4h 6c", g.p[1].cards, 2);
        g.p[0].chips = 435;
        g.p[1].chips = 435;
        g.do_showdown();
        CHECK(g.result == Result::SPLIT && g.result_amt == 60, "130 splits as 60 each");
        CHECK(g.p[0].chips == 495 && g.p[1].chips == 505, "the odd 10 goes to the player off the button");
        CHECK(g.winners == 3, "both win");
    }
    // Chips are never made or lost, over many seeded matches, and every match ends with one player out.
    int ended = 0;
    for (uint32_t seed = 1; seed <= 60; seed++) {
        Game g = seeded_match(seed * 977);
        uint32_t k = seed;
        int presses = 0;
        bool ok = true;
        while (presses++ < 3000 && !(g.phase == Phase::OVER && g.match_over)) {
            if (g.wait != Wait::NONE) {
                fire(g);
            } else {
                k = k * 1103515245 + 12345;
                int x = (k >> 16) % 10;
                Key key = (x < 6) ? Key::MIDDLE : (x < 8) ? Key::LAST : Key::FIRST;
                g.press(key, (x == 7));
            }
            ok = ok && (g.chips_on_table() == TOTAL);
        }
        CHECK(ok, "seed %u: 1000 chips on the table at every step", seed);
        ended += g.match_over;
    }
    CHECK(ended >= 50, "most seeded matches run to the end (%d of 60)", ended);
    printf("ok   betting: blinds, the button, the minimum raise, short stacks, uncalled chips, splits, chips kept\n");
}

/* ---------- 3. the raise sizes ---------- */

static void test_raise_sizes()
{
    // Facing a bet of 40 into 80 with 540 against 380 (mockup 4): min, ½ to 2x pot after the call, their all in.
    Game g = mock_game(REF_MOCKS[3]);
    RaiseOptions o = g.raise_options(0);
    const int want_to[] = {80, 120, 160, 200, 280, 360, 380};
    const Tag want_tag[] = {Tag::MIN_RAISE, Tag::HALF_POT, Tag::THREE_QUARTER_POT, Tag::POT, Tag::POT_AND_HALF,
                            Tag::TWO_POT, Tag::THEIR_ALL_IN
                           };
    CHECK(o.n == 7, "seven sizes, got %d", o.n);
    for (int i = 0; i < 7 && i < o.n; i++) {
        CHECK(o.o[i].to == want_to[i] && o.o[i].tag == want_tag[i], "size %d: to %d (%s), got %d (%s)", i, want_to[i],
              tag_text(want_tag[i]), o.o[i].to, tag_text(o.o[i].tag));
    }
    // Nothing bet yet: Bet, and the first size is the minimum bet of 20.
    Game c = mock_game(REF_MOCKS[2]);
    o = c.raise_options(0);
    CHECK(o.o[0].to == 20 && o.o[0].tag == Tag::MIN_BET, "an open street starts at the minimum bet of 20");
    char label[32];
    c.raise_label(0, o.o[1], label, sizeof(label));
    CHECK(!strcmp(label, "Bet 40"), "an open street says Bet, got %s", label);
    g.raise_label(0, o.o[1], label, sizeof(label));
    CHECK(!strncmp(label, "Raise to ", 9), "facing a bet says Raise to, got %s", label);
    g.raise_tab(0, RaiseOption{120, Tag::HALF_POT}, label, sizeof(label));
    CHECK(!strcmp(label, "To 120"), "the Middle tab says To 120, got %s", label);
    // Your own all in is named so.
    Game a = c;
    a.p[1].chips = 900;
    a.p[0].chips = 100;
    o = a.raise_options(0);
    CHECK(o.o[o.n - 1].to == 100 && o.o[o.n - 1].tag == Tag::ALL_IN, "the last size is your all in");
    a.raise_label(0, o.o[o.n - 1], label, sizeof(label));
    CHECK(!strcmp(label, "All in 100"), "All in 100, got %s", label);
    a.raise_tab(0, o.o[o.n - 1], label, sizeof(label));
    CHECK(!strcmp(label, "All in"), "the tab says All in, got %s", label);
    // Sizes under the minimum are left out, sizes past what the other can call too; none when they are all in.
    Game b = mock_game(REF_MOCKS[3]);
    b.last_raise = 200;
    o = b.raise_options(0);
    CHECK(o.o[0].to == 240 && o.o[1].to == 280, "with a 200 minimum, ½ to pot are left out: %d, %d", o.o[0].to, o.o[1].to);
    b.p[1].chips = 0;
    CHECK(b.raise_options(0).n == 0, "no raise against an all in player");
    Game n = mock_game(REF_MOCKS[3]);
    n.p[0].chips = 40;
    CHECK(n.raise_options(0).n == 0, "no raise when the call takes every chip");
    // Each size is a multiple of 10, increasing.
    for (uint32_t seed = 1; seed <= 200; seed++) {
        Game m = seeded_match(seed);
        if (m.phase != Phase::HERO) {
            continue;
        }
        RaiseOptions r = m.raise_options(0);
        for (int i = 1; i < r.n; i++) {
            CHECK(r.o[i].to > r.o[i - 1].to, "seed %u: sizes increase", seed);
        }
    }
    // The picker steps: Last up, First down, Last held jumps to all in, First held backs out.
    Game p = mock_game(REF_MOCKS[3]);
    p.press(Key::LAST, false);
    CHECK(p.picker && p.pick == 0, "Last opens the sizes at the smallest");
    p.press(Key::LAST, false);
    p.press(Key::LAST, false);
    CHECK(p.pick == 2, "Last twice: the third size");
    p.press(Key::FIRST, false);
    CHECK(p.pick == 1, "First: one smaller");
    p.press(Key::LAST, true);
    CHECK(p.pick == p.opts.n - 1, "Last held: the largest");
    p.press(Key::LAST, false);
    CHECK(p.pick == p.opts.n - 1, "Last on the largest stays");
    p.press(Key::FIRST, true);
    CHECK(!p.picker, "First held backs out");
    p.press(Key::LAST, true);
    CHECK(p.picker && p.pick == p.opts.n - 1, "Last held from your turn opens at the largest");
    p.press(Key::FIRST, true);
    p.press(Key::LAST, false);
    p.press(Key::FIRST, false);
    CHECK(!p.picker, "First on the smallest backs out");
    p.press(Key::LAST, false);
    p.press(Key::LAST, false);
    int to = p.opts.o[1].to;
    p.press(Key::MIDDLE, false);
    CHECK(!p.picker && p.current_bet == to && p.phase == Phase::BOT, "Middle confirms the gold size: raise to %d", to);
    printf("ok   raise sizes: min, ½, ¾, pot, 1½, 2x, all in; left out sizes; labels; the picker's keys\n");
}

/* ---------- 4. the opponent ---------- */

static void test_opponent()
{
    int n = 0;
    for (const RefDecision &r : REF_DECISIONS) {
        Game g = mock_game(REF_MOCKS[r.mock - 1]);
        g.rng.a = r.seed;
        Game copy = g;
        Decision d = bot_decide(copy);
        g.apply_bot(d.type, d.to, copy.rng);
        std::string got = digest(g);
        CHECK(got == board_deal(r.digest), "mockup %d, seed %u: the page's opponent did\n  %s\nthis one did\n  %s", r.mock, r.seed,
              r.digest, got.c_str());
        n++;
    }
    CHECK(n == 80, "80 decisions from the page, got %d", n);
    // The same seed gives the same decision; it does not depend on anything but the game and the seed.
    Game g = mock_game(REF_MOCKS[6]);
    g.rng.a = 77;
    Game c1 = g;
    Game c2 = g;
    Decision d1 = bot_decide(c1);
    Decision d2 = bot_decide(c2);
    CHECK(d1.type == d2.type && d1.to == d2.to && c1.rng.a == c2.rng.a, "a seeded decision repeats");
    // A sure winner raises, a hopeless hand facing a big bet folds.
    Game strong = mock_game(REF_MOCKS[6]);
    parse_cards("Kc Ks", strong.p[1].cards, 2);  // three Kings on Kh 7c 2d 9s
    int raises = 0;
    for (uint32_t s = 1; s <= 30; s++) {
        Game x = strong;
        x.rng.a = s;
        raises += (bot_decide(x).type == Act::RAISE);
    }
    CHECK(raises >= 25, "three Kings raises almost always (%d of 30)", raises);
    Game weak = mock_game(REF_MOCKS[6]);
    parse_cards("3h 4c", weak.p[1].cards, 2);
    weak.current_bet = 300;
    weak.p[0].bet = 300;
    weak.p[0].chips = 160;
    int folds = 0;
    for (uint32_t s = 1; s <= 30; s++) {
        Game x = weak;
        x.rng.a = s;
        folds += (bot_decide(x).type == Act::FOLD);
    }
    CHECK(folds >= 25, "3 4 offsuit facing a 300 bet folds (%d of 30)", folds);
    // At most two raises a street.
    Game cap = strong;
    cap.street_raises = 2;
    for (uint32_t s = 1; s <= 10; s++) {
        Game x = cap;
        x.rng.a = s;
        CHECK(bot_decide(x).type != Act::RAISE, "no third raise in a street (seed %u)", s);
    }
    // How long 300 random finishes take here (the board logs its own).
    auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < 20; i++) {
        Game x = mock_game(REF_MOCKS[6]);
        x.rng.a = i + 1;
        bot_decide(x);
    }
    double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / 20;
    printf("ok   opponent: 80 decisions match the page for 40 seeds, strong raises, weak folds, two raises a street "
           "(%.2f ms a decision on the Mac)\n", ms);
}

/* ---------- 4b. the board's opponent (poker_ai.hpp) ---------- */

// A spot for the opponent to act in: its cards, yours, the board, the pot from earlier streets, this street's
// bets, the chips behind and the dealer. you_acted: you already checked or bet on this street.
static Game ai_spot(const char *opp, const char *you, const char *board, int pot, int you_bet, int opp_bet,
                    int you_chips, int opp_chips, int dealer, bool you_acted)
{
    Game g;
    parse_cards(opp, g.p[1].cards, 2);
    parse_cards(you, g.p[0].cards, 2);
    g.board_n = board[0] ? parse_cards(board, g.board, 5) : 0;
    g.street = (g.board_n == 0) ? 0 : g.board_n - 2;
    g.pot = pot;
    g.p[0].bet = you_bet;
    g.p[1].bet = opp_bet;
    g.p[0].chips = you_chips;
    g.p[1].chips = opp_chips;
    g.p[0].acted = you_acted;
    g.dealer = dealer;
    g.current_bet = std::max(you_bet, opp_bet);
    g.last_raise = std::max(BB, you_bet - opp_bet);
    g.phase = Phase::BOT;
    g.to_act = 1;
    g.hand = 1;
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
    return g;
}

static int count_acts(const Game &spot, Act type, int seeds)
{
    int n = 0;
    for (int s = 1; s <= seeds; s++) {
        Game x = spot;
        x.rng.a = (uint32_t)s * 7919u;
        n += (ai_decide(x).type == type);
    }
    return n;
}

// True when d is a move player i may make in g (a raise only to one of the offered sizes, never a third a street).
static bool ai_legal(const Game &g, int i, const Decision &d)
{
    int tc = g.to_call(i);
    if (d.type == Act::CHECK) {
        return tc == 0;
    }
    if (d.type == Act::CALL) {
        return tc > 0;
    }
    if (d.type == Act::FOLD) {
        return true;
    }
    if (g.street_raises >= 2) {
        return false;
    }
    RaiseOptions o = g.raise_options(i);
    for (int k = 0; k < o.n; k++) {
        if (o.o[k].to == d.to) {
            return true;
        }
    }
    return false;
}

static void test_ai()
{
    // The fast evaluator gives evaluate_best's score for every hand of 5, 6 and 7 cards tried.
    Rng r;
    r.a = 4242;
    int same_scores = 0;
    int tried = 0;
    for (int k = 0; k < 300000; k++) {
        Card deck[52];
        for (int i = 0; i < 52; i++) {
            deck[i] = full_deck(i);
        }
        int n = 5 + (k % 3);
        for (int j = 0; j < n; j++) {
            int x = j + ai::below(r, 52 - j);
            std::swap(deck[j], deck[x]);
        }
        tried++;
        same_scores += (ai::score(deck, n) == evaluate_best(deck, n).score);
    }
    CHECK(same_scores == tried, "the fast evaluator matches evaluate_best on %d of %d hands", same_scores, tried);
    Card h[7];
    parse_cards("As 2d 3c 4h 5s Kd Kc", h, 7);
    CHECK(ai::score(h, 7) == evaluate_best(h, 7).score && (ai::score(h, 7) >> 20) == STRAIGHT, "the wheel");
    parse_cards("Ah Kh Qh Jh 10h 9h 8h", h, 7);
    CHECK((ai::score(h, 7) >> 20) == STRAIGHT_FLUSH && ((ai::score(h, 7) >> 16) & 15) == 14, "a royal flush");

    // The starting hands: Aces first, 3 2 offsuit last, suited above offsuit.
    auto top = [](const char *s) {
        Card c[2];
        parse_cards(s, c, 2);
        return ai::top_share(c[0], c[1]);
    };
    CHECK(top("As Ad") < 0.01f && top("Ks Kd") < top("8s 8d"), "Aces are the best start, Kings above eights");
    CHECK(top("3s 2d") > 0.98f, "3 2 offsuit is the worst start (%.3f)", top("3s 2d"));
    CHECK(top("As Ks") < top("As Kd") && top("7h 6h") < top("7h 6d"), "suited above offsuit");
    CHECK(top("Ks Qd") == top("Qc Kh"), "the order of the two cards does not matter");

    // A trash hand folds to a big bet: 7 2 offsuit, nothing on the flop, a pot sized bet.
    Game trash = ai_spot("7c 2d", "Ah Kd", "Qs 9h 4c", 200, 200, 0, 300, 300, 0, true);
    int folds = count_acts(trash, Act::FOLD, 40);
    CHECK(folds >= 39, "7 2 offsuit folds to a pot sized bet on the flop (%d of 40)", folds);
    // And to an all in before the flop.
    Game shove = ai_spot("7c 2d", "Ah Kd", "", 0, 500, 20, 0, 480, 1, true);
    folds = count_acts(shove, Act::FOLD, 40);
    CHECK(folds >= 39, "7 2 offsuit folds to an all in before the flop (%d of 40)", folds);

    // A clearly good price is called: second pair on the river, a bet of 20 into 400 (it needs 4 % to win).
    Game cheap = ai_spot("9c 8d", "Ah Kd", "Ks 9h 4c 2d 3s", 400, 20, 0, 280, 300, 0, true);
    int calls = count_acts(cheap, Act::CALL, 40) + count_acts(cheap, Act::RAISE, 40);
    CHECK(calls == 40, "second pair calls a 20 bet into 400 on the river (%d of 40)", calls);
    // A draw calls a small bet on the flop: the flush draw against half the pot.
    Game draw = ai_spot("Ah 5h", "Kd Qc", "Kh 9h 2c", 120, 40, 0, 400, 440, 1, true);
    int stays = count_acts(draw, Act::CALL, 40) + count_acts(draw, Act::RAISE, 40);
    CHECK(stays >= 38, "the nut flush draw stays against a third of the pot (%d of 40)", stays);

    // A sure winner bets when checked to, and raises a bet.
    Game nuts = ai_spot("Kc Ks", "Ad Qd", "Kh 7c 2d 9s", 160, 0, 0, 380, 460, 1, true);
    int bets = count_acts(nuts, Act::RAISE, 40);
    CHECK(bets >= 30, "three Kings bets when checked to (%d of 40)", bets);
    Game nuts_bet = ai_spot("Kc Ks", "Ad Qd", "Kh 7c 2d 9s", 160, 80, 0, 300, 460, 0, true);
    int raises = count_acts(nuts_bet, Act::RAISE, 40);
    CHECK(raises >= 30, "three Kings raises a half pot bet (%d of 40)", raises);
    // Its bets follow the pot: a bet with three Kings is between half the pot and the pot.
    {
        Game x = nuts;
        for (uint32_t s = 1; s <= 40; s++) {
            x = nuts;
            x.rng.a = s;
            Decision d = ai_decide(x);
            if (d.type == Act::RAISE) {
                CHECK(d.to >= 80 && d.to <= 160, "a bet of %d into 160 (seed %u)", d.to, s);
            }
        }
    }
    // Never a third raise in a street.
    Game cap = nuts_bet;
    cap.street_raises = 2;
    CHECK(count_acts(cap, Act::RAISE, 30) == 0, "no third raise in a street");

    // It bluffs now and then, but not always: air on the river, checked to, in position.
    Game air = ai_spot("6c 5d", "Ah Kd", "Ks Qh 9c 2d 2s", 200, 0, 0, 400, 400, 1, true);
    int bluffs = count_acts(air, Act::RAISE, 400);
    CHECK(bluffs >= 20 && bluffs <= 120, "air bluffs the river now and then (%d of 400)", bluffs);
    // Against someone who never folds it bluffs less.
    Game air_sticky = air;
    air_sticky.tally[0] = {100, 20, 60, 1};
    int sticky_bluffs = count_acts(air_sticky, Act::RAISE, 400);
    CHECK(sticky_bluffs * 2 < bluffs, "fewer bluffs against someone who never folds (%d of 400, %d otherwise)",
          sticky_bluffs, bluffs);
    // A bet means less from someone who raises all the time: top pair raises a big river bet instead of calling.
    Game medium = ai_spot("Qd 10c", "Ah Kd", "Qs 8h 4c 2d 3s", 200, 200, 0, 200, 400, 0, true);
    Game vs_tight = medium;
    vs_tight.tally[0] = {100, 10, 50, 20};
    Game vs_wild = medium;
    vs_wild.tally[0] = {100, 80, 50, 20};
    int folds_tight = count_acts(vs_tight, Act::FOLD, 60);
    int folds_wild = count_acts(vs_wild, Act::FOLD, 60);
    int raises_tight = count_acts(vs_tight, Act::RAISE, 60);
    int raises_wild = count_acts(vs_wild, Act::RAISE, 60);
    CHECK(folds_wild <= folds_tight && raises_wild > raises_tight, "top pair facing a pot sized river bet raises more "
          "and folds no more against a wild bettor (raises %d, folds %d of 60; against a tight one raises %d, folds %d)",
          raises_wild, folds_wild, raises_tight, folds_tight);

    // The same game and seed give the same decision and leave the same random state.
    Game a = nuts;
    Game b = nuts;
    a.rng.a = b.rng.a = 99;
    Decision da = ai_decide(a);
    Decision db = ai_decide(b);
    CHECK(da.type == db.type && da.to == db.to && a.rng.a == b.rng.a, "a seeded decision repeats");

    // Seeded matches with your moves at random: every one of its moves is legal, and a match plays out the
    // same twice.
    int moves = 0;
    int bad = 0;
    std::string first_run;
    for (int run = 0; run < 2; run++) {
        std::string trace;
        for (uint32_t seed = 1; seed <= 60; seed++) {
            Game g = seeded_match(seed * 131);
            Rng you;
            you.a = seed;
            for (int step = 0; (step < 3000) && !(g.phase == Phase::OVER && g.match_over); step++) {
                if (g.phase == Phase::OVER) {
                    g.press(Key::MIDDLE, false);
                } else if (g.phase == Phase::BOT) {
                    Game copy = g;
                    Decision d = ai_decide(copy);
                    moves++;
                    if (!ai_legal(g, 1, d)) {
                        bad++;
                    }
                    g.apply_bot(d.type, d.to, copy.rng);
                } else if (g.phase == Phase::RUNOUT) {
                    g.runout();
                } else {
                    int tc = g.to_call(0);
                    RaiseOptions o = g.raise_options(0);
                    int k = ai::below(you, 10);
                    if ((k < 2) && (tc > 0)) {
                        g.act(0, Act::FOLD);
                    } else if ((k >= 7) && (o.n > 0)) {
                        g.act(0, Act::RAISE, o.o[ai::below(you, o.n)].to);
                    } else {
                        g.act(0, (tc > 0) ? Act::CALL : Act::CHECK);
                    }
                }
                CHECK(g.chips_on_table() == TOTAL, "the chips add up (seed %u)", seed);
            }
            trace += digest(g) + "\n";
        }
        if (run == 0) {
            first_run = trace;
        } else {
            CHECK(trace == first_run, "60 seeded matches play out the same twice");
        }
    }
    CHECK(bad == 0, "%d of %d moves were not legal", bad, moves);

    // Your moves are counted for its read, and a new match starts the count again.
    Game t = seeded_match(5);
    while (t.phase != Phase::HERO) {
        fire(t);
    }
    Tally before = t.tally[0];
    int tc = t.to_call(0);
    t.act(0, (tc > 0) ? Act::CALL : Act::CHECK);
    CHECK(t.tally[0].acts == before.acts + 1 && t.tally[0].raises == before.raises &&
          t.tally[0].faced == before.faced + ((tc > 0) ? 1 : 0), "a call or check counts as a move");
    t.new_match();
    CHECK(t.tally[0].acts == 0 && t.tally[1].acts == 0, "a new match starts the count again");

    // The board plays this opponent.
    std::string app = app_source();
    CHECK(app.find("ai_decide(s_think.work)") != std::string::npos && app.find("bot_decide(") == std::string::npos,
          "the app plays ai_decide, not the page's opponent");

    // How long a decision takes here, against the page's opponent on the same spots.
    auto time_of = [](bool fresh) {
        auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < 200; i++) {
            Game x = mock_game(REF_MOCKS[6]);
            x.rng.a = i + 1;
            if (fresh) {
                ai_decide(x);
            } else {
                bot_decide(x);
            }
        }
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / 200;
    };
    double old_ms = time_of(false);
    double new_ms = time_of(true);
    CHECK(new_ms < old_ms * 1.5, "a decision takes %.3f ms, the page's %.3f ms", new_ms, old_ms);
    printf("ok   board opponent: fast evaluator on %d hands, folds trash, calls a good price, bets and raises the "
           "nuts, bluffs in measure, reads your betting, %d legal moves, repeats with a seed (%.3f ms a decision on "
           "the Mac, the page's %.3f)\n", tried, moves, new_ms, old_ms);
}

/* ---------- 5. states and transitions ---------- */

static void test_states()
{
    // Whole matches against the page: the same seed and keys give the same state after every step.
    int steps = 0;
    for (const RefMatch &m : REF_MATCHES) {
        Game g = seeded_match(m.seed);
        bool same_all = true;
        for (int i = 0; i < m.steps && same_all; i++) {
            char k = m.step[i].key;
            if (k == 'T') {
                CHECK(g.wait != Wait::NONE, "seed %u step %d: the page fired a timer, this game waits for none", m.seed, i);
                fire(g);
            } else {
                page_press(g, k);
            }
            std::string got = digest(g);
            if (got != board_deal(m.step[i].digest)) {
                same_all = false;
                CHECK(false, "seed %u step %d (%c): the page has\n  %s\nthis game has\n  %s", m.seed, i, k,
                      m.step[i].digest, got.c_str());
            }
            steps++;
        }
    }
    CHECK(steps >= 3000, "at least 3000 steps compared, got %d", steps);

    // The page's diagram, edge by edge.
    Game g = seeded_match(3);
    CHECK(g.hand == 1 && g.chips_on_table() == TOTAL, "New match: hand 1, 500 each, the blinds in");
    CHECK(g.phase == Phase::HERO || g.phase == Phase::BOT, "Deal: someone's turn");
    // Your fold ends the hand at once, the opponent's cards stay hidden.
    while (g.phase != Phase::HERO) {
        fire(g);
    }
    bool free_check = (g.to_call(0) == 0);
    g.press(Key::FIRST, false);
    CHECK((g.fold_arm && g.phase == Phase::HERO) == free_check, "the first First asks only when checking is free");
    if (free_check) {
        g.press(Key::FIRST, false);
    }
    CHECK(g.phase == Phase::OVER && g.p[0].folded && g.result == Result::YOU_LOSE, "You fold: the hand is over");
    View v = make_view(g);
    CHECK(v.opp[0].kind == CardKind::BACK && !v.me[0].dim && !v.opp[0].dim, "You fold: their cards stay down, none fades");
    int dealer = g.dealer;
    g.press(Key::MIDDLE, false);
    CHECK(g.phase != Phase::OVER && g.hand == 2 && g.dealer == 1 - dealer, "Middle: Deal, the button moves");
    // Check, check through the streets: flop, turn, river, showdown.
    Game s = seeded_match(8);
    int streets_seen = 0;
    int guard = 0;
    while (s.phase != Phase::OVER && guard++ < 50) {
        int st = s.street;
        if (s.phase == Phase::BOT) {
            s.apply_bot((s.to_call(1) > 0) ? Act::CALL : Act::CHECK, 0, s.rng);
        } else if (s.phase == Phase::HERO) {
            s.press(Key::MIDDLE, false);
        } else {
            fire(s);
        }
        if (s.street == st + 1) {
            streets_seen++;
            CHECK(s.board_n == board_for_street(s.street), "street %d has %d cards", s.street, s.board_n);
        }
    }
    CHECK(streets_seen == 3 && s.showdown && s.reveal, "Flop, Turn, River, then the Showdown");
    CHECK(s.result == Result::YOU_WIN || s.result == Result::YOU_LOSE || s.result == Result::SPLIT,
          "the cards decide: You win, You lose or Split pot");
    // The opponent folds: you win, its cards stay down.
    Game f = mock_game(REF_MOCKS[6]);
    f.apply_bot(Act::FOLD, 0, f.rng);
    CHECK(f.phase == Phase::OVER && f.result == Result::YOU_WIN && f.result_amt == 160, "Opponent folds: you win 160");
    CHECK(make_view(f).opp[0].kind == CardKind::BACK && !make_view(f).opp[0].dim, "its cards stay down, full strength");
    // Match won and lost: Deal starts the next match with 500 each, as Deal starts the next hand.
    for (int idx : {19, 20}) {
        Game w = mock_game(REF_MOCKS[idx]);
        CHECK(key_map(w).tabs[1].text == std::string("Deal") && key_map(w).tabs[0].empty && key_map(w).tabs[2].empty,
              "%s: only Deal, over Middle", REF_MOCKS[idx].name);
        w.press(Key::MIDDLE, false);
        CHECK(!w.match_over && w.hand == 1 && w.chips_on_table() == TOTAL && w.p[0].chips + w.p[0].bet == START &&
              w.p[1].chips + w.p[1].bet == START, "%s: Deal starts a new match with 500 each", REF_MOCKS[idx].name);
    }
    // All in and called runs out with the cards up.
    Game r = mock_game(REF_MOCKS[11]);
    r.set_wait(Wait::RUNOUT, RUNOUT_FIRST_MS);
    int st = 0;
    while (r.phase == Phase::RUNOUT && st++ < 5) {
        r.runout();
    }
    CHECK(r.phase == Phase::OVER && r.board_n == 5 && r.showdown, "All in run out: the board comes, then the showdown");
    printf("ok   states: %d steps of 10 seeded matches match the page; the diagram's edges one by one\n", steps);
}

/* ---------- 6. keys per state ---------- */

static void test_keys()
{
    for (const RefMock &m : REF_MOCKS) {
        Game g = mock_game(m);
        KeyMap k = key_map(g);
        std::string tabs;
        std::string rows;
        const char *names[3] = {"First", "Middle", "Last"};
        for (int i = 0; i < 3; i++) {
            tabs += (i ? "," : "") + tab_class(k.tabs[i]) + ":" + (k.tabs[i].empty ? "" : k.tabs[i].text);
            rows += std::string(i ? "|" : "") + names[i] + "/" + k.rows[i][0] + "/" + k.rows[i][1];
        }
        CHECK(tabs == board_deal(m.tabs), "mockup %d %s: tabs\n  page %s\n  here %s", m.n, m.name, m.tabs, tabs.c_str());
        std::string want_rows = m.rows;
        CHECK(rows == want_rows, "mockup %d %s: keys\n  page %s\n  here %s", m.n, m.name, want_rows.c_str(), rows.c_str());
        CHECK(!strcmp(k.rows[1][1], NEVER), "mockup %d: holding Middle is never used", m.n);
    }
    // No state uses a long Middle press: in every mockup and every state of the seeded matches it changes nothing.
    int states = 0;
    auto no_long_middle = [&](Game g, const char *where) {
        std::string before = digest(g);
        char sb[SAVE_MAX] = "";
        save_game(g, sb, sizeof(sb));
        bool changed = g.press(Key::MIDDLE, true);
        char sa[SAVE_MAX] = "";
        save_game(g, sa, sizeof(sa));
        CHECK(!changed && digest(g) == before && !strcmp(sa, sb), "%s: a long Middle press changed the game", where);
        CHECK(!strcmp(key_map(g).rows[1][1], NEVER), "%s: the legend says holding Middle is never used", where);
        states++;
    };
    for (const RefMock &m : REF_MOCKS) {
        no_long_middle(mock_game(m), m.name);
    }
    for (const RefMatch &m : REF_MATCHES) {
        Game g = seeded_match(m.seed);
        for (int i = 0; i < m.steps; i++) {
            char k = m.step[i].key;
            if (k == 'T') {
                fire(g);
            } else {
                page_press(g, k);
            }
            char where[32];
            snprintf(where, sizeof(where), "seed %u step %d", m.seed, i);
            no_long_middle(g, where);
        }
    }
    // While the opponent thinks or the board runs out, no key does anything.
    for (int idx : {6, 11, 18}) {
        Game g = mock_game(REF_MOCKS[idx]);
        std::string before = digest(g);
        for (Key key : {Key::FIRST, Key::MIDDLE, Key::LAST}) {
            for (bool lp : {false, true}) {
                CHECK(!g.press(key, lp) && digest(g) == before, "%s: keys wait", REF_MOCKS[idx].name);
            }
        }
    }
    // Facing a bet one First folds at once, with no question; a long First does nothing.
    int facing = 0;
    int free_checks = 0;
    for (int idx = 0; idx < (int)(sizeof(REF_MOCKS) / sizeof(REF_MOCKS[0])); idx++) {
        Game c = mock_game(REF_MOCKS[idx]);
        if ((c.phase != Phase::HERO) || c.picker || c.fold_arm || (c.to_call(0) == 0)) {
            continue;
        }
        facing++;
        CHECK(!strcmp(key_map(c).tabs[0].text, "Fold"), "%s: the First tab says Fold", REF_MOCKS[idx].name);
        Game lp = c;
        lp.press(Key::FIRST, true);
        CHECK(!lp.fold_arm && !lp.p[0].folded && lp.phase == Phase::HERO, "%s: a long First does not fold",
              REF_MOCKS[idx].name);
        CHECK(c.press(Key::FIRST, false) && !c.fold_arm && c.p[0].folded && c.phase == Phase::OVER &&
              c.result == Result::YOU_LOSE, "%s: facing a bet, one First folds at once", REF_MOCKS[idx].name);
        View ov = make_view(c);
        CHECK(ov.me_bubble.shown && !strcmp(ov.me_bubble.text, "Fold") && ov.me_bubble.style == BubbleStyle::RED,
              "%s: a red Fold by your cards, no Fold? first", REF_MOCKS[idx].name);
    }
    CHECK(facing >= 2, "the page's states include a bet to face (%d)", facing);
    // When checking is free the fold asks first: First shows "Fold?", a second First folds, any other key only
    // takes the question back (the game as it was before the first press).
    for (int idx = 0; idx < (int)(sizeof(REF_MOCKS) / sizeof(REF_MOCKS[0])); idx++) {
        Game c = mock_game(REF_MOCKS[idx]);
        if ((c.phase != Phase::HERO) || c.picker || c.fold_arm || (c.to_call(0) != 0)) {
            continue;
        }
        free_checks++;
        std::string before = digest(c);
        CHECK(c.press(Key::FIRST, false) && c.fold_arm && !c.p[0].folded && c.phase == Phase::HERO,
              "%s: the first First only asks", REF_MOCKS[idx].name);
        CHECK(!strcmp(key_map(c).tabs[0].text, "Fold?"), "%s: the First tab says Fold?", REF_MOCKS[idx].name);
        View fv = make_view(c);
        CHECK(fv.me_bubble.shown && fv.me_bubble.style == BubbleStyle::RED && !strcmp(fv.me_bubble.text, "Fold?") &&
              !strcmp(fv.me_bubble.sub, "Press again"), "%s: the red Fold? bubble with Press again", REF_MOCKS[idx].name);
        c.press(Key::FIRST, true);
        CHECK(c.fold_arm && !c.p[0].folded, "%s: a long First press does not fold", REF_MOCKS[idx].name);
        for (Key other : {Key::MIDDLE, Key::LAST}) {
            Game d = c;
            CHECK(d.press(other, false) && digest(d) == before, "%s: %s takes the question back and does nothing else",
                  REF_MOCKS[idx].name, other == Key::MIDDLE ? "Middle" : "Last");
            CHECK(!strcmp(key_map(d).tabs[0].text, "Fold") && !make_view(d).me_bubble.shown, "%s: the tab and bubble go back",
                  REF_MOCKS[idx].name);
        }
        Game lastl = c;
        lastl.press(Key::LAST, true);
        CHECK(digest(lastl) == before, "%s: a long Last only takes the question back too", REF_MOCKS[idx].name);
        Game mid = c;
        CHECK(!mid.press(Key::MIDDLE, true) && mid.fold_arm, "%s: a long Middle keeps the question", REF_MOCKS[idx].name);
        c.press(Key::FIRST, false);
        CHECK(c.p[0].folded && c.phase == Phase::OVER && c.result == Result::YOU_LOSE, "%s: the second First folds",
              REF_MOCKS[idx].name);
        View ov = make_view(c);
        CHECK(ov.me_bubble.shown && !strcmp(ov.me_bubble.text, "Fold") && ov.me_bubble.style == BubbleStyle::RED &&
              ov.me[0].kind == CardKind::FACE && ov.opp[0].kind == CardKind::BACK,
              "%s: your cards stay up, theirs down, a red Fold by yours", REF_MOCKS[idx].name);
    }
    CHECK(free_checks >= 1, "the page's states include a free check (%d)", free_checks);
    // The press detector: short on release, long at 500 ms with no short after it.
    PressDetector d;
    CHECK(d.update(true, 0) == Press::NONE, "down: nothing yet");
    CHECK(d.update(true, 499) == Press::NONE, "499 ms: nothing yet");
    CHECK(d.update(false, 520) == Press::SHORT, "up before 500 ms: a short press");
    d.update(true, 1000);
    CHECK(d.update(true, 1500) == Press::LONG, "held 500 ms: a long press, at once");
    CHECK(d.update(true, 2600) == Press::NONE, "a long press fires once");
    CHECK(d.update(false, 2700) == Press::NONE, "the release after a long press does nothing");
    printf("ok   keys: the 21 states' tabs and legend match the page; long Middle does nothing in %d states\n", states);
}

/* ---------- 7. the screen ---------- */

static std::vector<uint16_t> s_texture;

// The page's screen line as the board shows it. Intended differences (Sandy, 2026-12-03): the page keeps the
// opponent's move from an earlier street in a faded bubble, the board drops it when the next street starts; the
// page fades cards (losers at a showdown, folded hands), the board never fades a card; the page draws every
// opponent move in a white bubble, the board colors Fold red and Bet, Raise and All in gold, like the tabs; the
// page's raise bubble has the size ("½ pot") on a second line, the board's only "Raise to 120".
static std::string board_screen(const RefMock &m)
{
    std::string s = board_deal(m.screen);
    // The fold question's second line says "Press again"; your own fold shows a red Fold by your cards.
    for (size_t p = s.find("First again"); p != std::string::npos; p = s.find("First again")) {
        s.replace(p, strlen("First again"), "Press again");
    }
    if (m.folded0 && !strcmp(m.phase, "over")) {
        size_t me = s.find(";me=-");
        if (me != std::string::npos) {
            s.replace(me, strlen(";me=-"), ";me=red:Fold");
        }
    }
    size_t at = s.find(";opp=stale:");
    if (at != std::string::npos) {
        size_t end = s.find(';', at + 1);
        s.replace(at, end - at, ";opp=-");
    }
    for (size_t p = s.find("-dim"); p != std::string::npos; p = s.find("-dim")) {
        s.erase(p, 4);
    }
    at = s.find(";opp=white:");
    if (at != std::string::npos) {
        size_t text = at + strlen(";opp=white:");
        std::string move = s.substr(text, s.find(';', text) - text);
        if (move == "Fold") {
            s.replace(at, strlen(";opp=white"), ";opp=red");
        } else if (!move.compare(0, 3, "Bet") || !move.compare(0, 5, "Raise") || (move == "All in")) {
            s.replace(at, strlen(";opp=white"), ";opp=bet");
        }
    }
    at = s.find(";me=gold:");
    if (at != std::string::npos) {
        size_t slash = s.find('/', at);
        size_t end = s.find(';', at + 1);
        if ((slash != std::string::npos) && ((end == std::string::npos) || (slash < end))) {
            s.erase(slash, ((end == std::string::npos) ? s.size() : end) - slash);
        }
    }
    return s;
}

static void test_screen(const char *out_dir)
{
    Fonts f = fonts();
    render::Art art;
    for (const RefMock &m : REF_MOCKS) {
        Game g = mock_game(m);
        View v = make_view(g);
        std::string got = screen_line(v);
        std::string want = board_screen(m);
        CHECK(got == want, "mockup %d %s: screen\n  page %s\n  here %s", m.n, m.name, want.c_str(), got.c_str());
        Layout L = make_layout(f, v);
        // Every text at 18 px or more, inside the glass; the tabs on the top edge.
        auto text_ok = [&](const TextBox &t, const char *what) {
            if (!t.shown) {
                return;
            }
            CHECK(FONT_PX[t.font] >= MIN_TEXT_PX, "mockup %d: %s at %d px", m.n, what, FONT_PX[t.font]);
            const lv_font_t *font = f.f[t.font];
            int w = t.clip_w ? t.clip_w : t.w;
            int top = t.y + (font->line_height - font->base_line) - FONT_PX[t.font] * 3 / 4;  // about the cap height
            CHECK(on_glass(t.x, top, w, font->line_height - (top - t.y)), "mockup %d: %s \"%s\" at %d,%d (%d wide) is off the glass",
                  m.n, what, t.text, t.x, t.y, w);
        };
        for (const TabBox &t : L.tabs) {
            if (t.shown) {
                text_ok(t.label, "tab");
                CHECK(t.h == TAB_H, "a tab is 38 px tall");
            }
        }
        for (const RowBox &r : {L.chips[0], L.chips[1], L.pot}) {
            text_ok(r.word, "pot word");
            text_ok(r.num, "number");
            if (r.coin) {
                CHECK(on_glass(r.coin_x - CHIP_PAD, r.coin_y - CHIP_PAD, CHIP_PIC, CHIP_PIC), "mockup %d: a chip is off the glass", m.n);
            }
        }
        for (const BubbleBox &b : L.bubbles) {
            if (!b.shown) {
                continue;
            }
            text_ok(b.line[0], "bubble");
            text_ok(b.line[1], "bubble");
            text_ok(b.sub, "bubble sub");
            CHECK(on_glass(b.x, b.y, b.w, b.h), "mockup %d: a bubble at %d,%d %dx%d is off the glass", m.n, b.x, b.y, b.w, b.h);
            CHECK(b.w <= BUBBLE_MAX_W, "mockup %d: a bubble is at most 142 wide", m.n);
        }
        for (const CardBox &c : L.cards) {
            CHECK(on_glass(c.x, c.y, CARD_W, CARD_H), "mockup %d: a card is off the glass", m.n);
            if (c.v.kind == CardKind::FACE) {
                text_ok(TextBox{true, F_RANK34, c.x + c.rank.x, c.y + c.rank.y, c.rank.w, 0, ""}, "rank");
            }
        }
        if (out_dir) {
            render::Canvas cv(SCREEN, SCREEN);
            render::screen(cv, f, art, L, s_texture);
            char path[512];
            snprintf(path, sizeof(path), "%s/poker_state_%02d.png", out_dir, m.n);
            CHECK(render::save(cv, path), "wrote %s", path);
        }
    }
    // The press feedback: the tab brightens and grows 4 px down, its top stays on the screen's top edge.
    Game g = mock_game(REF_MOCKS[3]);
    View v = make_view(g);
    for (int i = 0; i < 3; i++) {
        Layout L = make_layout(f, v, i);
        CHECK(L.tabs[i].h == TAB_FLASH_H && L.tabs[(i + 1) % 3].h == TAB_H, "tab %d: 42 px while pressed", i);
        CHECK(L.tabs[i].bg != make_layout(f, v).tabs[i].bg, "tab %d: brighter while pressed", i);
        CHECK(L.tabs[i].label.y >= make_layout(f, v).tabs[i].label.y, "tab %d: the label never moves up", i);
    }
    // Long words shrink to 18 px and no further.
    Game big = mock_game(REF_MOCKS[4]);
    big.p[0].chips = 960;
    big.p[1].chips = 0;
    View bv = make_view(big);
    snprintf(bv.tabs[1].text, sizeof(bv.tabs[1].text), "To 1000");
    Layout bl = make_layout(f, bv);
    CHECK(FONT_PX[bl.tabs[1].label.font] >= 18 && bl.tabs[1].label.w <= TAB_W - 8, "To 1000 fits a tab (%d px font, %d wide)",
          FONT_PX[bl.tabs[1].label.font], bl.tabs[1].label.w);
    printf("ok   screen: the 21 states match the page's screen, text 18 px or more inside the glass%s\n",
           out_dir ? ", PNGs saved" : "");
}

/* ---------- 8. the saved match ---------- */

static void test_save()
{
    int n = 0;
    for (const RefMatch &m : REF_MATCHES) {
        Game g = seeded_match(m.seed);
        for (int i = 0; i < m.steps; i++) {
            char k = m.step[i].key;
            if (k == 'T') {
                fire(g);
            } else {
                page_press(g, k);
            }
            char text[SAVE_MAX];
            bool saved = save_game(g, text, sizeof(text));
            CHECK(saved && strlen(text) < SAVE_MAX - 1, "seed %u step %d: saves in under 128 bytes", m.seed, i);
            Game back;
            back.rng.a = 12345;
            CHECK(load_game(text, &back), "seed %u step %d: loads \"%s\"", m.seed, i, text);
            // The same game, less what is not kept (the picker, the fold question, the note).
            Game plain = g;
            plain.picker = false;
            plain.pick = 0;
            plain.fold_arm = false;
            plain.note[0] = '\0';
            CHECK(digest(back) == digest(plain), "seed %u step %d: comes back the same\n  %s\n  %s", m.seed, i,
                  digest(plain).c_str(), digest(back).c_str());
            CHECK(screen_line(make_view(back)) == screen_line(make_view(plain)), "seed %u step %d: shows the same", m.seed, i);
            CHECK((back.wait != Wait::NONE) == (plain.phase == Phase::BOT || plain.phase == Phase::RUNOUT),
                  "seed %u step %d: a thinking opponent or a run out starts again", m.seed, i);
            // The cards still to come are the same cards.
            if (plain.phase != Phase::OVER) {
                for (int c = 0; c < 5 - plain.board_n; c++) {
                    CHECK(same(back.deck[back.deck_n - 1 - c], plain.deck[plain.deck_n - 1 - c]),
                          "seed %u step %d: the next cards are kept", m.seed, i);
                }
            }
            n++;
        }
    }
    Game g;
    CHECK(!load_game("", &g) && !load_game("P0 1 2 3", &g) && !load_game(nullptr, &g), "junk does not load");
    Game ok = seeded_match(9);
    char text[SAVE_MAX];
    save_game(ok, text, sizeof(text));
    std::string t = text;
    std::string bad = t;
    bad[bad.size() - 1] = bad[bad.size() - 2];  // a repeated card
    CHECK(!load_game(bad.c_str(), &g), "a repeated card does not load");
    bad = t;
    size_t chips = bad.find(' ', 3);
    for (int i = 0; i < 9; i++) {
        chips = bad.find(' ', chips + 1);
    }
    bad.insert(chips + 1, "9");  // your chips gain a digit: not 1000 in all
    CHECK(!load_game(bad.c_str(), &g), "chips that do not add up to 1000 do not load: %s", bad.c_str());
    Game idle;
    CHECK(!save_game(idle, text, sizeof(text)), "nothing to save before a match");
    printf("ok   save: %d states of the seeded matches come back the same; junk is refused\n", n);
}

/* ---------- 9. the pictures ---------- */

// The pixels the outside reaches through pixels under limit coverage (flood fill from the border).
static std::vector<uint8_t> outside(const std::vector<uint8_t> &a, int w, int h, int limit)
{
    std::vector<uint8_t> seen(w * h, 0);
    std::vector<int> stack;
    for (int x = 0; x < w; x++) {
        stack.push_back(x);
        stack.push_back((h - 1) * w + x);
    }
    for (int y = 0; y < h; y++) {
        stack.push_back(y * w);
        stack.push_back(y * w + w - 1);
    }
    while (!stack.empty()) {
        int i = stack.back();
        stack.pop_back();
        if (seen[i] || a[i] >= limit) {
            continue;
        }
        seen[i] = 1;
        int x = i % w;
        int y = i / w;
        if (x > 0) stack.push_back(i - 1);
        if (x < w - 1) stack.push_back(i + 1);
        if (y > 0) stack.push_back(i - w);
        if (y < h - 1) stack.push_back(i + w);
    }
    return seen;
}

// True when the A8 picture has a hole: a pixel under a quarter covered that the outside cannot reach through
// pixels under half covered (so the soft edge at the tip of a notch between a lobe and the stem is not a hole).
static bool has_hole(const std::vector<uint8_t> &a, int w, int h)
{
    std::vector<uint8_t> out = outside(a, w, h, 128);
    for (int i = 0; i < w * h; i++) {
        if (!out[i] && a[i] < 64) {
            return true;
        }
    }
    return false;
}

// Pixels lying wholly inside the club's fill polygon (where the lobes and the stem meet), and how many of them
// are not fully covered.
static int gap_pixels(const std::vector<uint8_t> &a, int w, int h, int *inside)
{
    Shape fill;
    parse_path(CLUB_FILL, &fill);
    const SuitPath &sp = suit_path(CLUBS);
    float k = h / sp.box[3];
    auto in_poly = [&](float x, float y) {
        bool in = false;
        for (int i = 0, j = fill.n - 1; i < fill.n; j = i++) {
            const Pt &p = fill.pts[i];
            const Pt &q = fill.pts[j];
            if (((p.y > y) != (q.y > y)) && (x < (q.x - p.x) * (y - p.y) / (q.y - p.y) + p.x)) {
                in = !in;
            }
        }
        return in;
    };
    int gaps = 0;
    *inside = 0;
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            bool all = true;
            for (int c = 0; c < 4; c++) {
                float px = sp.box[0] + (x + (c & 1)) / k;
                float py = sp.box[1] + (y + (c >> 1)) / k;
                all = all && in_poly(px, py);
            }
            if (all) {
                (*inside)++;
                gaps += (a[y * w + x] < 255);
            }
        }
    }
    return gaps;
}

static void save_a8(const std::vector<uint8_t> &a, int w, int h, int scale, const std::string &path)
{
    std::vector<uint8_t> rgb(w * scale * h * scale * 3);
    for (int y = 0; y < h * scale; y++) {
        for (int x = 0; x < w * scale; x++) {
            uint8_t v = a[(y / scale) * w + x / scale];
            int i = (y * w * scale + x) * 3;
            rgb[i] = rgb[i + 1] = rgb[i + 2] = (uint8_t)(255 - v * (255 - 0x1b) / 255);
        }
    }
    render::write_png(path, w * scale, h * scale, rgb);
}

static void test_art(const char *out_dir)
{
    // The club is one solid shape at the card's size, 3x and 8x; the page's club has the hole the fix covers.
    for (int height : {SUIT_H, 3 * SUIT_H, 8 * SUIT_H}) {
        int w = suit_width(CLUBS, height);
        std::vector<uint8_t> fixed(w * height);
        std::vector<uint8_t> page(w * height);
        CHECK(draw_suit(CLUBS, height, fixed.data(), true), "the club draws");
        draw_suit(CLUBS, height, page.data(), false);
        CHECK(!has_hole(fixed, w, height), "the club at %d px has no hole", height);
        int inside = 0;
        int gaps = gap_pixels(fixed, w, height, &inside);
        CHECK(inside > 0 && gaps == 0, "the club at %d px is solid where its lobes and stem meet (%d of %d pixels not)",
              height, gaps, inside);
        if (height >= 3 * SUIT_H) {
            CHECK(has_hole(page, w, height), "the page's club at %d px has the hole (so the check can see one)", height);
            CHECK(gap_pixels(page, w, height, &inside) > 0, "the page's club at %d px is not solid there", height);
        }
        // The fill only closes the hole: every pixel it adds was enclosed in the page's club, none on the outline.
        std::vector<uint8_t> out = outside(page, w, height, 1);
        int more = 0;
        for (int i = 0; i < w * height; i++) {
            if (out[i] && fixed[i] > page[i]) {
                more++;
            }
        }
        CHECK(more == 0, "at %d px the fill adds nothing outside the page's club (%d pixels)", height, more);
        if (out_dir && height <= 3 * SUIT_H) {
            char path[512];
            snprintf(path, sizeof(path), "%s/poker_club_%dpx.png", out_dir, height);
            save_a8(fixed, w, height, 1, path);
            snprintf(path, sizeof(path), "%s/poker_club_%dpx_zoom.png", out_dir, height);
            save_a8(fixed, w, height, (height == SUIT_H) ? 8 : 3, path);
        }
    }
    for (int s = 0; s < 4; s++) {
        int w = suit_width(s, SUIT_H);
        std::vector<uint8_t> a(w * SUIT_H);
        draw_suit(s, SUIT_H, a.data());
        int full = 0;
        for (uint8_t v : a) {
            full += (v == 255);
        }
        CHECK(full > w * SUIT_H / 4, "suit %d is drawn (%d solid pixels)", s, full);
        CHECK(!has_hole(a, w, SUIT_H), "suit %d has no hole", s);
        CHECK(a[0] == 0 && a[w - 1] == 0, "suit %d leaves its corners clear", s);
    }
    // The card back (Sandy's quieter design): clear corners, a cream rim, a plain red field, a framed weave at 60 %.
    std::vector<uint16_t> rgb(CARD_W * CARD_H);
    std::vector<uint8_t> alpha(CARD_W * CARD_H);
    draw_card_back(rgb.data(), alpha.data());
    CHECK(alpha[0] == 0 && alpha[CARD_W * CARD_H - 1] == 0, "the back's corners are clear");
    CHECK(rgb[2 * CARD_W + CARD_W / 2] == rgb565(BACK_CREAM) && alpha[2 * CARD_W + CARD_W / 2] == 255, "the rim is cream");
    CHECK(rgb[45 * CARD_W + 7] == rgb565(BACK_RED) && rgb[7 * CARD_W + 32] == rgb565(BACK_RED),
          "the field between the rim and the frame is plain red, no outline");
    const float cx = CARD_W / 2.0f;
    const float cy = CARD_H / 2.0f;
    const float k = BACK_TILE / 12;
    const uint32_t weave = back_weave_cream();
    uint32_t c;
    CHECK(weave != BACK_CREAM && weave != BACK_RED, "the weave's cream is at 60 %% over the red (%06x)", weave);
    CHECK(back_point(10, 40, &c) && c == BACK_CREAM, "a cream outline around the framed area");
    CHECK(back_point(cx + 0.01f, cy + 0.01f, &c) && c == weave, "a ring's dot at the card's center, at 60 %%");
    CHECK(back_point(cx + 2.4f * k, cy, &c) && c == weave, "the ring's edge at radius 2.4 x 22 / 12");
    CHECK(back_point(cx + 1.6f * k, cy, &c) && c == BACK_RED, "red inside the ring");
    CHECK(back_point(cx - 5.5f, cy - 5.5f, &c) && c == weave, "a band down the diagonal, no red line in it");
    CHECK(back_point(cx, cy - 11, &c) && c == BACK_RED, "red at a tile edge's middle: no diamonds");
    CHECK(back_point(8, 45, &c) && c == BACK_RED, "outside the frame the field is plain red");
    CHECK(back_point(7, 10, &c) && c == BACK_RED && back_point(32, 82, &c) && c == BACK_RED,
          "the frame's outline stops at the frame (none along the field past it)");
    CHECK(BACK_TILE == 22 && BACK_TILE_X == 21 && BACK_TILE_Y == 34 && BACK_BAND == 1.6f * k, "a 22 px tile, its corner at 21, 34");
    // The tile copied into the field is the same as sampling every pixel of the design.
    int off = 0;
    for (int y = 0; y < CARD_H; y++) {
        for (int x = 0; x < CARD_W; x++) {
            float r, g, b;
            int n = sample_pixel(back_point, (float)x, (float)y, &r, &g, &b);
            uint16_t want = (n > 0) ? rgb565(((uint32_t)(r + 0.5f) << 16) | ((uint32_t)(g + 0.5f) << 8) | (uint32_t)(b + 0.5f)) : 0;
            uint16_t got = rgb[y * CARD_W + x];
            int d = std::max(abs((want >> 11) - (got >> 11)), std::max(abs(((want >> 5) & 63) - ((got >> 5) & 63)),
                             abs((want & 31) - (got & 31))));
            off += (d > 1) || (alpha[y * CARD_W + x] != (uint8_t)(n * 255 / 16));
        }
    }
    CHECK(off == 0, "the copied tile matches the design sampled pixel by pixel (%d pixels off)", off);
    if (out_dir) {
        for (int z : {1, 4}) {
            std::vector<uint8_t> img(CARD_W * z * CARD_H * z * 3);
            for (int y = 0; y < CARD_H * z; y++) {
                for (int x = 0; x < CARD_W * z; x++) {
                    // 1x: the board's picture; 4x: the design itself, sampled 4x4 at four times the size
                    float a;
                    int cr;
                    int cg;
                    int cb;
                    if (z == 1) {
                        int i = y * CARD_W + x;
                        a = alpha[i] / 255.0f;
                        uint16_t v = rgb[i];
                        cr = (v >> 11) * 255 / 31;
                        cg = ((v >> 5) & 63) * 255 / 63;
                        cb = (v & 31) * 255 / 31;
                    } else {
                        float sr = 0, sg = 0, sb = 0;
                        int n = 0;
                        for (int sy = 0; sy < 4; sy++) {
                            for (int sx = 0; sx < 4; sx++) {
                                uint32_t col;
                                if (back_point((x + (sx + 0.5f) / 4) / z, (y + (sy + 0.5f) / 4) / z, &col)) {
                                    sr += (col >> 16) & 0xff;
                                    sg += (col >> 8) & 0xff;
                                    sb += col & 0xff;
                                    n++;
                                }
                            }
                        }
                        a = n / 16.0f;
                        cr = n ? (int)(sr / n) : 0;
                        cg = n ? (int)(sg / n) : 0;
                        cb = n ? (int)(sb / n) : 0;
                    }
                    uint8_t *o = &img[(y * CARD_W * z + x) * 3];
                    o[0] = (uint8_t)(cr * a + 0x15 * (1 - a));  // over the felt's base color
                    o[1] = (uint8_t)(cg * a + 0x4c * (1 - a));
                    o[2] = (uint8_t)(cb * a + 0x29 * (1 - a));
                }
            }
            char path[512];
            snprintf(path, sizeof(path), "%s/poker_back_%dx.png", out_dir, z);
            CHECK(render::write_png(path, CARD_W * z, CARD_H * z, img), "wrote %s", path);
        }
    }
    // The coin: round, gold, a white dashed rim.
    // The chip (Sandy's design): round, red, eight white edge spots, a dashed white ring, a soft shadow below.
    std::vector<uint16_t> crgb(CHIP_PIC * CHIP_PIC);
    std::vector<uint8_t> ca(CHIP_PIC * CHIP_PIC);
    draw_chip(crgb.data(), ca.data());
    int mid = CHIP_PIC / 2;
    CHECK(ca[0] == 0 && ca[mid * CHIP_PIC + mid] == 255 && crgb[mid * CHIP_PIC + mid] == rgb565(CHIP_RED),
          "the chip is round and red in the middle");
    uint32_t col;
    int spots = 0;
    for (int k2 = 0; k2 < 8; k2++) {
        float t = k2 * 0.78539816f;
        CHECK(chip_point(13.5f * sinf(t), -13.5f * cosf(t), &col) && col == 0xffffff, "edge spot %d is white", k2);
        spots += (col == 0xffffff);
        CHECK(chip_point(14.5f * sinf(t + 0.3927f), -14.5f * cosf(t + 0.3927f), &col) && col == CHIP_RED,
              "red between spots %d and %d", k2, k2 + 1);
    }
    CHECK(spots == 8, "eight edge spots");
    CHECK(chip_point(10.2f, 0.1f, &col) && col == 0xffffff, "the ring's first dash starts at 3 o'clock");
    CHECK(chip_point(10.2f * cosf(2.6f / 10.2f), 10.2f * sinf(2.6f / 10.2f), &col) && col == CHIP_RED,
          "then a gap after 2.2 units");
    CHECK(!chip_point(16.2f, 0, &col), "nothing past radius 16");
    int below = ca[(CHIP_PIC - 4) * CHIP_PIC + mid];  // just under the disc
    int above = ca[3 * CHIP_PIC + mid];  // just over it
    CHECK(below > above && below > 0 && below < 200, "the shadow is soft and falls below (%d under, %d over)", below, above);
    CHECK(COIN == 30 && CHIP_PIC == 38, "a 30 px chip in a 38 px picture");
    if (out_dir) {
        for (int z : {1, 4}) {
            std::vector<uint8_t> img(CHIP_PIC * z * CHIP_PIC * z * 3);
            for (int y = 0; y < CHIP_PIC * z; y++) {
                for (int x = 0; x < CHIP_PIC * z; x++) {
                    uint8_t *o = &img[(y * CHIP_PIC * z + x) * 3];
                    if (z == 1) {
                        int i = y * CHIP_PIC + x;
                        float a = ca[i] / 255.0f;
                        uint16_t v = crgb[i];
                        o[0] = (uint8_t)(((v >> 11) * 255 / 31) * a + 0x15 * (1 - a));
                        o[1] = (uint8_t)((((v >> 5) & 63) * 255 / 63) * a + 0x4c * (1 - a));
                        o[2] = (uint8_t)(((v & 31) * 255 / 31) * a + 0x29 * (1 - a));
                        continue;
                    }
                    // 4x: the design itself at four times the size (no shadow), sampled 4x4
                    float sr = 0, sg = 0, sb = 0;
                    for (int sy = 0; sy < 4; sy++) {
                        for (int sx = 0; sx < 4; sx++) {
                            float px = (x + (sx + 0.5f) / 4) / z - CHIP_PIC / 2.0f;
                            float py = (y + (sy + 0.5f) / 4) / z - CHIP_PIC / 2.0f;
                            uint32_t cc = 0x154c29;
                            chip_point(px * 33.0f / COIN, py * 33.0f / COIN, &cc);
                            sr += (cc >> 16) & 0xff;
                            sg += (cc >> 8) & 0xff;
                            sb += cc & 0xff;
                        }
                    }
                    o[0] = (uint8_t)(sr / 16);
                    o[1] = (uint8_t)(sg / 16);
                    o[2] = (uint8_t)(sb / 16);
                }
            }
            char path[512];
            snprintf(path, sizeof(path), "%s/poker_chip_%dx.png", out_dir, z);
            CHECK(render::write_png(path, CHIP_PIC * z, CHIP_PIC * z, img), "wrote %s", path);
        }
    }
    // The felt: base color in the middle, darker by 37 % at the edges, the picture at 24 %.
    std::vector<uint16_t> px(SCREEN * SCREEN, rgb565(0xffffff));
    std::vector<uint16_t> line(felt_scratch_entries(SCREEN, SCREEN));
    compose_felt(px.data(), SCREEN, SCREEN, false, FELT_LOOK, line.data());
    auto chan = [](uint16_t c, int k) {
        return (k == 0) ? (c >> 11) * 255 / 31 : (k == 1) ? ((c >> 5) & 63) * 255 / 63 : (c & 31) * 255 / 31;
    };
    uint16_t center = px[240 * SCREEN + 240];
    CHECK(abs(chan(center, 1) - 0x4c) <= 4 && abs(chan(center, 0) - 0x15) <= 9, "no picture: the base color #154c29 in the middle");
    uint16_t edge = px[240 * SCREEN + 0];
    CHECK(abs(chan(edge, 1) - (int)(0x4c * 0.63f)) <= 5, "at the edge 37 %% darker (green %d)", chan(edge, 1));
    uint16_t inner = px[240 * SCREEN + 240 + 70];  // 0.29 of the radius: still clear
    CHECK(abs(chan(inner, 1) - 0x4c) <= 4, "clear out to 35 %% of the radius");
    std::vector<uint16_t> white_tex(SCREEN * SCREEN, rgb565(0xffffff));
    compose_felt(white_tex.data(), SCREEN, SCREEN, true, FELT_LOOK, line.data());
    uint16_t wc = white_tex[240 * SCREEN + 240];
    int want_g = (int)(0x4c * 0.76f + 255 * 0.24f);
    CHECK(abs(chan(wc, 1) - want_g) <= 5, "a white picture at 24 %% lifts the middle to green %d, got %d", want_g, chan(wc, 1));
    // With a picture the table is not the plain one: the felt shows (a missing texture would look plain).
    std::vector<uint16_t> checker(SCREEN * SCREEN);
    for (int y = 0; y < SCREEN; y++) {
        for (int x = 0; x < SCREEN; x++) {
            checker[y * SCREEN + x] = (((x / 20) + (y / 20)) & 1) ? rgb565(0xffffff) : rgb565(0x000000);
        }
    }
    std::vector<uint16_t> plain(SCREEN * SCREEN);
    compose_felt(plain.data(), SCREEN, SCREEN, false, FELT_LOOK, line.data());
    std::vector<uint16_t> textured = checker;
    compose_felt(textured.data(), SCREEN, SCREEN, true, FELT_LOOK, line.data());
    int differ = 0;
    for (int i = 0; i < SCREEN * SCREEN; i++) {
        differ += abs(chan(textured[i], 1) - chan(plain[i], 1)) > 8;
    }
    CHECK(differ > SCREEN * SCREEN * 9 / 10, "a textured table differs from the plain one almost everywhere (%d pixels)",
          differ);
    int on_white = chan(textured[240 * SCREEN + 230], 1);  // a white square of the checker at the middle
    int on_black = chan(textured[240 * SCREEN + 250], 1);  // a black one
    CHECK(abs(on_white - on_black - (int)(255 * 0.24f)) <= 6, "the picture shows at 24 %%: white and black differ by %d",
          on_white - on_black);
    if (!s_texture.empty()) {
        std::vector<uint16_t> real = s_texture;
        compose_felt(real.data(), SCREEN, SCREEN, true, FELT_LOOK, line.data());
        int changed = 0;
        for (int i = 0; i < SCREEN * SCREEN; i++) {
            changed += (real[i] != plain[i]);
        }
        CHECK(changed > SCREEN * SCREEN / 2, "Sandy's felt shows in the table (%d pixels differ from plain)", changed);
        printf("ok   the felt picture given: %d of %d pixels differ from the plain table\n", changed, SCREEN * SCREEN);
    }
    // The fast table (integers, the vignette from a table) matches the float reference within one RGB565 step.
    {
        std::vector<uint16_t> tex(SCREEN * SCREEN);
        if (!s_texture.empty()) {
            tex = s_texture;
        } else {
            uint32_t k = 12345;
            for (uint16_t &c : tex) {
                k = k * 1103515245 + 12345;
                c = (uint16_t)(k >> 16);
            }
        }
        for (bool with : {false, true}) {
            std::vector<uint16_t> fast = tex;
            std::vector<uint16_t> ref = tex;
            compose_felt(fast.data(), SCREEN, SCREEN, with, FELT_LOOK, line.data());
            compose_felt_reference(ref.data(), SCREEN, SCREEN, with, FELT_LOOK, line.data());
            int worst = 0;
            long total = 0;
            for (int i = 0; i < SCREEN * SCREEN; i++) {
                int dr = abs((fast[i] >> 11) - (ref[i] >> 11));
                int dg = abs(((fast[i] >> 5) & 63) - ((ref[i] >> 5) & 63));
                int db = abs((fast[i] & 31) - (ref[i] & 31));
                int d = std::max(dr, std::max(dg, db));
                worst = std::max(worst, d);
                total += dr + dg + db;
            }
            CHECK(worst <= 1, "%s: the fast table is within one RGB565 step of the reference (worst %d)",
                  with ? "with the picture" : "plain", worst);
            CHECK(total < SCREEN * SCREEN / 4, "%s: and almost always the same (%ld steps in all)", with ? "picture" : "plain",
                  total);
        }
        auto t0 = std::chrono::steady_clock::now();
        std::vector<uint16_t> t = tex;
        compose_felt(t.data(), SCREEN, SCREEN, true, FELT_LOOK, line.data());
        double fast_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        t0 = std::chrono::steady_clock::now();
        t = tex;
        compose_felt_reference(t.data(), SCREEN, SCREEN, true, FELT_LOOK, line.data());
        double ref_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        printf("ok   the fast table matches the float one within a step (%.1f ms against %.1f ms on the Mac)\n", fast_ms, ref_ms);
    }
    CHECK(FELT_BASE == 0x154c29 && FELT_TEXTURE_OPACITY == 0.24f && FELT_BLUR_PX == 0 && FELT_BLEND == Blend::NORMAL &&
          FELT_VIGNETTE_START == 0.35f && FELT_VIGNETTE_EDGE == 0.37f, "Sandy's felt values");
    printf("ok   pictures: the club is solid at 30, 90 and 240 px (the page's has a hole), suits, back, coin, felt%s\n",
           out_dir ? ", club PNGs saved" : "");
}

/* ---------- 10. the bubbles ---------- */

static void test_bubbles(const char *out_dir)
{
    Fonts f = fonts();
    // The opponent's move from an earlier street is gone once the next street starts (mockups 9 to 11; the page
    // fades it); its move on this street stays (mockup 3).
    for (int m : {9, 10, 11}) {
        View v = make_view(mock_game(REF_MOCKS[m - 1]));
        CHECK(!v.opp_bubble.shown, "mockup %d: the last street's move is not shown", m);
    }
    Game g = mock_game(REF_MOCKS[2]);
    Layout L = make_layout(f, make_view(g));
    const BubbleBox &b = L.bubbles[0];
    CHECK(b.shown && !strcmp(b.line[0].text, "Check"), "mockup 3: the opponent's Check on this street shows");
    // Box and tail are one picture: where they meet every pixel is covered once, fully, in the bubble's color.
    std::vector<uint8_t> pic(BUBBLE_PIC_BYTES);
    BubblePic p = draw_bubble(f, b, pic.data());
    const uint16_t *rgb = (const uint16_t *)pic.data();
    const uint8_t *alpha = pic.data() + (size_t)p.w * p.h * 2;
    int mid = p.h / 2;
    for (int x = TAIL_W - 4; x <= TAIL_W + 4; x++) {
        CHECK(alpha[mid * p.w + x] == 255 && rgb[mid * p.w + x] == rgb565(b.bg),
              "the tail and box are one solid shape at x %d (alpha %d)", x, alpha[mid * p.w + x]);
    }
    int sum = 0;
    for (int y = 0; y < p.h; y++) {
        for (int x = 0; x < TAIL_W; x++) {
            sum += alpha[y * p.w + x];
        }
    }
    CHECK(sum > 255 * TAIL_W * TAIL_H / 3, "the tail is there (coverage %d)", sum);
    if (out_dir) {
        render::Canvas cv(p.w, p.h);
        for (int i = 0; i < p.w * p.h; i++) {
            cv.r[i] = 0x15 / 255.0f;
            cv.g[i] = 0x4c / 255.0f;
            cv.b[i] = 0x29 / 255.0f;
        }
        render::image565a8(cv, rgb, alpha, p.w, p.h, 0, 0, 1);
        const int Z = 6;
        std::vector<uint8_t> big(p.w * Z * p.h * Z * 3);
        for (int y = 0; y < p.h * Z; y++) {
            for (int x = 0; x < p.w * Z; x++) {
                int i = (y / Z) * p.w + x / Z;
                uint8_t *o = &big[(y * p.w * Z + x) * 3];
                o[0] = (uint8_t)(cv.r[i] * 255 + 0.5f);
                o[1] = (uint8_t)(cv.g[i] * 255 + 0.5f);
                o[2] = (uint8_t)(cv.b[i] * 255 + 0.5f);
            }
        }
        char path[512];
        snprintf(path, sizeof(path), "%s/poker_bubble_zoom.png", out_dir);
        CHECK(render::write_png(path, p.w * Z, p.h * Z, big), "wrote %s", path);
    }
    // The hand names at a showdown are plain white bubbles with dark text: no gold outline (Sandy 2026-12-03).
    for (int m : {13, 16, 20}) {
        Game sd = mock_game(REF_MOCKS[m - 1]);
        Layout sl = make_layout(f, make_view(sd));
        for (const BubbleBox &bb : sl.bubbles) {
            if (!bb.shown) {
                continue;
            }
            BubblePic q = draw_bubble(f, bb, pic.data());
            const uint16_t *c = (const uint16_t *)pic.data();
            int gold = 0;
            for (int i = 0; i < q.w * q.h; i++) {
                gold += (c[i] == rgb565(GOLD));
            }
            CHECK(bb.bg == 0xffffff && gold == 0, "mockup %d: a white hand name bubble with no gold (%d pixels)", m, gold);
        }
    }
    // No card is ever faded: every mockup and every state of the seeded matches.
    int faded = 0;
    int cards = 0;
    auto count = [&](const View &v) {
        for (const CardView *c : {&v.opp[0], &v.opp[1], &v.board[0], &v.board[1], &v.board[2], &v.board[3], &v.board[4],
                                  &v.me[0], &v.me[1]}) {
            faded += c->dim;
            cards++;
        }
    };
    for (const RefMock &m : REF_MOCKS) {
        count(make_view(mock_game(m)));
    }
    for (const RefMatch &m : REF_MATCHES) {
        Game t = seeded_match(m.seed);
        for (int i = 0; i < m.steps; i++) {
            char k = m.step[i].key;
            if (k == 'T') {
                fire(t);
            } else {
                page_press(t, k);
            }
            count(make_view(t));
        }
    }
    CHECK(faded == 0, "no card is faded (%d of %d)", faded, cards);
    Layout sd = make_layout(f, make_view(mock_game(REF_MOCKS[12])));
    int outlined = 0;
    for (const CardBox &c : sd.cards) {
        outlined += c.v.win;
        CHECK(c.rank.opa == 255 || c.v.kind != CardKind::FACE, "showdown: every rank at full strength");
    }
    CHECK(outlined == 5, "showdown: the winning five are marked by their outline only (%d)", outlined);
    // The opponent's move in the tabs' colors: Fold red with white text, Bet, Raise and All in gold with brown text,
    // Check and Call white with dark text.
    struct {
        const char *move;
        uint32_t bg;
        uint32_t ink;
    } MOVES[] = {{"Fold", FOLD_BG, 0xffffff}, {"Bet 40", GOLD, BET_INK}, {"Raise 120", GOLD, BET_INK},
        {"All in", GOLD, BET_INK}, {"Call", 0xffffff, INK}, {"Check", 0xffffff, INK}
    };
    for (const auto &mv : MOVES) {
        Game m = mock_game(REF_MOCKS[3]);
        snprintf(m.bot_move, sizeof(m.bot_move), "%s", mv.move);
        Layout ml = make_layout(f, make_view(m));
        const BubbleBox &bb = ml.bubbles[0];
        CHECK(bb.shown && bb.bg == mv.bg && bb.line[0].color == mv.ink, "%s: bubble %06x, text %06x (got %06x, %06x)",
              mv.move, mv.bg, mv.ink, bb.bg, bb.line[0].color);
        std::vector<uint8_t> pic2(BUBBLE_PIC_BYTES);
        BubblePic q = draw_bubble(f, bb, pic2.data());
        const uint16_t *c2 = (const uint16_t *)pic2.data();
        const uint8_t *a2 = pic2.data() + (size_t)q.w * q.h * 2;
        CHECK(c2[(q.h / 2) * q.w + 2] == rgb565(mv.bg) && a2[(q.h / 2) * q.w + 3] > 128, "%s: the tail is the bubble's color",
              mv.move);
    }
    // The raise picker's gold bubble has one line, no size under it; "Fold?" has "Press again" under it.
    Layout pk = make_layout(f, make_view(mock_game(REF_MOCKS[4])));
    CHECK(pk.bubbles[1].shown && !strcmp(pk.bubbles[1].line[0].text, "Raise to 120") && !pk.bubbles[1].sub.shown &&
          !pk.bubbles[1].line[1].shown, "the raise bubble says Raise to 120 and nothing under it");
    Layout fa = make_layout(f, make_view(mock_game(REF_MOCKS[5])));
    CHECK(fa.bubbles[1].sub.shown && !strcmp(fa.bubbles[1].sub.text, "Press again"), "Fold? says Press again under it");
    Game thinking = mock_game(REF_MOCKS[6]);
    CHECK(make_layout(f, make_view(thinking)).bubbles[0].bg == 0xffffff, "the thinking dots stay white");
    printf("ok   bubbles: no earlier street's move; box and tail are one picture; hand names have no outline%s\n",
           out_dir ? ", zoom saved" : "");
}

/* ---------- 11. the open ---------- */

static void test_open()
{
    struct Ops {
        bool render_ok = true;
        bool send_ok = true;
        std::string log;
        bool render_into_spare()
        {
            log += "render,";
            return render_ok;
        }
        bool send_spare()
        {
            log += "send,";
            return send_ok;
        }
        void release_panel()
        {
            log += "release,";
        }
    };
    Ops ok;
    CHECK(first_frame(ok, true) && ok.log == "render,send,", "held: the frame is rendered, then sent at once (%s)",
          ok.log.c_str());
    Ops bad_render;
    bad_render.render_ok = false;
    CHECK(!first_frame(bad_render, true) && bad_render.log == "render,release,",
          "a failed render sends nothing and gives LVGL the panel (%s)", bad_render.log.c_str());
    Ops bad_send;
    bad_send.send_ok = false;
    CHECK(!first_frame(bad_send, true) && bad_send.log == "render,send,release,", "a failed send gives LVGL the panel");
    Ops not_held;
    CHECK(!first_frame(not_held, false) && not_held.log.empty(), "not held: nothing to send, LVGL draws as usual");
    printf("ok   open: the first frame is the whole table in one step, LVGL draws it only when that fails\n");
}

/* ---------- 11b. the home bar ---------- */

// Brookesia's home bar follows the rule every app has (main/home_bar_rule.hpp, test_home_bar.cpp): hidden over
// the table, shown by a touch, hidden 3 s after the finger lifts. Poker has no copy of its own, and no touch
// controls (the keys play), so a touch that shows the bar never acts on the table.
static void test_home_bar()
{
    std::ifstream f("../../components/brookesia_app_poker/esp_brookesia_app_poker.cpp");
    std::stringstream ss;
    ss << f.rdbuf();
    std::string app = ss.str();
    CHECK(!app.empty(), "could not read the Poker app");
    CHECK(app.find("setIndicatorBarVisible") == std::string::npos && app.find("home_bar") == std::string::npos,
          "the Poker app runs its own home bar rule again: main/home_bar.cpp does it for every app");
    CHECK(app.find("LV_EVENT_CLICKED") == std::string::npos && app.find("LV_EVENT_PRESSED") == std::string::npos,
          "Poker has a touch control: a touch that shows the bar would also act on the table");
    printf("ok   home bar: Poker uses the shared rule and has no touch control a touch could hit\n");
}

/* ---------- 12. the result banner, the gaps, the dots, the hidden tabs ---------- */

static void test_banner_dots_tabs(const char *out_dir)
{
    Fonts f = fonts();
    // The banner per result: a pill 42 px tall sized to its words, centered on the pot's row; gold with dark brown
    // words when you win, red with white when you lose, light gray with dark on a split; no chip, no number.
    struct {
        int mock;
        uint32_t bg;
        uint32_t ink;
        const char *word;
    } R[] = {
        {13, GOLD, BET_INK, "You win"},
        {15, FOLD_BG, 0xffffff, "You lose"},
        {16, SPLIT_BG, INK, "Split pot"},
        {17, FOLD_BG, 0xffffff, "You lose"},
        {18, GOLD, BET_INK, "You win"},
        {20, GOLD, BET_INK, "You win the match"},
        {21, FOLD_BG, 0xffffff, "You lose the match"},
    };
    std::vector<uint8_t> pic(BANNER_PIC_BYTES);
    for (const auto &r : R) {
        Layout L = make_layout(f, make_view(mock_game(REF_MOCKS[r.mock - 1])));
        const BannerBox &b = L.banner;
        CHECK(b.shown && !L.pot.coin && !L.pot.word.shown && !L.pot.num.shown, "mockup %d: the banner replaces the pot", r.mock);
        CHECK(b.h == 42 && b.y + b.h / 2 == POT_Y + CHIPS_H / 2 && b.w == b.word.w + 2 * BANNER_PAD_X &&
              abs(b.x + b.w / 2 - SCREEN / 2) <= 1, "mockup %d: a 42 px pill sized to its words (%d wide), centered", r.mock, b.w);
        CHECK(b.bg == r.bg && b.word.color == r.ink && !strcmp(b.word.text, r.word), "mockup %d: %s on %06x (got \"%s\")", r.mock,
              r.word, r.bg, b.word.text);
        CHECK(!strpbrk(b.word.text, "0123456789"), "mockup %d: no number in the banner", r.mock);
        CHECK(FONT_PX[b.word.font] == 24, "bold 24 px words");
        CHECK(abs((b.word.x - b.x) - (b.x + b.w - b.word.x - b.word.w)) <= 1, "mockup %d: the words are centered", r.mock);
        CHECK(on_glass(b.x, b.y, b.w, b.h) && banner_pic_w(b) * BANNER_PIC_H * 3 <= (int)BANNER_PIC_BYTES,
              "mockup %d: the banner is on the glass and fits its picture", r.mock);
        draw_banner(f, b, pic.data());
        int W = banner_pic_w(b);
        const uint16_t *rgb = (const uint16_t *)pic.data();
        const uint8_t *alpha = pic.data() + (size_t)W * BANNER_PIC_H * 2;
        int px = BANNER_PAD + 14;  // inside the pill, left of the words
        int py = BANNER_PAD + b.h / 2;
        CHECK(rgb[py * W + px] == rgb565(r.bg) && alpha[py * W + px] == 255, "mockup %d: the pill's color", r.mock);
        int under = alpha[(BANNER_PAD + b.h + 2) * W + W / 2];
        CHECK(under > 10 && under < 160, "mockup %d: a soft shadow under the pill (%d)", r.mock, under);
        // The match win's sweep lightens a band of the pill only, and leaves the picture as it was at the end.
        std::vector<uint16_t> orig(rgb, rgb + W * BANNER_PIC_H);
        std::vector<uint16_t> out(W * BANNER_PIC_H);
        banner_sweep(b, orig.data(), out.data(), b.w / 2.0f - SWEEP_W / 2.0f);
        int lighter = 0;
        int outside = 0;
        for (int y = 0; y < BANNER_PIC_H; y++) {
            for (int x = 0; x < W; x++) {
                if (out[y * W + x] != orig[y * W + x]) {
                    bool in_band = (x >= BANNER_PAD + b.w / 2 - SWEEP_W / 2 - 1) && (x <= BANNER_PAD + b.w / 2 + SWEEP_W / 2 + 1);
                    lighter += in_band;
                    outside += !in_band || (alpha[y * W + x] == 0);
                }
            }
        }
        CHECK(lighter > 500 && outside == 0, "mockup %d: the sweep lightens its band of the pill only (%d, %d outside)", r.mock,
              lighter, outside);
        banner_sweep(b, orig.data(), out.data(), (float)b.w + 20);
        CHECK(out == orig, "mockup %d: past the end the banner is as drawn", r.mock);
    }
    // One gap between a chip and its text everywhere: the corners, the pot (both sides), the banner (both sides).
    Layout run = make_layout(f, make_view(mock_game(REF_MOCKS[11])));  // "All in (chip) 840"
    std::vector<int> gaps30;
    for (const RowBox &r : {run.chips[0], run.chips[1], run.pot}) {
        gaps30.push_back(r.num.x - (r.coin_x + COIN));
    }
    gaps30.push_back(run.pot.coin_x - (run.pot.word.x + run.pot.word.w));
    for (int g : gaps30) {
        CHECK(g == ROW_GAP, "a 30 px chip's gap is %d px, got %d", ROW_GAP, g);
    }
    CHECK(chip_gap(COIN) == ROW_GAP, "the 30 px chip's gap is ROW_GAP");
    // The thinking dots, fading (section 15.2): three 9 px dots, no text, that do not move; each fades from 0.25
    // to full and back in turn, 150 ms apart, a 1.2 s loop.
    Layout think = make_layout(f, make_view(mock_game(REF_MOCKS[6])));
    const BubbleBox &tb = think.bubbles[0];
    CHECK(tb.shown && tb.dots && !tb.line[0].shown && tb.bg == 0xffffff, "the thinking bubble is white with dots, no text");
    CHECK(DOT == 9 && DOT_COLOR == 0x112233 && DOT_LOOP_MS == 1200 && DOT_STAGGER_MS == 150 && DOT_FRAME_MS == 50 &&
          DOT_DIM == 0.25f, "9 px #123 dots from 0.25, 150 ms apart, 1.2 s loop, 20 frames a second");
    for (int i = 0; i < 3; i++) {
        float top = 0;
        float low = 1;
        uint32_t when = 0;
        for (uint32_t t = 0; t < DOT_LOOP_MS; t += 5) {
            float o = dot_opacity(i, t);
            if (o > top) {
                top = o;
                when = t;
            }
            low = fminf(low, o);
        }
        CHECK(fabsf(top - 1) < 0.01f && fabsf(low - 0.25f) < 1e-6f, "dot %d fades from 0.25 to full (%.2f to %.2f)", i, low, top);
        CHECK(abs((int)when - (int)(i * DOT_STAGGER_MS + DOT_PULSE_MS / 2)) <= 5, "dot %d is full %u ms in (at %u)", i,
              i * DOT_STAGGER_MS + DOT_PULSE_MS / 2, when);
        CHECK(dot_opacity(i, (i * DOT_STAGGER_MS + 900) % DOT_LOOP_MS) == 0.25f &&
              fabsf(dot_opacity(i, i * DOT_STAGGER_MS + 300 + DOT_LOOP_MS) - 1) < 0.01f,
              "dot %d rests dim between fades and loops every 1.2 s", i);
        int x;
        int y;
        dot_spot(tb, i, &x, &y);
        CHECK(x >= tb.x && x + DOT <= tb.x + tb.w && y >= tb.y && y + DOT <= tb.y + tb.h, "dot %d sits inside the bubble", i);
    }
    {
        std::string app = app_source();
        size_t at = app.find("void place_dots(uint32_t now)");
        std::string body = app.substr(at, app.find("\n}\n", at) - at);
        CHECK(body.find("dot_opacity(") != std::string::npos && body.find("lv_obj_set_pos(s.dots[i], x, y);") != std::string::npos &&
              body.find("rise") == std::string::npos && app.find("peek_frame") == std::string::npos,
              "the app fades the dots in place, and nothing peeks");
    }
    // Hidden tabs: a key that does nothing has no tab; the key still does nothing.
    for (int m : {7, 12, 19}) {
        Layout l = make_layout(f, make_view(mock_game(REF_MOCKS[m - 1])));
        CHECK(!l.tabs[0].shown && !l.tabs[1].shown && !l.tabs[2].shown, "mockup %d: no tab while the keys wait", m);
    }
    Game top = mock_game(REF_MOCKS[4]);
    top.press(Key::LAST, true);
    Layout tl = make_layout(f, make_view(top));
    CHECK(tl.tabs[0].shown && tl.tabs[1].shown && !tl.tabs[2].shown, "the largest size: no More tab");
    std::string before_more = digest(top);
    CHECK(!top.press(Key::LAST, false) && digest(top) == before_more, "and Last still does nothing there");
    Game noraise = mock_game(REF_MOCKS[3]);
    noraise.p[0].chips = 40;  // the call takes everything: no raise
    Layout nl = make_layout(f, make_view(noraise));
    CHECK(nl.tabs[0].shown && nl.tabs[1].shown && !nl.tabs[2].shown, "no raise possible: no Raise tab");
    if (out_dir) {
        render::Art art;
        for (uint32_t t : {0u, 200u, 350u, 500u}) {
            render::Canvas cv(SCREEN, SCREEN);
            render::screen(cv, f, art, think, s_texture, t);
            char path[512];
            snprintf(path, sizeof(path), "%s/poker_dots_%03u.png", out_dir, t);
            CHECK(render::save(cv, path), "wrote %s", path);
        }
    }
    printf("ok   banner: colors, words, sized and centered, the sweep; one chip gap everywhere; the dots hop; idle keys have no tab\n");
}

/* ---------- 13. the motion: chips, plans, the toss ---------- */

// Plays a plan's chips on the counts a shows, departures and landings in time order: the counts it ends on, and
// whether any count went below 0 on the way. Also checks the plan is in time order and ends last.
struct Played {
    int count[3] = {};
    bool negative = false;
    bool ordered = true;
    uint32_t last_motion = 0;  // when the last chip, card or D stops
};

static Played play_counts(const Game &a, const Plan &p)
{
    Played r;
    View va = make_view(a);
    r.count[0] = va.chips[0];
    r.count[1] = va.chips[1];
    r.count[2] = pot_count(a);
    struct Ev {
        uint32_t at;
        int order;
        int who;
        int delta;
    };
    std::vector<Ev> ev;
    for (int i = 0; i < p.n; i++) {
        const Step &st = p.steps[i];
        if (i > 0 && st.at < p.steps[i - 1].at) {
            r.ordered = false;
        }
        uint32_t stop = st.at;
        switch (st.kind) {
        case StepKind::CHIP:
            ev.push_back({st.at, i * 2, st.i, -st.amount});
            ev.push_back({st.at + st.dur, i * 2 + 1, st.to, st.amount});
            stop = st.at + st.dur;
            break;
        case StepKind::COUNT:
            ev.push_back({st.at, i * 2, st.i, 1 << 30});
            ev.back().delta = st.amount - (1 << 30);  // marks a set, below
            break;
        case StepKind::DEAL:
            stop = st.at + DEAL_MS + ((st.card.kind == CardKind::FACE) ? FLIP_MS : 0);
            break;
        case StepKind::FLIP:
            stop = st.at + FLIP_MS;
            break;
        case StepKind::COLLECT:
            stop = st.at + DEAL_MS;
            break;
        default:
            break;
        }
        if (st.kind != StepKind::END) {
            r.last_motion = std::max(r.last_motion, stop);
        }
    }
    if (p.n == 0 || p.steps[p.n - 1].kind != StepKind::END) {
        r.ordered = false;
    }
    std::stable_sort(ev.begin(), ev.end(), [](const Ev &x, const Ev &y) { return x.at < y.at || (x.at == y.at && x.order < y.order); });
    for (const Ev &e : ev) {
        if (e.delta < -(1 << 29)) {
            r.count[e.who] = e.delta + (1 << 30);
        } else {
            r.count[e.who] += e.delta;
        }
        r.negative = r.negative || r.count[e.who] < 0;
    }
    return r;
}

static int steps_of(const Plan &p, StepKind k)
{
    int n = 0;
    for (int i = 0; i < p.n; i++) {
        n += p.steps[i].kind == k;
    }
    return n;
}

static const Step *first_of(const Plan &p, StepKind k)
{
    for (int i = 0; i < p.n; i++) {
        if (p.steps[i].kind == k) {
            return &p.steps[i];
        }
    }
    return nullptr;
}

static uint32_t last_chip_landing(const Plan &p)
{
    uint32_t t = 0;
    for (int i = 0; i < p.n; i++) {
        if (p.steps[i].kind == StepKind::CHIP) {
            t = std::max(t, p.steps[i].at + p.steps[i].dur);
        }
    }
    return t;
}

// Checks one change's plan: the counts end where the game is, never below 0, in order, nothing moves after it.
static void check_plan(const Game &a, const Game &b, Cause cause, const char *where, int *plans, bool fresh = false)
{
    Plan p;
    plan_change(a, b, cause, p, fresh);
    Played r = play_counts(a, p);
    View vb = make_view(b);
    CHECK(r.count[0] == vb.chips[0] && r.count[1] == vb.chips[1] && r.count[2] == pot_count(b),
          "%s: the counts end at %d/%d/%d, the game has %d/%d/%d", where, r.count[0], r.count[1], r.count[2], vb.chips[0],
          vb.chips[1], pot_count(b));
    CHECK(!r.negative, "%s: no count goes below 0", where);
    // The piles, played as the app does: a stack's chip leaves its pile's top as it launches, a chip lands on the
    // top as it lands, a COUNT sets the pile at once. Each leaves from or lands on the top, and the piles end where
    // the counts say (the screen after the plan shows no jump).
    {
        View va = make_view(a);
        int pile[2] = {pile_chips(va.chips[0]), pile_chips(va.chips[1])};
        struct Ev {
            uint32_t t;
            int order;
            const Step *st;
            bool land;
        };
        std::vector<Ev> evs;
        for (int i = 0; i < p.n; i++) {
            const Step &st = p.steps[i];
            if (st.kind == StepKind::CHIP) {
                evs.push_back({st.at, i, &st, false});
                evs.push_back({st.at + st.dur, i, &st, true});
            } else if ((st.kind == StepKind::COUNT) && (st.i != (int8_t)Spot::POT)) {
                evs.push_back({st.at, i, &st, false});
            }
        }
        std::stable_sort(evs.begin(), evs.end(), [](const Ev &x, const Ev &y) { return x.t < y.t; });
        bool tops = true;
        bool inside = true;
        for (const Ev &e : evs) {
            const Step &st = *e.st;
            if (st.kind == StepKind::COUNT) {
                pile[st.i] = pile_chips(st.amount);
                continue;
            }
            if (!e.land && (st.i != (int8_t)Spot::POT)) {
                tops = tops && (st.slot == std::max(0, pile[st.i] - 1));
                pile[st.i] = st.pile;
            } else if (e.land && (st.to != (int8_t)Spot::POT)) {
                bool grows = st.pile > pile[st.to];
                tops = tops && (st.slot == (grows ? pile[st.to] : std::max(0, pile[st.to] - 1)));
                pile[st.to] = st.pile;
            }
            inside = inside && (pile[0] >= 0) && (pile[0] <= PILE_MAX) && (pile[1] >= 0) && (pile[1] <= PILE_MAX);
        }
        View vb2 = make_view(b);
        CHECK(tops && inside, "%s: each chip leaves from or lands on the top of its pile, the piles within 0 to 10", where);
        CHECK(pile[0] == pile_chips(vb2.chips[0]) && pile[1] == pile_chips(vb2.chips[1]),
              "%s: the piles end at %d/%d, the counts want %d/%d", where, pile[0], pile[1], pile_chips(vb2.chips[0]),
              pile_chips(vb2.chips[1]));
    }
    CHECK(r.ordered && p.n < MAX_STEPS, "%s: the plan is in time order and ends last (%d steps)", where, p.n);
    CHECK(r.last_motion <= p.end, "%s: everything has stopped by the end (%u, %u)", where, r.last_motion, p.end);
    const Step *banner = first_of(p, StepKind::BANNER);
    if (banner) {
        CHECK(banner->at >= last_chip_landing(p), "%s: the banner comes after the last chip lands", where);
    }
    (*plans)++;
}

static void test_motion()
{
    // Shares: n chips carry an amount exactly, no chip carries less than 0 or one more than another.
    for (int amount = 0; amount <= 1200; amount += (amount < 100) ? 1 : 7) {
        for (int n = 1; n <= 12; n++) {
            int sum = 0;
            int lo = 1 << 30;
            int hi = -1;
            for (int k = 1; k <= n; k++) {
                int a = share_of(amount, n, k);
                sum += a;
                lo = std::min(lo, a);
                hi = std::max(hi, a);
            }
            if (sum != amount || lo < 0 || hi - lo > 1) {
                CHECK(false, "%d in %d chips: the shares add to %d (from %d to %d)", amount, n, sum, lo, hi);
            }
        }
    }
    CHECK(share_of(100, 6, 1) == 17 && share_of(100, 6, 2) == 16 && share_of(100, 6, 3) == 17,
          "the page's Math.round shares: 100 in 6 is 17, 16, 17, ...");
    // The piles (section 17): one chip per 100 (1000 / 10), rounded up, at least one above 0, none at 0, 10 at most.
    CHECK(PILE_MAX == 10 && PILE_UNIT == 100 && PILE_DY == 5, "10 chips at most, one per 100, 5 px apart");
    CHECK(pile_chips(0) == 0 && pile_chips(-5) == 0 && pile_chips(1) == 1 && pile_chips(100) == 1 && pile_chips(101) == 2 &&
          pile_chips(760) == 8 && pile_chips(999) == 10 && pile_chips(1000) == 10 && pile_chips(5000) == 10,
          "pile chips: 0 none, 1 and 100 one, 101 two, 760 eight, 1000 ten");
    for (int a = 0; a < 1000; a++) {
        if ((pile_chips(a + 1) < pile_chips(a)) || ((a > 0) && (pile_chips(a) < 1)) || (pile_chips(a + 1) - pile_chips(a) > 1)) {
            CHECK(false, "%d: more chips never shows fewer, any amount shows one, a chip at a time", a);
        }
    }
    CHECK(pile_chip_top(0, 0) == 410 && pile_chip_top(1, 0) == 124 && pile_chip_top(1, 9) == 124 - 45 && pile_chip_top(0, 1) == 405,
          "the piles' bottom chips sit where the coins were (410, and 124 under the opponent's cards), 5 px a chip up");
    CHECK(OPP_CHIPS_Y + CHIPS_H == OPP_CARD_Y + CARD_H - 1 && ME_CHIPS_Y + CHIPS_H == ME_CARD_Y + CARD_H + 1,
          "both counts line up with the bottom of their player's cards");
    // The chip path, the page's toPot and toStack (section 9): to the pot the vertical motion leads (up from your
    // stack, down from the opponent's), from the pot the sideways motion leads, and each is the other backwards.
    float x;
    float y;
    chip_path(40, 409, 225, 181, 0.3f, true, &x, &y);
    CHECK((409 - y) / 228 > (x - 40) / 185 + 0.2f, "at 30 %% a chip from your stack has gone further up than sideways");
    CHECK(fabsf(x - (40 + 185 * 0.09f)) < 0.01f && fabsf(y - (409 - 228 * 0.51f)) < 0.01f,
          "your stack to the pot: the page's toPot at 30 %% (%.2f, %.2f)", x, y);
    chip_path(40, 65, 225, 181, 0.3f, true, &x, &y);
    CHECK((y - 65) / 116 > (x - 40) / 185 + 0.2f, "at 30 %% a chip from the opponent's stack has gone further down than sideways");
    chip_path(40, 409, 225, 181, 1, true, &x, &y);
    CHECK(x == 225 && y == 181, "and lands on the pot");
    chip_path(225, 181, 40, 409, 0.3f, false, &x, &y);
    CHECK((225 - x) / 185 > (y - 181) / 228 + 0.2f, "at 30 %% a chip from the pot has gone further sideways than down");
    for (int i = 0; i <= 20; i++) {
        float ax, ay, bx, by;
        chip_path(40, 409, 225, 181, i / 20.0f, true, &ax, &ay);
        chip_path(225, 181, 40, 409, 1 - i / 20.0f, false, &bx, &by);
        if (fabsf(ax - bx) > 0.01f || fabsf(ay - by) > 0.01f) {
            CHECK(false, "to the pot is the pot to stack curve backwards at %d of 20", i);
        }
    }
    CHECK(BET_FLY_MS == 440 && BET_GAP_MS == 90, "the page's bet timing: 440 ms a chip, 90 ms apart");
    std::ifstream app_file("../../components/brookesia_app_poker/esp_brookesia_app_poker.cpp");
    std::stringstream app_ss;
    app_ss << app_file.rdbuf();
    CHECK(app_ss.str().find("f.to == (uint8_t)Spot::POT, &x, &y)") != std::string::npos,
          "the app flies chips to the pot on the toPot curve");

    // Every change of the seeded matches (and of random play): the counts follow the chips to the game's totals.
    int plans = 0;
    for (const RefMatch &m : REF_MATCHES) {
        Game g = seeded_match(m.seed);
        for (int i = 0; i < m.steps; i++) {
            char k = m.step[i].key;
            Game before = g;
            g.flow_n = 0;
            Cause cause = Cause::PRESS;
            if (k == 'T') {
                cause = (g.wait == Wait::BOT) ? Cause::BOT : Cause::RUNOUT;
                fire(g);
            } else {
                // one press at a time, as the board takes them
                Key key = (k == 'F' || k == 'f') ? Key::FIRST : (k == 'M' || k == 'm') ? Key::MIDDLE : Key::LAST;
                if (!g.press(key, k >= 'a')) {
                    continue;
                }
            }
            char where[48];
            snprintf(where, sizeof(where), "seed %u step %d", m.seed, i);
            if (needs_plan(before, g)) {
                check_plan(before, g, cause, where, &plans);
            }
        }
    }
    for (uint32_t seed = 1; seed <= 40; seed++) {
        Game g = seeded_match(seed * 7919);
        uint32_t k = seed;
        for (int n = 0; n < 1500 && !(g.phase == Phase::OVER && g.match_over); n++) {
            Game before = g;
            g.flow_n = 0;
            Cause cause = Cause::PRESS;
            if (g.wait != Wait::NONE) {
                cause = (g.wait == Wait::BOT) ? Cause::BOT : Cause::RUNOUT;
                fire(g);
            } else {
                k = k * 1103515245 + 12345;
                int r = (k >> 16) % 10;
                Key key = (r < 5) ? Key::MIDDLE : (r < 8) ? Key::LAST : Key::FIRST;
                if (!g.press(key, r == 7)) {
                    continue;
                }
            }
            if (needs_plan(before, g)) {
                char where[48];
                snprintf(where, sizeof(where), "random seed %u move %d", seed, n);
                check_plan(before, g, cause, where, &plans);
            }
        }
        if (g.match_over) {
            Game before = g;
            g.flow_n = 0;
            g.press(Key::MIDDLE, false);  // Rematch
            Plan p;
            plan_change(before, g, Cause::PRESS, p);
            CHECK(steps_of(p, StepKind::COUNT) == 3 && p.steps[p.n - 1].kind == StepKind::END,
                  "seed %u: a rematch puts 500 back on each stack before the blinds", seed);
            check_plan(before, g, Cause::PRESS, "rematch", &plans);
        }
    }
    CHECK(plans > 3000, "plans checked: %d", plans);

    // A new hand: every card on the table goes back 40 ms apart, the blinds fly, then the four hole
    // cards come 120 ms apart (yours turning up, the opponent's face down).
    {
        Game a = mock_game(REF_MOCKS[12]);  // the showdown
        Game b = a;
        b.flow_n = 0;
        b.press(Key::MIDDLE, false);
        Plan p;
        plan_change(a, b, Cause::PRESS, p);
        CHECK(steps_of(p, StepKind::COLLECT) == 9, "all nine cards go back");
        std::vector<uint32_t> collect;
        uint32_t last_collect = 0;
        uint32_t first_blind = UINT32_MAX;
        uint32_t first_deal = UINT32_MAX;
        std::vector<int> deal_order;
        for (int i = 0; i < p.n; i++) {
            const Step &st = p.steps[i];
            if (st.kind == StepKind::COLLECT) {
                collect.push_back(st.at);
                last_collect = std::max(last_collect, st.at + DEAL_MS);
            } else if (st.kind == StepKind::CHIP) {
                first_blind = std::min(first_blind, st.at);
            } else if (st.kind == StepKind::DEAL) {
                first_deal = std::min(first_deal, st.at);
                deal_order.push_back(st.i);
                CHECK((st.i < 2) ? st.card.kind == CardKind::BACK : st.card.kind == CardKind::FACE,
                      "card %d is dealt %s", st.i, st.i < 2 ? "face down" : "to turn up");
            }
        }
        CHECK(collect.size() == 9 && collect[1] - collect[0] == COLLECT_GAP_MS && COLLECT_GAP_MS == 25 && COLLECT_MS == 240,
              "25 ms apart, 240 ms each");
        CHECK(b.dealer != a.dealer, "the button moved in this hand, and the plan still does not wait for it");
        CHECK(first_blind == 8 * COLLECT_GAP_MS + COLLECT_MS + 150, "the blinds start 150 ms after the last card is back, no D toss to wait for (got %u)", (unsigned)first_blind);
        CHECK(first_of(p, StepKind::CLEAR) && first_of(p, StepKind::CLEAR)->at == 0, "the banner and the +N go first");
        CHECK(first_blind >= last_collect && first_deal > first_blind, "the cards are back before the blinds, the deal after");
        CHECK(deal_order == std::vector<int>({7, 0, 8, 1}), "you, the opponent, you, the opponent");
        CHECK(first_of(p, StepKind::TABS_UP) && first_of(p, StepKind::TABS_UP)->at == TAB_FLASH_MS,
              "the Deal tab goes up after its press shows");
    }
    // Folds: no card moves, the red Fold by whoever folded, then the hand's normal win or loss.
    for (int who = 0; who < 2; who++) {
        Game a = mock_game(REF_MOCKS[3]);  // facing a bet
        Game b = a;
        Cause cause;
        if (who == 0) {
            b.flow_n = 0;
            b.press(Key::FIRST, false);  // facing a bet: folds at once
            cause = Cause::PRESS;
        } else {
            a = mock_game(REF_MOCKS[6]);  // the opponent thinking
            b = a;
            b.flow_n = 0;
            b.apply_bot(Act::FOLD, 0, b.rng);
            cause = Cause::BOT;
        }
        Plan p;
        plan_change(a, b, cause, p);
        CHECK(steps_of(p, StepKind::DEAL) + steps_of(p, StepKind::FLIP) + steps_of(p, StepKind::COLLECT) == 0,
              "%s fold: no card moves", who ? "the opponent's" : "your");
        bool said = false;
        for (int i = 0; i < p.n; i++) {
            const Step &st = p.steps[i];
            if (st.kind == StepKind::BUBBLE && st.i == (who ? 0 : 1) && st.at == 0) {
                said = said || (st.bubble.shown && !strcmp(st.bubble.text, "Fold") && st.bubble.style == BubbleStyle::RED);
            }
        }
        CHECK(said, "%s fold: a red Fold bubble at once", who ? "the opponent's" : "your");
        const Step *chip = first_of(p, StepKind::CHIP);
        CHECK(chip && chip->i == (int)Spot::POT && chip->to == (who ? (int)Spot::ME : (int)Spot::OPP) && chip->bump,
              "%s fold: the pot goes to the other player, the count bumping", who ? "the opponent's" : "your");
        int w = who ? 0 : 1;  // the one who did not fold
        int gain = pile_chips(make_view(b).chips[w]) - pile_chips(make_view(a).chips[w]);
        CHECK(steps_of(p, StepKind::CHIP) == std::max(1, gain) && steps_of(p, StepKind::PLUS) == 1 && steps_of(p, StepKind::BANNER) == 1,
              "one chip per pile chip won (%d), one +N, the banner", steps_of(p, StepKind::CHIP));
        CHECK(first_of(p, StepKind::PLUS)->at == last_chip_landing(p), "the +N shows as the last chip lands");
        check_plan(a, b, cause, who ? "the opponent folds" : "you fold", &plans);
    }
    // A split: the chips go to both stacks in turn, both get their +N.
    {
        Game a = mock_game(REF_MOCKS[15]);
        a.phase = Phase::RUNOUT;
        a.result = Result::NONE;
        a.result_amt = -1;
        a.pot = 100;
        a.p[0].chips = 450;
        a.p[1].chips = 450;
        a.showdown = false;
        a.street = 3;
        Game b = a;
        b.flow_n = 0;
        b.runout();
        Plan p;
        plan_change(a, b, Cause::RUNOUT, p);
        int to_me = 0;
        int to_opp = 0;
        for (int i = 0; i < p.n; i++) {
            if (p.steps[i].kind == StepKind::CHIP) {
                (p.steps[i].to == (int)Spot::ME ? to_me : to_opp)++;
            }
        }
        // 450 + 50 each: the piles stay at 5 chips, so one chip lands on each
        CHECK(b.result == Result::SPLIT && to_me == 1 && to_opp == 1 && steps_of(p, StepKind::PLUS) == 2,
              "a split: a chip onto each pile, both +N");
        check_plan(a, b, Cause::RUNOUT, "split", &plans);
    }
    // An all in: more chips, then the pot bumps.
    {
        Game a = mock_game(REF_MOCKS[3]);
        a.p[0].chips = 300;  // fewer than the opponent: the largest size is your all in
        a.press(Key::LAST, true);
        Game b = a;
        b.flow_n = 0;
        b.press(Key::MIDDLE, false);
        Plan p;
        plan_change(a, b, Cause::PRESS, p);
        const Step *bump = first_of(p, StepKind::BUMP);
        CHECK(bump && bump->i == (int)Spot::POT && bump->at == last_chip_landing(p), "the pot bumps as the last all in chip lands");
        CHECK(b.flows[0].all_in && steps_of(p, StepKind::CHIP) == pile_chips(300),
              "an all in of %d flies its whole pile, %d chips", b.flows[0].amount, steps_of(p, StepKind::CHIP));
        int expect = pile_chips(300) - 1;
        bool tops = true;
        for (int i = 0; i < p.n; i++) {
            const Step &st = p.steps[i];
            if (st.kind == StepKind::CHIP) {
                tops = tops && (st.slot == expect) && (st.pile == expect);
                expect--;
            }
        }
        CHECK(tops, "each chip leaves from the top of the pile, the pile shrinking as it leaves");
    }
    // A match won (16.21): the pot onto your pile, the crown onto it 500 ms after the last chip, then the banner
    // and its halo once the crown is in. A match lost (8.7): the pot onto the opponent's pile, the crown onto it
    // 500 ms after the last chip, the spotlight and the banner 300 ms after it.
    for (int won = 0; won < 2; won++) {
        Game a = mock_game(REF_MOCKS[won ? 19 : 20]);
        a.phase = Phase::RUNOUT;
        a.match_over = false;
        a.result = Result::NONE;
        a.result_amt = -1;
        a.showdown = false;
        a.pot = 240;
        a.p[won ? 0 : 1].chips = 760;
        a.p[won ? 1 : 0].chips = 0;
        Game b = a;
        b.flow_n = 0;
        b.runout();
        Plan p;
        plan_change(a, b, Cause::RUNOUT, p);
        uint32_t last = last_chip_landing(p);
        const Step *crown = first_of(p, StepKind::CROWN);
        const Step *banner = first_of(p, StepKind::BANNER);
        CHECK(b.match_over && crown && banner && (crown->i == (won ? (int)Spot::ME : (int)Spot::OPP)) &&
              (crown->at == last + CROWN_AFTER_CHIP_MS), "match %s: the crown onto the winner's pile %u ms after the last chip",
              won ? "won" : "lost", CROWN_AFTER_CHIP_MS);
        if (won) {
            const Step *halo = first_of(p, StepKind::HALO);
            CHECK(halo && (banner->at == crown->at + CROWN_IN_MS) && (halo->at == banner->at) && !first_of(p, StepKind::SPOT),
                  "match won: the banner and its halo once the crown is in (%u ms after it starts)", CROWN_IN_MS);
        } else {
            const Step *spot = first_of(p, StepKind::SPOT);
            CHECK(spot && (spot->at == last + LOSS_BANNER_MS) && (banner->at == spot->at) && !first_of(p, StepKind::HALO),
                  "match lost: the spotlight and the banner %u ms after the last chip, no halo", LOSS_BANNER_MS);
        }
        int chips = 0;
        for (int i = 0; i < p.n; i++) {
            chips += (p.steps[i].kind == StepKind::CHIP) && (p.steps[i].to == (won ? (int)Spot::ME : (int)Spot::OPP));
        }
        CHECK(chips == pile_chips(1000) - pile_chips(760), "match %s: the pot lands on the pile chip by chip (%d)", won ? "won" : "lost",
              chips);
        View vb = make_view(b);
        CHECK(!strcmp(banner_text(vb.pot.result), won ? "You win the match" : "You lose the match"), "the match's words");
        check_plan(a, b, Cause::RUNOUT, "match end", &plans);
    }
    // The opponent's move pops in at once; the move that ends a street goes before the new cards come.
    {
        Game a = mock_game(REF_MOCKS[6]);
        a.p[0].acted = true;  // you checked: its check closes the turn
        Game b = a;
        b.flow_n = 0;
        b.apply_bot(Act::CHECK, 0, b.rng);  // checks behind: the river comes
        Plan p;
        plan_change(a, b, Cause::BOT, p);
        const Step *say = first_of(p, StepKind::BUBBLE);
        CHECK(say && say->at == 0 && say->i == 0 && !strcmp(say->bubble.text, "Check"), "the opponent's Check at once");
        const Step *deal = first_of(p, StepKind::DEAL);
        uint32_t gone = 0;
        for (int i = 0; i < p.n; i++) {
            if (p.steps[i].kind == StepKind::BUBBLE && p.steps[i].i == 0 && !p.steps[i].bubble.shown) {
                gone = p.steps[i].at;
            }
        }
        CHECK(deal && deal->i == 6 && gone >= BOT_SAY_MS && gone + BUBBLE_FADE_MS <= deal->at,
              "its Check shows, then fades before the river comes (%u, %d)", gone, deal ? (int)deal->at : -1);
    }
    // Keys that only move within your turn need no plan.
    {
        Game a = mock_game(REF_MOCKS[3]);
        Game b = a;
        b.flow_n = 0;
        b.press(Key::LAST, false);  // the sizes
        CHECK(!needs_plan(a, b), "opening the sizes just redraws");
        Game free_check = mock_game(REF_MOCKS[2]);  // checking is free
        Game c = free_check;
        c.flow_n = 0;
        c.press(Key::FIRST, false);  // Fold?
        CHECK(c.fold_arm && !needs_plan(free_check, c), "the fold question just redraws");
    }
    printf("ok   motion: shares add up, %d plans end on the game's counts, new hand, folds, split, all in, match ends\n",
           plans);
}

/* ---------- 14. the menu (First and Last together), the victory tally and the chord ---------- */

// A label's ink box (the pixels its glyphs cover), as render::text draws it.
static void ink_box(const Fonts &fonts, const TextBox &t, int *l, int *r, int *top, int *bot)
{
    const lv_font_t *f = fonts.f[t.font];
    const lv_font_fmt_txt_dsc_t *d = (const lv_font_fmt_txt_dsc_t *)f->dsc;
    int pen = t.x;
    int base = t.y + (f->line_height - f->base_line);
    *l = 100000;
    *r = -100000;
    *top = 100000;
    *bot = -100000;
    for (const char *p = t.text; *p;) {
        int gi = glyph_index(f, next_utf8(p));
        if (gi == 0) {
            continue;
        }
        const lv_font_fmt_txt_glyph_dsc_t &g = d->glyph_dsc[gi];
        if ((g.box_w > 0) && (g.box_h > 0)) {
            *l = std::min(*l, pen + g.ofs_x);
            *r = std::max(*r, pen + g.ofs_x + g.box_w);
            int gt = base - g.box_h - g.ofs_y;
            *top = std::min(*top, gt);
            *bot = std::max(*bot, gt + g.box_h);
        }
        pen += ((int)g.adv_w + 8) / 16;
    }
}

// Tab i's label sits in the middle of its tab (its ink within 1 px across, 1.5 px down), and the tab's middle is
// its key's (126, 240 and 354 px, as Orbit Duet's and 4 in a Row's tabs), with room on both sides.
static void check_tab_centered(const Fonts &f, const TabView &v, int i, const char *where)
{
    static const int KEY_MID[3] = {126, 240, 354};
    TabBox t = tab_box(f, v, i, false);
    if (!t.shown) {
        return;
    }
    int l, r, top, bot;
    ink_box(f, t.label, &l, &r, &top, &bot);
    float dx = (l + r) / 2.0f - (t.x + t.w / 2.0f);
    float dy = (top + bot) / 2.0f - t.h / 2.0f;
    CHECK(t.x + t.w / 2 == KEY_MID[i], "%s: tab %d \"%s\" is centered at %d, its key at %d", where, i, t.label.text,
          t.x + t.w / 2, KEY_MID[i]);
    CHECK(fabsf(dx) <= 1 && fabsf(dy) <= 1.5f, "%s: tab %d \"%s\" label off its tab's middle by %.1f, %.1f px", where, i,
          t.label.text, dx, dy);
    CHECK(l - t.x >= 4 && t.x + t.w - r >= 4, "%s: tab %d \"%s\" has %d and %d px either side", where, i, t.label.text,
          l - t.x, t.x + t.w - r);
}

static void test_menu()
{
    Fonts f = fonts();
    // At the open there is no question (Sandy, 2026-12-06): a saved match still being played goes on, none or
    // one that ended opens a new match.
    Game playing = mock_game(REF_MOCKS[3]);
    Game between = mock_game(REF_MOCKS[12]);  // a hand over, the match goes on
    Game ended = mock_game(REF_MOCKS[19]);
    Game idle;
    CHECK(keep_saved(true, playing) && keep_saved(true, between), "a match in a hand or between hands goes on");
    CHECK(!keep_saved(true, ended) && !keep_saved(false, playing) && !keep_saved(true, idle),
          "a match that ended, nothing saved or no match: a new one");
    std::string app = app_source();
    size_t st = app.find("void start(void)");
    std::string start = app.substr(st, app.find("\n}\n", st) - st);
    CHECK(start.find("s.menu = Menu();") != std::string::npos && start.find("menu_show") == std::string::npos &&
          app.find("open_with_choice") == std::string::npos && app.find("choice_") == std::string::npos &&
          app.find("\"Continue\"") == std::string::npos && app.find("\"New match\"") == std::string::npos,
          "the app opens on the table with no menu and has no Continue or New match");
    // The menu's keys and tabs: Close over First, no Middle tab, Clear over Last.
    Menu m;
    Wins w;
    w.n[0] = 7;
    w.n[1] = 4;
    CHECK(menu_press(m, w, Key::FIRST, false) == MenuAct::NONE, "no menu up: its keys do nothing");
    menu_open(m);
    TabView tabs[3];
    menu_tabs(m, tabs);
    CHECK(!strcmp(tabs[0].text, "Close") && tabs[0].style == TabStyle::CALL && tabs[1].empty &&
          !strcmp(tabs[2].text, "Clear") && tabs[2].style == TabStyle::FOLD && !tab_box(f, tabs[1], 1, false).shown &&
          tab_box(f, tabs[2], 2, false).bg == tab_box(f, key_map(mock_game(REF_MOCKS[5])).tabs[0], 0, false).bg,
          "the tabs: Close over First, none over Middle, Clear over Last, red like Fold");
    for (int i = 0; i < 3; i++) {
        check_tab_centered(f, tabs[i], i, "the menu");
    }
    CHECK(menu_press(m, w, Key::MIDDLE, false) == MenuAct::NONE && m.up && !m.armed, "Middle does nothing");
    CHECK(menu_press(m, w, Key::FIRST, true) == MenuAct::NONE && menu_press(m, w, Key::LAST, true) == MenuAct::NONE &&
          menu_press(m, w, Key::MIDDLE, true) == MenuAct::NONE && m.up && !m.armed, "long presses do nothing");
    // Clear arms first, as Fold does when checking is free: the tab says Clear? in Fold's red.
    CHECK(menu_press(m, w, Key::LAST, false) == MenuAct::ARM && m.up && m.armed && w.n[0] == 7 && w.n[1] == 4,
          "Last once arms Clear and clears nothing");
    menu_tabs(m, tabs);
    CHECK(!strcmp(tabs[2].text, "Clear?") && tabs[2].style == TabStyle::FOLD && !strcmp(tabs[0].text, "Close") &&
          tab_box(f, tabs[2], 2, false).bg == tab_box(f, key_map(mock_game(REF_MOCKS[5])).tabs[0], 0, false).bg,
          "armed: the tab says Clear? in the red of Fold?");
    for (int i = 0; i < 3; i++) {
        check_tab_centered(f, tabs[i], i, "the menu, Clear armed");
    }
    PanelBox armed = panel_box(f, w, true);
    CHECK(!strcmp(armed.title.text, "Press again to clear wins") && armed.title.color == FOLD_BG &&
          !strcmp(panel_box(f, w, false).title.text, "Wins") && armed.title.x >= PANEL_X && armed.title.x + armed.title.w <= PANEL_X + PANEL_W,
          "armed: the panel's title says to press again, in red");
    CHECK(menu_press(m, w, Key::FIRST, false) == MenuAct::CLOSE && !m.up && !m.armed && w.n[0] == 7 && w.n[1] == 4,
          "First while armed closes the menu at once and clears nothing");
    menu_open(m);
    menu_press(m, w, Key::LAST, false);
    CHECK(menu_press(m, w, Key::MIDDLE, false) == MenuAct::DISARM && m.up && !m.armed && w.n[0] == 7,
          "Middle while armed only takes the question back");
    menu_press(m, w, Key::LAST, false);
    CHECK(menu_press(m, w, Key::LAST, true) == MenuAct::NONE && m.armed, "a long Last keeps the question");
    CHECK(menu_press(m, w, Key::LAST, false) == MenuAct::CLEAR && !m.up && !m.armed && w.n[0] == 0 && w.n[1] == 0,
          "Last again clears both to 0 and closes the menu");
    menu_open(m);
    menu_tabs(m, tabs);
    CHECK(!strcmp(tabs[2].text, "Clear") && tabs[2].style == TabStyle::FOLD, "reopened: Clear, in red, not armed");
    CHECK(menu_press(m, w, Key::FIRST, false) == MenuAct::CLOSE && !m.up, "First closes");
    // Fold's question, which Clear copies, has no timeout either: the game keeps it until a key.
    Game fq = mock_game(REF_MOCKS[2]);
    fq.press(Key::FIRST, false);
    CHECK(fq.fold_arm && fq.wait == Wait::NONE, "Fold? waits for a key, with no timer");
    // The chord opens the menu in every state of a match, never over the menu or with no match.
    int n = 0;
    for (const RefMatch &rm : REF_MATCHES) {
        Game g = seeded_match(rm.seed);
        for (int i = 0; i < rm.steps; i++) {
            if (rm.step[i].key == 'T') {
                fire(g);
            } else {
                page_press(g, rm.step[i].key);
            }
            Menu closed;
            Menu open;
            menu_open(open);
            CHECK(chord_opens_menu(g, closed) && !chord_opens_menu(g, open), "seed %u step %d: the chord opens the menu once",
                  rm.seed, i);
            n++;
        }
    }
    CHECK(!chord_opens_menu(idle, Menu()), "no match: no menu");
    CHECK(n > 3000, "states checked: %d", n);
    // The app: the chord shows the menu, keys go to it while it is up, the game's waits hold under it.
    CHECK(app.find("if (!s.playing && chord_opens_menu(s.game, s.menu)) {\n            menu_show();") != std::string::npos &&
          app.find("if (s.menu.up) {\n            menu_key(KEYS[i].key, long_press);") != std::string::npos &&
          app.find("if (s.playing || s.menu.up) {\n        s.wait_since = now;") != std::string::npos,
          "the app: the chord shows the menu, its keys go to it, the waits hold under it");
    // Every tab of every state is centered over its key.
    for (const RefMock &rm : REF_MOCKS) {
        KeyMap k = key_map(mock_game(rm));
        for (int i = 0; i < 3; i++) {
            check_tab_centered(f, k.tabs[i], i, rm.name);
        }
    }
    // The chord: First and Last within 100 ms open the menu once, and neither key also acts; alone each acts
    // as a press, 100 ms late when held.
    auto run = [](std::vector<std::pair<uint32_t, int>> changes, uint32_t until, int *chords, std::string *presses) {
        PokerKeys k;
        bool down[3] = {false, false, false};
        size_t c = 0;
        for (uint32_t t = 0; t <= until; t += 20) {
            while (c < changes.size() && changes[c].first <= t) {
                int key = changes[c].second;
                down[key < 0 ? -key - 1 : key - 1] = key > 0;
                c++;
            }
            KeyEvents e = k.update(down, t);
            *chords += e.chord;
            for (int i = 0; i < 3; i++) {
                if (e.press[i] != Press::NONE) {
                    *presses += std::string(i == 0 ? "F" : (i == 1 ? "M" : "L")) + (e.press[i] == Press::LONG ? "+" : "") +
                                "@" + std::to_string(t) + " ";
                }
            }
        }
    };
    int chords = 0;
    std::string presses;
    run({{0, 1}, {60, 3}, {300, -1}, {320, -3}}, 1500, &chords, &presses);
    CHECK(chords == 1 && presses.empty(), "First then Last 60 ms later: the chord, no press (%d, %s)", chords, presses.c_str());
    chords = 0;
    presses.clear();
    run({{0, 3}, {80, 1}, {900, -3}, {900, -1}}, 1500, &chords, &presses);
    CHECK(chords == 1 && presses.empty(), "Last then First, held long: still only the chord (%d, %s)", chords, presses.c_str());
    chords = 0;
    presses.clear();
    run({{0, 1}, {200, -1}}, 1000, &chords, &presses);
    CHECK(chords == 0 && presses == "F@200 ", "First alone: a press as it comes up (%s)", presses.c_str());
    chords = 0;
    presses.clear();
    run({{0, 1}, {160, 3}, {300, -3}, {400, -1}}, 1000, &chords, &presses);
    CHECK(chords == 0 && presses == "L@300 F@400 ", "Last 160 ms after First is no chord: two presses (%s)", presses.c_str());
    chords = 0;
    presses.clear();
    run({{0, 2}, {40, 1}, {100, -2}, {120, -1}}, 1000, &chords, &presses);
    CHECK(chords == 0 && presses == "M@100 F@140 ", "Middle with First is no chord: a quick First counts as it comes up (%s)",
          presses.c_str());
    chords = 0;
    presses.clear();
    run({{0, 1}, {800, -1}}, 1000, &chords, &presses);
    CHECK(chords == 0 && presses == "F+@600 ", "First held: a long press, 100 ms late (%s)", presses.c_str());
    printf("ok   menu: no question at the open; Close, Clear armed like Fold then clearing; tabs over their keys; the chord\n");
}

struct Box {
    int x, y, w, h;
    const char *what;
};

static bool overlaps(const Box &a, const Box &b)
{
    return (a.x < b.x + b.w) && (b.x < a.x + a.w) && (a.y < b.y + b.h) && (b.y < a.y + a.h);
}

static Box text_box(const Fonts &f, const TextBox &t, const char *what, float scale = 1)
{
    const lv_font_t *font = f.f[t.font];
    int w = (int)ceilf(t.w * scale);
    int h = (int)ceilf(font->line_height * scale);
    return {t.x - (w - t.w) / 2, t.y - (h - font->line_height) / 2, w, h, what};
}

// Everything the table can show at rest for a game, and what moves in place (a tab's press, a count's bump, a
// card's turn, the +N over any pile, the crown on a full pile), as boxes; the bubbles lifted over tallies of count.
static std::vector<Box> table_boxes(const Fonts &f, const Game &g, int count)
{
    View v = make_view(g);
    Layout L = make_layout(f, v);
    std::vector<Box> out;
    for (int i = 0; i < 3; i++) {
        if (L.tabs[i].shown) {
            out.push_back({L.tabs[i].x, 0, L.tabs[i].w, TAB_FLASH_H, "a tab"});
        }
    }
    for (int who = 0; who < 2; who++) {
        const RowBox &r = L.chips[who];
        out.push_back(text_box(f, r.num, "a count", BUMP));
        for (int k = 0; k < PILE_MAX; k++) {
            out.push_back({CHIPS_X - CHIP_PAD, pile_chip_top(who, k) - CHIP_PAD, CHIP_PIC, CHIP_PIC, "a pile"});
        }
        for (int pile = 1; pile <= ((who == 0) ? PILE_MAX : 1); pile++) {
            out.push_back(text_box(f, plus_box(f, who, 1000, pile), (who == 0) ? "your +N" : "the opponent's +N"));
        }
        int bx, by;
        crown_base(who, PILE_MAX, &bx, &by);
        out.push_back({bx - CROWN_BASE_X, by - CROWN_BASE_Y, CROWN_W, CROWN_H, "the match end's crown"});
    }
    for (const CardBox &c : L.cards) {
        int grow = (int)ceilf(CARD_W * (FLIP_LIFT - 1) / 2);
        out.push_back({c.x - grow, c.y - grow, CARD_W + 2 * grow, CARD_H + 2 * grow, "a card"});
    }
    if (L.banner.shown) {
        out.push_back({L.banner.x, L.banner.y, L.banner.w, L.banner.h, "the banner"});
    } else {
        if (L.pot.coin) {
            out.push_back({L.pot.coin_x - CHIP_PAD, L.pot.coin_y - CHIP_PAD, CHIP_PIC, CHIP_PIC, "the pot's chip"});
            out.push_back(text_box(f, L.pot.num, "the pot", BUMP));
        }
        if (L.pot.word.shown) {
            out.push_back(text_box(f, L.pot.word, "the pot's word"));
        }
    }
    for (int k = 0; k < 2; k++) {
        // bubbles[0] is the opponent's (tally 1), bubbles[1] yours (tally 0)
        BubbleBox b = lift_bubble(f, L.bubbles[k], 1 - k, count);
        if (b.shown) {
            BubblePic p = bubble_pic(b);
            out.push_back({p.x, p.y, p.w, b.h, "a bubble"});
        }
    }
    return out;
}

// A bubble lifted over a tally (lift_bubble): it rises only where it would meet the tally's block, then ends
// TALLY_BUBBLE_GAP above it; it stays on the glass, under the tabs and above the board. side: the tally's player.
static bool check_lift(const Fonts &f, const BubbleBox &asked, int side, int count, const char *what, int *lifted)
{
    if (!asked.shown) {
        return true;
    }
    TallyBox t = tally_box(f, side, count);
    Box block = {t.x, t.y, t.w, t.h, "the tally"};
    BubblePic pa = bubble_pic(asked);
    bool meets = overlaps(block, {pa.x, pa.y, pa.w, asked.h, "a bubble"});
    BubbleBox b = lift_bubble(f, asked, side, count);
    BubblePic p = bubble_pic(b);
    Box bb = {p.x, p.y, p.w, b.h, "a bubble"};
    bool ok = !overlaps(block, bb) && on_glass(bb.x, bb.y, bb.w, bb.h) && (b.x == asked.x) && (b.w == asked.w) &&
              (b.h == asked.h) && (b.line[0].y - b.y == asked.line[0].y - asked.y) && (b.sub.y - b.y == asked.sub.y - asked.y);
    if (meets) {
        ok = ok && (b.y + b.h == t.y - TALLY_BUBBLE_GAP) && (b.y < asked.y);
        (*lifted)++;
    } else {
        ok = ok && (b.y == asked.y);
    }
    if (side == 1) {
        ok = ok && (b.y >= TAB_FLASH_H + 8);
    } else {
        int grow = (int)ceilf(CARD_W * (FLIP_LIFT - 1) / 2);
        ok = ok && (b.y >= BOARD_Y + CARD_H + grow + 8);
    }
    CHECK(ok, "%s (tally %d, %d): %s at %d,%d %dx%d, lifted to %d (the block %d,%d %dx%d)", what, side, count,
          meets ? "meets it" : "clear", asked.x, asked.y, asked.w, asked.h, b.y, t.x, t.y, t.w, t.h);
    return ok;
}

static void check_tally_clear(const Fonts &f, const Game &g, const char *where, uint32_t seed, int step, int *n)
{
    Layout L = make_layout(f, make_view(g));
    for (int count : {0, 7, 99, 999}) {
        std::vector<Box> boxes = table_boxes(f, g, count);
        for (int who = 0; who < 2; who++) {
            TallyBox t = tally_box(f, who, count);
            Box a = {t.x, t.y, t.w, t.h, "the tally"};
            int l, r, top, bot;
            ink_box(f, t.num, &l, &r, &top, &bot);
            bool inside = (t.crown_x >= t.x) && (t.crown_x + TALLY_CROWN_W <= t.x + t.w) && (t.crown_y >= t.y) &&
                          (t.crown_y + TALLY_CROWN_H <= t.y + t.h) && (l >= t.x) && (r <= t.x + t.w) && (top >= t.y) &&
                          (bot + SHADOW_DY <= t.y + t.h);
            CHECK(inside && on_glass(a.x, a.y, a.w, a.h), "%s %u %d: tally %d (%d) leaves its box or the glass", where, seed,
                  step, who, count);
            // As the mockup (crown_mirror): the chip block mirrored. The crown's ink ends CHIPS_X from the right edge,
            // its middle on the coin's; the count right aligned chip_gap left of it, in the chip count's font, color,
            // line and shadow.
            const RowBox &row = L.chips[who];
            CHECK(t.crown_x + TALLY_CROWN_INK_X1 == SCREEN - CHIPS_X && std::abs(2 * t.crown_y + TALLY_CROWN_H - (2 * row.coin_y + COIN)) <= 1 &&
                      t.num.x + t.num.w == t.crown_x - chip_gap(COIN) && t.num.font == row.num.font && t.num.y == row.num.y &&
                      t.num.color == row.num.color && t.num.opa == row.num.opa && t.num_shadow.x == t.num.x &&
                      t.num_shadow.y == t.num.y + SHADOW_DY && t.num_shadow.color == row.num_shadow.color &&
                      t.num_shadow.opa == row.num_shadow.opa,
                  "%s %u %d: tally %d (%d): crown at %d,%d, count %d to %d, the chip count's line %d", where, seed, step, who,
                  count, t.crown_x, t.crown_y, t.num.x, t.num.x + t.num.w, row.num.y);
            for (const Box &b : boxes) {
                CHECK(!overlaps(a, b), "%s %u %d: tally %d (%d) at %d,%d %dx%d covers %s at %d,%d %dx%d", where, seed, step,
                      who, count, a.x, a.y, a.w, a.h, b.what, b.x, b.y, b.w, b.h);
            }
            (*n)++;
        }
        // Each bubble lifted only where it meets its player's tally, and then 8 px clear of it.
        int lifted = 0;
        check_lift(f, L.bubbles[0], 1, count, where, &lifted);
        check_lift(f, L.bubbles[1], 0, count, where, &lifted);
    }
}

static void test_wins()
{
    Fonts f = fonts();
    // The text in NVS.
    Wins w;
    w.n[0] = 7;
    w.n[1] = 4;
    char t[16];
    Wins r;
    CHECK(save_wins(w, t, sizeof(t)) && !strcmp(t, "W1 7 4") && load_wins(t, &r) && r.n[0] == 7 && r.n[1] == 4,
          "the tally saves as \"W1 7 4\" and loads back (%s)", t);
    for (const char *bad : {"", "W2 1 1", "W1 1", "W1 -1 2", "W1 1 2 3", "W1 1000 0", "W1 a b", "W11 1 1", "W1 1 2 "}) {
        Wins keep = r;
        CHECK(!load_wins(bad, &r) && r.n[0] == keep.n[0] && r.n[1] == keep.n[1], "\"%s\" does not load", bad);
    }
    // Counting: whole matches with the game's own keys, two in a row from each seed. Each match end counts once,
    // for its winner; the Deal after it counts nothing and starts the next match.
    int ends = 0;
    for (uint32_t seed = 1; seed <= 40; seed++) {
        Game g;
        g.rng.a = seed;
        g.new_match();
        Wins tally;
        Rng pick;
        pick.a = seed * 17;
        int matches = 0;
        for (int steps = 0; (steps < 9000) && (matches < 2); steps++) {
            Game before = g;
            if (g.phase == Phase::HERO) {
                if (pick.next() < 0.4) {
                    g.press(Key::LAST, pick.next() < 0.5);
                }
                g.press(Key::MIDDLE, false);
            } else if (g.phase == Phase::OVER) {
                g.press(Key::MIDDLE, false);
            } else {
                fire(g);
            }
            Wins was = tally;
            bool counted = count_match_end(before, g, tally);
            if (g.match_over && !before.match_over) {
                int who = (g.result == Result::MATCH_WON) ? 0 : 1;
                CHECK(counted && tally.n[who] == was.n[who] + 1 && tally.n[1 - who] == was.n[1 - who],
                      "seed %u: the match end counts once, for %s", seed, who ? "the opponent" : "you");
                CHECK(key_map(g).tabs[1].text == std::string("Deal"), "seed %u: the match end offers Deal", seed);
                matches++;
                ends++;
            } else {
                CHECK(!counted && tally.n[0] == was.n[0] && tally.n[1] == was.n[1], "seed %u step %d: nothing counted", seed,
                      steps);
            }
            if (before.match_over && !g.match_over) {
                CHECK(g.hand == 1 && g.p[0].chips + g.p[0].bet == START, "seed %u: Deal after the match starts the next",
                      seed);
            }
        }
        CHECK(tally.n[0] + tally.n[1] == matches, "seed %u: %d matches, tally %d and %d", seed, matches, tally.n[0],
              tally.n[1]);
    }
    CHECK(ends >= 60, "match ends counted: %d", ends);
    // The animation test's match end counts nothing: it is played with play_change, never game_changed.
    Wins capped;
    capped.n[0] = WINS_MAX;
    Game a = mock_game(REF_MOCKS[3]);
    Game won = anim_test_match_end(a, true);
    CHECK(count_match_end(a, won, capped) && capped.n[0] == WINS_MAX, "the tally stops at %d", WINS_MAX);
    std::string app = app_source();
    size_t at = app.find("void anim_test_start(bool won)");
    std::string test_body = app.substr(at, app.find("\n}\n", at) - at);
    CHECK(test_body.find("game_changed") == std::string::npos && test_body.find("count_match_end") == std::string::npos &&
          test_body.find("play_change(before, Cause::RUNOUT, false);") != std::string::npos,
          "the animation test's match end is not counted");
    // The app keeps it in NVS (poker/wins): read at the open, saved after every change of the game, after a clear
    // and at the close, like the match.
    at = app.find("void game_changed(const Game &before, Cause cause, bool fresh)\n{");
    std::string changed = app.substr(at, app.find("\n}\n", at) - at);
    at = app.find("void stop(void)");
    std::string stop = app.substr(at, app.find("\n}\n", at) - at);
    at = app.find("void start_match(void)");
    std::string start = app.substr(at, app.find("\n}\n", at) - at);
    CHECK(app.find("NVS_KEY_WINS = \"wins\"") != std::string::npos &&
          changed.find("count_match_end(before, s.game, s.wins)") != std::string::npos &&
          changed.find("save_wins_now();") != std::string::npos && stop.find("save_wins_now();") != std::string::npos &&
          start.find("settings_get_str(NVS_NAMESPACE, NVS_KEY_WINS, wins, sizeof(wins));") != std::string::npos &&
          start.find("load_wins(wins, &s.wins)") != std::string::npos &&
          app.find("if (a == MenuAct::CLEAR) {\n        ESP_UTILS_LOGI(\"Wins cleared\");\n        save_wins_now();\n        paint_tally();\n    }\n    if ((a == MenuAct::CLOSE) || (a == MenuAct::CLEAR)) {") !=
              std::string::npos,
          "the app reads the tally at the open and saves it after a change, a clear and at the close");
    // The crowns on the table never cover anything: every page state and every state of the seeded matches, for
    // counts of 0 to 999, against the tabs (pressed), the counts (bumped), the full piles, the +N, the cards
    // (turning), the pot or the banner, the bubbles (with their tails) and the match end's crown.
    int n = 0;
    for (const RefMock &rm : REF_MOCKS) {
        check_tally_clear(f, mock_game(rm), rm.name, 0, 0, &n);
    }
    for (const RefMatch &rm : REF_MATCHES) {
        Game g = seeded_match(rm.seed);
        for (int i = 0; i < rm.steps; i++) {
            if (rm.step[i].key == 'T') {
                fire(g);
            } else {
                page_press(g, rm.step[i].key);
            }
            check_tally_clear(f, g, "seed", rm.seed, i, &n);
        }
    }
    CHECK(n > 20000, "tally places checked: %d", n);
    // Every bubble kind against both tallies, for every count: the opponent's moves (and the thinking dots), the
    // raise picker's sizes, "Fold? / Press again", "No raise", your Fold, and the hand names on one and two lines.
    {
        std::vector<BubbleView> kinds;
        std::vector<std::string> moves = {"Fold", "Check", "Call", "All in", "\xE2\x80\xA6"};
        for (int a = 10; a <= 1000; a += 10) {
            moves.push_back("Bet " + std::to_string(a));
            moves.push_back("Raise " + std::to_string(a));
            moves.push_back("Raise to " + std::to_string(a));
        }
        for (const std::string &m : moves) {
            kinds.push_back(move_bubble(m.c_str()));
            BubbleView pick = move_bubble(m.c_str());
            pick.style = BubbleStyle::GOLD;
            kinds.push_back(pick);
        }
        kinds.push_back(make_view(mock_game(REF_MOCKS[4])).me_bubble);  // the raise picker
        kinds.push_back(make_view(mock_game(REF_MOCKS[5])).me_bubble);  // Fold? / Press again
        {
            BubbleView nr;
            nr.shown = true;
            snprintf(nr.text, sizeof(nr.text), "No raise");
            kinds.push_back(nr);
        }
        static const char *const names[] = {"Royal flush", "Straight flush", "Four Threes", "Four Queens", "Full house",
                                            "Flush", "Straight", "Three Sevens", "Three Queens", "Two pair",
                                            "Pair of Threes", "Pair of Kings", "Queen high", "Seven high",
                                            "Straight flush, Five high"};
        for (const char *nm : names) {
            BubbleView hv;
            hv.shown = true;
            hv.wrap = true;
            snprintf(hv.text, sizeof(hv.text), "%s", nm);
            kinds.push_back(hv);
        }
        CHECK(make_view(mock_game(REF_MOCKS[4])).me_bubble.style == BubbleStyle::GOLD &&
                  !strcmp(make_view(mock_game(REF_MOCKS[5])).me_bubble.sub, "Press again"),
              "the picker and the fold question are in the list");
        int lifted = 0, placed = 0;
        bool all = true;
        for (const BubbleView &k : kinds) {
            for (int side = 0; side < 2; side++) {
                BubbleBox asked = bubble_box(f, k, side == 0);  // side 0: your bubble over your tally
                for (int count = 0; count <= WINS_MAX; count++) {
                    all = check_lift(f, asked, side, count, k.text, &lifted) && all;
                    placed++;
                }
            }
        }
        CHECK(all && lifted > 0 && lifted < placed, "every bubble kind clears both tallies by %d px: %d of %d places lifted",
              TALLY_BUBBLE_GAP, lifted, placed);
        n += placed;
        // The app lifts each bubble it shows, with the tally's own count.
        CHECK(app.find("BubbleBox b = (s.game.phase != Phase::IDLE) ? lift_bubble(s.fonts, asked, 1 - who, s.wins.n[1 - who]) : asked;") !=
                  std::string::npos,
              "the app lifts each bubble over its player's tally");
    }
    // The +N: yours straight up from your pile, centered on it, PLUS_PILE_GAP above its top chip; at +1000 (the
    // widest) over any pile it never meets your crown block, on the glass and clear of the cards.
    {
        bool centered = true, clear = true;
        int least = 9999;
        Layout L0 = make_layout(f, make_view(mock_game(REF_MOCKS[17])));
        for (int pile = 1; pile <= PILE_MAX; pile++) {
            for (int amount : {1, 120, 999, 1000}) {
                TextBox p = plus_box(f, 0, amount, pile);
                centered = centered && (std::abs(2 * p.x + p.w - (2 * CHIPS_X + COIN)) <= 1) &&
                           (p.y + PLUS_LINE + PLUS_PILE_GAP == pile_chip_top(0, pile - 1));
                int l, r, top, bot;
                ink_box(f, p, &l, &r, &top, &bot);
                Box ink = {l, top, r - l, bot + SHADOW_DY - top, "the +N"};
                clear = clear && on_glass(ink.x, ink.y, ink.w, ink.h);
                for (const CardBox &c : L0.cards) {
                    clear = clear && !overlaps(ink, {c.x, c.y, CARD_W, CARD_H, "a card"});
                }
                for (int count = 0; count <= WINS_MAX; count++) {
                    TallyBox t = tally_box(f, 0, count);
                    Box block = {t.x, t.y, t.w, t.h, "the tally"};
                    clear = clear && !overlaps(text_box(f, p, "the +N"), block);
                    least = std::min(least, block.x - (p.x + p.w));
                }
            }
        }
        CHECK(centered, "your +N is centered over your pile, %d px above its top chip", PLUS_PILE_GAP);
        CHECK(clear && least > 100, "your +1000 never meets your crown (at least %d px apart) and stays on the glass, off the cards",
              least);
        CHECK(app.find("TextBox t = plus_box(s.fonts, who, amount, s.pile_n[who]);") != std::string::npos,
              "the app places the +N over the pile as it is");
    }
    // Nothing hides your crown: the tally shows whenever the table does, whatever the +N does.
    {
        size_t at2 = app.find("void paint_tally(void)\n{");
        std::string paint = app.substr(at2, app.find("\n}\n", at2) - at2);
        at2 = app.find("void plus_show(int who, int amount, uint32_t now)");
        std::string plus = app.substr(at2, app.find("\n}\n", at2) - at2);
        CHECK(paint.find("bool on = s.art && (s.game.phase != Phase::IDLE);") != std::string::npos &&
                  paint.find("opa") == std::string::npos && plus.find("tally") == std::string::npos &&
                  app.find("tally_away") == std::string::npos && app.find("tally_frame") == std::string::npos,
              "your crown never hides or fades for a +N");
    }
    // The pictures: the crown scaled by its ink box, the table's muted to a quiet gold at part opacity.
    std::vector<uint8_t> big((size_t)PANEL_CROWN_W * PANEL_CROWN_H * 4);
    std::vector<uint8_t> small((size_t)TALLY_CROWN_W * TALLY_CROWN_H * 4);
    scale_crown(poker_crown_60.data, PANEL_CROWN_W, big.data());
    scale_crown(poker_crown_60.data, TALLY_CROWN_W, small.data());
    auto edges = [](const std::vector<uint8_t> &px, int w, int h) {
        int lft = 0, rgt = 0, top = 0, bot = 0;
        for (int y = 0; y < h; y++) {
            lft = std::max(lft, (int)px[((size_t)y * w) * 4 + 3]);
            rgt = std::max(rgt, (int)px[((size_t)y * w + w - 1) * 4 + 3]);
        }
        for (int x = 0; x < w; x++) {
            top = std::max(top, (int)px[(size_t)x * 4 + 3]);
            bot = std::max(bot, (int)px[((size_t)(h - 1) * w + x) * 4 + 3]);
        }
        return (lft > 20) && (rgt > 20) && (top > 20) && (bot > 20);  // the orb's tip is thin at 33 px
    };
    CHECK(PANEL_CROWN_H == 41 && TALLY_CROWN_W == 33 && TALLY_CROWN_H == 34 && edges(big, PANEL_CROWN_W, PANEL_CROWN_H) &&
          edges(small, TALLY_CROWN_W, TALLY_CROWN_H), "the crowns fill their boxes (%d x %d, %d x %d)", PANEL_CROWN_W,
          PANEL_CROWN_H, TALLY_CROWN_W, TALLY_CROWN_H);
    std::vector<uint8_t> muted = small;
    mute_crown(muted.data(), TALLY_CROWN_W * TALLY_CROWN_H);
    // The margins: the chip stack's ink starts CHIPS_X from the left edge, the crown's ends as far from the right.
    {
        int ink_x1 = 0;
        for (int x = 0; x < TALLY_CROWN_W; x++) {
            for (int y = 0; y < TALLY_CROWN_H; y++) {
                if (muted[((size_t)y * TALLY_CROWN_W + x) * 4 + 3] >= 128) {
                    ink_x1 = x + 1;
                }
            }
        }
        render::Art art;
        int chip_left = -1;
        for (int x = 0; (x < CHIP_PIC) && (chip_left < 0); x++) {
            for (int y = 0; y < CHIP_PIC; y++) {
                if (art.coin_a[(size_t)y * CHIP_PIC + x] >= 128) {
                    chip_left = CHIPS_X - CHIP_PAD + x;
                    break;
                }
            }
        }
        int right = SCREEN - (TALLY_CROWN_X + ink_x1);
        CHECK(ink_x1 == TALLY_CROWN_INK_X1 && right == 40 && chip_left == 40,
              "the crown's ink ends %d px from the right edge, the chips' starts %d px from the left", right, chip_left);
    }
    auto sat = [](const uint8_t *p) {
        int mx = std::max({p[0], p[1], p[2]});
        int mn = std::min({p[0], p[1], p[2]});
        return mx ? (float)(mx - mn) / mx : 0.0f;
    };
    float s_before = 0, s_after = 0, wsum = 0;
    bool quiet = true;
    for (int i = 0; i < TALLY_CROWN_W * TALLY_CROWN_H; i++) {
        const uint8_t *o = &small[(size_t)i * 4];
        const uint8_t *q = &muted[(size_t)i * 4];
        quiet = quiet && (q[3] <= (o[3] * TALLY_OPA + 127) / 255 + 1) && (q[3] <= TALLY_OPA);
        s_before += sat(o) * o[3];
        s_after += sat(q) * o[3];
        wsum += o[3];
    }
    CHECK(quiet && s_after < s_before * 0.85f, "the table's crown is at most %d opaque and less saturated (%.2f, was %.2f)",
          TALLY_OPA, s_after / wsum, s_before / wsum);
    // The lent slot 1 still holds the small pictures, with both crowns.
    auto up64 = [](size_t b) { return (b + 63) & ~(size_t)63; };
    size_t used = up64(CARD_W * CARD_H * 3) + up64(CHIP_PIC * CHIP_PIC * 3) + 2 * up64(BUBBLE_PIC_BYTES) + up64(DOT * DOT) +
                  up64(TALLY_CROWN_W * TALLY_CROWN_H * 4) + up64(PANEL_CROWN_W * PANEL_CROWN_H * 4) +
                  up64(GLINT_PIC * GLINT_PIC);
    for (int i = 0; i < 4; i++) {
        used += up64((size_t)suit_width(i, SUIT_H) * SUIT_H);
    }
    CHECK(used <= 128 * 1024 && app.find("uint8_t *tally = take(p, TALLY_CROWN_W * TALLY_CROWN_H * 4);") != std::string::npos &&
          app.find("uint8_t *panel_crown = take(p, PANEL_CROWN_W * PANEL_CROWN_H * 4);") != std::string::npos,
          "slot 1 holds the small pictures and both crowns: %u of 131072 bytes", (unsigned)used);
    // The panel: on the glass below the tabs, its parts inside it and apart, for any counts.
    for (int a0 : {0, 7, 999}) {
        for (bool arm : {false, true}) {
            Wins pw;
            pw.n[0] = a0;
            pw.n[1] = 999 - a0;
            PanelBox b = panel_box(f, pw, arm);
            CHECK(on_glass(b.x, b.y, b.w, b.h) && b.y > TAB_FLASH_H, "the panel is on the glass, below the tabs");
            std::vector<Box> parts;
            auto ink = [&](const TextBox &tb, const char *what) {
                int l, rr, top, bot;
                ink_box(f, tb, &l, &rr, &top, &bot);
                parts.push_back({l, top, rr - l, bot - top, what});
            };
            ink(b.title, "the title");
            for (int i = 0; i < 2; i++) {
                parts.push_back({b.crown_x[i], b.crown_y, PANEL_CROWN_W, PANEL_CROWN_H, "a crown"});
                ink(b.num[i], "a count");
                ink(b.name[i], "a name");
            }
            for (size_t i = 0; i < parts.size(); i++) {
                const Box &p = parts[i];
                CHECK(p.x >= b.x + 12 && p.x + p.w <= b.x + b.w - 12 && p.y >= b.y + 8 && p.y + p.h <= b.y + b.h - 8,
                      "panel (%d, %d): %s is inside it", a0, (int)arm, p.what);
                for (size_t j = i + 1; j < parts.size(); j++) {
                    CHECK(!overlaps(p, parts[j]), "panel (%d, %d): %s and %s overlap", a0, (int)arm, p.what, parts[j].what);
                }
            }
        }
    }
    printf("ok   tally: saved text, one count per match end, none for the test; crowns clear of everything in %d places; "
           "the pictures and the panel\n", n);
}

// The two scenes of the crown_mirror mockup Sandy picked, drawn from the app's own layout (tally_box, lift_bubble,
// plus_box over the pile, the crown made as the app makes it): the bot folds and you win +120 (wins 7 and 12), and
// a showdown with two line hand names on both sides (wins 12 and 12). Each at 480 and a 1000 px copy.
static void render_crown_scene(const Fonts &f, const render::Art &art, const std::vector<uint8_t> &crown, int scene,
                               const char *out_dir, const char *name)
{
    Game g;
    int wins[2];
    if (scene == 0) {
        g = mock_game(REF_MOCKS[17]);  // "Opponent folds"
        g.p[0].chips = 660;
        g.p[1].chips = 340;
        wins[0] = 7;
        wins[1] = 12;
    } else {
        RefMock m = REF_MOCKS[12];  // "Showdown"
        m.you = "Qh Qc";
        m.opp = "3c 3d";
        m.board = "Qs 8d 7h 2c 4s";
        m.chips0 = 660;
        m.chips1 = 340;
        m.result_amt = 120;
        g = mock_game(m);
        wins[0] = wins[1] = 12;
    }
    View v = make_view(g);
    Layout L = make_layout(f, v);
    L.bubbles[0] = lift_bubble(f, L.bubbles[0], 1, wins[1]);
    L.bubbles[1] = lift_bubble(f, L.bubbles[1], 0, wins[0]);
    render::Canvas cv(SCREEN, SCREEN);
    render::screen(cv, f, art, L, s_texture);
    for (int who = 0; who < 2; who++) {
        int n = pile_chips(v.chips[who]);
        for (int k = 1; k < n; k++) {
            render::image565a8(cv, art.coin_rgb.data(), art.coin_a.data(), CHIP_PIC, CHIP_PIC, CHIPS_X - CHIP_PAD,
                               pile_chip_top(who, k) - CHIP_PAD, 1);
        }
        TallyBox t = tally_box(f, who, wins[who]);
        for (int y = 0; y < TALLY_CROWN_H; y++) {
            for (int x = 0; x < TALLY_CROWN_W; x++) {
                const uint8_t *q = &crown[((size_t)y * TALLY_CROWN_W + x) * 4];
                cv.put(t.crown_x + x, t.crown_y + y, ((uint32_t)q[2] << 16) | ((uint32_t)q[1] << 8) | q[0], q[3] / 255.0f);
            }
        }
        render::text(cv, f, t.num_shadow);
        render::text(cv, f, t.num);
    }
    TextBox p = plus_box(f, 0, 120, pile_chips(v.chips[0]));
    TextBox sh = p;
    sh.y += SHADOW_DY;
    sh.color = 0x000000;
    sh.opa = SHADOW_OPA;
    render::text(cv, f, sh);
    render::text(cv, f, p);
    char path[512];
    snprintf(path, sizeof(path), "%s/%s.png", out_dir, name);
    CHECK(render::save(cv, path), "wrote %s", path);
    const int BIG = 1000;
    render::Canvas big(BIG, BIG);
    for (int y = 0; y < BIG; y++) {
        float sy = (y + 0.5f) * SCREEN / BIG - 0.5f;
        int y0 = std::max(0, std::min(SCREEN - 1, (int)floorf(sy)));
        int y1 = std::min(SCREEN - 1, y0 + 1);
        float fy = std::max(0.0f, std::min(1.0f, sy - y0));
        for (int x = 0; x < BIG; x++) {
            float sx = (x + 0.5f) * SCREEN / BIG - 0.5f;
            int x0 = std::max(0, std::min(SCREEN - 1, (int)floorf(sx)));
            int x1 = std::min(SCREEN - 1, x0 + 1);
            float fx = std::max(0.0f, std::min(1.0f, sx - x0));
            auto mix = [&](const std::vector<float> &c) {
                float top = c[y0 * SCREEN + x0] * (1 - fx) + c[y0 * SCREEN + x1] * fx;
                float bot = c[y1 * SCREEN + x0] * (1 - fx) + c[y1 * SCREEN + x1] * fx;
                return top * (1 - fy) + bot * fy;
            };
            big.r[y * BIG + x] = mix(cv.r);
            big.g[y * BIG + x] = mix(cv.g);
            big.b[y * BIG + x] = mix(cv.b);
        }
    }
    snprintf(path, sizeof(path), "%s/%s_1000.png", out_dir, name);
    CHECK(render::save(big, path), "wrote %s", path);
}

static void test_crown_scenes(const char *out_dir)
{
    if (!out_dir) {
        return;
    }
    Fonts f = fonts();
    render::Art art;
    std::vector<uint8_t> crown((size_t)TALLY_CROWN_W * TALLY_CROWN_H * 4);
    scale_crown(poker_crown_60.data, TALLY_CROWN_W, crown.data());
    mute_crown(crown.data(), TALLY_CROWN_W * TALLY_CROWN_H);
    render_crown_scene(f, art, crown, 0, out_dir, "poker_crown_fold");
    render_crown_scene(f, art, crown, 1, out_dir, "poker_crown_showdown");
    printf("ok   the crown scenes: the fold and the showdown, from the app's layout\n");
}

/* ---------- 15. the match win's worked out toss, the layers, the animation test ---------- */

static std::string app_source()
{
    std::ifstream f("../../components/brookesia_app_poker/esp_brookesia_app_poker.cpp");
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

static void test_match_end_speed()
{
    std::string app = app_source();
    // The crown's entrance (16.21 and 8.7, the same for both): falls 205 px level, accelerating, in 60 % of 600 ms,
    // one 7 px bounce tilting up to 6 degrees, level and still from 600 ms; the next part starts 140 ms later.
    {
        float up;
        float tilt;
        crown_motion(0, &up, &tilt);
        CHECK(up == CROWN_DROP && tilt == 0 && CROWN_DROP == 205, "it starts 205 px up, level");
        bool falls = true;
        float prev = CROWN_DROP + 1;
        for (uint32_t t = 0; t < CROWN_FALL_MS; t += 5) {
            crown_motion(t, &up, &tilt);
            falls = falls && (up < prev) && (tilt == 0);
            prev = up;
        }
        CHECK(falls && CROWN_FALL_MS == 360, "it falls level, always lower, for 360 ms");
        crown_motion(CROWN_FALL_MS + (CROWN_DROP_MS - CROWN_FALL_MS) / 2, &up, &tilt);
        CHECK(fabsf(up - 7) < 0.01f && fabsf(tilt - 6) < 0.01f, "the bounce: 7 px up and 6 degrees at its middle (%.2f, %.2f)", up,
              tilt);
        crown_motion(CROWN_DROP_MS, &up, &tilt);
        float up2;
        float tilt2;
        crown_motion(CROWN_DROP_MS + 5000, &up2, &tilt2);
        CHECK(up == 0 && tilt == 0 && up2 == 0 && tilt2 == 0 && CROWN_IN_MS == 740, "level and still from 600 ms, in at 740 ms");
        CHECK(CROWN_AFTER_CHIP_MS == 500 && GLINT_DELAY_MS == 0 && GLINT_MS == 480 && SWEEP_MS == 520 && SWEEP_W == 60 &&
              HALO_IN_MS == 420 && LOSS_BANNER_MS == 300, "the page's times: 500 ms after the chip, glint 480, shine 520, halo 420");
        // The glint: across the left, middle and right points, growing and fading in and out.
        float x;
        float y;
        float sc;
        float turn;
        float opa;
        glint_motion(0, &x, &y, &sc, &turn, &opa);
        CHECK(fabsf(x - 13.2f) < 0.01f && fabsf(y - 25.2f) < 0.01f && opa == 0 && fabsf(sc - 0.3f) < 0.01f, "the glint starts on the left point, unseen");
        glint_motion(GLINT_MS / 2, &x, &y, &sc, &turn, &opa);
        CHECK(fabsf(x - 30) < 0.01f && fabsf(y - 13.2f) < 0.01f && fabsf(opa - 1) < 0.01f && fabsf(sc - 1.2f) < 0.01f &&
              fabsf(turn - 45) < 0.01f, "it is brightest over the middle point");
        glint_motion(GLINT_MS, &x, &y, &sc, &turn, &opa);
        CHECK(fabsf(x - 46.8f) < 0.01f && opa < 0.01f, "and ends on the right point");
        std::vector<uint8_t> g(GLINT_PIC * GLINT_PIC);
        draw_glint(g.data());
        CHECK(g[(GLINT_PIC / 2) * GLINT_PIC + GLINT_PIC / 2] == 255 && g[0] < 40, "the glint's star is solid in its middle");
        std::vector<uint8_t> h(HALO_W * HALO_H);
        draw_halo(h.data());
        CHECK(abs(h[(HALO_H / 2) * HALO_W + HALO_W / 2] - 140) <= 2 && h[0] == 0 && h[(HALO_H / 2) * HALO_W + 10] == 0,
              "the halo: 55 %% in its middle, nothing at its edges (%d)", h[(HALO_H / 2) * HALO_W + HALO_W / 2]);
    }
    // The crown sits on the top chip of the pile as it is (its base on the chip's middle), and a full pile with the
    // crown clears the top tabs (the opponent's pile, under the tabs).
    {
        int bx;
        int by;
        crown_base(1, 10, &bx, &by);
        CHECK(bx == CHIPS_X + COIN / 2 && by == pile_chip_top(1, 9) + COIN / 2, "on the middle of the top chip");
        int crown_top = by - CROWN_BASE_Y + CROWN_INK_Y;  // the crown's ink, not its picture's clear margin
        int tabs_bottom = 0;
        for (const RefMock &m : REF_MOCKS) {
            Layout l = make_layout(fonts(), make_view(mock_game(m)));
            for (int i = 0; i < 3; i++) {
                if (l.tabs[i].shown) {
                    tabs_bottom = std::max(tabs_bottom, l.tabs[i].h + 4);  // from the top edge, 4 px more pressed
                }
            }
        }
        CHECK(tabs_bottom > 0 && crown_top >= tabs_bottom, "a full pile and its crown clear the tabs (crown from y %d, tabs to %d)",
              crown_top, tabs_bottom);
        crown_base(0, 1, &bx, &by);
        CHECK(by - CROWN_BASE_Y + CROWN_H < SCREEN, "your crown stays on the screen");
    }
    // The layers: the piles over the counts and under the spotlight, the halo under the cards, the crown and its
    // glint over the cards (bright in the loss's spotlight), the banner, then the flying chips on top.
    size_t ui = app.find("void build_ui(lv_obj_t *screen)");
    size_t ui_end = app.find("\n}\n", ui);
    std::string b = app.substr(ui, ui_end - ui);
    size_t pot = b.find("s.rows[2] = make_row(screen);");
    size_t piles = b.find("for (auto &pile : s.pile)");
    size_t spot = b.find("s.spot = plain_image(screen);");
    size_t halo = b.find("s.halo = plain_image(screen);");
    size_t cards = b.find("for (CardObj &c : s.cards)");
    size_t crown = b.find("s.crown = plain_image(screen);");
    size_t glint = b.find("s.glint = plain_image(screen);");
    size_t tabs = b.find("for (TabObj &t : s.tabs)");
    size_t banner = b.find("s.banner = plain_image(screen);");
    size_t fly = b.find("for (ChipFly &f : s.fly)");
    CHECK(pot < piles && piles < spot && spot < halo && halo < cards && cards < crown && crown < glint && glint < tabs &&
          tabs < banner && banner < fly && fly != std::string::npos, "the layers: counts, piles, spotlight, halo, cards, crown, "
          "glint, tabs, banner, flying chips");
    CHECK(app.find("toss") == app.find("dealer_toss") || app.find("Toss") == std::string::npos, "the chip toss is gone");
    CHECK(app.find("lv_snapshot_take_to_draw_buf(s.screen") != std::string::npos && app.find("snap_take") == std::string::npos &&
          app.find("TossKey") == std::string::npos && app.find("spin_dsc") == std::string::npos,
          "no toss snapshot, keys or spin pictures (the open's first frame still uses a snapshot)");
    CHECK(app.find("pile_show(f.to, f.pile);") != std::string::npos && app.find("pile_show(st.i, st.pile);") != std::string::npos &&
          app.find("show(o.coin, k == (int)Spot::POT);") != std::string::npos,
          "the app lands and takes chips on the piles, and the stacks show no coin of their own");
    CHECK(app.find("plus_fade_now(1, now);") != std::string::npos, "the match loss fades the opponent's +N as its banner comes");
    CHECK(app.find("crown_begin(st.i, now);") != std::string::npos && app.find("halo_begin(now);") != std::string::npos &&
          app.find("crown_hide();\n        halo_hide();") != std::string::npos, "the crown and the halo come with their steps and go "
          "with the next hand");

    // The animation test's match end: all chips to the winner, the stacks into the pot first, the crown for both,
    // the halo for the win and the spotlight for the loss; the game it starts from is not touched.
    for (int idx : {0, 3, 6}) {
        Game g = mock_game(REF_MOCKS[idx]);
        std::string before = digest(g);
        for (bool won : {true, false}) {
            Game e = anim_test_match_end(g, won);
            int w = won ? 0 : 1;
            CHECK(e.p[w].chips == TOTAL && e.p[1 - w].chips == 0 && e.pot == 0 && e.match_over && e.phase == Phase::OVER &&
                  e.result == (won ? Result::MATCH_WON : Result::MATCH_LOST), "%s: the match %s, every chip to the winner",
                  REF_MOCKS[idx].name, won ? "won" : "lost");
            CHECK(e.flow_n == 2 && e.flows[0].from == (Spot)(1 - w) && e.flows[0].to == Spot::POT && !e.flows[0].all_in &&
                  e.flows[1].from == Spot::POT && e.flows[1].to == (Spot)w && e.flows[1].kind == FlowKind::WIN,
                  "%s: the loser's stack into the pot, then the pot to the winner", REF_MOCKS[idx].name);
            Game a = g;
            if (a.phase == Phase::OVER) {
                a.phase = Phase::HERO;
            }
            Plan pl;
            plan_change(a, e, Cause::RUNOUT, pl, false);
            const Step *cr = first_of(pl, StepKind::CROWN);
            const Step *bn = first_of(pl, StepKind::BANNER);
            CHECK(cr && bn && (cr->i == w) && ((first_of(pl, StepKind::HALO) != nullptr) == won) &&
                  ((first_of(pl, StepKind::SPOT) != nullptr) == !won), "%s: the crown on the winner, and the %s",
                  REF_MOCKS[idx].name, won ? "halo" : "spotlight");
            uint32_t ends = std::max(bn->at + BANNER_IN_MS, cr->at);
            CHECK(pl.end == ends, "%s: the plan (and the keys' wait) ends as the banner lands (%u, %u)", REF_MOCKS[idx].name,
                  pl.end, ends);
        }
        CHECK(digest(g) == before, "%s: the game itself is unchanged", REF_MOCKS[idx].name);
    }
    CHECK(app.find("s.game = s.three->test_saved;") != std::string::npos &&
          app.find("play_change(before, Cause::RUNOUT, false);") != std::string::npos,
          "the app plays the test without saving and puts the real game back");
    size_t test_fn = app.find("void anim_test_start(bool won)");
    size_t test_fn_end = app.find("\n}\n", test_fn);
    CHECK(app.substr(test_fn, test_fn_end - test_fn).find("save_match") == std::string::npos,
          "the test never saves the match");

    // The test chords (only with the test on): First and Middle the win, Middle and Last the loss, First and Last
    // still the menu, all with the 100 ms chord timing; off, Middle acts at once as before.
    auto run3 = [](bool test, std::vector<std::pair<uint32_t, int>> changes, uint32_t until, std::string *out) {
        PokerKeys k(test);
        bool down[3] = {false, false, false};
        size_t c = 0;
        for (uint32_t t = 0; t <= until; t += 20) {
            while (c < changes.size() && changes[c].first <= t) {
                int key = changes[c].second;
                down[key < 0 ? -key - 1 : key - 1] = key > 0;
                c++;
            }
            KeyEvents e = k.update(down, t);
            if (e.chord) {
                *out += "FL ";
            }
            if (e.test_win) {
                *out += "win ";
            }
            if (e.test_loss) {
                *out += "loss ";
            }
            for (int i = 0; i < 3; i++) {
                if (e.press[i] != Press::NONE) {
                    *out += std::string(1, "FML"[i]) + (e.press[i] == Press::LONG ? "+" : "") + "@" + std::to_string(t) + " ";
                }
            }
        }
    };
    std::string o;
    run3(true, {{0, 1}, {60, 2}, {300, -1}, {300, -2}}, 1000, &o);
    CHECK(o == "win ", "test: First then Middle: the win only (%s)", o.c_str());
    o.clear();
    run3(true, {{0, 3}, {40, 2}, {900, -3}, {900, -2}}, 1500, &o);
    CHECK(o == "loss ", "test: Last then Middle, held: the loss only (%s)", o.c_str());
    o.clear();
    run3(true, {{0, 1}, {60, 3}, {300, -1}, {320, -3}}, 1000, &o);
    CHECK(o == "FL ", "test: First and Last still open the menu (%s)", o.c_str());
    o.clear();
    run3(true, {{0, 2}, {200, -2}}, 1000, &o);
    CHECK(o == "M@200 ", "test: Middle alone is a press (%s)", o.c_str());
    o.clear();
    run3(true, {{0, 1}, {200, 2}, {300, -1}, {400, -2}}, 1000, &o);
    CHECK(o == "F@300 M@400 ", "test: Middle 200 ms after First is two presses, no chord (%s)", o.c_str());
    o.clear();
    run3(false, {{0, 1}, {60, 2}, {300, -1}, {300, -2}}, 1000, &o);
    CHECK(o.find("win") == std::string::npos && o.find("M@") != std::string::npos, "test off: no win chord (%s)", o.c_str());
    o.clear();
    run3(false, {{0, 2}, {60, -2}}, 400, &o);
    CHECK(o == "M@60 ", "test off: Middle acts as soon as it comes up (%s)", o.c_str());
    // The new hand's sweep: face down from its first frame, a plain picture at full size, an ease in.
    {
        size_t at = app.find("// COLLECT: to the deal point face down");
        std::string sweep = app.substr(at, app.find("\n}\n", at) - at);
        CHECK(sweep.find("ease_in((float)e / COLLECT_MS)") != std::string::npos &&
              sweep.find("b.kind = CardKind::BACK;") != std::string::npos && sweep.find("cosf") == std::string::npos &&
              sweep.find("paint_card(i, b, x, y, 1, 1)") != std::string::npos, "the sweep moves plain backs, no turn");
        CHECK(app.find("Sweep: %d cards back in %u ms") != std::string::npos, "the sweep logs its time");
    }
    printf("ok   match end: the toss worked out ahead, its layers, the animation test and its chords\n");
}

/* ---------- 16. nothing from the last hand or match after Deal ---------- */

// A new hand clean: no bubble, banner, +N, fold question, size picker or note from before, and the plan's first
// step clears the banner, the +N, the spotlight, the toss and both bubbles.
static void check_clean_start(const Game &a, const Game &b, bool fresh, const char *what, uint32_t seed)
{
    View v = make_view(b);
    // the new hand's own thinking dots are fine when the opponent acts first
    bool thinking = (b.phase == Phase::BOT) && !strcmp(v.opp_bubble.text, "\xE2\x80\xA6");
    CHECK((!v.opp_bubble.shown || thinking) && !v.me_bubble.shown, "seed %u %s: no bubble from before (opp %s, me %s)", seed,
          what, v.opp_bubble.text, v.me_bubble.text);
    CHECK(v.pot.result == Result::NONE && !b.match_over && (b.result == Result::NONE), "seed %u %s: no banner", seed, what);
    CHECK(!b.fold_arm && !b.picker && (b.note[0] == '\0') && (b.bot_move[0] == '\0') && (b.bot_move_street == 0),
          "seed %u %s: no fold question, picker, note or opponent move", seed, what);
    Plan p;
    plan_change(a, b, Cause::PRESS, p, fresh);
    bool clear0 = false;
    int fades = 0;
    for (int i = 0; i < p.n; i++) {
        const Step &st = p.steps[i];
        clear0 = clear0 || ((st.kind == StepKind::CLEAR) && (st.at == 0));
        fades += (st.kind == StepKind::BUBBLE) && (st.at == 0) && !st.bubble.shown;
    }
    CHECK(clear0 && fades == 2, "seed %u %s: the plan clears everything at once (clear %d, fades %d)", seed, what, clear0, fades);
}

// The pot's word as the app shows it while a plan plays: the app keeps the word of the last screen it drew with
// no result (render_static), and a plan's steps may set it (pot_word_after). The first blinds after a hand or a
// match that ended on an all in must not land under the old "All in".
static void check_pot_word(const Game &a, const Game &b, const char *before_word, const char *what, uint32_t seed)
{
    Plan p;
    plan_change(a, b, Cause::PRESS, p, false);
    char word[24];
    snprintf(word, sizeof(word), "%s", before_word);
    bool blinds_seen = false;
    for (int i = 0; i < p.n; i++) {
        const Step &st = p.steps[i];
        pot_word_after(st, word, sizeof(word));
        if ((st.kind == StepKind::CHIP) && (st.to == (int8_t)Spot::POT)) {
            blinds_seen = true;
            CHECK(strcmp(word, "All in") != 0, "seed %u %s: a blind goes into the pot under \"%s\"", seed, what, word);
        }
    }
    CHECK(blinds_seen, "seed %u %s: the blinds go in", seed, what);
}

static void test_clean_rematch()
{
    int matches = 0;
    int all_in_ends = 0;
    int rematch_after_all_in = 0;
    int deals_after_runout = 0;
    for (uint32_t seed = 1; seed <= 60; seed++) {
        Game g;
        g.rng.a = seed;
        g.new_match();
        Rng pick;
        pick.a = seed * 31;
        bool last_all_in = false;
        char shown_word[24] = "";
        int runout_deals = 0;
        for (int steps = 0; (steps < 4000) && !g.match_over; steps++) {
            if (make_view(g).pot.result == Result::NONE) {
                snprintf(shown_word, sizeof(shown_word), "%s", make_view(g).pot.word);
            }
            if (g.phase == Phase::HERO) {
                if (pick.next() < 0.5) {
                    g.press(Key::LAST, true);  // the sizes at All in
                }
                g.press(Key::MIDDLE, false);
            } else if (g.phase == Phase::OVER) {
                Game a = g;
                g.flow_n = 0;
                g.press(Key::MIDDLE, false);  // Deal
                check_clean_start(a, g, false, "Deal", seed);
                if (!strcmp(shown_word, "All in")) {
                    check_pot_word(a, g, shown_word, "Deal after a run out", seed);
                    runout_deals++;
                }
                last_all_in = false;
            } else {
                fire(g);
            }
            for (int f = 0; f < g.flow_n; f++) {
                last_all_in = last_all_in || g.flows[f].all_in;
            }
            last_all_in = last_all_in || !strcmp(g.bot_move, "All in");
        }
        if (!g.match_over) {
            continue;
        }
        matches++;
        all_in_ends += last_all_in;
        // Deal from the match's end.
        Game a = g;
        Game b = g;
        b.flow_n = 0;
        if (make_view(g).pot.result == Result::NONE) {
            snprintf(shown_word, sizeof(shown_word), "%s", make_view(g).pot.word);
        }
        CHECK(b.press(Key::MIDDLE, false) && b.hand == 1, "seed %u: Deal after the match starts hand 1", seed);
        check_clean_start(a, b, false, "Deal after the match", seed);
        check_pot_word(a, b, shown_word, "Deal after the match", seed);
        rematch_after_all_in += !strcmp(shown_word, "All in");
        deals_after_runout += runout_deals;
    }
    CHECK(matches >= 30 && all_in_ends >= 10, "matches played to the end: %d, %d of them ending on an all in", matches,
          all_in_ends);
    CHECK(rematch_after_all_in >= 10 && deals_after_runout >= 10,
          "rematches with \"All in\" in the pot before: %d, deals after a run out: %d", rematch_after_all_in, deals_after_runout);
    // The board log: every change of the pot's word and every time it shows or goes.
    {
        std::string app = app_source();
        CHECK(app.find("pot_word_set(v.pot.word, \"render_static\");") != std::string::npos &&
              app.find("pot_word_set(word, \"the new hand's CLEAR\");") != std::string::npos &&
              app.find("pot_word_log(shown ? \"shown,\" : \"hidden, was\", \"the pot row\");") != std::string::npos,
              "the app logs the pot's word where it is set and where it shows or goes");
        size_t direct = app.find("snprintf(s.pot_word,");
        size_t setter = app.find("void pot_word_set(");
        CHECK(direct != std::string::npos && direct > setter && direct < app.find("\n}\n", setter),
              "the pot's word is set only through pot_word_set");
    }
    // The app: the plan's CLEAR drops both bubbles and forgets their pictures, whatever they were doing.
    std::string app = app_source();
    size_t clear = app.find("case StepKind::CLEAR:");
    size_t clear_end = app.find("break;", clear);
    CHECK(app.substr(clear, clear_end - clear).find("bubbles_clear(now);") != std::string::npos,
          "the app's CLEAR clears both bubbles");
    size_t fn = app.find("void bubbles_clear(uint32_t now)");
    std::string body = (fn == std::string::npos) ? std::string() : app.substr(fn, app.find("\n}\n", fn) - fn);
    CHECK(body.find("o.have = false;") != std::string::npos && body.find("BubbleObj::FADE") != std::string::npos,
          "bubbles_clear forgets each picture and fades what shows");
    printf("ok   new hand, next match: no bubble, banner, +N or question from before\n");
}

int main(int argc, char **argv)
{
    const char *out_dir = (argc > 1) ? argv[1] : nullptr;
    if (argc > 2) {
        s_texture = render::load_rgb565(argv[2], SCREEN, SCREEN);
        CHECK(!s_texture.empty(), "read the felt picture %s (raw 480x480 RGB565)", argv[2]);
    }
    test_evaluator();
    test_betting();
    test_raise_sizes();
    test_opponent();
    test_ai();
    test_states();
    test_keys();
    test_screen(out_dir);
    test_save();
    test_art(out_dir);
    test_bubbles(out_dir);
    test_open();
    test_home_bar();
    test_banner_dots_tabs(out_dir);
    test_motion();
    test_menu();
    test_wins();
    test_crown_scenes(out_dir);
    test_match_end_speed();
    test_clean_rematch();
    if (s_failures) {
        printf("FAILED: %d of %d checks\n", s_failures, s_checks);
        return 1;
    }
    printf("test_poker: all %d checks passed\n", s_checks);
    return 0;
}
