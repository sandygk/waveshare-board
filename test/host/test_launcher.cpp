// The launcher's folders and key navigation (main/launcher_nav.hpp) and their layout (main/launcher_layout.hpp):
// which app lands in which folder, First and Last moving the highlight (wrapping on the launcher, leaving a folder
// at its ends), Middle opening on a short press only, touch, pages, the boxes against the glass's rounded corners,
// and the wiring in main.cpp and screen_idle; no gesture from the bottom edge on the launcher (launcher_gesture.hpp);
// the status bar's shade over the wallpaper, its contrast and its rows (status_bar_look.hpp). Also renders the launcher
// and each open folder with the real icons and Brookesia's fonts as test/host/build/launcher_*.png (the board's own
// layout and shade code; LVGL itself is not on the Mac).
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include <zlib.h>
#include "lvgl.h"
#include "home_bar_rule.hpp"
#include "launcher_gesture.hpp"
#include "launcher_layout.hpp"
#include "launcher_nav.hpp"
#include "screen_idle_logic.hpp"
#include "status_bar_look.hpp"

using namespace launcher;
namespace L = launcher_layout;

static int s_failures = 0;

#define CHECK(cond, ...) do { if (!(cond)) { s_failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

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

// LAUNCHER_APPS as main.cpp lists them.
static std::vector<std::string> launcher_apps()
{
    std::string main_cpp = read_file("../../main/main.cpp");
    std::vector<std::string> apps;
    size_t at = main_cpp.find("LAUNCHER_APPS = {");
    size_t end = main_cpp.find("};", at);
    for (size_t q = main_cpp.find('"', at); (q != std::string::npos) && (q < end); q = main_cpp.find('"', q + 1)) {
        size_t close = main_cpp.find('"', q + 1);
        apps.push_back(main_cpp.substr(q + 1, close - q - 1));
        q = close;
    }
    return apps;
}

static std::vector<std::string> names_in(const Folder &f, const std::vector<std::string> &apps)
{
    std::vector<std::string> out;
    for (int i : f.apps) {
        out.push_back(apps[i]);
    }
    return out;
}

/* ---------- which app goes where ---------- */

static void test_folders_for_the_launcher_apps()
{
    std::vector<std::string> apps = launcher_apps();
    CHECK(apps.size() == 9, "main.cpp lists %d launcher apps", (int)apps.size());
    std::vector<Folder> f = make_folders(apps);
    CHECK(f.size() == 3, "three folders, got %d", (int)f.size());
    if (f.size() != 3) {
        return;
    }
    CHECK(f[0].group == Group::CLOCKS && f[1].group == Group::GAMES && f[2].group == Group::TOOLS,
          "in the order Clocks, Games, Tools");
    CHECK((names_in(f[0], apps) == std::vector<std::string>{"Photos", "Aerials", "Timer"}),
          "Clocks: Album Clock (Photos), Aerials Clock (Aerials) and the Timer");
    CHECK((names_in(f[1], apps) == std::vector<std::string>{"Poker", "Orbit Duet", "4 in a Row"}),
          "Games: Poker, Orbit Duet and 4 in a Row");
    CHECK((names_in(f[2], apps) == std::vector<std::string>{"Cameras", "Flashlight", "Settings"}),
          "Tools: Cameras, Flashlight and Settings");
    int total = 0;
    for (const Folder &one : f) {
        total += (int)one.apps.size();
    }
    CHECK(total == (int)apps.size(), "every launcher app is in exactly one folder");
    CHECK(group_of("Video") == Group::TOOLS && group_of("Something new") == Group::TOOLS,
          "Video, if it comes back, and any other app go to Tools");
    CHECK(strcmp(group_name(Group::CLOCKS), "Clocks") == 0 && strcmp(group_name(Group::GAMES), "Games") == 0 &&
          strcmp(group_name(Group::TOOLS), "Tools") == 0, "the folder names");
    std::vector<Folder> no_games = make_folders({"Settings", "Timer"});
    CHECK(no_games.size() == 2 && no_games[0].group == Group::CLOCKS && no_games[1].group == Group::TOOLS,
          "an empty folder is left out");
    printf("ok   launcher folders: Clocks (Album Clock, Aerials Clock, Aerials Timer), Games (Poker, Orbit Duet, 4 in a Row), "
           "Tools (Cameras, Flashlight, Settings)\n");
}

// The Timer's launcher label is "Aerials Timer" (Sandy, 2026-12-23); its registry name stays "Timer". Brookesia's
// getName() is the label, so the places that compare it must use the label too.
static void test_timer_label_is_aerials_timer()
{
    std::string timer = read_file("../../components/brookesia_app_timer/esp_brookesia_app_timer.cpp");
    CHECK(has(timer, "#define APP_LABEL \"Aerials Timer\""), "the Timer's label is Aerials Timer");
    CHECK(has(timer, "App(APP_LABEL, &esp_brookesia_app_icon_launcher_timer_112_112"),
          "the Timer app is created with its label, not its registry name");
    CHECK(has(timer, "#define APP_NAME \"Timer\""), "the registry name stays Timer");
    CHECK(!has(timer, "App(APP_NAME,"), "the label never goes back to the registry name Timer");
    std::string rotate = read_file("../../components/orientation/orientation_filter.hpp");
    std::string idle = read_file("../../components/screen_idle/screen_idle_logic.hpp");
    std::string sleep = read_file("../../main/board_sleep.cpp");
    std::string main_cpp = read_file("../../main/main.cpp");
    CHECK(has(rotate, "strcmp(app_name, \"Aerials Timer\")") && has(idle, "strcmp(active_app, \"Aerials Timer\")") &&
              has(sleep, "strcmp(active->getName(), \"Aerials Timer\")") &&
              has(main_cpp, "strcmp(name, \"Aerials Timer\")"),
          "orientation, screen_idle, the power off save and main.cpp match the open Timer by its label");
    printf("ok   Timer label: Aerials Timer (registry name Timer)\n");
}

/* ---------- moving the highlight ---------- */

static Nav launcher_nav()
{
    Nav n;
    n.set(make_folders(launcher_apps()));
    return n;
}

/* ---------- the highlight shows only after a key press ---------- */

static void test_highlight_hidden_until_a_key()
{
    Nav n = launcher_nav();
    CHECK(!n.lit(), "the highlight is hidden at start");
    Result r = n.key_next(1000, 3);
    CHECK(r.act == Act::MOVE && n.lit() && n.home_selection() == 0, "Last while hidden shows it without moving");
    r = n.key_next(1500, 3);
    CHECK(n.home_selection() == 1 && n.lit(), "Last while it shows moves it");
    n.hide();
    r = n.key_prev(2000, 3);
    CHECK(r.act == Act::MOVE && n.lit() && n.home_selection() == 0, "First while hidden shows it on the first tile, no move");
    n.hide();
    r = n.key_select(3000, 3);
    CHECK(r.act == Act::MOVE && n.lit() && !n.in_folder(), "Middle while hidden only shows it, no folder opens");
    r = n.key_select(3100, 3);
    CHECK(r.act == Act::OPEN_FOLDER && n.in_folder() && n.lit(), "Middle while it shows opens the folder");
    n.set(make_folders(launcher_apps()));
    CHECK(!n.lit(), "set hides it again");
}

static void test_highlight_times_out()
{
    Nav n = launcher_nav();
    n.key_next(10000, 3);
    CHECK(!n.tick(13999) && n.lit(), "still showing just under 4 s");
    CHECK(n.tick(14000) && !n.lit(), "hidden at 4 s");
    CHECK(!n.tick(20000), "nothing more to redraw once hidden");
    n.key_next(20000, 3);
    n.key_next(22000, 3);
    CHECK(!n.tick(25999) && n.lit(), "a key press restarts the 4 s");
    CHECK(n.tick(26000) && !n.lit(), "and it hides 4 s after the last press");
    n.key_next(30000, 3);
    n.hide();
    CHECK(!n.lit() && !n.tick(40000), "hide() (an app opened) hides it at once");
    n.key_next(50000, 3);
    n.tap_folder(1);
    CHECK(n.lit() && n.tick(54000) == true, "a tap does not restart the timer");
    Nav t = launcher_nav();
    t.tap_folder(2);
    CHECK(!t.lit(), "a tap does not show the highlight");
    CHECK(t.tap_app(1).act == Act::LAUNCH && !t.lit(), "a tapped app opens with the highlight hidden");
}

static void test_highlight_in_a_folder()
{
    Nav n = launcher_nav();
    n.key_select(1000, 6);
    n.key_select(1100, 6);
    CHECK(n.in_folder() && n.lit() && n.folder_selection() == 0, "folder open by keys, highlight shows");
    n.tick(5100);
    CHECK(!n.lit() && n.in_folder(), "it hides inside the folder after 4 s");
    Result r = n.key_next(6000, 6);
    CHECK(r.act == Act::MOVE && n.lit() && n.folder_selection() == 0, "Last in a hidden folder shows it on the first app, no move");
    r = n.key_select(6500, 6);
    CHECK(r.act == Act::LAUNCH, "Middle while it shows opens the app");
    n.hide();
    r = n.key_select(7000, 6);
    CHECK(r.act == Act::MOVE && n.in_folder() && n.lit(), "Middle while hidden in a folder only shows it");
    r = n.key_next(8000, 6);
    CHECK(n.in_folder() && n.folder_selection() == 1 && n.lit(), "Last moves inside the folder");
    r = n.key_prev(8500, 6);
    r = n.key_prev(9000, 6);
    CHECK(r.act == Act::CLOSE_FOLDER && !n.in_folder() && n.lit(), "leaving the folder keeps the highlight on its tile");
    CHECK(!n.tick(12999) && n.lit(), "the 4 s restarted at the exit");
    CHECK(n.tick(13000) && !n.lit(), "and it hides 4 s after");
}

