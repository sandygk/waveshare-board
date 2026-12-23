// 4 in a Row (components/brookesia_app_drop_four): the rules (wins in all four directions, a draw, a full column),
// the board's player (it takes a win, blocks a loss, how long a move takes, the levels against each other), the
// keys and screens, the saved line, and the painter: a part repainted alone matches the whole screen, everything
// sits on the glass, and the mockups (PNGs drawn by the board's own painter) are written to the build folder or the
// folder given as the first argument.
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <zlib.h>
#include "lvgl.h"
#include "drop_logic.hpp"
#include "drop_paint.hpp"
#include "drop_ui.hpp"

using namespace drop4;

extern "C" const lv_font_t dropfour_font_bold_22;
extern "C" const lv_font_t dropfour_font_bold_20;
extern "C" const lv_font_t dropfour_font_regular_17;
extern "C" const lv_font_t dropfour_font_title_46;

static int s_failures = 0;
static int s_checks = 0;

#define CHECK(cond, ...) do { s_checks++; if (!(cond)) { s_failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static Game play(const char *moves)
{
    Game g;
    for (const char *p = moves; *p; p++) {
        g.drop(*p - '0');
    }
    return g;
}

static uint64_t cells(std::initializer_list<std::pair<int, int>> list)
{
    uint64_t m = 0;
    for (auto &cr : list) {
        m |= bit(cr.first, cr.second);
    }
    return m;
}

/* ---------- the rules ---------- */

static void test_rules()
{
    // Horizontal: Coral along the bottom row, Ice on top of it.
    Game h = play("0010203");
    CHECK(h.result == Result::WIN && h.winner == CORAL, "four along the bottom row win for Coral");
    CHECK(h.win_cells == cells({{0, 0}, {1, 0}, {2, 0}, {3, 0}}), "the four bottom cells are the winning line");
    CHECK(h.count() == 7, "seven moves played (%d)", h.count());

    // Vertical: Ice four high in column 6.
    Game v = play("060626");
    CHECK(v.result == Result::PLAYING, "three high is not a win yet");
    v.drop(4);
    v.drop(6);
    CHECK(v.result == Result::WIN && v.winner == ICE, "four high in one column win for Ice");
    CHECK(v.win_cells == cells({{6, 0}, {6, 1}, {6, 2}, {6, 3}}), "the column's four are the winning line");

    // Diagonal up to the right: Coral (0,0) (1,1) (2,2) (3,3).
    Game d1 = play("01122323363");
    CHECK(d1.result == Result::WIN && d1.winner == CORAL, "a rising diagonal wins (result %d)", (int)d1.result);
    CHECK(d1.win_cells == cells({{0, 0}, {1, 1}, {2, 2}, {3, 3}}), "the rising diagonal's four cells");

    // Diagonal down to the right: Coral (3,0) (2,1) (1,2) (0,3).
    Game d2 = play("32211010060");
    CHECK(d2.result == Result::WIN && d2.winner == CORAL, "a falling diagonal wins (result %d)", (int)d2.result);
    CHECK(d2.win_cells == cells({{3, 0}, {2, 1}, {1, 2}, {0, 3}}), "the falling diagonal's four cells");

    // Five in a row: all five light up.
    Game five = play("0011224");
    five.drop(4);
    five.drop(3);
    CHECK(five.result == Result::WIN && popcount(five.win_cells) == 5, "five in a row light all five (%d)",
          popcount(five.win_cells));

    // No moves after a win.
    CHECK(h.drop(5) == -1 && h.count() == 7, "no disc goes in once the game is won");

    // A full column is refused and changes nothing.
    Game full = play("000000");
    CHECK(full.result == Result::PLAYING, "six alternating discs in one column win nothing");
    int turn = full.turn();
    CHECK(!full.can_drop(0) && full.drop(0) == -1, "a seventh disc in a full column is refused");
    CHECK(full.count() == 6 && full.turn() == turn, "and the turn and count stay as they were");
    CHECK(full.drop(7) == -1 && full.drop(-1) == -1, "columns off the board are refused");

    // A draw: a full board with no four, found by a seeded search.
    const char *draw_moves = nullptr;
    static char found[CELLS + 1];
    {
        // Each side drops at random among the moves that do not make four, until the board is full.
        for (uint32_t seed = 1; seed < 2000 && !draw_moves; seed++) {
            Rng rng(seed);
            Game g;
            int n = 0;
            while (!g.over()) {
                int opts[COLS];
                int k = 0;
                for (int c = 0; c < COLS; c++) {
                    if (g.can_drop(c) && !g.board.wins_with(c)) {
                        opts[k++] = c;
                    }
                }
                if (k == 0) {
                    break;
                }
                int c = opts[rng.below(k)];
                found[n++] = (char)('0' + c);
                g.drop(c);
            }
            found[n] = 0;
            if (g.result == Result::DRAW) {
                draw_moves = found;
            }
        }
    }
    CHECK(draw_moves != nullptr, "a drawn game was found");
    if (draw_moves) {
        Game g = play(draw_moves);
        CHECK(g.result == Result::DRAW && g.winner == -1 && g.count() == CELLS && g.win_cells == 0,
              "a full board with no four is a draw");
        CHECK(g.drop(3) == -1, "nothing goes in after a draw");
    }

    // The bit tricks agree with a plain scan of the grid.
    Rng rng(42);
    for (int t = 0; t < 300; t++) {
        Board b;
        int n = rng.below(30);
        for (int i = 0; i < n; i++) {
            int c = rng.below(COLS);
            if (b.can_play(c)) {
                b.play(c);
            }
        }
        for (int p = 0; p < 2; p++) {
            uint64_t want = 0;
            for (int c = 0; c < COLS; c++) {
                for (int r = 0; r < ROWS; r++) {
                    if (b.cell(c, r) != -1) {
                        continue;
                    }
                    uint64_t with = b.pos[p] | bit(c, r);
                    if (fours(with) & bit(c, r)) {
                        want |= bit(c, r);
                    }
                }
            }
            CHECK(winning_cells(b.pos[p], b.mask()) == want, "winning_cells matches a scan (try %d, player %d)", t, p);
        }
    }
    printf("ok   rules: wins in rows, columns and both diagonals, five in a row, a draw, a full column refused\n");
}

