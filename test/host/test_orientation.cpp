#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include "orientation_filter.hpp"

using namespace orientation;

static int s_failures = 0;

#define CHECK(cond, ...) do { if (!(cond)) { s_failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

// Gravity at `deg` degrees: 0 is the normal bottom edge down, 90 the normal right edge down.
static void down_at(double deg, int *x, int *y)
{
    *x = (int)std::lround(1000.0 * std::sin(deg * M_PI / 180.0));
    *y = (int)std::lround(1000.0 * std::cos(deg * M_PI / 180.0));
}

static bool feed(Filter &f, double deg, uint32_t from_ms, uint32_t to_ms, uint32_t step = 50)
{
    bool changed = false;
    int x, y;
    down_at(deg, &x, &y);
    for (uint32_t t = from_ms; t <= to_ms; t += step) {
        changed |= f.update(x, y, t);
    }
    return changed;
}

static void test_turns_after_settle()
{
    Filter f;
    CHECK(!feed(f, 90, 0, 400), "turned before the settle time");
    CHECK(f.rotation() == ROT_0, "rotation %d", f.rotation());
    CHECK(feed(f, 90, 450, 700), "did not turn after the settle time");
    CHECK(f.rotation() == ROT_270, "right edge down should turn the picture to 270, got %d", f.rotation());
    printf("ok   a quarter turn is taken after it holds for the settle time\n");
}

static void test_each_edge_down()
{
    struct { double deg; Rotation want; } cases[] = {{0, ROT_0}, {90, ROT_270}, {180, ROT_180}, {-90, ROT_90}};
    for (auto &c : cases) {
        Filter f;
        feed(f, c.deg, 0, 2000);
        CHECK(f.rotation() == c.want, "%.0f deg: got %d want %d", c.deg, f.rotation(), c.want);
    }
    printf("ok   each edge down picks its rotation\n");
}

static void test_hysteresis_holds_near_the_45_degree_line()
{
    Filter f;
    CHECK(!feed(f, 60, 0, 3000), "60 deg is inside 45 + 20, must stay");
    CHECK(f.rotation() == ROT_0, "rotation %d", f.rotation());
    feed(f, 75, 3000, 5000);
    CHECK(f.rotation() == ROT_270, "75 deg should turn, got %d", f.rotation());
    CHECK(!feed(f, 30, 5000, 9000), "back to 30 deg is inside the band of 270 (60 from its center), must stay");
    CHECK(f.rotation() == ROT_270, "rotation %d", f.rotation());
    feed(f, 10, 9000, 11000);
    CHECK(f.rotation() == ROT_0, "10 deg turns back, got %d", f.rotation());
    printf("ok   no flip back and forth around 45 degrees\n");
}

static void test_wobble_resets_settle()
{
    Filter f;
    int ax, ay, bx, by;
    down_at(90, &ax, &ay);
    down_at(5, &bx, &by);
    bool changed = false;
    for (uint32_t t = 0; t < 5000; t += 100) {
        bool a = ((t / 300) % 2) == 0;
        changed |= f.update(a ? ax : bx, a ? ay : by, t);
    }
    CHECK(!changed && f.rotation() == ROT_0, "a wobble shorter than the settle time must not turn");
    printf("ok   a short wobble restarts the settle timer\n");
}

static void test_flat_keeps_rotation()
{
    Filter f;
    feed(f, 180, 0, 2000);
    CHECK(f.rotation() == ROT_180, "rotation %d", f.rotation());
    bool changed = false;
    for (uint32_t t = 2000; t < 6000; t += 50) {
        changed |= f.update(200, -300, t);
    }
    CHECK(!changed && f.rotation() == ROT_180, "lying flat must keep the last rotation");
    printf("ok   lying flat keeps the last rotation\n");
}

static void test_touch_and_picture_maps_are_inverse()
{
    const int n = 480;
    int bad = 0;
    for (int r = 0; r < 4; r++) {
        for (int y = 0; y < n; y += 37) {
            for (int x = 0; x < n; x += 41) {
                int gx, gy, px, py;
                picture_to_glass((Rotation)r, n, x, y, &gx, &gy);
                touch_to_picture((Rotation)r, n, gx, gy, &px, &py);
                if ((px != x) || (py != y) || gx < 0 || gy < 0 || gx >= n || gy >= n) {
                    bad++;
                }
            }
        }
    }
    CHECK(bad == 0, "%d points do not round trip", bad);
    int gx, gy;
    picture_to_glass(ROT_90, n, 0, 0, &gx, &gy);
    CHECK(gx == n - 1 && gy == 0, "90: picture top left should show at glass top right, got %d,%d", gx, gy);
    picture_to_glass(ROT_270, n, 0, 0, &gx, &gy);
    CHECK(gx == 0 && gy == n - 1, "270: picture top left should show at glass bottom left, got %d,%d", gx, gy);
    printf("ok   touch mapping undoes the picture rotation for all four turns\n");
}

