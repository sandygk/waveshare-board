#pragma once

#include <cstdint>
#include <cstdio>
#include <cstring>
#include "aerials_keys.hpp"
#include "drop_logic.hpp"

// 4 in a Row's screens and keys, pure code (host tested in test/host/test_drop_four.cpp). The app feeds it the key
// levels and the time; it says what to draw (drop_paint.hpp builds the picture from it) and when the board's
// player must think.
//
// The three keys sit on the top edge, over the screen: First (left), Middle, Last (right).
//   In a game: First and Last move the column cursor (wrapping round; held, they repeat), Middle drops the disc.
//              First and Last together open the menu.
//   Game over: Middle opens the menu (New game first).
//   Menu:      First and Last move up and down, Middle chooses (Continue, New game) or changes the setting
//              (Players, Level). First and Last together go back to the game when one is in progress.
// Middle acts on a short press only (released within 0.7 s): holding the power key powers the board off.
namespace drop4 {

enum class Screen : uint8_t { MENU, GAME };
enum class Mode : uint8_t { TWO_PLAYERS, VS_BOARD };
enum class Item : uint8_t { CONTINUE, NEW_GAME, PLAYERS, LEVEL };

// In a game against the board, you play Coral (first) and the board Ice.
constexpr int BOARD_SIDE = ICE;

inline const char *level_name(Level l)
{
    switch (l) {
    case Level::EASY:
        return "Easy";
    case Level::MEDIUM:
        return "Medium";
    default:
        return "Hard";
    }
}

inline const char *player_name(int p)
{
    return (p == CORAL) ? "Coral" : "Ice";
}

/* ---------- keys ---------- */

struct KeyOut {
    bool left = false;   // First
    bool right = false;  // Last
    bool select = false; // Middle, short press
    bool menu = false;   // First and Last together
    int pressed = -1;    // the key whose tab flashes (0, 1, 2), or -1
};

class Keys {
public:
    static constexpr uint32_t LONG_MS = 700;        // Middle held this long does nothing (the power key)
    static constexpr uint32_t REPEAT_DELAY_MS = 420; // First or Last held: the cursor moves again after this
    static constexpr uint32_t REPEAT_EVERY_MS = 150; // and then this often

    void reset()
    {
        *this = Keys();
    }