/* ---------- the board's player ---------- */

static void test_ai()
{
    for (int lv = 0; lv < LEVELS; lv++) {
        Level level = (Level)lv;
        // A win at once: Coral has 0 1 2 on the bottom row and is to move.
        for (uint32_t seed = 1; seed <= 20; seed++) {
            Rng rng(seed);
            Game g = play("051526");
            AiResult r = choose_move(g.board, level, rng);
            CHECK(r.col == 3, "%s takes the win in column 3 (seed %u, chose %d)", level_name(level), seed, r.col);
            // A win upward: Ice has three in column 4.
            Game up = play("4041420");
            AiResult u = choose_move(up.board, level, rng);
            Game after = up;
            after.drop(u.col);
            CHECK(after.result == Result::WIN, "%s wins when it can (seed %u, chose %d)", level_name(level), seed,
                  u.col);
            // A block: Coral threatens column 3 on the bottom row; Ice to move must block.
            Game b = play("06162");
            AiResult k = choose_move(b.board, level, rng);
            CHECK(k.col == 3, "%s blocks the four at column 3 (seed %u, chose %d)", level_name(level), seed, k.col);
            // A block up a column: Ice has three in column 5, Coral to move.
            Game bc2 = play("052545");
            CHECK(bc2.turn() == CORAL, "setup: Coral to move with Ice three high in column 5");
            AiResult kc = choose_move(bc2.board, level, rng);
            CHECK(kc.col == 5, "%s blocks the column (seed %u, chose %d)", level_name(level), seed, kc.col);
        }
    }
    // No level drops a disc that hands the opponent a four (a disc right under the opponent's four, or leaving a
    // threat unblocked), whenever some move avoids it: checked over random positions.
    Rng pos_rng(9);
    int checked = 0;
    for (int t = 0; t < 200; t++) {
        Game g;
        int n = 6 + pos_rng.below(20);
        for (int i = 0; i < n && !g.over(); i++) {
            int c = pos_rng.below(COLS);
            if (g.can_drop(c) && !g.board.wins_with(c)) {
                g.drop(c);
            }
        }
        if (g.over()) {
            continue;
        }
        uint64_t playable = g.board.playable();
        if ((winning_cells(g.board.pos[g.turn()], g.board.mask()) & playable) ||
            (winning_cells(g.board.pos[g.turn() ^ 1], g.board.mask()) & playable)) {
            continue;
        }
        bool safe_exists = false;
        for (int c = 0; c < COLS; c++) {
            if (!g.can_drop(c)) {
                continue;
            }
            Board nb = g.board;
            nb.play(c);
            if ((winning_cells(nb.pos[nb.turn()], nb.mask()) & nb.playable()) == 0) {
                safe_exists = true;
            }
        }
        if (!safe_exists) {
            continue;
        }
        for (int lv = 0; lv < LEVELS; lv++) {
            Rng rng(t * 3 + lv + 1);
            AiResult r = choose_move(g.board, (Level)lv, rng);
            Board nb = g.board;
            nb.play(r.col);
            CHECK((winning_cells(nb.pos[nb.turn()], nb.mask()) & nb.playable()) == 0,
                  "%s never leaves a four to take when it need not (position %d, column %d)", level_name((Level)lv), t,
                  r.col);
        }
        checked++;
    }
    CHECK(checked > 50, "enough positions checked (%d)", checked);

    // The time a move takes on the Mac, and how deep each level goes, over whole games against Medium.
    for (int lv = 0; lv < LEVELS; lv++) {
        double worst_ms = 0;
        double sum_ms = 0;
        int moves = 0;
        int min_depth = 99;
        int max_depth = 0;
        uint32_t max_nodes = 0;
        for (int gi = 0; gi < 4; gi++) {
            Rng me(100 + gi);
            Rng other(200 + gi);
            Game g;
            int side = gi & 1;
            while (!g.over()) {
                bool mine = (g.turn() == side);
                auto t0 = std::chrono::steady_clock::now();
                AiResult r = choose_move(g.board, mine ? (Level)lv : Level::MEDIUM, mine ? me : other);
                double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
                if (mine) {
                    worst_ms = ms > worst_ms ? ms : worst_ms;
                    sum_ms += ms;
                    moves++;
                    if (!r.forced) {
                        min_depth = r.depth < min_depth ? r.depth : min_depth;
                        max_depth = r.depth > max_depth ? r.depth : max_depth;
                    }
                    max_nodes = r.nodes > max_nodes ? r.nodes : max_nodes;
                    CHECK(r.nodes <= LEVEL_SPECS[lv].nodes + 1, "%s stays in its node budget (%u)", level_name((Level)lv),
                          r.nodes);
                }
                CHECK(g.drop(r.col) >= 0, "the chosen column %d can be played", r.col);
            }
        }
        printf("ok   %s: a move takes %.3f ms on average and %.3f ms at most on this Mac (%d moves), depth %d to %d, "
               "at most %u positions (budget %u)\n",
               level_name((Level)lv), sum_ms / moves, worst_ms, moves, min_depth, max_depth, max_nodes,
               LEVEL_SPECS[lv].nodes);
        CHECK(worst_ms < 250.0, "%s: no move takes a quarter second on the Mac (%.1f ms)", level_name((Level)lv),
              worst_ms);
    }
    // From the empty board Hard looks deep and picks the middle.
    {
        Rng rng(1);
        Board b;
        AiResult r = choose_move(b, Level::HARD, rng);
        printf("ok   Hard on the empty board: column %d, depth %d, %u positions\n", r.col, r.depth, r.nodes);
        CHECK(r.col == 3, "Hard opens in the middle (%d)", r.col);
        CHECK(r.depth >= 8, "Hard looks at least 8 plies ahead from the empty board (%d)", r.depth);
    }
    // The deadline stops a search early on the board (a fake clock that jumps 100 ms per read).
    {
        static uint32_t fake = 0;
        fake = 0;
        auto clock = []() -> uint32_t {
            fake += 100;
            return fake;
        };
        Rng rng(1);
        Board b;
        AiResult r = choose_move(b, Level::HARD, rng, clock, 250);
        CHECK(r.col >= 0 && r.nodes < LEVEL_SPECS[(int)Level::HARD].nodes, "a deadline stops Hard early (%u positions)",
              r.nodes);
    }
    // The levels against each other: Hard beats Easy, and wins more than it loses against Medium.
    auto match = [](Level a, Level b, int games, int *wa, int *wb, int *draws) {
        *wa = *wb = *draws = 0;
        for (int gi = 0; gi < games; gi++) {
            Rng ra(1000 + gi);
            Rng rb(2000 + gi);
            Game g;
            int a_side = gi & 1;
            while (!g.over()) {
                bool is_a = (g.turn() == a_side);
                g.drop(choose_move(g.board, is_a ? a : b, is_a ? ra : rb).col);
            }
            if (g.result == Result::DRAW) {
                (*draws)++;
            } else if (g.winner == a_side) {
                (*wa)++;
            } else {
                (*wb)++;
            }
        }
    };
    int w1, l1, d1, w2, l2, d2, w3, l3, d3;
    match(Level::HARD, Level::EASY, 10, &w1, &l1, &d1);
    match(Level::HARD, Level::MEDIUM, 10, &w2, &l2, &d2);
    match(Level::MEDIUM, Level::EASY, 10, &w3, &l3, &d3);
    printf("ok   Hard against Easy %d-%d (%d drawn), Hard against Medium %d-%d (%d), Medium against Easy %d-%d (%d)\n",
           w1, l1, d1, w2, l2, d2, w3, l3, d3);
    CHECK(w1 >= 9, "Hard beats Easy (%d of 10)", w1);
    CHECK(w2 > l2, "Hard wins more than it loses against Medium (%d-%d)", w2, l2);
    CHECK(w3 > l3, "Medium wins more than it loses against Easy (%d-%d)", w3, l3);
}