static void test_highlight_reveals_on_the_first_of_the_screen()
{
    Nav n = launcher_nav();
    n.key_next(100, 3);
    n.key_next(200, 3);
    CHECK(n.home_selection() == 1, "moved to Games");
    n.hide();
    CHECK(n.key_prev(300, 3).act == Act::MOVE && n.home_selection() == 0, "First while hidden: Clocks, the first tile");
    n.hide();
    n.key_next(400, 3);
    n.key_next(500, 3);
    n.hide();
    CHECK(n.key_next(600, 3).act == Act::MOVE && n.home_selection() == 0, "Last while hidden: the first tile too");
    n.hide();
    CHECK(n.key_select(700, 3).act == Act::MOVE && n.home_selection() == 0 && !n.in_folder(),
          "Middle while hidden: the first tile, nothing opens");
    // A folder of 8 apps has two pages of 6: a swipe to page 2, then hidden, reveals on its first app.
    Folder f;
    f.group = Group::TOOLS;
    for (int i = 0; i < 8; i++) {
        f.apps.push_back(i);
    }
    Nav m;
    m.set({f});
    m.tap_folder(0);
    CHECK(m.page_turn(1, 6).act == Act::MOVE && m.folder_selection() == 6, "page 2");
    m.key_next(10, 6);
    m.key_next(20, 6);
    CHECK(m.folder_selection() == 7, "moved to the second app of page 2");
    m.hide();
    CHECK(m.key_prev(30, 6).act == Act::MOVE && m.folder_selection() == 6, "reveals on the first app of this page");
}

static void test_launcher_moves_wrap()
{
    Nav n = launcher_nav();
    CHECK(!n.in_folder() && n.home_selection() == 0, "the launcher starts with the highlight on Clocks");
    CHECK(n.next().act == Act::MOVE && n.home_selection() == 1, "Last: Games");
    n.next();
    CHECK(n.home_selection() == 2, "Last: Tools");
    n.next();
    CHECK(n.home_selection() == 0, "Last on the last folder wraps to the first");
    n.prev();
    CHECK(n.home_selection() == 2, "First on the first folder wraps to the last");
    CHECK(n.selected_app() == -1, "no app is highlighted on the launcher");
    printf("ok   launcher: First and Last move between the folders and wrap round\n");
}

static void test_middle_opens_a_folder_and_an_app()
{
    std::vector<std::string> apps = launcher_apps();
    Nav n = launcher_nav();
    n.next();
    Result r = n.select();
    CHECK(r.act == Act::OPEN_FOLDER && n.in_folder() && n.open_folder() == 1, "Middle opens Games");
    CHECK(n.folder_selection() == 0 && apps[n.selected_app()] == "Poker", "the highlight on its first app");
    n.next();
    CHECK(n.folder_selection() == 1 && apps[n.selected_app()] == "Orbit Duet", "Last: Orbit Duet");
    n.next();
    r = n.select();
    CHECK(r.act == Act::LAUNCH && apps[r.app] == "4 in a Row", "Middle on 4 in a Row opens it");
    CHECK(n.in_folder() && n.open_folder() == 1, "the folder stays open under the app, for coming home");
    printf("ok   Middle opens the highlighted folder, then the highlighted app\n");
}

// Sandy's two exits: Last on the last app and First on the first leave the folder, with the highlight back on its
// tile; nothing wraps inside a folder.
static void test_folder_ends_leave_the_folder()
{
    Nav n = launcher_nav();
    n.next();
    n.select();
    n.next();
    n.next();
    CHECK(n.folder_selection() == 2, "on Games' last app");
    Result r = n.next();
    CHECK(r.act == Act::CLOSE_FOLDER && !n.in_folder(), "Last on the last app leaves the folder");
    CHECK(n.home_selection() == 1, "with the highlight on Games");
    n.select();
    CHECK(n.folder_selection() == 0, "open again on the first app");
    r = n.prev();
    CHECK(r.act == Act::CLOSE_FOLDER && !n.in_folder() && n.home_selection() == 1,
          "First on the first app leaves it too, the highlight on Games");
    n.prev();
    n.select();
    CHECK(n.open_folder() == 0, "Clocks opens");
    n.next();
    n.prev();
    CHECK(n.in_folder() && n.folder_selection() == 0, "First from the second app goes to the first, inside");
    n.prev();
    CHECK(!n.in_folder() && n.home_selection() == 0, "and out on the next First, onto Clocks");
    Nav one;
    one.set(make_folders({"Settings"}));
    one.select();
    CHECK(one.next().act == Act::CLOSE_FOLDER, "a one app folder: Last leaves at once");
    one.select();
    CHECK(one.prev().act == Act::CLOSE_FOLDER, "and First too");
    printf("ok   in a folder: Last on the last app and First on the first leave it, the highlight on its tile\n");
}

static void test_touch_and_back()
{
    std::vector<std::string> apps = launcher_apps();
    Nav n = launcher_nav();
    Result r = n.tap_folder(2);
    CHECK(r.act == Act::OPEN_FOLDER && n.open_folder() == 2 && n.home_selection() == 2, "a tap opens Tools");
    CHECK(n.tap_folder(0).act == Act::NONE, "folder tiles are not under the finger while a folder is open");
    r = n.tap_app(2);
    CHECK(r.act == Act::LAUNCH && apps[r.app] == "Settings" && n.folder_selection() == 2,
          "a tap opens Settings and moves the highlight there");
    CHECK(n.tap_app(5).act == Act::NONE && n.tap_app(-1).act == Act::NONE, "no app at that place");
    r = n.back();
    CHECK(r.act == Act::CLOSE_FOLDER && !n.in_folder() && n.home_selection() == 2,
          "back (a tap outside the panel) closes it, the highlight on Tools");
    CHECK(n.back().act == Act::NONE, "back on the launcher does nothing");
    CHECK(n.tap_app(0).act == Act::NONE, "no app tiles on the launcher");
    Nav empty;
    empty.set({});
    CHECK(empty.next().act == Act::NONE && empty.prev().act == Act::NONE && empty.select().act == Act::NONE,
          "no folders: the keys do nothing");
    printf("ok   touch: a tap opens a folder or an app and moves the highlight; back closes a folder\n");
}

// A folder of more than one page (none has yet: each holds three): the highlight moves across the page boundary,
// the page follows it, and a swipe turns the page.
static void test_pages()
{
    std::vector<std::string> many = {"Cameras", "Flashlight", "Settings", "Video", "A", "B", "C", "D"};
    Nav n;
    n.set(make_folders(many));
    n.select();
    const int per = L::FOLDER_PER_PAGE;
    for (int i = 0; i < per - 1; i++) {
        n.next();
    }
    CHECK(n.folder_selection() == per - 1 && n.page(per) == 0, "the last app of the first page");
    n.next();
    CHECK(n.folder_selection() == per && n.page(per) == 1, "Last goes on to the second page");
    n.prev();
    CHECK(n.page(per) == 0, "First comes back to the first page");
    CHECK(n.page_turn(1, per).act == Act::MOVE && n.folder_selection() == per, "a swipe left: page 2, first app");
    CHECK(n.page_turn(1, per).act == Act::NONE, "no page after the last");
    CHECK(n.page_turn(-1, per).act == Act::MOVE && n.folder_selection() == 0, "a swipe right: page 1");
    CHECK(n.page_turn(-1, per).act == Act::NONE, "no page before the first");
    n.next();
    n.next();
    n.next();
    n.next();
    n.next();
    n.next();
    n.next();
    CHECK(n.folder_selection() == 7, "the last app on page 2");
    CHECK(n.next().act == Act::CLOSE_FOLDER, "Last there leaves the folder");
    Nav home = launcher_nav();
    CHECK(home.page(L::HOME_PER_PAGE) == 0 && home.folder_count() <= L::HOME_PER_PAGE,
          "the three folders fit one launcher page");
    printf("ok   pages: the highlight crosses pages, a swipe turns them, the ends stop\n");
}

/* ---------- gestures ---------- */