    // down: the debounced levels of First, Middle and Last.
    KeyOut update(const bool down[3], uint32_t now)
    {
        KeyOut o;
        if (_chord.update(down[0], down[2], now)) {
            o.menu = true;
        }
        bool side[2] = {_chord.first(), _chord.last()};
        for (int k = 0; k < 2; k++) {
            bool fire = false;
            if (side[k] && !_side[k]) {
                fire = true;
                _next[k] = now + REPEAT_DELAY_MS;
            } else if (side[k] && ((int32_t)(now - _next[k]) >= 0)) {
                fire = true;
                _next[k] = now + REPEAT_EVERY_MS;
            }
            _side[k] = side[k];
            if (fire) {
                if (k == 0) {
                    o.left = true;
                    o.pressed = 0;
                } else {
                    o.right = true;
                    o.pressed = 2;
                }
            }
        }
        if (down[1] && !_mid) {
            _mid = true;
            _mid_since = now;
        } else if (!down[1] && _mid) {
            _mid = false;
            if ((uint32_t)(now - _mid_since) < LONG_MS) {
                o.select = true;
                o.pressed = 1;
            }
        }
        return o;
    }

private:
    esp_brookesia::apps::aerials::KeyChord _chord;
    bool _side[2] = {false, false};
    uint32_t _next[2] = {0, 0};
    bool _mid = false;
    uint32_t _mid_since = 0;
};

/* ---------- the drop's motion ---------- */

// Where things go on the screen, shared with the painter.
constexpr int SCREEN = 480;
constexpr int CELL = 48;
constexpr int PAD = 8;
constexpr int HOLE_R = 20;
constexpr int DISC_R = 18;
constexpr int BOARD_W = COLS * CELL + 2 * PAD;   // 352
constexpr int BOARD_H = ROWS * CELL + 2 * PAD;   // 304
constexpr int BOARD_X = (SCREEN - BOARD_W) / 2;  // 64
constexpr int BOARD_BOTTOM = 446;                // 34 px over the bottom edge
constexpr int BOARD_Y = BOARD_BOTTOM - BOARD_H;  // 142
constexpr int HOVER_Y = BOARD_Y - 26;            // the middle of the disc over the board

constexpr int cell_x(int col)
{
    return BOARD_X + PAD + col * CELL + CELL / 2;
}
// row 0 is the bottom row
constexpr int cell_y(int row)
{
    return BOARD_Y + PAD + (ROWS - 1 - row) * CELL + CELL / 2;
}

// The fall: from the hover disc down to its cell under gravity, then one small bounce.
constexpr float FALL_G = 4200.0f;     // px/s^2: the whole height in about 0.38 s
constexpr uint32_t BOUNCE_MS = 130;
constexpr float BOUNCE_SHARE = 0.06f; // of the fall's height, at most BOUNCE_MAX px
constexpr float BOUNCE_MAX = 10.0f;

inline uint32_t fall_ms(int row)
{
    float d = (float)(cell_y(row) - HOVER_Y);
    float t = __builtin_sqrtf(2.0f * d / FALL_G);
    return (uint32_t)(t * 1000.0f + 0.5f);
}

// The falling disc's middle, t ms after it was let go; done once it rests.
inline int fall_y(int row, uint32_t t, bool *done)
{
    uint32_t land = fall_ms(row);
    float d = (float)(cell_y(row) - HOVER_Y);
    *done = false;
    if (t < land) {
        float s = (float)t / 1000.0f;
        return HOVER_Y + (int)(0.5f * FALL_G * s * s + 0.5f);
    }
    uint32_t after = t - land;
    if (after >= BOUNCE_MS) {
        *done = true;
        return cell_y(row);
    }
    float h = d * BOUNCE_SHARE;
    if (h > BOUNCE_MAX) {
        h = BOUNCE_MAX;
    }
    float u = (float)after / (float)BOUNCE_MS;
    float lift = h * 4.0f * u * (1.0f - u);
    return cell_y(row) - (int)(lift + 0.5f);
}

/* ---------- the app's state ---------- */

class Ui {
public:
    // The board's pace, so its move can be seen: it thinks at least THINK_MIN_MS, then its disc slides one column
    // every AI_STEP_MS to the column it chose and drops AI_PAUSE_MS after it gets there.
    static constexpr uint32_t THINK_MIN_MS = 450;
    static constexpr uint32_t AI_STEP_MS = 110;
    static constexpr uint32_t AI_PAUSE_MS = 160;
    static constexpr uint32_t FLASH_MS = 140;

    Game game;
    Mode mode = Mode::VS_BOARD;
    Level level = Level::MEDIUM;
    Screen screen = Screen::MENU;
    int cursor = 3;
    int sel = 0;  // the menu row picked (an index into items())

    // The disc falling, if one is.
    bool falling = false;
    int fall_col = 0;
    int fall_row = 0;
    int fall_player = 0;
    uint32_t fall_since = 0;
    int fall_now_y = HOVER_Y;

    // The tab of the key just pressed, until FLASH_MS after flash_since.
    int flash = -1;
    uint32_t flash_since = 0;

    // The board's move: job counts its turns, so a late answer to an old one is dropped.
    uint32_t job = 0;
    bool job_asked = false;
    bool job_answered = false;
    int ai_col = -1;
    uint32_t turn_since = 0;
    uint32_t ai_step_since = 0;

    // Bumped on each change worth saving (a move, a new game, a setting).
    uint32_t changes = 0;

    void begin(Mode m, Level l, const Game &saved, uint32_t now)
    {
        mode = m;
        level = l;
        game = saved;
        screen = Screen::MENU;
        cursor = 3;
        falling = false;
        flash = -1;
        new_turn(now);
        sel = index_of(in_progress() ? Item::CONTINUE : Item::NEW_GAME);
    }