/* ---------- keys and screens ---------- */

struct Clock {
    uint32_t now = 1000;
};

// Presses keys on a Keys and feeds the Ui, 10 ms a poll as the app does.
struct Hands {
    Keys keys;
    Ui &ui;
    Clock clock;

    explicit Hands(Ui &u) : ui(u)
    {
    }
    void poll(bool f, bool m, bool l, int ms)
    {
        for (int t = 0; t < ms; t += 10) {
            bool d[3] = {f, m, l};
            KeyOut o = keys.update(d, clock.now);
            ui.keys(o, clock.now);
            ui.tick(clock.now);
            clock.now += 10;
        }
    }
    void tap(int key)
    {
        poll(key == 0, key == 1, key == 2, 60);
        poll(false, false, false, 150);
    }
    void chord()
    {
        poll(true, false, true, 60);
        poll(false, false, false, 150);
    }
    void wait(int ms)
    {
        poll(false, false, false, ms);
    }
    // Lets the board's player answer whenever the Ui asks (on the spot, Hard).
    void run_board(int ms)
    {
        for (int t = 0; t < ms; t += 10) {
            if (ui.wants_move()) {
                ui.asked();
                Rng rng(5);
                ui.answer(ui.job, choose_move(ui.game.board, ui.level, rng).col);
            }
            poll(false, false, false, 10);
        }
    }
};

