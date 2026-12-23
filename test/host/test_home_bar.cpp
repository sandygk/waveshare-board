// The home bar rule every app follows (main/home_bar_rule.hpp): Brookesia's home bar is hidden in an app, shows
// while a finger is down, and hides 3 s after it lifts, never while it springs back after a home swipe. The
// launcher and its folders never show it (Sandy, 2026-12-06; 2026-12-07: only there, apps keep it). There is no
// recents screen. Also checks that main.cpp starts the rule for every app and that no app runs a copy of its own.
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include "home_bar_rule.hpp"

static int s_failures = 0;

#define CHECK(cond, ...) do { if (!(cond)) { s_failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static std::string read_file(const char *path)
{
    std::ifstream f(path);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

// Poker's rule from before every app had it (commit 691334e), now with the app on screen as an input.
static void test_poker_timing()
{
    const int app = 4;
    HomeBarRule b;
    CHECK(b.update(100, app, false, true, false) == BarAct::HIDE, "the bar hides when the app opens");
    CHECK(b.update(115, app, false, false, false) == BarAct::NONE, "a hidden bar is left hidden");
    CHECK(b.update(1000, app, true, false, false) == BarAct::SHOW, "a touch shows the bar");
    CHECK(b.update(1015, app, true, true, false) == BarAct::NONE, "the bar stays while the finger is down");
    CHECK(b.update(1200, app, true, true, false) == BarAct::NONE, "still down: the bar stays");
    CHECK(b.update(1215, app, false, true, false) == BarAct::NONE, "the finger lifts: the bar stays");
    CHECK(b.update(1200 + HOME_BAR_SHOW_MS - 1, app, false, true, false) == BarAct::NONE,
          "the bar stays until %u ms after the finger lifts", (unsigned)HOME_BAR_SHOW_MS);
    CHECK(b.update(1200 + HOME_BAR_SHOW_MS, app, false, true, true) == BarAct::NONE,
          "the bar is not hidden while it springs back");
    CHECK(b.update(1200 + HOME_BAR_SHOW_MS + 15, app, false, true, false) == BarAct::HIDE, "then the bar hides");
    CHECK(b.update(5000, app, true, false, false) == BarAct::SHOW && b.update(5500, app, false, true, false) == BarAct::NONE &&
          b.update(5000 + HOME_BAR_SHOW_MS, app, false, true, false) == BarAct::HIDE, "a second touch starts the 3 s again");
    HomeBarRule wrap;
    CHECK(wrap.update(0xFFFFFF00u, app, true, false, false) == BarAct::SHOW &&
          wrap.update(0x00000100u, app, false, true, false) == BarAct::NONE, "the 3 s count across the tick wrap");
    CHECK(HOME_BAR_SHOW_MS == 3000, "the bar shows for %u ms after a touch, Poker's was 3000", (unsigned)HOME_BAR_SHOW_MS);
    printf("ok   home bar: hidden in an app, shown by a touch, hidden %u ms after the finger lifts\n",
           (unsigned)HOME_BAR_SHOW_MS);
}

// A swipe up from the bottom edge in an app: Brookesia grows the bar under the finger every move, and the rule never
// hides it while the finger is down, however long the drag, nor while it springs back after the release.
static void test_drag_in_app()
{
    const int app = 7;
    HomeBarRule b;
    CHECK(b.update(100, app, false, true, false) == BarAct::HIDE, "the app opens with the bar hidden");
    CHECK(b.update(1000, app, true, false, false) == BarAct::SHOW, "the finger lands near the bottom: the bar shows");
    bool kept = true;
    for (uint32_t t = 1015; t < 1000 + 4 * HOME_BAR_SHOW_MS; t += 15) {
        kept = kept && (b.update(t, app, true, true, false) == BarAct::NONE);
    }
    CHECK(kept, "a drag longer than %u ms keeps the bar up the whole time", (unsigned)HOME_BAR_SHOW_MS);
    uint32_t up = 1000 + 4 * HOME_BAR_SHOW_MS;
    CHECK(b.update(up, app, false, true, true) == BarAct::NONE, "the release: the bar springs back, not hidden");
    CHECK(b.update(up + HOME_BAR_SHOW_MS, app, false, true, true) == BarAct::NONE, "still springing: still not hidden");
    CHECK(b.update(up + HOME_BAR_SHOW_MS, HOME_BAR_LAUNCHER, false, true, true) == BarAct::HIDE,
          "the swipe went home: the launcher hides it at once");
    printf("ok   home bar: a drag in an app keeps the bar up under the finger, home hides it\n");
}

// The launcher never shows the bar, and each app opens with the bar hidden.
static void test_apps_and_launcher()
{
    const int L = HOME_BAR_LAUNCHER;
    HomeBarRule b;
    CHECK(b.update(100, L, false, true, false) == BarAct::HIDE, "the bar Brookesia shows on the launcher hides at once");
    CHECK(b.update(115, L, false, false, false) == BarAct::NONE, "a hidden bar is left hidden on the launcher");
    CHECK(b.update(130, L, true, false, false) == BarAct::NONE, "a touch on the launcher does not show it");
    CHECK(b.update(145, L, true, true, false) == BarAct::HIDE, "a bar shown under a finger on the launcher hides");
    CHECK(b.update(160, L, false, true, true) == BarAct::HIDE,
          "the spring back of the swipe that came home hides at once on the launcher (home_bar.cpp stops the spring)");
    CHECK(b.update(200, 2, false, true, false) == BarAct::HIDE, "an app opens: the bar hides at once");
    CHECK(b.update(300, 2, true, false, false) == BarAct::SHOW, "a touch in the app shows it");
    CHECK(b.update(350, 2, false, true, true) == BarAct::NONE, "in an app the bar is never hidden while it springs back");
    CHECK(b.update(400, L, false, true, true) == BarAct::HIDE, "home: the launcher hides the bar, springing or not");
    CHECK(b.update(500, 3, false, true, false) == BarAct::HIDE,
          "the next app opens with the bar hidden, the last app's touch does not carry over");
    CHECK(b.update(600, 3, true, false, false) == BarAct::SHOW && b.update(700, 5, false, true, false) == BarAct::HIDE,
          "a switch to another app hides the bar at once");
    bool never = true;
    HomeBarRule l;
    for (uint32_t t = 0; t < 10000; t += 15) {
        bool down = ((t / 500) % 2) == 0;
        BarAct act = l.update(t, L, down, true, (t % 30) == 0);
        never = never && (act == BarAct::HIDE);
        never = never && (l.update(t + 1, L, down, false, false) == BarAct::NONE);
    }
    CHECK(never, "on the launcher the rule never shows the bar and always hides it, finger down or not");
    CHECK(HOME_BAR_LAUNCHER < 0, "the launcher is told apart from every app id");
    printf("ok   home bar: never on the launcher or in a folder, every app opens with it hidden\n");
}

// main.cpp starts the rule for every app, home_bar.cpp checks it before each frame (so the bar Brookesia shows at
// a screen change never reaches the panel), and no app hides or shows the bar on its own.
static void test_wiring()
{
    std::string main_cpp = read_file("../../main/main.cpp");
    std::string glue = read_file("../../main/home_bar.cpp");
    std::string cmake = read_file("../../main/CMakeLists.txt");
    CHECK(main_cpp.find("home_bar_start(phone)") != std::string::npos, "main.cpp does not start the home bar rule");
    CHECK(cmake.find("\"home_bar.cpp\"") != std::string::npos, "main/CMakeLists.txt does not build home_bar.cpp");
    CHECK(glue.find("LV_EVENT_REFR_START") != std::string::npos, "home_bar.cpp does not check the bar before each frame");
    CHECK(glue.find("TICK_MS = 15") != std::string::npos, "home_bar.cpp does not check every 15 ms as Poker did");
    CHECK(glue.find("int app = (active != nullptr) ? active->getId() : HOME_BAR_LAUNCHER;") != std::string::npos,
          "home_bar.cpp tells the launcher (no app on screen) from the apps");
    CHECK(glue.find("ecents") == std::string::npos, "home_bar.cpp reads the recents screen: there is none");
    CHECK(glue.find("lv_timer_create(tick_cb, TICK_MS") != std::string::npos,
          "home_bar.cpp does not run the rule on a timer (the 3 s after a touch need it)");
    size_t hide = glue.find("act == BarAct::HIDE");
    CHECK((hide != std::string::npos) &&
          (glue.find("controlIndicatorBarScaleBackAnim(Gesture::IndicatorBarType::BOTTOM, false)", hide) <
           glue.find("setIndicatorBarVisible(Gesture::IndicatorBarType::BOTTOM, false)", hide)),
          "home_bar.cpp stops the spring back before it hides the bar");
    CHECK(glue.find("setIndicatorBarVisible(Gesture::IndicatorBarType::BOTTOM, false)") != std::string::npos &&
          glue.find("setIndicatorBarVisible(Gesture::IndicatorBarType::BOTTOM, true)") != std::string::npos,
          "home_bar.cpp does not hide and show the bar");
    const char *apps[] = {
        "../../components/brookesia_app_aerials/esp_brookesia_app_aerials.cpp",
        "../../components/brookesia_app_cameras/esp_brookesia_app_cameras.cpp",
        "../../components/brookesia_app_drop_four/esp_brookesia_app_drop_four.cpp",
        "../../components/brookesia_app_flashlight/esp_brookesia_app_flashlight.cpp",
        "../../components/brookesia_app_orbit/esp_brookesia_app_orbit.cpp",
        "../../components/brookesia_app_photos/esp_brookesia_app_photos.cpp",
        "../../components/brookesia_app_poker/esp_brookesia_app_poker.cpp",
        "../../components/brookesia_app_settings/esp_brookesia_app_settings.cpp",
        "../../components/brookesia_app_timer/esp_brookesia_app_timer.cpp",
        "../../components/brookesia_app_video/esp_brookesia_app_video.cpp",
    };
    for (const char *path : apps) {
        std::string app = read_file(path);
        CHECK(!app.empty(), "could not read %s", path);
        CHECK(app.find("setIndicatorBarVisible") == std::string::npos,
              "%s sets the home bar itself: the shared rule in main/home_bar.cpp does it for every app", path);
    }
    printf("ok   home bar: main.cpp runs the rule for every app, before each frame too, and no app has its own\n");
}

int main()
{
    test_poker_timing();
    test_drag_in_app();
    test_apps_and_launcher();
    test_wiring();
    if (s_failures != 0) {
        printf("%d home bar check(s) failed\n", s_failures);
        return 1;
    }
    printf("all home bar checks passed\n");
    return 0;
}