    // A game that can still be played (Continue shows).
    bool in_progress() const
    {
        return !game.over() && (game.count() > 0);
    }

    bool board_to_move() const
    {
        return (mode == Mode::VS_BOARD) && !game.over() && (game.turn() == BOARD_SIDE);
    }

    // The menu's rows: Continue only while a game is in progress.
    int items(Item out[4]) const
    {
        int n = 0;
        if (in_progress()) {
            out[n++] = Item::CONTINUE;
        }
        out[n++] = Item::NEW_GAME;
        out[n++] = Item::PLAYERS;
        out[n++] = Item::LEVEL;
        return n;
    }

    int index_of(Item it) const
    {
        Item list[4];
        int n = items(list);
        for (int i = 0; i < n; i++) {
            if (list[i] == it) {
                return i;
            }
        }
        return 0;
    }

    Item selected() const
    {
        Item list[4];
        int n = items(list);
        return list[(sel < n) ? sel : 0];
    }

    // Level means nothing with two players: the cursor skips it then.
    bool item_enabled(Item it) const
    {
        return (it != Item::LEVEL) || (mode == Mode::VS_BOARD);
    }

    // The board's player should be asked for a move now (the app posts a job and calls asked()).
    bool wants_move() const
    {
        return (screen == Screen::GAME) && board_to_move() && !falling && !job_asked;
    }
    void asked()
    {
        job_asked = true;
    }
    // Its answer for turn job_id. False when it came too late (another turn, a new game).
    bool answer(uint32_t job_id, int col)
    {
        if ((job_id != job) || !job_asked || job_answered || !board_to_move() || !game.can_drop(col)) {
            return false;
        }
        job_answered = true;
        ai_col = col;
        return true;
    }

    void keys(const KeyOut &k, uint32_t now)
    {
        if (k.pressed >= 0) {
            flash = k.pressed;
            flash_since = now;
        }
        if (screen == Screen::MENU) {
            menu_keys(k, now);
            return;
        }
        if (k.menu) {
            open_menu(in_progress() ? Item::CONTINUE : Item::NEW_GAME);
            return;
        }
        if (game.over()) {
            if (k.select) {
                open_menu(Item::NEW_GAME);
            }
            return;
        }
        if (falling || board_to_move()) {
            return;  // the disc is on its way, or the board is to move
        }
        if (k.left) {
            cursor = (cursor + COLS - 1) % COLS;
        }
        if (k.right) {
            cursor = (cursor + 1) % COLS;
        }
        if (k.select) {
            start_drop(cursor, now);
        }
    }

    // Moves time on: the fall, the board's slide to its column, the tab flash. Call it every frame.
    void tick(uint32_t now)
    {
        if ((flash >= 0) && ((uint32_t)(now - flash_since) >= FLASH_MS)) {
            flash = -1;
        }
        if (falling) {
            bool done = false;
            fall_now_y = fall_y(fall_row, now - fall_since, &done);
            if (done) {
                falling = false;
                game.drop(fall_col);
                changes++;
                new_turn(now);
            }
            return;
        }
        if ((screen != Screen::GAME) || !board_to_move() || !job_answered) {
            return;
        }
        if ((uint32_t)(now - turn_since) < THINK_MIN_MS) {
            return;
        }
        if (cursor != ai_col) {
            if ((uint32_t)(now - ai_step_since) >= AI_STEP_MS) {
                cursor += (ai_col > cursor) ? 1 : -1;
                ai_step_since = now;
            }
            return;
        }
        if ((uint32_t)(now - ai_step_since) >= AI_PAUSE_MS) {
            start_drop(ai_col, now);
        }
    }

    // The game was put away while the board slid or a disc fell (the app went to the background): finish it now,
    // so nothing is half done when it comes back.
    void settle(uint32_t now)
    {
        if (falling) {
            falling = false;
            game.drop(fall_col);
            changes++;
            new_turn(now);
        }
    }