// No drag from the bottom on the launcher or in an open folder (Sandy, 2026-12-06): Brookesia never sees such a
// gesture, so no home bar grows and no long swipe opens the recents screen; the folder stays open and closes by the
// keys or a tap outside. Apps keep the swipe up that leaves them (test_app_swipe_goes_home), and a folder's pages
// still turn with a swipe.
static void test_no_bottom_gesture()
{
    using P = GesturePhase;
    const bool LAUNCHER = true;
    const bool APP = false;
    const bool BOTTOM = true;
    const bool MIDDLE = false;

    // On the launcher: a swipe up from the bottom edge, short or long, stops before Brookesia and does nothing.
    GestureGate g;
    GestureCall c = g.on(P::PRESS, LAUNCHER, BOTTOM, false, false, false);
    CHECK(!c.block && c.page == 0 && !g.from_app(), "the press only notes where the gesture began");
    bool all = true;
    for (int i = 0; i < 40; i++) {
        c = g.on(P::PRESSING, LAUNCHER, BOTTOM, false, false, false);
        all = all && c.block && (c.page == 0);
    }
    CHECK(all, "every move of a bottom swipe on the launcher is kept from Brookesia (no bar, no recents screen)");
    c = g.on(P::RELEASE, LAUNCHER, BOTTOM, false, false, false);
    CHECK(c.block && c.page == 0, "and its release");

    // In an open folder: the same swipe leaves the folder open.
    Nav n = launcher_nav();
    CHECK(n.tap_folder(1).act == Act::OPEN_FOLDER, "Games opens");
    g.on(P::PRESS, LAUNCHER, BOTTOM, false, false, true);
    c = g.on(P::PRESSING, LAUNCHER, BOTTOM, false, false, true);
    CHECK(c.block && c.page == 0, "a swipe up from the bottom in a folder is kept from Brookesia");
    c = g.on(P::RELEASE, LAUNCHER, BOTTOM, false, false, true);
    CHECK(c.block && c.page == 0 && n.in_folder(), "and the folder stays open: no swipe closes it");
    // It still closes by a tap outside its panel and by the keys past either end.
    CHECK(n.back().act == Act::CLOSE_FOLDER && !n.in_folder(), "a tap outside the panel closes it");
    n.select();
    CHECK(n.in_folder() && n.prev().act == Act::CLOSE_FOLDER && !n.in_folder(), "First on its first app closes it");
    n.select();
    n.next();
    n.next();
    CHECK(n.next().act == Act::CLOSE_FOLDER && !n.in_folder(), "Last on its last app closes it");

    // A folder's pages: a swipe from the middle turns them and Brookesia still sees it; one from the bottom edge turns
    // them too but stops there.
    GestureGate p;
    p.on(P::PRESS, LAUNCHER, MIDDLE, false, false, true);
    CHECK(!p.on(P::PRESSING, LAUNCHER, MIDDLE, true, false, true).block, "a swipe from the middle is not stopped");
    c = p.on(P::RELEASE, LAUNCHER, MIDDLE, true, false, true);
    CHECK(!c.block && c.page == 1, "a swipe left turns to the next page");
    p.on(P::PRESS, LAUNCHER, MIDDLE, false, false, true);
    CHECK(p.on(P::RELEASE, LAUNCHER, MIDDLE, false, true, true).page == -1, "a swipe right to the previous one");
    p.on(P::PRESS, LAUNCHER, BOTTOM, false, false, true);
    c = p.on(P::RELEASE, LAUNCHER, BOTTOM, true, false, true);
    CHECK(c.block && c.page == 1, "a swipe left along the bottom edge turns the page, and Brookesia does not see it");
    p.on(P::PRESS, LAUNCHER, MIDDLE, false, false, false);
    CHECK(p.on(P::RELEASE, LAUNCHER, MIDDLE, true, false, false).page == 0, "no pages to turn with no folder open");

    // A gesture that began in an app and ends on the launcher (the app closed itself under the finger): what is left
    // of it is kept from Brookesia, but not its release (Brookesia clears its navigation lock there), and it turns no
    // page of the folder the app was opened from.
    GestureGate r;
    r.on(P::PRESS, APP, BOTTOM, false, false, true);
    CHECK(r.on(P::PRESSING, LAUNCHER, BOTTOM, false, false, true).block, "back home, the rest of it is kept");
    c = r.on(P::RELEASE, LAUNCHER, BOTTOM, true, false, true);
    CHECK(!c.block && c.page == 0 && !c.short_swipe, "its release reaches Brookesia and turns no page");
    GestureGate t;
    t.on(P::PRESS, APP, MIDDLE, false, false, true);
    CHECK(t.on(P::RELEASE, LAUNCHER, MIDDLE, true, false, true).page == 0, "nor does any swipe that began in an app");

    // On the launcher a swipe up from the bottom is kept from Brookesia whole and marked nothing.
    GestureGate h;
    h.on(P::PRESS, LAUNCHER, BOTTOM, false, false, false);
    c = h.on(P::PRESSING, LAUNCHER, BOTTOM, false, false, false);
    GestureCall end = h.on(P::RELEASE, LAUNCHER, BOTTOM, false, false, false);
    CHECK(c.block && !c.short_swipe && !end.short_swipe && end.block, "a swipe up on the launcher does nothing at all");

    // Anything not from the bottom on the launcher goes on to Brookesia as before.
    GestureGate m;
    m.on(P::PRESS, LAUNCHER, MIDDLE, false, false, false);
    CHECK(!m.on(P::PRESSING, LAUNCHER, MIDDLE, false, false, false).block &&
          !m.on(P::RELEASE, LAUNCHER, MIDDLE, false, false, false).block, "a gesture from the middle is not stopped");

    // The glue: before Brookesia's handlers, on press, moves and release, and nothing in it closes a folder.
    std::string glue = read_file("../../main/launcher_folders.cpp");
    size_t gb = glue.find("void gesture_cb(lv_event_t *e)");
    size_t ge = glue.find("\n}\n", gb);
    std::string body = (gb != std::string::npos) ? glue.substr(gb, ge - gb) : "";
    CHECK(has(body, "s->gesture_gate.on(") && has(body, "lv_event_stop_processing(e)") &&
          has(body, "Gesture::AREA_BOTTOM_EDGE"), "gesture_cb runs the gate and stops Brookesia's handlers");
    CHECK(!has(body, "nav.back()") && !has(glue, "home swipe"), "no gesture closes a folder");
    CHECK(has(glue, "(lv_event_code_t)(code | LV_EVENT_PREPROCESS)") && has(glue, "gesture->getPressEventCode()") &&
          has(glue, "gesture->getPressingEventCode()") && has(glue, "gesture->getReleaseEventCode()"),
          "it listens before Brookesia (preprocess) on the press, the moves and the release");
    CHECK(has(glue, "apply(s->nav.back(), \"tap outside\");"), "a tap outside the panel closes the folder");
    printf("ok   gestures: no bottom drag on the launcher or in a folder, pages still swipe\n");
}

// What Brookesia does with a swipe from the bottom edge, as its phone manager has it
// (esp_brookesia_phone_manager.cpp): its moves grow the bar under the finger and show its mask, and open the recents
// screen once the swipe up is no longer short; its release goes home from an app only when it is short. Only the
// handlers the gate lets through run, and the gate's short mark counts. The home bar rule (home_bar_rule.hpp) runs
// every 15 ms beside it, as home_bar.cpp does.
struct BrookesiaModel {
    int short_ms = 800;   // Brookesia's own threshold, before main.cpp sets NO_RECENTS_SHORT_SWIPE_MS
    bool recents = false;
    bool home = false;
    bool bar = false;     // the bar grew under the finger (its mask and indicator handler)
    bool mask = false;
    bool bar_hidden_while_down = false;  // the home bar rule hid the bar while the finger was still down

    // One swipe up from the bottom edge in an app, held ms long with a move every 20 ms (the detect period), through
    // the gate when there is one.
    void swipe(uint32_t ms, GestureGate *gate)
    {
        const int app = 3;
        HomeBarRule rule;
        bool visible = true;  // Brookesia showed it when the app opened
        visible = visible && (rule.update(0, app, false, visible, false) != BarAct::HIDE);
        if (gate != nullptr) {
            gate->on(GesturePhase::PRESS, false, true, false, false, false);
        }
        for (uint32_t t = 20; t < ms; t += 20) {
            BarAct act = rule.update(1000 + t, app, true, visible, false);
            if (act == BarAct::SHOW) {
                visible = true;
            } else if (act == BarAct::HIDE) {
                visible = false;
                bar_hidden_while_down = true;
            }
            bool up = (t >= 60);  // the direction shows once the finger has moved 50 px
            GestureCall c;
            if (gate != nullptr) {
                c = gate->on(GesturePhase::PRESSING, false, true, false, false, false);
            }
            if (c.block) {
                continue;
            }
            bool is_short = (t < (uint32_t)short_ms) || c.short_swipe;
            if (up && !is_short) {
                recents = true;
            }
            if (t >= 60) {  // gesture_mask_indicator_trigger_time_ms
                bar = bar || visible;
                mask = true;
            }
        }
        GestureCall c;
        if (gate != nullptr) {
            c = gate->on(GesturePhase::RELEASE, false, true, false, false, false);
        }
        bool is_short = (ms < (uint32_t)short_ms) || c.short_swipe;
        if (!c.block && is_short && !recents) {
            home = true;
        }
        if (!c.block) {
            mask = false;  // Brookesia's release handler hides its mask
        }
    }
};

// Inside an app the swipe up from the bottom edge always goes home (the app then closes on its own, close_on_home),
// short or long, fast or slow, and no recents screen ever opens (Sandy, 2026-12-06). The bar grows under the finger
// as Brookesia draws it (Sandy, 2026-12-07: the bar stays in apps).
static void test_app_swipe_goes_home()
{
    // Before: a long swipe opened the recents screen, and the bar grew under every swipe.
    BrookesiaModel old_long;
    old_long.swipe(2000, nullptr);
    CHECK(old_long.recents && !old_long.home && old_long.bar, "the old long swipe opened the recents screen (model check)");
    BrookesiaModel old_short;
    old_short.swipe(300, nullptr);
    CHECK(old_short.home && !old_short.recents && old_short.bar, "the old short swipe went home (model check)");

    const uint32_t swipes[] = {100, 300, 799, 800, 801, 2000, 10000, 60000};
    bool all = true;
    for (uint32_t ms : swipes) {
        BrookesiaModel b;
        b.short_ms = NO_RECENTS_SHORT_SWIPE_MS;
        GestureGate g;
        b.swipe(ms, &g);
        CHECK(b.home && !b.recents && b.bar && !b.mask && !b.bar_hidden_while_down,
              "a %u ms swipe up in an app: home %d, recents %d, bar grew %d, mask left up %d, bar hidden under the "
              "finger %d", (unsigned)ms, b.home, b.recents, b.bar, b.mask, b.bar_hidden_while_down);
        all = all && b.home && !b.recents && b.bar;
    }
    CHECK(all, "every swipe up in an app goes home, with the bar under the finger");
    // Each half holds on its own: the gate alone (Brookesia's 800 ms kept), and the threshold alone (no gate).
    BrookesiaModel gate_only;
    GestureGate g;
    gate_only.swipe(5000, &g);
    CHECK(gate_only.home && !gate_only.recents && gate_only.bar, "the gate alone sends a long swipe home");
    BrookesiaModel threshold_only;
    threshold_only.short_ms = NO_RECENTS_SHORT_SWIPE_MS;
    threshold_only.swipe(5000, nullptr);
    CHECK(threshold_only.home && !threshold_only.recents, "the threshold alone sends a long swipe home");
    CHECK(NO_RECENTS_SHORT_SWIPE_MS >= 60 * 60 * 1000, "no finger stays down past the threshold");

    // The gate in an app: every move and the release from the bottom edge reach Brookesia, marked short. A tap or a
    // swipe from the middle of an app is left alone.
    GestureGate a;
    GestureCall c = a.on(GesturePhase::PRESS, false, true, false, false, false);
    CHECK(!c.block && !c.short_swipe && a.from_app(), "a press in an app only notes where it began");
    c = a.on(GesturePhase::PRESSING, false, true, false, false, false);
    CHECK(!c.block && c.short_swipe, "a move reaches Brookesia (the bar grows), marked short (no recents)");
    c = a.on(GesturePhase::RELEASE, false, true, false, false, false);
    CHECK(!c.block && c.short_swipe && c.page == 0, "the release reaches Brookesia marked short: home");
    a.on(GesturePhase::PRESS, false, false, false, false, false);
    c = a.on(GesturePhase::PRESSING, false, false, false, false, false);
    GestureCall rel = a.on(GesturePhase::RELEASE, false, false, false, false, false);
    CHECK(!c.block && !c.short_swipe && !rel.block && !rel.short_swipe, "a swipe from the middle of an app is left alone");

    // The glue: the short mark is applied, nothing shows Brookesia's mask in its place, the launcher is told apart
    // without the recents screen, and main.cpp sets the threshold.
    std::string glue = read_file("../../main/launcher_folders.cpp");
    size_t gb = glue.find("void gesture_cb(lv_event_t *e)");
    size_t ge = glue.find("\n}\n", gb);
    std::string body = (gb != std::string::npos) ? glue.substr(gb, ge - gb) : "";
    CHECK(has(body, "if (call.short_swipe) {") && has(body, "info->flags.short_duration = 1"),
          "gesture_cb marks the app's bottom swipe short");
    CHECK(!has(body, "setMaskObjectVisible"), "gesture_cb shows the mask itself: Brookesia's own handler does it");
    CHECK(has(body, "bool on_launcher = (s->phone->getManager().getActiveApp() == nullptr);") && !has(glue, "Recents"),
          "the launcher is no app on screen; nothing reads the recents screen");
    std::string main_cpp = read_file("../../main/main.cpp");
    CHECK(has(main_cpp, "status_bar_stylesheet.manager.gesture.threshold.duration_short_ms = "
                        "launcher::NO_RECENTS_SHORT_SWIPE_MS;"), "main.cpp sets the threshold");
    CHECK(main_cpp.find("duration_short_ms") < main_cpp.find("phone->addStylesheet(status_bar_stylesheet)"),
          "before the stylesheet is added");
    printf("ok   gestures: a short or a long swipe up in an app goes home with the bar under the finger, no recents\n");
}