static void test_ui()
{
    // Keys: First and Last act 100 ms late (the chord's wait), then repeat while held.
    {
        Keys k;
        uint32_t now = 0;
        int lefts = 0;
        bool d[3] = {true, false, false};
        for (int t = 0; t < 1000; t += 10) {
            KeyOut o = k.update(d, now);
            lefts += o.left ? 1 : 0;
            now += 10;
        }
        // Fires at 100 ms, again at 520, then every 150 ms: 670, 820, 970.
        CHECK(lefts == 5, "First held 1 s moves 5 times (%d)", lefts);
        bool up[3] = {false, false, false};
        k.update(up, now);
        int lefts2 = 0;
        bool tap[3] = {true, false, false};
        for (int t = 0; t < 40; t += 10) {
            lefts2 += k.update(tap, now).left ? 1 : 0;
            now += 10;
        }
        lefts2 += k.update(up, now).left ? 1 : 0;
        CHECK(lefts2 == 1, "a 40 ms tap of First moves once (%d)", lefts2);
        // Middle: on release, and only when short.
        bool mid[3] = {false, true, false};
        bool sel = false;
        for (int t = 0; t < 300; t += 10) {
            sel |= k.update(mid, now).select;
            now += 10;
        }
        CHECK(!sel, "Middle does nothing while held");
        CHECK(k.update(up, now).select, "Middle released after 0.3 s drops");
        for (int t = 0; t < 900; t += 10) {
            k.update(mid, now);
            now += 10;
        }
        CHECK(!k.update(up, now).select, "Middle held 0.9 s does nothing (the power key)");
        // The chord.
        bool both[3] = {true, false, true};
        bool menu = false;
        int moves = 0;
        for (int t = 0; t < 300; t += 10) {
            KeyOut o = k.update(both, now);
            menu |= o.menu;
            moves += (o.left || o.right) ? 1 : 0;
            now += 10;
        }
        CHECK(menu && moves == 0, "First and Last together open the menu and move nothing");
    }

    // Opening with nothing saved: the menu with New game picked; New game starts against the board.
    Ui ui;
    Game none;
    ui.begin(Mode::VS_BOARD, Level::HARD, none, 1000);
    Hands h(ui);
    h.clock.now = 1000;
    CHECK(ui.screen == Screen::MENU && ui.selected() == Item::NEW_GAME, "opens on the menu at New game");
    Item list[4];
    CHECK(ui.items(list) == 3, "no Continue without a game in progress");
    h.tap(1);
    CHECK(ui.screen == Screen::GAME && ui.game.count() == 0 && ui.cursor == 3, "Middle on New game starts a game");

    // The cursor wraps and the disc falls into the column.
    h.tap(2);
    h.tap(2);
    h.tap(2);
    CHECK(ui.cursor == 6, "three presses of Last move to column 6 (%d)", ui.cursor);
    h.tap(2);
    CHECK(ui.cursor == 0, "Last at column 6 wraps to 0 (%d)", ui.cursor);
    h.tap(0);
    CHECK(ui.cursor == 6, "First at column 0 wraps to 6 (%d)", ui.cursor);
    h.tap(1);
    CHECK(ui.falling && ui.fall_col == 6 && ui.fall_row == 0, "Middle lets the disc go in column 6");
    h.tap(0);
    CHECK(ui.cursor == 6, "keys do nothing while the disc falls");
    h.wait(600);
    CHECK(!ui.falling && ui.game.count() == 1 && ui.game.board.cell(6, 0) == CORAL, "the disc rests at the bottom");
    CHECK(ui.board_to_move() && ui.wants_move(), "then the board is asked to move");
    h.tap(0);
    CHECK(ui.cursor == 6, "your keys do nothing on the board's turn");

    // The board answers, waits its pause, slides and drops.
    ui.asked();
    uint32_t job = ui.job;
    CHECK(!ui.answer(job + 1, 2), "an answer for another turn is dropped");
    CHECK(ui.answer(job, 2), "the board's answer is taken");
    uint32_t t0 = h.clock.now;
    h.wait(2000);
    CHECK(ui.game.count() == 2 && ui.game.board.cell(2, 0) == ICE, "the board dropped in column 2 (took %u ms)",
          h.clock.now - t0);
    CHECK(ui.cursor == 2, "its cursor stays where it dropped");
    CHECK(!ui.board_to_move(), "your turn again");

    // The menu during a game: Continue first; Players switches to two players at once.
    h.chord();
    CHECK(ui.screen == Screen::MENU && ui.selected() == Item::CONTINUE, "the chord opens the menu at Continue");
    CHECK(ui.items(list) == 4, "Continue shows with a game in progress");
    h.tap(2);
    h.tap(2);
    CHECK(ui.selected() == Item::PLAYERS, "Last moves down to Players");
    h.tap(1);
    CHECK(ui.mode == Mode::TWO_PLAYERS && ui.selected() == Item::PLAYERS, "Middle switches to Two players");
    h.tap(2);
    CHECK(ui.selected() == Item::CONTINUE, "Level is skipped with two players; Last wraps to Continue");
    h.tap(0);
    CHECK(ui.selected() == Item::PLAYERS, "First goes up past Level too");
    h.chord();
    CHECK(ui.screen == Screen::GAME && ui.game.count() == 2, "the chord goes back to the game as it was");
    h.tap(1);
    h.wait(600);
    CHECK(ui.game.count() == 3 && !ui.board_to_move() && !ui.wants_move(),
          "with two players nobody is asked after Coral");
    CHECK(ui.game.turn() == ICE, "Ice to play by hand");

    // Back to the board at Easy, then play to a win against it from a known spot.
    h.chord();
    h.tap(2);
    h.tap(2);
    h.tap(1);  // Players: vs Board
    CHECK(ui.mode == Mode::VS_BOARD, "back to vs Board");
    h.tap(2);
    h.tap(1);
    CHECK(ui.level == Level::EASY, "Level goes Hard to Easy (%s)", level_name(ui.level));
    h.tap(2);  // to Continue (wraps)
    CHECK(ui.selected() == Item::CONTINUE, "at Continue (%d)", (int)ui.selected());
    h.tap(1);
    CHECK(ui.screen == Screen::GAME, "Continue goes back to the game");
    h.run_board(3000);
    CHECK(!ui.board_to_move() && ui.game.count() == 4, "the board made Ice's move after the switch");

    // A game that ends: Middle then opens the menu at New game, and Continue is gone.
    Ui end;
    end.begin(Mode::TWO_PLAYERS, Level::MEDIUM, play("001122"), 0);
    Hands he(end);
    CHECK(end.selected() == Item::CONTINUE, "a saved game in progress opens at Continue");
    he.tap(1);
    CHECK(end.screen == Screen::GAME && end.cursor == 3, "Continue");
    he.tap(1);
    he.wait(600);
    CHECK(end.game.result == Result::WIN && end.game.winner == CORAL, "Coral's fourth on the bottom row wins");
    he.tap(0);
    CHECK(end.screen == Screen::GAME, "First does nothing once the game is over");
    he.tap(1);
    CHECK(end.screen == Screen::MENU && end.selected() == Item::NEW_GAME && end.items(list) == 3,
          "Middle opens the menu at New game, without Continue");
    he.tap(1);
    CHECK(end.screen == Screen::GAME && end.game.count() == 0, "New game starts over");

    // Going home mid fall finishes the drop.
    end.keys(KeyOut{false, false, true, false, 1}, he.clock.now);
    CHECK(end.falling, "a disc falls");
    end.settle(he.clock.now);
    CHECK(!end.falling && end.game.count() == 1, "settle puts it in its cell");

    // A whole game against each level through the keys and the board's player finishes.
    for (int lv = 0; lv < LEVELS; lv++) {
        Ui g;
        g.begin(Mode::VS_BOARD, (Level)lv, Game(), 0);
        Hands hg(g);
        hg.tap(1);
        Rng mine(77 + lv);
        for (int turn = 0; turn < 50 && !g.game.over(); turn++) {
            int target = choose_move(g.game.board, Level::EASY, mine).col;
            while (g.cursor != target) {
                hg.tap(g.cursor < target ? 2 : 0);
            }
            hg.tap(1);
            hg.run_board(2500);
        }
        CHECK(g.game.over(), "a game against %s through the keys ends (%d moves)", level_name((Level)lv),
              g.game.count());
    }
    printf("ok   keys and screens: the cursor wraps and repeats, Middle on release, the chord, the menu, the board's "
           "turn and pace, the end of a game\n");
}

