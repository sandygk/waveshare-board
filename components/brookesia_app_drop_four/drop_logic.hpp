#pragma once

#include <cstdint>

// 4 in a Row: the rules and the board's player, pure code with no LVGL (host tested in test/host/test_drop_four.cpp).
//
// A 7 column by 6 row grid. The players take turns dropping a disc into a column; it falls to the lowest empty cell.
// Four of one player's discs in a line (a row, a column or either diagonal) win; a full grid with no four is a draw.
// Coral always moves first, Ice second.
//
// The grid is a pair of bitboards (one per player): bit col * 7 + row, row 0 at the bottom, 7 bits a column so the
// unused top bit of each column keeps lines from running from one column into the next.
namespace drop4 {

constexpr int COLS = 7;
constexpr int ROWS = 6;
constexpr int CELLS = COLS * ROWS;
constexpr int H1 = ROWS + 1;  // bits per column

constexpr int CORAL = 0;
constexpr int ICE = 1;

constexpr uint64_t bit(int col, int row)
{
    return 1ULL << (col * H1 + row);
}

constexpr uint64_t column_mask(int col)
{
    return ((1ULL << ROWS) - 1) << (col * H1);
}

constexpr uint64_t make_bottom()
{
    uint64_t m = 0;
    for (int c = 0; c < COLS; c++) {
        m |= bit(c, 0);
    }
    return m;
}

constexpr uint64_t BOTTOM = make_bottom();
constexpr uint64_t BOARD_MASK = BOTTOM * ((1ULL << ROWS) - 1);

inline int popcount(uint64_t v)
{
    int n = 0;
    while (v != 0) {
        v &= v - 1;
        n++;
    }
    return n;
}

// Every cell of b that is part of four in a line (vertical, horizontal and the two diagonals).
inline uint64_t fours(uint64_t b)
{
    static constexpr int SHIFTS[4] = {1, H1, H1 - 1, H1 + 1};
    uint64_t out = 0;
    for (int s : SHIFTS) {
        uint64_t m = b & (b >> s);
        m &= m >> (2 * s);
        out |= m | (m << s) | (m << (2 * s)) | (m << (3 * s));
    }
    return out & BOARD_MASK;
}

// The empty cells where player p would make four (playable now or not).
inline uint64_t winning_cells(uint64_t p, uint64_t mask)
{
    uint64_t r = (p << 1) & (p << 2) & (p << 3);
    static constexpr int SHIFTS[3] = {H1, H1 - 1, H1 + 1};
    for (int s : SHIFTS) {
        uint64_t q = (p << s) & (p << (2 * s));
        r |= q & (p << (3 * s));
        r |= q & (p >> s);
        q = (p >> s) & (p >> (2 * s));
        r |= q & (p << s);
        r |= q & (p >> (3 * s));
    }
    return r & (BOARD_MASK ^ mask);
}

struct Board {
    uint64_t pos[2] = {0, 0};
    uint8_t height[COLS] = {};
    uint8_t count = 0;

    int turn() const
    {
        return count & 1;
    }
    uint64_t mask() const
    {
        return pos[0] | pos[1];
    }
    bool full() const
    {
        return count >= CELLS;
    }
    bool can_play(int col) const
    {
        return (col >= 0) && (col < COLS) && (height[col] < ROWS);
    }
    // The cells a disc can go in now (one per column that is not full).
    uint64_t playable() const
    {
        return (mask() + BOTTOM) & BOARD_MASK;
    }
    // Drops the side to move's disc in col. Returns its row, or -1 when the column is full or there is no such
    // column (nothing changes then).
    int play(int col)
    {
        if (!can_play(col)) {
            return -1;
        }
        int row = height[col];
        pos[turn()] |= bit(col, row);
        height[col]++;
        count++;
        return row;
    }
    // -1 empty, else CORAL or ICE.
    int cell(int col, int row) const
    {
        uint64_t b = bit(col, row);
        if (pos[0] & b) {
            return CORAL;
        }
        if (pos[1] & b) {
            return ICE;
        }
        return -1;
    }
    // True when the side to move would make four by dropping in col.
    bool wins_with(int col) const
    {
        return can_play(col) && (fours(pos[turn()] | bit(col, height[col])) != 0);
    }
};

enum class Result : uint8_t { PLAYING, WIN, DRAW };

// A game: the board, the moves so far and how it ended.
struct Game {
    Board board;
    uint8_t moves[CELLS] = {};
    Result result = Result::PLAYING;
    int winner = -1;           // CORAL or ICE once won
    uint64_t win_cells = 0;    // the discs of the winning line(s)