    void new_game(uint32_t now)
    {
        game.reset();
        falling = false;
        cursor = 3;
        changes++;
        new_turn(now);
    }

private:
    void new_turn(uint32_t now)
    {
        job++;
        job_asked = false;
        job_answered = false;
        ai_col = -1;
        turn_since = now;
        ai_step_since = now;
    }

    void start_drop(int col, uint32_t now)
    {
        if (!game.can_drop(col)) {
            return;
        }
        falling = true;
        fall_col = col;
        fall_row = game.board.height[col];
        fall_player = game.turn();
        fall_since = now;
        fall_now_y = HOVER_Y;
    }

    void open_menu(Item it)
    {
        screen = Screen::MENU;
        sel = index_of(it);
    }

    void menu_keys(const KeyOut &k, uint32_t now)
    {
        Item list[4];
        int n = items(list);
        if (k.menu) {
            if (in_progress()) {
                screen = Screen::GAME;
                turn_since = now;  // the board takes its pause again when it is to move
                ai_step_since = now;
            }
            return;
        }
        if (k.left || k.right) {
            int step = k.left ? n - 1 : 1;
            for (int i = 0; i < n; i++) {
                sel = (sel + step) % n;
                if (item_enabled(list[sel])) {
                    break;
                }
            }
        }
        if (!k.select) {
            return;
        }
        switch (list[sel]) {
        case Item::CONTINUE:
            screen = Screen::GAME;
            turn_since = now;
            ai_step_since = now;
            break;
        case Item::NEW_GAME:
            new_game(now);
            screen = Screen::GAME;
            break;
        case Item::PLAYERS:
            // Applies at once, to the game in progress too: Continue goes on with the other mode.
            mode = (mode == Mode::VS_BOARD) ? Mode::TWO_PLAYERS : Mode::VS_BOARD;
            new_turn(now);
            changes++;
            break;
        case Item::LEVEL:
            level = (Level)(((int)level + 1) % LEVELS);
            new_turn(now);
            changes++;
            break;
        }
        // Continue may have come or gone with the mode; keep the same row picked.
        Item picked = list[sel];
        sel = index_of(picked);
    }
};

/* ---------- saving ---------- */

// The mode, the level and the moves as one short line for NVS: "v2:3324..." (v vs the board or t two players,
// the level 0 to 2, then one digit per move, columns 0 to 6). At most 3 + 42 characters.
constexpr size_t SAVE_MAX = 48;

inline void save_text(const Ui &ui, char *out, size_t len)
{
    size_t n = 0;
    if (len < 4) {
        if (len > 0) {
            out[0] = 0;
        }
        return;
    }
    out[n++] = (ui.mode == Mode::VS_BOARD) ? 'v' : 't';
    out[n++] = (char)('0' + (int)ui.level);
    out[n++] = ':';
    // A finished game is not kept: the next open starts a new one.
    int moves = ui.game.over() ? 0 : ui.game.count();
    for (int i = 0; (i < moves) && (n + 1 < len); i++) {
        out[n++] = (char)('0' + ui.game.moves[i]);
    }
    out[n] = 0;
}

// Reads a saved line. False (and the defaults) when it is missing or broken; a move that cannot be played ends
// the game read there.
inline bool load_text(const char *text, Mode *mode, Level *level, Game *game)
{
    *mode = Mode::VS_BOARD;
    *level = Level::MEDIUM;
    game->reset();
    if ((text == nullptr) || (strlen(text) < 3) || (text[2] != ':')) {
        return false;
    }
    if ((text[0] != 'v') && (text[0] != 't')) {
        return false;
    }
    if ((text[1] < '0') || (text[1] >= '0' + LEVELS)) {
        return false;
    }
    *mode = (text[0] == 'v') ? Mode::VS_BOARD : Mode::TWO_PLAYERS;
    *level = (Level)(text[1] - '0');
    for (const char *p = text + 3; *p; p++) {
        int col = *p - '0';
        if ((col < 0) || (col >= COLS) || (game->drop(col) < 0)) {
            game->reset();
            return true;
        }
    }
    if (game->over()) {
        game->reset();
    }
    return true;
}

} // namespace drop4