static void test_save()
{
    Ui ui;
    ui.begin(Mode::TWO_PLAYERS, Level::HARD, play("3324"), 0);
    char text[SAVE_MAX];
    save_text(ui, text, sizeof(text));
    CHECK(strcmp(text, "t2:3324") == 0, "two players, Hard, four moves save as t2:3324 (%s)", text);
    Mode m;
    Level l;
    Game g;
    CHECK(load_text(text, &m, &l, &g) && m == Mode::TWO_PLAYERS && l == Level::HARD && g.count() == 4 &&
              g.board.cell(3, 1) == ICE,
          "and read back the same");
    CHECK(!load_text("", &m, &l, &g) && m == Mode::VS_BOARD && l == Level::MEDIUM && g.count() == 0,
          "nothing saved: vs Board, Medium, no game");
    CHECK(!load_text("x1:33", &m, &l, &g) && !load_text("v9:33", &m, &l, &g) && !load_text("v133", &m, &l, &g),
          "broken lines are refused");
    CHECK(load_text("v0:0000000", &m, &l, &g) && g.count() == 0, "a move into a full column drops the game");
    CHECK(load_text("v1:0010203", &m, &l, &g) && g.count() == 0, "a finished game is not reopened");
    Ui done;
    done.begin(Mode::VS_BOARD, Level::EASY, play("0010203"), 0);
    save_text(done, text, sizeof(text));
    CHECK(strcmp(text, "v0:") == 0, "a finished game saves no moves (%s)", text);
    CHECK(SAVE_MAX >= 3 + CELLS + 1 && SAVE_MAX < 128, "the longest line fits the buffer and NVS's 128 bytes");
    printf("ok   saved line: mode, level and moves; broken and finished games start fresh\n");
}