static void test_madctl_matches_bsp_cycle()
{
    CHECK(madctl_for(ROT_0) == 0xA0, "normal must stay the BSP init value 0xA0");
    CHECK((madctl_for(ROT_180) ^ madctl_for(ROT_0)) == 0xC0, "180 flips both mirrors");
    CHECK((madctl_for(ROT_90) ^ madctl_for(ROT_270)) == 0xC0, "90 and 270 differ by both mirrors");
    printf("ok   MADCTL values follow the BSP rotation cycle\n");
}

// Runs the sensor task's steps (axis mapping, then the filter) on one sensor reading for a while.
static Rotation board_rotation(const AxisMap &map, const int sensor_mg[3], uint32_t ms = 2000)
{
    Filter f;
    int dx = 0;
    int dy = 0;
    sensor_to_screen_down(map, sensor_mg, &dx, &dy);
    for (uint32_t t = 0; t <= ms; t += 100) {
        f.update(dx, dy, t);
    }
    return f.rotation();
}

// What the board's sensor reads at rest, held normally (bottom edge down) and upside down. It reads +1 g
// along its y axis held normally: that is what the board check found when the old y sign showed the
// picture upside down.
static void test_board_axes_normal_and_upside_down()
{
    const int normal[3] = {0, 1000, 0};
    const int upside_down[3] = {0, -1000, 0};
    CHECK(board_rotation(BOARD_AXES, normal) == ROT_0, "held normally should be 0, got %d",
          90 * board_rotation(BOARD_AXES, normal));
    CHECK(board_rotation(BOARD_AXES, upside_down) == ROT_180, "upside down should be 180, got %d",
          90 * board_rotation(BOARD_AXES, upside_down));
    const AxisMap old_map = {0, -1, 1, -1};
    CHECK(board_rotation(old_map, normal) == ROT_180, "the old y sign should turn a normal board to 180");
    CHECK(board_rotation(old_map, normal) != ROT_0, "the old y sign must fail the normal check");
    printf("ok   the board's axis map gives 0 held normally and 180 upside down (the old y sign does not)\n");
}

// The sensor task's loop on a screen that turns: filter, then the wanted rotation.
struct Follow {
    Filter filter;
    Rotation wanted = ROT_0;
    void feed(double deg, uint32_t from_ms, uint32_t to_ms)
    {
        int x, y;
        down_at(deg, &x, &y);
        for (uint32_t t = from_ms; t <= to_ms; t += 100) {
            filter.update(x, y, t);
            wanted = wanted_rotation(filter.rotation(), false, ROT_0, true);
        }
    }
};

// On a screen that turns (one of the three apps), the picture follows the board.
static void test_whole_system_follows_the_board()
{
    for (int r = 0; r < 4; r++) {
        CHECK(wanted_rotation((Rotation)r, false, ROT_0, true) == (Rotation)r, "board %d should give %d", 90 * r,
              90 * r);
    }
    Follow f;
    f.feed(-90, 0, 1000);
    CHECK(f.wanted == ROT_90, "left edge down turns the whole screen to 90, got %d", 90 * f.wanted);
    printf("ok   a screen that turns follows the board\n");
}

// An app's lock (Poker, keys on top) holds the rotation whatever the board does; once it lets go the screen
// follows the board again (on a screen that turns).
static void test_app_lock()
{
    for (int r = 0; r < 4; r++) {
        CHECK(wanted_rotation((Rotation)r, true, ROT_0, true) == ROT_0, "locked at 0: board %d gives 0", 90 * r);
        CHECK(wanted_rotation((Rotation)r, true, ROT_180, false) == ROT_180, "locked at 180 stays 180");
        CHECK(wanted_rotation((Rotation)r, false, ROT_0, true) == (Rotation)r, "unlocked: follows the board");
    }
    printf("ok   an app's lock holds the rotation over the board, and lets go\n");
}