// Nothing on the board opens the recents screen: no key, no gesture of ours and no code asks Brookesia for it, and the
// memory label it carried is no longer set.
static void test_no_recents_anywhere()
{
    int files = 0;
    for (const char *root : {"../../main", "../../components"}) {
        for (const auto &entry : std::filesystem::recursive_directory_iterator(root)) {
            std::string ext = entry.path().extension().string();
            if (!entry.is_regular_file() || ((ext != ".cpp") && (ext != ".hpp") && (ext != ".c") && (ext != ".h"))) {
                continue;
            }
            files++;
            std::string text = read_file(entry.path().string().c_str());
            CHECK(!has(text, "NavigateType::RECENTS_SCREEN") && !has(text, "processRecentsScreenShow") &&
                  !has(text, "getRecentsScreen"), "%s reaches the recents screen", entry.path().string().c_str());
        }
    }
    CHECK(files > 50, "only %d source files found", files);
    printf("ok   no recents: none of %d source files opens or reads the recents screen\n", files);
}

/* ---------- keys ---------- */

static KeyActs feed(Keys &k, bool first, bool middle, bool last, uint32_t t)
{
    bool down[3] = {first, middle, last};
    return k.update(down, t);
}

static void test_keys()
{
    Keys k;
    k.reset();
    feed(k, false, false, false, 0);
    KeyActs a = feed(k, true, false, false, 20);
    CHECK(a.prev && !a.next && !a.select, "First acts as it goes down");
    int moves = 0;
    for (uint32_t t = 40; t < 3000; t += 20) {
        moves += feed(k, true, false, false, t).prev ? 1 : 0;
    }
    CHECK(moves == 0, "a held First moves once, no repeat (it would run out of a folder)");
    feed(k, false, false, false, 3000);
    CHECK(feed(k, false, false, true, 3020).next, "Last acts as it goes down");
    feed(k, false, false, false, 3040);
    CHECK(!feed(k, false, true, false, 4000).select, "Middle does nothing as it goes down");
    a = feed(k, false, false, false, 4000 + Keys::LONG_MS - 20);
    CHECK(a.select, "Middle acts on the release of a short press");
    feed(k, false, true, false, 6000);
    bool any = false;
    for (uint32_t t = 6020; t <= 6000 + Keys::LONG_MS; t += 20) {
        any = any || feed(k, false, true, false, t).select;
    }
    any = any || feed(k, false, false, false, 6000 + Keys::LONG_MS + 20).select;
    CHECK(!any, "a long Middle press (%u ms, the power key's) does nothing", (unsigned)Keys::LONG_MS);
    CHECK(Keys::LONG_MS == screen_idle::SleepKey::LONG_MS, "the same long press as the sleep key");

    // Coming home with a key still down (the press that left an app): it does nothing until it has been up.
    Keys back;
    back.reset();
    CHECK(!feed(back, true, true, true, 0).prev && !feed(back, true, true, true, 20).next, "held keys at reset do nothing");
    a = feed(back, false, false, false, 40);
    CHECK(!a.select, "the release of a Middle press made in an app opens nothing");
    CHECK(feed(back, true, false, false, 60).prev, "the next First acts");
    feed(back, false, false, false, 80);
    feed(back, false, true, false, 100);
    CHECK(feed(back, false, false, false, 200).select, "the next short Middle acts");
    printf("ok   keys: First and Last once per press, Middle on a short release only, nothing from a held key\n");
}

// Middle on the launcher opens instead of powering off (it still sleeps in Settings), and the launcher gets the keys
// through screen_idle, with the wake and control panel filters.
static void test_wiring()
{
    CHECK(!screen_idle::middle_sleeps(screen_idle::Screen::LAUNCHER), "Middle on the launcher does not sleep");
    CHECK(screen_idle::middle_sleeps(screen_idle::Screen::SETTINGS), "it still sleeps in Settings");
    CHECK(screen_idle::reads_keys_itself(screen_idle::Screen::LAUNCHER), "screen_idle reads the launcher's keys");
    std::string idle = read_file("../../components/screen_idle/screen_idle.cpp");
    CHECK(has(idle, "s_cfg.launcher_keys(s_cfg.ctx, screen == Screen::LAUNCHER, seen_keys, now)"),
          "and passes the filtered levels to the launcher every poll");
    CHECK(has(idle, "seen_keys[i] = seen;"), "the levels after the wake and panel filters");
    std::string main_cpp = read_file("../../main/main.cpp");
    CHECK(has(main_cpp, "launcher_folders_start(phone, launcher_apps, launcher_ids)"), "main.cpp starts the folders");
    CHECK(has(main_cpp, "idle_cfg.launcher_keys = launcher_folders_keys;"), "and gives them the keys");
    CHECK(!has(main_cpp, "hide_single_page_dot"), "Brookesia's page dots go with its hidden launcher");
    std::string glue = read_file("../../main/launcher_folders.cpp");
    CHECK(has(glue, "s->keys.reset();") && has(glue, "if (!on_launcher) {"), "the keys reset whenever an app is open");
    CHECK(has(glue, "launcher::GestureGate gesture_gate;"), "the gestures go through the gate (no bottom drag here)");
    CHECK(has(glue, "AppEventType::START"), "an app opens through Brookesia");
    CHECK(has(read_file("../../main/CMakeLists.txt"), "\"launcher_folders.cpp\""), "it is built");
    printf("ok   wiring: screen_idle feeds the launcher's keys, Middle no longer sleeps there, main.cpp starts it\n");
}

/* ---------- the wallpaper ---------- */