    void reset()
    {
        *this = Game();
    }
    bool over() const
    {
        return result != Result::PLAYING;
    }
    int turn() const
    {
        return board.turn();
    }
    int count() const
    {
        return board.count;
    }
    bool can_drop(int col) const
    {
        return !over() && board.can_play(col);
    }
    // Drops the side to move's disc in col; returns its row, or -1 when the game is over or the column is full
    // (nothing changes then).
    int drop(int col)
    {
        if (!can_drop(col)) {
            return -1;
        }
        int who = board.turn();
        int n = board.count;
        int row = board.play(col);
        moves[n] = (uint8_t)col;
        uint64_t f = fours(board.pos[who]);
        if (f != 0) {
            result = Result::WIN;
            winner = who;
            win_cells = f;
        } else if (board.full()) {
            result = Result::DRAW;
        }
        return row;
    }
};

/* ---------- the board's player ---------- */

enum class Level : uint8_t { EASY, MEDIUM, HARD };
constexpr int LEVELS = 3;

// Small and fast random numbers (xorshift32), the same on the board and the Mac.
struct Rng {
    uint32_t s = 0x9E3779B9u;

    explicit Rng(uint32_t seed = 0x9E3779B9u) : s(seed ? seed : 0x9E3779B9u)
    {
    }
    uint32_t next()
    {
        s ^= s << 13;
        s ^= s >> 17;
        s ^= s << 5;
        return s;
    }
    int below(int n)
    {
        return (int)(next() % (uint32_t)n);
    }
};

// Columns from the middle out: the order every search tries the moves in (the middle column is worth the most).
constexpr int ORDER[COLS] = {3, 2, 4, 1, 5, 0, 6};

constexpr int WIN_SCORE = 10000;  // less the plies to the win, so a nearer win scores higher
constexpr int INF = 1 << 20;

// What each level searches. depth: plies looked ahead. nodes: the most positions one move may look at (the
// search stops at the last depth it finished once a deeper one would pass it), which keeps a move under about a
// second on the ESP32-S3. spread: the root moves within this many points of the best count as equally good, and
// one of them is picked at random. wander: the chance in 100 that the move is any column that does not lose
// at once instead.
struct LevelSpec {
    int depth;
    uint32_t nodes;
    int spread;
    int wander;
};

constexpr LevelSpec LEVEL_SPECS[LEVELS] = {
    {2, 2000, 6, 30},       // Easy: two plies, loose and now and then wandering
    {4, 20000, 1, 0},       // Medium: four plies, a random pick among the best
    {12, 250000, 0, 0},     // Hard: as deep as 250000 positions go (iterative deepening), always the best
};

struct AiResult {
    int col = -1;
    int score = 0;
    int depth = 0;       // the deepest search finished
    uint32_t nodes = 0;  // positions looked at
    bool forced = false; // an immediate win or a block, no search
};

class Search {
public:
    uint32_t nodes = 0;
    uint32_t cap = 0;
    bool aborted = false;
    // Optional, on the board: a clock in ms and the time the search must stop by (checked every 1024 positions),
    // so a move never takes much over its time whatever the board's speed. The Mac tests leave it off, so the
    // node budget alone decides and the result is the same on every run.
    uint32_t (*clock_ms)(void) = nullptr;
    uint32_t deadline_ms = 0;

    // The side to move's score: positive is good for it. Plies counts from the root, for WIN_SCORE - plies.
    int negamax(const Board &b, int depth, int alpha, int beta, int ply)
    {
        if (++nodes > cap) {
            aborted = true;
            return 0;
        }
        if ((clock_ms != nullptr) && ((nodes & 1023) == 0) && ((int32_t)(clock_ms() - deadline_ms) >= 0)) {
            aborted = true;
            return 0;
        }
        if (b.full()) {
            return 0;
        }
        uint64_t mask = b.mask();
        uint64_t me = b.pos[b.turn()];
        uint64_t opp = b.pos[b.turn() ^ 1];
        uint64_t playable = b.playable();
        if (winning_cells(me, mask) & playable) {
            return WIN_SCORE - (ply + 1);
        }
        uint64_t opp_wins = winning_cells(opp, mask);
        uint64_t forced = opp_wins & playable;
        uint64_t candidates;
        if (forced) {
            if (forced & (forced - 1)) {
                return -(WIN_SCORE - (ply + 2));  // two places to block: the opponent wins next
            }
            candidates = forced;
        } else {
            candidates = playable & ~(opp_wins >> 1);  // never right under the opponent's four
        }
        if (candidates == 0) {
            return -(WIN_SCORE - (ply + 2));
        }
        if (depth <= 0) {
            return evaluate(b);
        }
        int best = -INF;
        for (int c : ORDER) {
            if ((candidates & column_mask(c)) == 0) {
                continue;
            }
            Board nb = b;
            nb.play(c);
            int score = -negamax(nb, depth - 1, -beta, -alpha, ply + 1);
            if (aborted) {
                return 0;
            }
            if (score > best) {
                best = score;
            }
            if (score > alpha) {
                alpha = score;
            }
            if (alpha >= beta) {
                break;
            }
        }
        return best;
    }