/* ---------- the painter ---------- */

static Fonts fonts()
{
    Fonts f;
    f.status = &dropfour_font_bold_22;
    f.item = &dropfour_font_bold_20;
    f.small = &dropfour_font_regular_17;
    f.title = &dropfour_font_title_46;
    return f;
}

static bool write_png(const std::string &path, int w, int h, const std::vector<uint8_t> &rgb)
{
    std::vector<uint8_t> raw;
    raw.reserve((size_t)h * (w * 3 + 1));
    for (int y = 0; y < h; y++) {
        raw.push_back(0);
        raw.insert(raw.end(), rgb.begin() + (size_t)y * w * 3, rgb.begin() + (size_t)(y + 1) * w * 3);
    }
    uLongf zlen = compressBound(raw.size());
    std::vector<uint8_t> z(zlen);
    if (compress2(z.data(), &zlen, raw.data(), raw.size(), 9) != Z_OK) {
        return false;
    }
    z.resize(zlen);
    FILE *f = fopen(path.c_str(), "wb");
    if (f == nullptr) {
        return false;
    }
    auto be32 = [](std::vector<uint8_t> &v, uint32_t x) {
        v.push_back(x >> 24);
        v.push_back(x >> 16);
        v.push_back(x >> 8);
        v.push_back(x);
    };
    auto chunk = [&](const char *type, const std::vector<uint8_t> &data) {
        std::vector<uint8_t> c;
        be32(c, (uint32_t)data.size());
        c.insert(c.end(), type, type + 4);
        c.insert(c.end(), data.begin(), data.end());
        be32(c, (uint32_t)crc32(0, c.data() + 4, (uInt)(c.size() - 4)));
        fwrite(c.data(), 1, c.size(), f);
    };
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    fwrite(sig, 1, 8, f);
    std::vector<uint8_t> ihdr;
    be32(ihdr, (uint32_t)w);
    be32(ihdr, (uint32_t)h);
    ihdr.insert(ihdr.end(), {8, 2, 0, 0, 0});
    chunk("IHDR", ihdr);
    chunk("IDAT", z);
    chunk("IEND", {});
    return fclose(f) == 0;
}

// How far in from the side the glass starts at a distance from the top or bottom edge (the board skill's table).
static float glass_inset(float from_edge)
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

static bool on_glass(int x, int y)
{
    float from_edge = (float)((y < SCREEN / 2) ? y : SCREEN - 1 - y) + 0.5f;
    float inset = glass_inset(from_edge);
    return ((float)x + 0.5f >= inset) && ((float)(SCREEN - 1 - x) + 0.5f >= inset);
}

// The screen as the panel shows it: black past the glass's rounded corners.
static bool write_screen(const std::string &path, const std::vector<uint16_t> &fb)
{
    std::vector<uint8_t> rgb((size_t)SCREEN * SCREEN * 3);
    for (int y = 0; y < SCREEN; y++) {
        for (int x = 0; x < SCREEN; x++) {
            uint32_t c = on_glass(x, y) ? rgb888(fb[(size_t)y * SCREEN + x]) : 0;
            uint8_t *o = &rgb[((size_t)y * SCREEN + x) * 3];
            o[0] = (uint8_t)(c >> 16);
            o[1] = (uint8_t)(c >> 8);
            o[2] = (uint8_t)c;
        }
    }
    return write_png(path, SCREEN, SCREEN, rgb);
}

static std::vector<uint16_t> render(const Scene &s)
{
    std::vector<uint16_t> fb((size_t)SCREEN * SCREEN, 0);
    paint(s, fonts(), fb.data(), SCREEN, FULL_RECT);
    return fb;
}