static std::string read_binary(const char *path)
{
    std::ifstream f(path, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

// Night ridge as the board decodes it: a baseline JPEG (esp_new_jpeg reads no progressive ones), 480 x 480, small
// enough for a lent 128 KB read slot. It is decoded into a lent video frame, so the frame goes back before any app
// opens (an app may borrow the buffers itself) and is taken again on the launcher.
static void test_wallpaper()
{
    std::string jpg = read_binary("../../main/assets/night_ridge.jpg");
    CHECK(jpg.size() > 1000 && jpg.size() <= 128 * 1024, "the JPEG fits a read slot (%u bytes)", (unsigned)jpg.size());
    bool baseline = false;
    bool progressive = false;
    int w = 0;
    int h = 0;
    for (size_t i = 2; i + 9 < jpg.size();) {
        if ((uint8_t)jpg[i] != 0xFF) {
            break;
        }
        uint8_t marker = (uint8_t)jpg[i + 1];
        int len = ((uint8_t)jpg[i + 2] << 8) | (uint8_t)jpg[i + 3];
        if ((marker == 0xC0) || (marker == 0xC2)) {
            baseline = baseline || (marker == 0xC0);
            progressive = progressive || (marker == 0xC2);
            h = ((uint8_t)jpg[i + 5] << 8) | (uint8_t)jpg[i + 6];
            w = ((uint8_t)jpg[i + 7] << 8) | (uint8_t)jpg[i + 8];
        }
        if (marker == 0xDA) {
            break;
        }
        i += 2 + len;
    }
    CHECK(baseline && !progressive, "a baseline JPEG");
    CHECK(w == L::SCREEN && h == L::SCREEN, "480 x 480, got %d x %d", w, h);
    std::string glue = read_file("../../main/launcher_folders.cpp");
    size_t start = glue.find("void start_app(int app)");
    std::string body = (start == std::string::npos) ? "" : glue.substr(start, glue.find("\n}\n", start) - start);
    size_t give = body.find("wallpaper_give_back();");
    CHECK((give != std::string::npos) && (give < body.find("sendAppEvent")),
          "the frame goes back before Brookesia runs the app");
    CHECK(has(glue, "player_decode_jpeg_lvgl(") && has(glue, "player_lend_buffers(&s->lent)"),
          "decoded into a lent frame, no buffer of its own");
    size_t give_fn = glue.find("void wallpaper_give_back(void)");
    std::string gb = (give_fn == std::string::npos) ? "" : glue.substr(give_fn, glue.find("\n}\n", give_fn) - give_fn);
    CHECK(gb.find("LV_OBJ_FLAG_HIDDEN") < gb.find("player_return_buffers()") &&
          gb.find("lv_image_set_src(s->wallpaper, nullptr)") < gb.find("player_return_buffers()"),
          "the wallpaper hides before the frame goes back");
    std::string main_cpp = read_file("../../main/main.cpp");
    size_t timer = main_cpp.find("static void open_saved_timer_cb(");
    std::string tb = (timer == std::string::npos) ? "" : main_cpp.substr(timer, main_cpp.find("\n}\n", timer) - timer);
    CHECK((tb.find("launcher_folders_before_app();") != std::string::npos) &&
          (tb.find("launcher_folders_before_app();") < tb.find("sendAppEvent")),
          "the saved Timer at power on gets the buffers too");
    CHECK(has(read_file("../../main/CMakeLists.txt"), "EMBED_FILES \"assets/night_ridge.jpg\""), "it is in the image");
    CHECK(has(read_file("../../README.md"), "Filip Kvasnak") && has(read_file("../../README.md"), "Unsplash License"),
          "the photo's credit is in the README");
    printf("ok   wallpaper: a %u byte baseline 480 x 480 JPEG decoded into a lent frame, given back before any app\n",
           (unsigned)jpg.size());
}

// Coming home from an app (Sandy, 2026-12-07: a dark grey screen showed for about half a second before the wallpaper).
// A model of the LVGL task after the swipe home: the app that went home still holds the video frames (Poker, Photos,
// Cameras, Orbit Duet and 4 in a Row borrow them) until close_on_home closes it, and the wallpaper needs a frame. Each
// frame first runs the REFR_START handlers in the order they were added, then draws. Before the fix the close came
// from a 100 ms timer and the wallpaper from the 20 ms key poll, so the first frames drew the bare background.
struct ReturnModel {
    bool app_open = true;    // paused, still holding the frames
    bool wallpaper = false;
    bool close_before_frame = false;      // close_on_home's REFR_START handler
    bool wallpaper_before_frame = false;  // the launcher's REFR_START handler, added after close_on_home's
    void close_check() { app_open = false; }
    void wallpaper_take() { wallpaper = wallpaper || !app_open; }
    // Frames every 33 ms from the swipe home, the timers at their periods; true when frame n has the wallpaper.
    std::vector<bool> run(int frames)
    {
        std::vector<bool> seen;
        for (int ms = 1; (int)seen.size() < frames; ms++) {
            if ((ms % 100) == 0) {
                close_check();
            }
            if ((ms % 20) == 0) {
                wallpaper_take();
            }
            if ((ms % 33) == 0) {
                if (close_before_frame) {
                    close_check();
                }
                if (wallpaper_before_frame) {
                    wallpaper_take();
                }
                seen.push_back(wallpaper);
            }
        }
        return seen;
    }
};

static void test_wallpaper_first_frame()
{
    ReturnModel old_way;
    std::vector<bool> f = old_way.run(6);
    CHECK(!f[0] && !f[1] && !f[2], "before: the first frames home have no wallpaper (model check)");
    ReturnModel m;
    m.close_before_frame = true;
    m.wallpaper_before_frame = true;
    f = m.run(6);
    bool all = true;
    for (bool b : f) {
        all = all && b;
    }
    CHECK(all, "the first frame home and every one after it has the wallpaper");
    ReturnModel wrong_order;
    wrong_order.wallpaper_before_frame = true;
    CHECK(!wrong_order.run(1)[0], "the wallpaper alone before the frame is not enough while the app holds the frames");

    // The glue: close_on_home checks before each frame, the launcher takes the wallpaper before each frame when no app
    // is on screen, and main.cpp adds close_on_home's handler first.
    std::string close = read_file("../../main/close_on_home.cpp");
    size_t cr = close.find("void refr_start_cb(lv_event_t *e)");
    std::string cb = (cr == std::string::npos) ? "" : close.substr(cr, close.find("\n}\n", cr) - cr);
    CHECK(has(cb, "check(s_phone);") && has(close, "lv_display_add_event_cb(disp, refr_start_cb, LV_EVENT_REFR_START"),
          "close_on_home closes the app that went home before the next frame");
    std::string glue = read_file("../../main/launcher_folders.cpp");
    size_t lr = glue.find("void refr_start_cb(lv_event_t *e)");
    std::string lb = (lr == std::string::npos) ? "" : glue.substr(lr, glue.find("\n}\n", lr) - lr);
    CHECK(has(lb, "getActiveApp() == nullptr") && has(lb, "wallpaper_take();") &&
          has(glue, "lv_display_add_event_cb(disp, refr_start_cb, LV_EVENT_REFR_START"),
          "the launcher decodes the wallpaper before the frame when no app is on screen");
    std::string main_cpp = read_file("../../main/main.cpp");
    size_t c = main_cpp.find("close_on_home_start(phone)");
    size_t l = main_cpp.find("launcher_folders_start(phone, launcher_apps, launcher_ids)");
    CHECK((c != std::string::npos) && (l != std::string::npos) && (c < l),
          "close_on_home's handler is added before the launcher's, so the close runs first");
    printf("ok   wallpaper: the first frame home has it (the app closes and the wallpaper decodes before the frame)\n");
}

/* ---------- layout ---------- */

// The glass's first visible column in the top left corner for rows 0, 4, 8, ... (test_timer.cpp, from the board's
// drawing), between them straight lines.
static const float VISIBLE_X[] = {95.4f, 53.5f, 42.4f, 34.8f, 28.8f, 23.9f, 19.8f, 16.5f, 13.6f, 11.1f, 9.1f, 7.3f,
                                  5.8f, 4.5f, 3.4f, 2.5f, 1.8f, 1.2f, 0.8f, 0.5f, 0.2f, 0.1f, 0.0f, 0.0f};

static float visible_x(float y)
{
    int n = (int)(sizeof(VISIBLE_X) / sizeof(VISIBLE_X[0]));
    float i = y / 4.0f;
    int i0 = (int)i;
    if (i0 >= n - 1) {
        return 0.0f;
    }
    float t = i - (float)i0;
    return VISIBLE_X[i0] * (1.0f - t) + VISIBLE_X[i0 + 1] * t;
}

static bool on_glass(float x, float y)
{
    float ey = (y < L::SCREEN / 2) ? y : (L::SCREEN - 1 - y);
    float ex = (x < L::SCREEN / 2) ? x : (L::SCREEN - 1 - x);
    return ex >= visible_x(ey);
}

static bool inside_glass(const L::Box &b, int margin)
{
    for (int y = b.y; y < b.y + b.h; y++) {
        if (!on_glass((float)b.x - margin, (float)y) || !on_glass((float)(b.x + b.w - 1 + margin), (float)y)) {
            return false;
        }
    }
    return (b.y >= 32) && (b.y + b.h <= L::SCREEN - 32);
}

static bool overlap(const L::Box &a, const L::Box &b)
{
    return (a.x < b.x + b.w) && (b.x < a.x + a.w) && (a.y < b.y + b.h) && (b.y < a.y + a.h);
}

static void check_grid(const char *what, int count, bool folder)
{
    for (int i = 0; i < count; i++) {
        L::Box icon = folder ? L::folder_icon(i, count) : L::home_icon(i, count);
        L::Box ring = L::ring(icon);
        L::Box label = L::label(icon);
        L::Box big = L::shown(icon, true, false);
        CHECK(inside_glass(ring, 2) && inside_glass(label, 0), "%s %d of %d: inside the glass", what, i, count);
        CHECK(ring.y + ring.h <= label.y, "%s %d: the ring clears the name", what, i);
        CHECK(big.x >= ring.x + L::RING_WIDTH + 2 && big.y >= ring.y + L::RING_WIDTH + 2, "%s %d: the grown icon sits inside "
              "the ring with room", what, i);
        CHECK(big.y > L::STATUS_BAR, "%s %d: under the status bar", what, i);
        for (int j = i + 1; j < count; j++) {
            L::Box other = folder ? L::folder_icon(j, count) : L::home_icon(j, count);
            CHECK(!overlap(ring, L::ring(other)) && !overlap(ring, L::label(other)) && !overlap(label, L::label(other)),
                  "%s %d and %d: no overlap", what, i, j);
        }
        if (folder) {
            L::Box p = L::panel(count);
            CHECK(ring.x >= p.x && ring.x + ring.w <= p.x + p.w && ring.y >= p.y && label.y + label.h <= p.y + p.h,
                  "%s %d: inside the panel", what, i);
        }
    }
}

static void test_layout()
{
    for (int n = 1; n <= L::HOME_PER_PAGE; n++) {
        check_grid("launcher tile", n, false);
    }
    for (int n = 1; n <= L::FOLDER_PER_PAGE; n++) {
        check_grid("folder tile", n, true);
        CHECK(inside_glass(L::panel(n), 0), "the panel for %d apps inside the glass", n);
    }
    L::Box mid = L::home_icon(1, 3);
    CHECK(mid.x + mid.w / 2 == L::SCREEN / 2, "the middle folder centered");
    CHECK(L::home_icon(0, 3).x + L::ICON / 2 == L::SCREEN / 2 - L::CELL_W, "Brookesia's 140 px cells");
    for (int n = 1; n <= L::FOLDER_PER_PAGE; n++) {
        L::Box title = L::title(n);
        CHECK(title.y >= L::STATUS_BAR + 20 && title.y + title.h + 16 <= L::panel(n).y,
              "the folder's name for %d apps between the status bar and the panel", n);
        CHECK(L::panel(n).y + L::panel(n).h <= L::SCREEN - 32, "the panel for %d apps ends 32 px over the bottom", n);
    }
    int block_top = L::title(3).y - L::STATUS_BAR;
    int block_bottom = L::SCREEN - 32 - (L::panel(3).y + L::panel(3).h);
    CHECK(block_top - block_bottom >= -1 && block_top - block_bottom <= 1, "one row: the name and panel centered (%d, %d)",
          block_top, block_bottom);
    for (int size : {L::ICON, L::ICON_SELECTED, L::ICON_PRESSED}) {
        L::Box tile = {0, 0, size, size};
        L::Box last = L::mini_icon(tile, 3);
        CHECK(L::mini_icon(tile, 0).x > 0 && last.x + last.w < size && last.y + last.h < size,
              "the small icons inside a %d px folder tile", size);
    }
    CHECK(L::scale_for(98, 112) == 224 && L::scale_for(112, 112) == 256, "LVGL's image scale, as Brookesia's 98 px");
    printf("ok   layout: every tile, ring, name and panel inside the glass, none overlapping\n");
}

/* ---------- the render ---------- */

extern "C" lv_font_t esp_brookesia_font_maison_neue_book_16;
extern "C" lv_font_t esp_brookesia_font_maison_neue_book_20;
extern "C" lv_font_t esp_brookesia_font_maison_neue_book_24;
extern "C" const lv_image_dsc_t esp_brookesia_app_icon_launcher_photos_112_112;
extern "C" const lv_image_dsc_t esp_brookesia_app_icon_launcher_aerials_112_112;
extern "C" const lv_image_dsc_t esp_brookesia_app_icon_launcher_timer_112_112;
extern "C" const lv_image_dsc_t esp_brookesia_app_icon_launcher_poker_112_112;
extern "C" const lv_image_dsc_t esp_brookesia_app_icon_launcher_orbit_112_112;
extern "C" const lv_image_dsc_t esp_brookesia_app_icon_launcher_drop_four_112_112;
extern "C" const lv_image_dsc_t esp_brookesia_app_icon_launcher_cameras_112_112;
extern "C" const lv_image_dsc_t esp_brookesia_app_icon_launcher_flashlight_112_112;
extern "C" const lv_image_dsc_t esp_brookesia_app_icon_launcher_settings_112_112;
extern "C" const lv_image_dsc_t esp_brookesia_image_large_status_bar_wifi_level3_36_36;
extern "C" const lv_image_dsc_t esp_brookesia_image_large_status_bar_battery_level4_36_36;

struct AppArt {
    const char *registry;
    const char *label;
    const lv_image_dsc_t *icon;
};

static const AppArt ART[] = {
    {"Photos", "Album Clock", &esp_brookesia_app_icon_launcher_photos_112_112},
    {"Aerials", "Aerials Clock", &esp_brookesia_app_icon_launcher_aerials_112_112},
    {"Timer", "Aerials Timer", &esp_brookesia_app_icon_launcher_timer_112_112},
    {"Poker", "Poker", &esp_brookesia_app_icon_launcher_poker_112_112},
    {"Orbit Duet", "Orbit Duet", &esp_brookesia_app_icon_launcher_orbit_112_112},
    {"4 in a Row", "4 in a Row", &esp_brookesia_app_icon_launcher_drop_four_112_112},
    {"Cameras", "Cameras", &esp_brookesia_app_icon_launcher_cameras_112_112},
    {"Flashlight", "Flashlight", &esp_brookesia_app_icon_launcher_flashlight_112_112},
    {"Settings", "Settings", &esp_brookesia_app_icon_launcher_settings_112_112},
};

static const AppArt &art_for(const std::string &registry)
{
    for (const AppArt &a : ART) {
        if (registry == a.registry) {
            return a;
        }
    }
    return ART[0];
}

// The wallpaper's source PNG (8 bit RGB, as the Bench page made it) for the render; the board shows the JPEG made from
// it (a 92 % quality JPEG, within a few levels of it).
static bool load_png_rgb(const char *path, std::vector<uint8_t> &rgb, int *w, int *h)
{
    std::string d = read_binary(path);
    if ((d.size() < 33) || (d.compare(1, 3, "PNG") != 0)) {
        return false;
    }
    auto be = [&](size_t i) {
        return ((uint32_t)(uint8_t)d[i] << 24) | ((uint32_t)(uint8_t)d[i + 1] << 16) | ((uint32_t)(uint8_t)d[i + 2] << 8) |
               (uint32_t)(uint8_t)d[i + 3];
    };
    *w = (int)be(16);
    *h = (int)be(20);
    if (((uint8_t)d[24] != 8) || ((uint8_t)d[25] != 2) || ((uint8_t)d[28] != 0)) {
        return false;
    }
    std::string z;
    for (size_t i = 8; i + 8 <= d.size();) {
        uint32_t len = be(i);
        std::string type = d.substr(i + 4, 4);
        if (type == "IDAT") {
            z += d.substr(i + 8, len);
        }
        i += 12 + len;
    }
    size_t row = (size_t)*w * 3;
    std::vector<uint8_t> raw((row + 1) * *h);
    uLongf out_len = raw.size();
    if (uncompress(raw.data(), &out_len, (const Bytef *)z.data(), z.size()) != Z_OK) {
        return false;
    }
    rgb.assign(row * *h, 0);
    for (int y = 0; y < *h; y++) {
        uint8_t f = raw[y * (row + 1)];
        const uint8_t *in = &raw[y * (row + 1) + 1];
        uint8_t *out = &rgb[y * row];
        const uint8_t *up = (y > 0) ? &rgb[(y - 1) * row] : nullptr;
        for (size_t x = 0; x < row; x++) {
            int a = (x >= 3) ? out[x - 3] : 0;
            int b = up ? up[x] : 0;
            int c = (up && (x >= 3)) ? up[x - 3] : 0;
            int v = in[x];
            if (f == 1) {
                v += a;
            } else if (f == 2) {
                v += b;
            } else if (f == 3) {
                v += (a + b) / 2;
            } else if (f == 4) {
                int pp = a + b - c;
                int pa = std::abs(pp - a);
                int pb = std::abs(pp - b);
                int pc = std::abs(pp - c);
                v += (pa <= pb && pa <= pc) ? a : ((pb <= pc) ? b : c);
            }
            out[x] = (uint8_t)v;
        }
    }
    return true;
}

struct Canvas {
    std::vector<float> px = std::vector<float>((size_t)L::SCREEN * L::SCREEN * 3, 0.0f);

    void blend(int x, int y, uint32_t rgb, float a)
    {
        if ((x < 0) || (y < 0) || (x >= L::SCREEN) || (y >= L::SCREEN) || (a <= 0.0f)) {
            return;
        }
        float *p = &px[((size_t)y * L::SCREEN + x) * 3];
        float c[3] = {(float)((rgb >> 16) & 0xFF), (float)((rgb >> 8) & 0xFF), (float)(rgb & 0xFF)};
        for (int i = 0; i < 3; i++) {
            p[i] = p[i] * (1.0f - a) + c[i] * a;
        }
    }
};

// 4 x 4 samples a pixel inside a rounded rectangle (x, y, w, h, radius r).
static bool in_rrect(float x, float y, const L::Box &b, float r)
{
    float l = (float)b.x;
    float t = (float)b.y;
    float rr = (float)(b.x + b.w);
    float bt = (float)(b.y + b.h);
    if ((x < l) || (x >= rr) || (y < t) || (y >= bt)) {
        return false;
    }
    float cx = (x < l + r) ? l + r : ((x > rr - r) ? rr - r : x);
    float cy = (y < t + r) ? t + r : ((y > bt - r) ? bt - r : y);
    float dx = x - cx;
    float dy = y - cy;
    return dx * dx + dy * dy <= r * r;
}

static float rrect_cover(int x, int y, const L::Box &b, float r)
{
    int n = 0;
    for (int sy = 0; sy < 4; sy++) {
        for (int sx = 0; sx < 4; sx++) {
            n += in_rrect(x + (sx + 0.5f) / 4.0f, y + (sy + 0.5f) / 4.0f, b, r) ? 1 : 0;
        }
    }
    return n / 16.0f;
}

static void fill_rrect(Canvas &c, const L::Box &b, int radius, uint32_t rgb, float opa)
{
    for (int y = b.y; y < b.y + b.h; y++) {
        for (int x = b.x; x < b.x + b.w; x++) {
            c.blend(x, y, rgb, opa * rrect_cover(x, y, b, (float)radius));
        }
    }
}

static void ring_rrect(Canvas &c, const L::Box &b, int radius, int width, uint32_t rgb, float opa)
{
    L::Box in = {b.x + width, b.y + width, b.w - 2 * width, b.h - 2 * width};
    for (int y = b.y; y < b.y + b.h; y++) {
        for (int x = b.x; x < b.x + b.w; x++) {
            float cover = rrect_cover(x, y, b, (float)radius) - rrect_cover(x, y, in, (float)(radius - width));
            c.blend(x, y, rgb, opa * cover);
        }
    }
}

// An ARGB8888 image (LVGL's B, G, R, A bytes) scaled into dst, bilinear, as LVGL draws a scaled lv_image; white
// recolors it white (Brookesia's IMAGE_RECOLOR_WHITE status bar icons).
static void draw_image(Canvas &c, const lv_image_dsc_t *img, const L::Box &dst, bool white = false)
{
    int sw = (int)img->header.w;
    int sh = (int)img->header.h;
    int stride = (img->header.stride != 0) ? (int)img->header.stride : sw * 4;
    auto at = [&](int x, int y, int ch) -> float {
        x = (x < 0) ? 0 : ((x >= sw) ? sw - 1 : x);
        y = (y < 0) ? 0 : ((y >= sh) ? sh - 1 : y);
        return (float)img->data[(size_t)y * stride + x * 4 + ch];
    };
    for (int y = 0; y < dst.h; y++) {
        for (int x = 0; x < dst.w; x++) {
            float fx = (x + 0.5f) * sw / dst.w - 0.5f;
            float fy = (y + 0.5f) * sh / dst.h - 0.5f;
            int x0 = (int)std::floor(fx);
            int y0 = (int)std::floor(fy);
            float tx = fx - x0;
            float ty = fy - y0;
            float v[4] = {};
            for (int ch = 0; ch < 4; ch++) {
                float a = at(x0, y0, ch) * (1 - tx) + at(x0 + 1, y0, ch) * tx;
                float b = at(x0, y0 + 1, ch) * (1 - tx) + at(x0 + 1, y0 + 1, ch) * tx;
                v[ch] = a * (1 - ty) + b * ty;
            }
            uint32_t rgb = white ? 0xFFFFFFu : (((uint32_t)v[2] << 16) | ((uint32_t)v[1] << 8) | (uint32_t)v[0]);
            c.blend(dst.x + x, dst.y + y, rgb, v[3] / 255.0f);
        }
    }
}

static int glyph_adv(const lv_font_t &font, char c, char next)
{
    const lv_font_fmt_txt_dsc_t *fd = (const lv_font_fmt_txt_dsc_t *)font.dsc;
    int gid = ((c >= 32) && (c < 127)) ? c - 32 + 1 : 0;
    int gnext = ((next >= 32) && (next < 127)) ? next - 32 + 1 : 0;
    int kv = 0;
    if ((gnext != 0) && (fd->kern_dsc != nullptr) && (fd->kern_classes == 1)) {
        const lv_font_fmt_txt_kern_classes_t *k = (const lv_font_fmt_txt_kern_classes_t *)fd->kern_dsc;
        int lc = k->left_class_mapping[gid];
        int rc = k->right_class_mapping[gnext];
        if ((lc > 0) && (rc > 0)) {
            kv = ((int)k->class_pair_values[(lc - 1) * k->right_class_cnt + (rc - 1)] * fd->kern_scale) >> 4;
        }
    }
    return ((int)fd->glyph_dsc[gid].adv_w + kv + 8) >> 4;
}

static int text_width(const lv_font_t &font, const char *text)
{
    int w = 0;
    for (const char *p = text; *p; p++) {
        w += glyph_adv(font, p[0], p[1]);
    }
    return w;
}

// Text on a line starting at line_top, as an LVGL label draws it (4 bit glyphs).
static void draw_text(Canvas &c, const lv_font_t &font, const char *text, int x, int line_top, uint32_t rgb)
{
    const lv_font_fmt_txt_dsc_t *fd = (const lv_font_fmt_txt_dsc_t *)font.dsc;
    for (const char *p = text; *p; p++) {
        int gid = ((*p >= 32) && (*p < 127)) ? *p - 32 + 1 : 0;
        const lv_font_fmt_txt_glyph_dsc_t &g = fd->glyph_dsc[gid];
        const uint8_t *bits = fd->glyph_bitmap + g.bitmap_index;
        int gx = x + g.ofs_x;
        int gy = line_top + (font.line_height - font.base_line) - g.box_h - g.ofs_y;
        for (int i = 0; i < g.box_w * g.box_h; i++) {
            int nib = (i & 1) ? (bits[i >> 1] & 0x0F) : (bits[i >> 1] >> 4);
            c.blend(gx + i % g.box_w, gy + i / g.box_w, rgb, nib / 15.0f);
        }
        x += glyph_adv(font, p[0], p[1]);
    }
}

static void draw_text_centered(Canvas &c, const lv_font_t &font, const char *text, const L::Box &line, uint32_t rgb)
{
    draw_text(c, font, text, line.x + (line.w - text_width(font, text)) / 2, line.y, rgb);
}

// Brookesia's status bar as main.cpp sets it up: 40 px tall, 32 px in from each side, Brookesia's 20 px font in white;
// the clock on the left, on the right the Wi-Fi icon (20 px), the percentage and the battery icon (27 px), 4 px apart,
// each centered in the bar's rows.
struct StatusBoxes {
    L::Box clock;
    L::Box wifi;
    L::Box percent;
    L::Box battery;
};

static StatusBoxes status_boxes()
{
    const lv_font_t &f = esp_brookesia_font_maison_neue_book_20;
    int lh = f.line_height;
    int ty = (status_look::BAR_ROWS - lh) / 2;
    StatusBoxes b;
    b.clock = {32, ty, text_width(f, "9:41 PM"), lh};
    b.battery = {L::SCREEN - 32 - 27, (status_look::BAR_ROWS - 27) / 2, 27, 27};
    int pw = text_width(f, "87%");
    b.percent = {b.battery.x - 4 - pw, ty, pw, lh};
    b.wifi = {b.percent.x - 4 - 20, (status_look::BAR_ROWS - 20) / 2, 20, 20};
    return b;
}

// The look before 2026-12-06, for the before render: Brookesia's grey strip and its white home bar.
constexpr uint32_t OLD_BAR_GREY = 0x38393A;

static void draw_status_bar(Canvas &c, bool old_look)
{
    if (old_look) {
        for (int y = 0; y < status_look::BAR_ROWS; y++) {
            for (int x = 0; x < L::SCREEN; x++) {
                c.blend(x, y, OLD_BAR_GREY, 1.0f);
            }
        }
    }
    StatusBoxes b = status_boxes();
    draw_text(c, esp_brookesia_font_maison_neue_book_20, "9:41 PM", b.clock.x, b.clock.y, 0xFFFFFF);
    draw_image(c, &esp_brookesia_image_large_status_bar_wifi_level3_36_36, b.wifi, true);
    draw_text(c, esp_brookesia_font_maison_neue_book_20, "87%", b.percent.x, b.percent.y, 0xFFFFFF);
    draw_image(c, &esp_brookesia_image_large_status_bar_battery_level4_36_36, b.battery, true);
}

// Brookesia's home bar: 240 x 10, white, 10 px above the bottom edge (home_bar_rule.hpp).
static void draw_home_bar(Canvas &c)
{
    L::Box bar = {(L::SCREEN - 240) / 2, L::SCREEN - 10 - 10, 240, 10};
    fill_rrect(c, bar, 5, 0xFFFFFF, 1.0f);
}

static void draw_tile_frame(Canvas &c, const L::Box &icon, bool selected)
{
    if (selected) {
        ring_rrect(c, L::ring(icon), L::RING_RADIUS, L::RING_WIDTH, L::RING_COLOR, L::RING_OPA / 255.0f);
    }
}

static void draw_folder_tile(Canvas &c, const Folder &f, const std::vector<std::string> &apps, const L::Box &icon,
                             bool selected)
{
    draw_tile_frame(c, icon, selected);
    L::Box b = L::shown(icon, selected, false);
    fill_rrect(c, b, L::tile_radius(b), L::TILE_COLOR, L::TILE_OPA / 255.0f);
    for (int k = 0; (k < (int)f.apps.size()) && (k < L::MINI_MAX); k++) {
        L::Box m = L::mini_icon(b, k);
        draw_image(c, art_for(apps[f.apps[k]]).icon, m);
    }
    draw_text_centered(c, esp_brookesia_font_maison_neue_book_16, group_name(f.group), L::label(icon), 0xFFFFFF);
}

static void draw_app_tile(Canvas &c, const AppArt &a, const L::Box &icon, bool selected)
{
    draw_tile_frame(c, icon, selected);
    draw_image(c, a.icon, L::shown(icon, selected, false));
    draw_text_centered(c, esp_brookesia_font_maison_neue_book_16, a.label, L::label(icon), 0xFFFFFF);
}

// The wallpaper as the board holds it: the source PNG in RGB565 (LVGL's order), with the status bar's shade
// darkened in by the board's own shade_565 unless old_look; back to 8 bit RGB for the canvas.
static bool wallpaper_565(std::vector<uint16_t> &px, bool shaded)
{
    static std::vector<uint8_t> wall;
    static int ww = 0;
    static int wh = 0;
    static bool tried = false;
    if (!tried) {
        tried = true;
        CHECK(load_png_rgb("../../main/assets/night_ridge.png", wall, &ww, &wh) && (ww == L::SCREEN) && (wh == L::SCREEN),
              "the wallpaper's source PNG reads as 480 x 480 RGB");
    }
    if (ww != L::SCREEN) {
        return false;
    }
    px.assign((size_t)L::SCREEN * L::SCREEN, 0);
    for (size_t i = 0; i < px.size(); i++) {
        uint32_t r = (wall[i * 3] * 31u + 127u) / 255u;
        uint32_t g = (wall[i * 3 + 1] * 63u + 127u) / 255u;
        uint32_t b = (wall[i * 3 + 2] * 31u + 127u) / 255u;
        px[i] = (uint16_t)((r << 11) | (g << 5) | b);
    }
    if (shaded) {
        status_look::shade_565(px.data(), L::SCREEN, L::SCREEN);
    }
    return true;
}

static void rgb_of_565(uint16_t v, float out[3])
{
    out[0] = (float)((((v >> 11) & 0x1F) * 527 + 23) >> 6);
    out[1] = (float)((((v >> 5) & 0x3F) * 259 + 33) >> 6);
    out[2] = (float)(((v & 0x1F) * 527 + 23) >> 6);
}

static void render(Canvas &c, const Nav &n, const std::vector<std::string> &apps, bool old_look = false)
{
    std::vector<uint16_t> wall;
    if (wallpaper_565(wall, !old_look)) {
        for (size_t i = 0; i < wall.size(); i++) {
            rgb_of_565(wall[i], &c.px[i * 3]);
        }
    }
    draw_status_bar(c, old_look);
    if (!n.in_folder()) {
        for (int i = 0; i < n.folder_count(); i++) {
            draw_folder_tile(c, n.folder_at(i), apps, L::home_icon(i, n.folder_count()), i == n.home_selection());
        }
    } else {
        const Folder &f = n.folder_at(n.open_folder());
        int count = (int)f.apps.size();
        draw_text_centered(c, esp_brookesia_font_maison_neue_book_24, group_name(f.group), L::title(count), 0xFFFFFF);
        fill_rrect(c, L::panel(count), L::PANEL_RADIUS, L::PANEL_COLOR, L::PANEL_OPA / 255.0f);
        for (int i = 0; i < count; i++) {
            draw_app_tile(c, art_for(apps[f.apps[i]]), L::folder_icon(i, count), i == n.folder_selection());
        }
    }
    // The home bar as the rule leaves it on the launcher: Brookesia shows it on every screen change, the rule hides it
    // before the first frame. The before render keeps it, as the launcher had it.
    HomeBarRule rule;
    bool bar_shown = old_look || (rule.update(100, HOME_BAR_LAUNCHER, false, true, false) != BarAct::HIDE);
    if (bar_shown) {
        draw_home_bar(c);
    }
    for (int y = 0; y < L::SCREEN; y++) {
        for (int x = 0; x < L::SCREEN; x++) {
            if (!on_glass(x + 0.5f, y + 0.5f)) {
                c.blend(x, y, 0x000000, 1.0f);
            }
        }
    }
}

// A PNG of w x h RGB pixels (test_timer_redraw.cpp's writer).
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

static bool save(const std::string &path, const Canvas &c)
{
    std::vector<uint8_t> rgb(c.px.size());
    for (size_t i = 0; i < c.px.size(); i++) {
        float v = c.px[i] + 0.5f;
        rgb[i] = (uint8_t)((v < 0) ? 0 : ((v > 255) ? 255 : v));
    }
    return write_png(path, L::SCREEN, L::SCREEN, rgb);
}

/* ---------- the status bar ---------- */

static float lin(float v8)
{
    float v = v8 / 255.0f;
    return (v <= 0.04045f) ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
}

static float luminance_565(uint16_t v)
{
    float c[3];
    rgb_of_565(v, c);
    return 0.2126f * lin(c[0]) + 0.7152f * lin(c[1]) + 0.0722f * lin(c[2]);
}

// White's contrast over the wallpaper under one box: over the box's mean luminance and over its 95th percentile (the
// stars are single bright pixels).
static void contrast_under(const std::vector<uint16_t> &px, const L::Box &b, float *mean_ratio, float *p95_ratio)
{
    std::vector<float> ls;
    double sum = 0;
    for (int y = b.y; y < b.y + b.h; y++) {
        for (int x = b.x; x < b.x + b.w; x++) {
            float l = luminance_565(px[(size_t)y * L::SCREEN + x]);
            ls.push_back(l);
            sum += l;
        }
    }
    std::sort(ls.begin(), ls.end());
    float mean = (float)(sum / ls.size());
    float p95 = ls[(ls.size() * 95) / 100];
    *mean_ratio = 1.05f / (mean + 0.05f);
    *p95_ratio = 1.05f / (p95 + 0.05f);
}

static void test_status_bar()
{
    using namespace status_look;
    // The shade: TOP_ALPHA at the top edge, falling every row, clear from SHADE_ROWS down.
    CHECK(shade_alpha(0) == TOP_ALPHA && TOP_ALPHA < 255 && TOP_ALPHA >= 96, "semi transparent black at the top edge");
    bool falls = true;
    for (int y = 1; y < SHADE_ROWS; y++) {
        falls = falls && (shade_alpha(y) <= shade_alpha(y - 1));
    }
    CHECK(falls && shade_alpha(SHADE_ROWS - 1) <= 1 && shade_alpha(SHADE_ROWS) == 0 && shade_alpha(-1) == 0,
          "it fades to fully clear by row %d, with no edge", SHADE_ROWS);
    CHECK(SHADE_ROWS > BAR_ROWS && SHADE_ROWS <= 2 * BAR_ROWS, "it reaches a little past the bar's %d rows", BAR_ROWS);
    CHECK(BAR_ROWS == L::STATUS_BAR, "the bar's rows are the launcher's status bar");

    // shade_565 changes only the shade's rows, only darker, and the dither keeps a flat color's mean.
    std::vector<uint16_t> pic((size_t)L::SCREEN * L::SCREEN);
    uint32_t seed = 12345;
    for (uint16_t &v : pic) {
        seed = seed * 1103515245u + 12345u;
        v = (uint16_t)(seed >> 16);
    }
    std::vector<uint16_t> shaded = pic;
    shade_565(shaded.data(), L::SCREEN, L::SCREEN);
    bool below_same = true;
    bool darker = true;
    for (int y = 0; y < L::SCREEN; y++) {
        for (int x = 0; x < L::SCREEN; x++) {
            uint16_t a = pic[(size_t)y * L::SCREEN + x];
            uint16_t b = shaded[(size_t)y * L::SCREEN + x];
            if (y >= SHADE_ROWS) {
                below_same = below_same && (a == b);
            } else {
                darker = darker && ((b >> 11) <= (a >> 11)) && (((b >> 5) & 0x3F) <= ((a >> 5) & 0x3F)) &&
                         ((b & 0x1F) <= (a & 0x1F));
            }
        }
    }
    CHECK(below_same, "no pixel under row %d changes", SHADE_ROWS);
    CHECK(darker, "no channel in the shade gets brighter");
    std::vector<uint16_t> flat((size_t)L::SCREEN * SHADE_ROWS, (uint16_t)((20 << 11) | (40 << 5) | 20));
    shade_565(flat.data(), L::SCREEN, SHADE_ROWS);
    float worst = 0;
    for (int y = 0; y < SHADE_ROWS; y += 4) {
        double sr = 0;
        for (int yy = y; yy < y + 4; yy++) {
            for (int x = 0; x < L::SCREEN; x++) {
                sr += (flat[(size_t)yy * L::SCREEN + x] >> 11) & 0x1F;
            }
        }
        double mean = sr / (4.0 * L::SCREEN);
        double want = 0;
        for (int yy = y; yy < y + 4; yy++) {
            want += 20.0 * (255 - shade_alpha(yy)) / 255.0 / 4.0;
        }
        worst = std::max(worst, (float)std::fabs(mean - want));
    }
    CHECK(worst < 0.15f, "the dithered fade keeps the in between shades (off by %.3f of a red step at most)", worst);

    // White text and icons stay readable over the shaded Night ridge: at least 4.5:1 under every one of them.
    std::vector<uint16_t> wall;
    std::vector<uint16_t> plain;
    CHECK(wallpaper_565(wall, true) && wallpaper_565(plain, false), "the wallpaper loads");
    StatusBoxes sb = status_boxes();
    const L::Box *boxes[] = {&sb.clock, &sb.wifi, &sb.percent, &sb.battery};
    const char *names[] = {"clock", "Wi-Fi", "percentage", "battery"};
    for (int i = 0; i < 4 && !wall.empty(); i++) {
        float mean_r = 0;
        float p95_r = 0;
        float plain_mean = 0;
        float plain_p95 = 0;
        contrast_under(wall, *boxes[i], &mean_r, &p95_r);
        contrast_under(plain, *boxes[i], &plain_mean, &plain_p95);
        CHECK(p95_r >= 4.5f && mean_r >= 4.5f, "white %s over the shade: %.1f:1 (mean), %.1f:1 (95th percentile)",
              names[i], mean_r, p95_r);
        printf("     contrast under the %s: %.1f:1 mean, %.1f:1 at the 95th percentile (without the shade %.1f, %.1f)\n",
               names[i], mean_r, p95_r, plain_mean, plain_p95);
    }

    // What redraws when the time or an icon changes: only that label's or icon's box, all inside the bar's rows, and
    // inside the glass's rounded corners.
    for (int i = 0; i < 4; i++) {
        const L::Box &b = *boxes[i];
        CHECK(b.y >= 0 && b.y + b.h <= BAR_ROWS, "the %s (rows %d to %d) inside the bar's %d rows", names[i], b.y,
              b.y + b.h - 1, BAR_ROWS);
    }
    // Every pixel the bar draws (its glyphs and icons, on black) is on the glass, clear of the rounded corners.
    Canvas ink;
    draw_status_bar(ink, false);
    int off_glass = 0;
    int inked = 0;
    for (int y = 0; y < BAR_ROWS; y++) {
        for (int x = 0; x < L::SCREEN; x++) {
            if (ink.px[((size_t)y * L::SCREEN + x) * 3] > 64.0f) {
                inked++;
                off_glass += on_glass(x + 0.5f, y + 0.5f) ? 0 : 1;
            }
        }
    }
    CHECK(inked > 200 && off_glass == 0, "the bar's text and icons clear the rounded corners (%d of %d pixels off)",
          off_glass, inked);
    CHECK(sb.wifi.x > sb.clock.x + sb.clock.w + 100, "the clock and the right side apart");

    // The clock is set only when its minute changes (Brookesia redrew the period label on every call).
    ClockGate gate;
    CHECK(gate.changed(21, 41) && !gate.changed(21, 41) && !gate.changed(21, 41), "the same minute sets nothing");
    CHECK(gate.changed(21, 42) && gate.changed(22, 42) && !gate.changed(22, 42), "a new minute or hour sets it once");

    // The wiring: the bar draws nothing behind its text, the shade is in the wallpaper's pixels (no gradient object,
    // nothing blended at draw time), and it is darkened in before LVGL is given the wallpaper.
    std::string main_cpp = read_file("../../main/main.cpp");
    std::string glue = read_file("../../main/launcher_folders.cpp");
    CHECK(has(main_cpp, "bar.main.background_color = StyleColor::COLOR_WITH_OPACITY(0x000000, LV_OPA_TRANSP);"),
          "no grey strip: the bar's background is fully transparent");
    CHECK(has(main_cpp, "bar.main.text_color = StyleColor::COLOR(0xFFFFFF);"), "its text is white");
    size_t gate_at = main_cpp.find("if (!s_gate.changed(hour, minute))");
    CHECK(gate_at != std::string::npos && gate_at < main_cpp.find("status_bar->setClock(hour, minute);"),
          "the clock is gated before Brookesia's setClock");
    size_t take = glue.find("void wallpaper_take(void)");
    size_t shade_at = glue.find("status_look::shade_565(s->lent.frames[0], L::SCREEN, L::SCREEN);", take);
    CHECK(take != std::string::npos && shade_at != std::string::npos &&
          shade_at < glue.find("lv_image_set_src(s->wallpaper, &d);", take),
          "the shade goes into the decoded wallpaper before LVGL draws it");
    CHECK(!has(glue, "bg_grad") && !has(main_cpp, "bg_grad"), "no LVGL gradient is drawn live");
    printf("ok   status bar: no grey strip, a %d row shade in the wallpaper, white over it at 4.5:1 or more, and "
           "redraws only inside its %d rows\n", SHADE_ROWS, BAR_ROWS);
}

// Sandy's sequence: the highlight on Games, Games open with the highlight on its last app, then (Last) back on the
// launcher with the highlight on Games; and Clocks and Tools open.
static void test_render(const char *dir)
{
    std::vector<std::string> apps = launcher_apps();
    struct Shot {
        const char *name;
        Nav nav;
    };
    std::vector<Shot> shots;
    Nav n = launcher_nav();
    n.next();
    shots.push_back({"launcher_1_home_games.png", n});
    n.select();
    n.next();
    n.next();
    shots.push_back({"launcher_2_games_last_app.png", n});
    n.next();
    CHECK(!n.in_folder() && n.home_selection() == 1, "the sequence ends on the launcher with Games highlighted");
    shots.push_back({"launcher_3_home_after_last.png", n});
    Nav clocks = launcher_nav();
    clocks.select();
    shots.push_back({"launcher_clocks.png", clocks});
    Nav tools = launcher_nav();
    tools.tap_folder(2);
    tools.next();
    shots.push_back({"launcher_tools.png", tools});
    // The look before and after 2026-12-06 (the grey strip and the white home bar, then the shade and no bar).
    shots.push_back({"launcher_look_after.png", launcher_nav()});
    for (Shot &s : shots) {
        Canvas c;
        render(c, s.nav, apps);
        std::string path = std::string(dir) + "/" + s.name;
        CHECK(save(path, c), "wrote %s", path.c_str());
    }
    {
        Canvas before;
        render(before, launcher_nav(), apps, true);
        std::string path = std::string(dir) + "/launcher_look_before.png";
        CHECK(save(path, before), "wrote %s", path.c_str());
        // The bottom rows: the before render has the white bar there, the launcher now has none.
        Canvas after;
        render(after, launcher_nav(), apps);
        int bx = L::SCREEN / 2;
        int by = L::SCREEN - 15;
        float was = before.px[((size_t)by * L::SCREEN + bx) * 3];
        float now = after.px[((size_t)by * L::SCREEN + bx) * 3];
        CHECK(was > 240 && now < 60, "no white bar at the bottom of the launcher (%.0f before, %.0f now)", was, now);
    }
    // The ring reads: on the highlighted tile its top edge is near white, on the others nothing is drawn there.
    Canvas c;
    render(c, shots[0].nav, apps);
    L::Box ring = L::ring(L::home_icon(1, 3));
    L::Box plain = L::ring(L::home_icon(0, 3));
    int mid = ring.x + ring.w / 2;
    float lit = c.px[((size_t)(ring.y + 1) * L::SCREEN + mid) * 3];
    float dark = c.px[((size_t)(plain.y + 1) * L::SCREEN + plain.x + plain.w / 2) * 3];
    CHECK(lit > 180 && lit > dark + 60, "the ring shows on the highlighted folder only (%.0f, %.0f)", lit, dark);
    printf("ok   rendered the launcher, the Games sequence, Clocks and Tools to %s/launcher_*.png\n", dir);
}

int main(int argc, char **argv)
{
    test_folders_for_the_launcher_apps();
    test_timer_label_is_aerials_timer();
    test_launcher_moves_wrap();
    test_middle_opens_a_folder_and_an_app();
    test_folder_ends_leave_the_folder();
    test_touch_and_back();
    test_pages();
    test_no_bottom_gesture();
    test_app_swipe_goes_home();
    test_no_recents_anywhere();
    test_keys();
    test_highlight_hidden_until_a_key();
    test_highlight_times_out();
    test_highlight_in_a_folder();
    test_highlight_reveals_on_the_first_of_the_screen();
    test_wiring();
    test_layout();
    test_wallpaper();
    test_wallpaper_first_frame();
    test_status_bar();
    test_render((argc > 1) ? argv[1] : "build");
    if (s_failures) {
        printf("%d launcher check(s) failed\n", s_failures);
        return 1;
    }
    printf("all launcher checks passed\n");
    return 0;
}