    // A position with no four in reach of the search, from the side to move's view: open places where a disc
    // would make four (threats; the low ones count more, they come into play sooner) and discs in the middle
    // columns.
    static int evaluate(const Board &b)
    {
        uint64_t mask = b.mask();
        int me = b.turn();
        int score = 0;
        for (int p = 0; p < 2; p++) {
            uint64_t t = winning_cells(b.pos[p], mask);
            int s = 8 * popcount(t) + 4 * popcount(t & (BOTTOM | (BOTTOM << 1) | (BOTTOM << 2)));
            s += 3 * popcount(b.pos[p] & column_mask(3)) + popcount(b.pos[p] & (column_mask(2) | column_mask(4)));
            score += (p == me) ? s : -s;
        }
        return score;
    }
};

// The column the side to move plays at this level. Takes a win at once, blocks a four the opponent could make
// next, else searches. rng gives the levels' randomness (Hard uses none).
inline AiResult choose_move(const Board &b, Level level, Rng &rng, uint32_t (*clock_ms)(void) = nullptr,
                            uint32_t budget_ms = 0)
{
    AiResult r;
    if (b.full()) {
        return r;
    }
    const LevelSpec &spec = LEVEL_SPECS[(int)level];
    uint64_t mask = b.mask();
    uint64_t playable = b.playable();
    uint64_t mine = winning_cells(b.pos[b.turn()], mask) & playable;
    uint64_t theirs = winning_cells(b.pos[b.turn() ^ 1], mask) & playable;
    uint64_t take = mine ? mine : theirs;
    if (take) {
        for (int c : ORDER) {
            if (take & column_mask(c)) {
                r.col = c;
                r.forced = true;
                r.score = mine ? WIN_SCORE - 1 : 0;
                return r;
            }
        }
    }
    // Iterative deepening: every root move scored at depth 1, 2, ... while the node budget lasts. Each root move
    // gets a full window so the scores can be compared for the random pick.
    int scores[COLS];
    int done[COLS];
    bool have = false;
    Search search;
    search.cap = spec.nodes;
    if (clock_ms != nullptr) {
        search.clock_ms = clock_ms;
        search.deadline_ms = clock_ms() + budget_ms;
    }
    for (int depth = 1; depth <= spec.depth; depth++) {
        for (int c = 0; c < COLS; c++) {
            scores[c] = -INF;
        }
        bool exact = (spec.spread > 0) || (spec.wander > 0);
        int alpha = -INF;
        for (int c : ORDER) {
            if (!b.can_play(c)) {
                continue;
            }
            Board nb = b;
            nb.play(c);
            // Hard needs only the best move: a window from the best so far cuts the rest short.
            int a = exact ? -INF : alpha;
            int s = -search.negamax(nb, depth - 1, -INF, -a, 1);
            if (search.aborted) {
                break;
            }
            scores[c] = s;
            if (s > alpha) {
                alpha = s;
            }
        }
        if (search.aborted) {
            break;
        }
        for (int c = 0; c < COLS; c++) {
            done[c] = scores[c];
        }
        have = true;
        r.depth = depth;
        // A sure win or loss found: looking deeper changes nothing.
        if ((alpha >= WIN_SCORE - 64) || (alpha <= -(WIN_SCORE - 64))) {
            break;
        }
    }
    r.nodes = search.nodes;
    if (!have) {
        for (int c : ORDER) {
            if (b.can_play(c)) {
                r.col = c;
                return r;
            }
        }
        return r;
    }
    int best = -INF;
    for (int c : ORDER) {
        if (b.can_play(c) && (done[c] > best)) {
            best = done[c];
            r.col = c;
        }
    }
    r.score = best;
    bool lost = best <= -(WIN_SCORE - 64);
    if (!lost && (spec.wander > 0) && (rng.below(100) < spec.wander)) {
        int pick[COLS];
        int n = 0;
        for (int c = 0; c < COLS; c++) {
            if (b.can_play(c) && (done[c] > -(WIN_SCORE - 64))) {
                pick[n++] = c;
            }
        }
        if (n > 0) {
            r.col = pick[rng.below(n)];
            r.score = done[r.col];
            return r;
        }
    }
    if (spec.spread > 0) {
        int pick[COLS];
        int n = 0;
        for (int c = 0; c < COLS; c++) {
            if (b.can_play(c) && (done[c] >= best - spec.spread)) {
                pick[n++] = c;
            }
        }
        if (n > 1) {
            r.col = pick[rng.below(n)];
            r.score = done[r.col];
        }
    }
    return r;
}

} // namespace drop4