// A game played by the levels against each other until it ends with a win, from a seed; with diagonal, only a win
// along a diagonal.
static Game won_game(uint32_t seed, bool diagonal = false)
{
    for (uint32_t s = seed; s < seed + 400; s++) {
        Rng a(s);
        Rng b(s + 1000);
        Game g;
        while (!g.over()) {
            bool first = (g.turn() == CORAL);
            g.drop(choose_move(g.board, first ? Level::HARD : Level::MEDIUM, first ? a : b).col);
        }
        bool diag = true;
        for (int r = 0; r < ROWS; r++) {
            uint64_t row = 0;
            for (int c = 0; c < COLS; c++) {
                row |= bit(c, r);
            }
            if ((g.win_cells & ~row) == 0) {
                diag = false;
            }
        }
        for (int c = 0; c < COLS; c++) {
            if ((g.win_cells & ~column_mask(c)) == 0) {
                diag = false;
            }
        }
        if ((g.result == Result::WIN) && (g.count() > 18) && (popcount(g.win_cells) == 4) && (!diagonal || diag)) {
            return g;
        }
    }
    return Game();
}

static Game played(int moves, uint32_t seed)
{
    Rng a(seed);
    Rng b(seed + 7);
    Game g;
    for (int i = 0; i < moves && !g.over(); i++) {
        bool first = (g.turn() == CORAL);
        g.drop(choose_move(g.board, first ? Level::MEDIUM : Level::EASY, first ? a : b).col);
    }
    return g;
}