static std::string read_file(const char *path)
{
    std::ifstream f(path);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

static bool has(const std::string &text, const char *what)
{
    return text.find(what) != std::string::npos;
}

// Only Album Clock, Aerials Clock and the Timer turn with the board (Sandy, 2026-12-06), by the names Brookesia
// gives them (their launcher labels, which the app sources set); the launcher and every other app stay upright.
static void test_which_apps_rotate()
{
    CHECK(app_rotates("Album Clock") && app_rotates("Aerials Clock") && app_rotates("Aerials Timer"),
          "the two clocks and the Timer turn");
    const char *fixed[] = {"Settings", "Poker", "Orbit Duet", "4 in a Row", "Cameras", "Flashlight", "Video",
                           "Photos", "Aerials", "timer", ""};
    for (const char *name : fixed) {
        CHECK(!app_rotates(name), "%s stays in the normal orientation", name);
    }
    CHECK(!app_rotates(nullptr), "the launcher (no open app) stays in the normal orientation");
    CHECK(has(read_file("../../components/brookesia_app_photos/esp_brookesia_app_photos.cpp"),
              "#define APP_LABEL \"Album Clock\""), "Album Clock's name as the Photos app sets it");
    CHECK(has(read_file("../../components/brookesia_app_aerials/esp_brookesia_app_aerials.cpp"),
              "#define APP_LABEL \"Aerials Clock\""), "Aerials Clock's name as the Aerials app sets it");
    CHECK(has(read_file("../../components/brookesia_app_timer/esp_brookesia_app_timer.cpp"),
              "#define APP_NAME \"Timer\""), "the Timer's name");
    printf("ok   only Album Clock, Aerials Clock and the Timer turn with the board\n");
}

// Rotation is decided per app only, with no setting involved: for every app name, the screen follows the board
// exactly when app_rotates says so (Album Clock, Aerials Clock and the Timer), and stays at 0 for the launcher and
// every other app. An app's lock still wins over both.
static void test_fixed_screens_stay_normal()
{
    const char *turning[] = {"Album Clock", "Aerials Clock", "Aerials Timer"};
    const char *fixed[] = {"Settings", "Poker", "Orbit Duet", "4 in a Row", "Cameras", "Flashlight", "Video",
                           "Photos", "Aerials", ""};
    for (int r = 0; r < 4; r++) {
        for (const char *name : turning) {
            CHECK(wanted_rotation((Rotation)r, false, ROT_0, app_rotates(name)) == (Rotation)r,
                  "%s follows the board at %d", name, 90 * r);
        }
        for (const char *name : fixed) {
            CHECK(wanted_rotation((Rotation)r, false, ROT_0, app_rotates(name)) == ROT_0,
                  "%s stays at 0 with the board at %d", name, 90 * r);
        }
        CHECK(wanted_rotation((Rotation)r, false, ROT_0, app_rotates(nullptr)) == ROT_0,
              "the launcher stays at 0 with the board at %d", 90 * r);
        CHECK(wanted_rotation((Rotation)r, true, ROT_180, false) == ROT_180, "a lock still wins");
    }
    printf("ok   the three apps rotate and the launcher and the other apps stay at 0, with no setting involved\n");
}

// Nothing reads the old Auto rotate setting any more: no source, header, build file or README mentions its
// getter, setter, NVS key or switch (the one NOTICE file is a license and is not code).
static void test_no_source_reads_the_old_setting()
{
    const char *files[] = {
        "../../components/orientation/orientation.cpp",
        "../../components/orientation/orientation.hpp",
        "../../components/orientation/orientation_filter.hpp",
        "../../components/orientation/CMakeLists.txt",
        "../../components/brookesia_app_settings/esp_brookesia_app_settings.cpp",
        "../../components/brookesia_app_settings/esp_brookesia_app_settings.hpp",
        "../../components/brookesia_app_settings/settings_ui.hpp",
        "../../components/brookesia_app_settings/settings_text.hpp",
        "../../components/control_panel/control_panel.cpp",
        "../../main/main.cpp",
    };
    const char *banned[] = {"orientation_set_auto_rotate", "orientation_auto_rotate", "load_auto_setting",
                            "save_auto_setting", "NVS_KEY_AUTO", "s_auto", "auto_rotate", "Auto rotate",
                            "orientation/auto"};
    for (const char *file : files) {
        std::string text = read_file(file);
        CHECK(!text.empty(), "%s should be readable", file);
        for (const char *word : banned) {
            CHECK(!has(text, word), "%s must not mention \"%s\"", file, word);
        }
    }
    CHECK(!has(read_file("../../components/orientation/orientation.cpp"), "settings_get_u8"),
          "orientation.cpp reads no saved value at boot (a stale orientation/auto key is never read)");
    printf("ok   no source reads or mentions the old Auto rotate setting\n");
}

// Leaving one of the three apps while the board is held sideways: the screen goes back to 0 at once, without the
// turn gate's waits (it turned to 90 a moment ago and the finger that went home just lifted), but never under the
// finger. orientation.cpp passes at_once for a change of the screen's turning, and main.cpp tells it each change.
static void test_leaving_returns_to_normal_at_once()
{
    TurnGate g;
    CHECK(g.try_turn(ROT_90, ROT_0, 1000), "in Aerials the screen turns to 90 with the board");
    Rotation applied = ROT_90;
    g.touch(true, 1200);  // the home swipe
    Rotation want = wanted_rotation(ROT_90, false, ROT_0, app_rotates(nullptr));
    CHECK(want == ROT_0, "home: the launcher wants 0");
    CHECK(!g.try_turn(want, applied, 1210, true), "not under the finger");
    g.touch(false, 1300);
    CHECK(!g.try_turn(want, applied, 1310), "the usual waits would hold it (300 ms after the lift, 1 s gap)");
    CHECK(g.try_turn(want, applied, 1310, true), "at once as soon as the finger lifts");
    applied = want;
    CHECK(wanted_rotation(ROT_90, false, ROT_0, app_rotates("Album Clock")) == ROT_90 &&
          g.try_turn(ROT_90, applied, 1400, true), "opening Album Clock sideways turns it at once too");

    std::string glue = read_file("../../components/orientation/orientation.cpp");
    size_t at = glue.find("void orientation_set_screen_rotates(");
    std::string body = (at == std::string::npos) ? "" : glue.substr(at, glue.find("\n}\n", at) - at);
    CHECK(has(body, "s_snap = true") && has(body, "apply_wanted_on_lvgl(true)"),
          "a change of the screen's turning applies at once");
    CHECK(has(glue, "apply_wanted_on_lvgl(s_snap)"), "and, under a finger, at once when it lifts");
    CHECK(has(glue, "(Rotation)s_board.load(), s_locked.load(), (Rotation)s_lock.load(),\n                   s_screen_rotates.load())"),
          "the wanted rotation counts the screen's turning");
    std::string main_cpp = read_file("../../main/main.cpp");
    CHECK(has(main_cpp, "orientation_set_screen_rotates(orientation::app_rotates("),
          "main.cpp passes the open app's name through app_rotates");
    printf("ok   leaving a turning app puts the screen back to 0 at once once the finger lifts\n");
}

// The BSP's own table, bsp_display_rotation_set() for ROTATE_0 to ROTATE_270.
static void test_bsp_rotation_sets_our_madctl()
{
    const uint8_t bsp_madctl[4] = {0x00, 0x60, 0xC0, 0xA0};
    for (int r = 0; r < 4; r++) {
        int b = bsp_rotation_for((Rotation)r);
        CHECK(b >= 0 && b < 4, "bsp index %d out of range", b);
        CHECK(bsp_madctl[b] == madctl_for((Rotation)r), "rotation %d: BSP sets 0x%02X, want 0x%02X", 90 * r,
              bsp_madctl[b], madctl_for((Rotation)r));
    }
    CHECK(bsp_madctl[bsp_rotation_for(ROT_0)] == 0xA0, "normal must stay 0xA0 (the up and down fix)");
    printf("ok   each rotation asks the BSP for the MADCTL it should\n");
}

// The status bar sits at the top of the picture with its content 32 px in from each side. On a square
// screen turned in quarter turns, that point lands 32 px from a corner of the glass along an edge.
static void test_status_bar_inset_lands_near_a_glass_corner()
{
    const int n = 480;
    const int inset = 32;
    for (int r = 0; r < 4; r++) {
        const int pts[2][2] = {{inset, 0}, {n - 1 - inset, 0}};
        for (auto &pt : pts) {
            int gx, gy;
            picture_to_glass((Rotation)r, n, pt[0], pt[1], &gx, &gy);
            // Distance from the nearest vertical and horizontal glass edges: one is 0 (it sits on an edge),
            // the other is how far it is from the corner along that edge.
            int dx = std::min(gx, n - 1 - gx);
            int dy = std::min(gy, n - 1 - gy);
            bool on_edge = (dx == 0) || (dy == 0);
            int along = (dx == 0) ? dy : dx;
            CHECK(on_edge && along == inset, "rotation %d: (%d, 0) shows at (%d, %d), %d px from a corner",
                  90 * r, pt[0], gx, gy, along);
        }
    }
    printf("ok   the status bar's 32 px inset stays 32 px from a glass corner in every rotation\n");
}

static void test_turn_waits_for_the_finger()
{
    TurnGate g;
    g.touch(true, 1000);
    CHECK(!g.try_turn(ROT_90, ROT_0, 1000), "must not turn while touched");
    CHECK(!g.try_turn(ROT_90, ROT_0, 5000), "must not turn while touched, however long");
    CHECK(!g.try_turn(ROT_90, ROT_0, 5000, true), "not even at once while touched");
    g.touch(false, 5000);
    CHECK(!g.try_turn(ROT_90, ROT_0, 5000 + TurnConfig{}.after_release_ms - 1), "must wait after the lift");
    CHECK(g.try_turn(ROT_90, ROT_0, 5000 + TurnConfig{}.after_release_ms), "turns once the lift wait is over");
    printf("ok   a turn waits for the finger to lift and a moment after\n");
}

static void test_turns_at_most_once_a_gap()
{
    TurnGate g;
    CHECK(!g.try_turn(ROT_0, ROT_0, 0), "no turn when already there");
    CHECK(g.try_turn(ROT_90, ROT_0, 100), "first turn is free");
    CHECK(!g.try_turn(ROT_180, ROT_90, 100 + TurnConfig{}.min_gap_ms - 1), "second turn inside the gap");
    CHECK(g.try_turn(ROT_180, ROT_90, 100 + TurnConfig{}.min_gap_ms), "second turn after the gap");
    CHECK(!g.try_turn(ROT_0, ROT_180, 100 + TurnConfig{}.min_gap_ms + 10), "third inside the gap");
    CHECK(g.try_turn(ROT_0, ROT_180, 100 + TurnConfig{}.min_gap_ms + 10, true), "the switch turns at once");
    printf("ok   turns come at most once per gap, except from the switch\n");
}

// The board waved between two orientations, each held just past the filter's settle time: the filter
// alone would turn the screen every 600 ms; with the gate the screen turns at most once a second.
static void test_waved_board_does_not_flap()
{
    Filter f;
    TurnGate g;
    Rotation applied = ROT_0;
    int turns = 0;
    uint32_t last_turn = 0;
    uint32_t min_between = UINT32_MAX;
    for (uint32_t t = 0; t < 12000; t += 50) {
        bool sideways = ((t / 600) % 2) == 1;
        int x, y;
        down_at(sideways ? 90 : 0, &x, &y);
        f.update(x, y, t);
        Rotation want = wanted_rotation(f.rotation(), false, ROT_0, true);
        if (g.try_turn(want, applied, t)) {
            if (turns > 0) {
                min_between = std::min(min_between, t - last_turn);
            }
            applied = want;
            last_turn = t;
            turns++;
        }
    }
    CHECK(turns > 0, "the screen should still follow the board");
    CHECK(turns == 1 || min_between >= TurnConfig{}.min_gap_ms, "turns %d, %u ms apart at the closest", turns,
          (unsigned)min_between);
    printf("ok   a waved board turns the screen at most once a second (%d turns in 12 s)\n", turns);
}

int main()
{
    test_turns_after_settle();
    test_each_edge_down();
    test_hysteresis_holds_near_the_45_degree_line();
    test_wobble_resets_settle();
    test_flat_keeps_rotation();
    test_touch_and_picture_maps_are_inverse();
    test_madctl_matches_bsp_cycle();
    test_board_axes_normal_and_upside_down();
    test_whole_system_follows_the_board();
    test_app_lock();
    test_which_apps_rotate();
    test_fixed_screens_stay_normal();
    test_no_source_reads_the_old_setting();
    test_leaving_returns_to_normal_at_once();
    test_bsp_rotation_sets_our_madctl();
    test_status_bar_inset_lands_near_a_glass_corner();
    test_turn_waits_for_the_finger();
    test_turns_at_most_once_a_gap();
    test_waved_board_does_not_flap();
    if (s_failures) {
        printf("%d orientation checks failed\n", s_failures);
        return 1;
    }
    printf("all orientation checks passed\n");
    return 0;
}