static void test_paint(const char *out_dir)
{
    Fonts f = fonts();
    CHECK(text_width(f.status, "Your turn") > 60 && cap_height(f.status) >= 14, "the fonts read (width %d, cap %d)",
          text_width(f.status, "Your turn"), cap_height(f.status));
    GlyphRef dot = find_glyph(f.small, 0xB7);
    CHECK(dot.dsc != nullptr, "the mode line's middle dot is in the small font");

    // The scenes the mockups show.
    Ui menu;
    menu.begin(Mode::VS_BOARD, Level::MEDIUM, played(9, 3), 0);
    Ui menu_new;
    menu_new.begin(Mode::TWO_PLAYERS, Level::MEDIUM, Game(), 0);

    Ui game;
    game.begin(Mode::VS_BOARD, Level::HARD, played(12, 5), 0);
    game.screen = Screen::GAME;
    game.cursor = 4;

    Ui thinking = game;
    thinking.game.drop(4);

    Ui falling = game;
    falling.keys(KeyOut{false, false, true, false, 1}, 10000);
    falling.tick(10000 + fall_ms(falling.fall_row) * 6 / 10);

    Ui win;
    win.begin(Mode::VS_BOARD, Level::HARD, Game(), 0);
    win.game = won_game(11, true);
    win.screen = Screen::GAME;
    CHECK(win.game.result == Result::WIN, "a won game for the mockup");

    Ui two;
    two.begin(Mode::TWO_PLAYERS, Level::MEDIUM, played(15, 8), 0);
    two.screen = Screen::GAME;
    two.cursor = 2;

    Ui two_win;
    two_win.begin(Mode::TWO_PLAYERS, Level::MEDIUM, Game(), 0);
    two_win.game = won_game(30);
    two_win.screen = Screen::GAME;

    struct Shot {
        const char *name;
        const Ui *ui;
    };
    const Shot shots[] = {
        {"drop_four_menu", &menu},
        {"drop_four_menu_new", &menu_new},
        {"drop_four_game", &game},
        {"drop_four_thinking", &thinking},
        {"drop_four_falling", &falling},
        {"drop_four_win", &win},
        {"drop_four_two_players", &two},
        {"drop_four_two_players_win", &two_win},
    };
    std::vector<Scene> scenes;
    for (const Shot &sh : shots) {
        Scene s = build_scene(*sh.ui);
        scenes.push_back(s);
        std::vector<uint16_t> fb = render(s);
        // Everything drawn sits on the glass, 32 px from the top and bottom edges except the key tabs, and not
        // within the corner cut.
        int off_glass = 0;
        int in_margin = 0;
        uint16_t bg = rgb565(C_BG);
        for (int y = 0; y < SCREEN; y++) {
            for (int x = 0; x < SCREEN; x++) {
                if (fb[(size_t)y * SCREEN + x] == bg) {
                    continue;
                }
                bool tab = (y <= TAB_FLASH_H);
                if (!on_glass(x, y)) {
                    off_glass++;
                }
                if (!tab && ((y < 32) || (y >= SCREEN - 32))) {
                    in_margin++;
                }
            }
        }
        CHECK(off_glass == 0, "%s: nothing past the rounded corners (%d px)", sh.name, off_glass);
        CHECK(in_margin == 0, "%s: nothing but the tabs within 32 px of the top or bottom edge (%d px)", sh.name,
              in_margin);
        std::string path = std::string(out_dir) + "/" + sh.name + ".png";
        CHECK(write_screen(path, fb), "wrote %s", path.c_str());
    }

    // The win: the winning discs ringed in white, the others dimmed.
    {
        Scene s = build_scene(win);
        std::vector<uint16_t> fb = render(s);
        uint64_t w = s.win;
        int ringed = 0;
        for (int c = 0; c < COLS; c++) {
            for (int r = 0; r < ROWS; r++) {
                if (w & bit(c, r)) {
                    uint32_t px = rgb888(fb[(size_t)cell_y(r) * SCREEN + cell_x(c) + HOLE_R]);
                    ringed += (((px >> 16) & 0xFF) > 0xE0 && ((px >> 8) & 0xFF) > 0xE0 && (px & 0xFF) > 0xE0) ? 1 : 0;
                } else if (s.cells[c][r] >= 0) {
                    uint32_t px = rgb888(fb[(size_t)cell_y(r) * SCREEN + cell_x(c)]);
                    uint32_t face = DISC[s.cells[c][r]].face;
                    CHECK(((px >> 16) & 0xFF) < ((face >> 16) & 0xFF) * 6 / 10 + 8,
                          "a disc outside the four steps back (%06X)", px);
                }
            }
        }
        CHECK(ringed == popcount(w), "every winning disc has its white ring (%d of %d)", ringed, popcount(w));
    }

    // A part repainted alone matches the whole screen: step through a game's scenes, repaint only what changed and
    // compare with painting all of it.
    {
        Ui ui;
        ui.begin(Mode::VS_BOARD, Level::MEDIUM, Game(), 0);
        Hands h(ui);
        Scene shown = build_scene(ui);
        std::vector<uint16_t> fb = render(shown);
        int frames = 0;
        int mismatched = 0;
        long painted = 0;
        auto step = [&]() {
            Scene next = build_scene(ui);
            Rect rects[8];
            int n = changed_rects(shown, next, rects);
            for (int i = 0; i < n; i++) {
                paint(next, f, fb.data(), SCREEN, rects[i]);
                Rect r = clip_rect(rects[i]);
                painted += (long)(r.x1 - r.x0) * (r.y1 - r.y0);
            }
            shown = next;
            frames++;
            if ((frames % 3) == 0) {
                std::vector<uint16_t> whole = render(next);
                if (whole != fb) {
                    mismatched++;
                    if (mismatched == 1) {
                        write_screen(std::string(out_dir) + "/drop_four_mismatch_part.png", fb);
                        write_screen(std::string(out_dir) + "/drop_four_mismatch_whole.png", whole);
                    }
                    fb = whole;
                }
            }
        };
        Rng rng(3);
        for (int turn = 0; turn < 60 && !(ui.game.over() && ui.screen == Screen::MENU); turn++) {
            int key = (int)rng.below(5);
            bool d[3] = {key == 0, key == 1 || key == 3, key == 2};
            if (key == 4) {
                d[0] = d[2] = true;  // now and then the menu
            }
            for (int t = 0; t < 80; t += 10) {
                ui.keys(h.keys.update(d, h.clock.now), h.clock.now);
                ui.tick(h.clock.now);
                h.clock.now += 10;
                step();
            }
            bool up[3] = {false, false, false};
            for (int t = 0; t < 700; t += 15) {
                if (ui.wants_move()) {
                    ui.asked();
                    Rng r2(turn);
                    ui.answer(ui.job, choose_move(ui.game.board, ui.level, r2).col);
                }
                ui.keys(h.keys.update(up, h.clock.now), h.clock.now);
                ui.tick(h.clock.now);
                h.clock.now += 15;
                step();
            }
        }
        CHECK(mismatched == 0, "every repainted part matches the whole screen (%d of %d checks differ)", mismatched,
              frames / 3);
        printf("ok   painter: %d frames repainted in parts, %.0f px a frame on average (the screen is %d)\n", frames,
               (double)painted / frames, SCREEN * SCREEN);
    }

    // The time a whole screen and a fall frame take to paint on the Mac.
    {
        Scene s = build_scene(game);
        std::vector<uint16_t> fb((size_t)SCREEN * SCREEN);
        auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < 10; i++) {
            paint(s, f, fb.data(), SCREEN, FULL_RECT);
        }
        double full_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() / 10;
        printf("ok   a whole game screen paints in %.2f ms on this Mac\n", full_ms);
    }
    printf("ok   mockups written to %s (drop_four_*.png)\n", out_dir);
}

int main(int argc, char **argv)
{
    const char *out = (argc > 1) ? argv[1] : "build";
    test_rules();
    test_ai();
    test_ui();
    test_save();
    test_paint(out);
    if (s_failures) {
        printf("drop four: %d of %d checks FAILED\n", s_failures, s_checks);
        return 1;
    }
    printf("drop four: all %d checks passed\n", s_checks);
    return 0;
}
