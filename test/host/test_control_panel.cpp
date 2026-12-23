// The pull down control panel (components/control_panel, Sandy's pick 2026-12-04: the drop sheet with no mute
// button): the touch rule (start zone, 12 px, half way, flicks, every way it closes), the slider values and when
// they are saved, the system volume's codec level (0 % silent), the keys while it is open (screen_idle), the dim,
// the look (the painter), the clock that stands still under it (Poker), and the wiring that puts it on every
// screen and pauses the apps that must not run under it.
#include <algorithm>
#include <chrono>
#include <functional>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include <zlib.h>
#include "flashlight_logic.hpp"
#include "lcd_flush_frame.hpp"
#include "lvgl.h"
#include "panel_gesture.hpp"
#include "panel_levels.hpp"
#include "panel_paint.hpp"
#include "panel_paint_fast.hpp"
#include "panel_plan.hpp"
#include "screen_idle_logic.hpp"
#include "volume_level.hpp"

using namespace control_panel;

static int s_failures = 0;

#define CHECK(cond, ...) do { if (!(cond)) { s_failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static std::string read_file(const char *path)
{
    std::ifstream f(path);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

// The body of the function that starts with head (up to the first line that is a lone "}").
static std::string body_of(const std::string &src, const std::string &head)
{
    // The definition: the occurrence whose next line opens the body (not a declaration or a call).
    size_t at = src.find(head);
    while (at != std::string::npos) {
        size_t eol = src.find('\n', at);
        if ((eol != std::string::npos) && (src.compare(eol + 1, 1, "{") == 0)) {
            break;
        }
        at = src.find(head, at + 1);
    }
    if (at == std::string::npos) {
        return "";
    }
    size_t end = src.find("\n}\n", at);
    return src.substr(at, (end == std::string::npos) ? std::string::npos : end - at);
}

// From head (a definition whose signature may run over several lines) to the end of its body.
static std::string span_of(const std::string &src, const std::string &head)
{
    size_t at = src.find(head);
    if (at == std::string::npos) {
        return "";
    }
    size_t end = src.find("\n}\n", at);
    return src.substr(at, (end == std::string::npos) ? std::string::npos : end - at);
}

static bool has(const std::string &s, const char *what)
{
    return s.find(what) != std::string::npos;
}

// A finger: down at (x, y), then moves, 30 ms a reading as LVGL reads the touch.
struct Finger {
    Gesture &g;
    uint32_t t;
    int x = 0;
    int y = 0;
    TouchOut last;

    TouchOut down(int px, int py)
    {
        x = px;
        y = py;
        last = g.touch(true, x, y, t);
        return last;
    }
    TouchOut to(int px, int py, uint32_t dt = 30)
    {
        t += dt;
        x = px;
        y = py;
        last = g.touch(true, x, y, t);
        return last;
    }
    TouchOut up(uint32_t dt = 30)
    {
        t += dt;
        last = g.touch(false, x, y, t);
        return last;
    }
};

static void settle(Gesture &g, uint32_t &t)
{
    for (int i = 0; i < 40; i++) {
        t += 15;
        g.step(t);
    }
}

// ---------- the touch rule ----------

static void test_start_zone()
{
    Gesture g;
    Finger f{g, 1000};
    CHECK(f.down(240, START_ZONE - 1).taken, "a touch down in the top %d px is the panel's", START_ZONE);
    CHECK(!g.shown(), "nothing shows before the finger moves");
    f.up();
    CHECK(g.phase() == Phase::CLOSED, "a tap in the start zone does nothing");

    Gesture g2;
    Finger f2{g2, 1000};
    CHECK(!f2.down(240, START_ZONE).taken, "a touch down at %d px is the app's", START_ZONE);
    CHECK(!f2.to(240, 5).taken && !f2.to(240, 200).taken, "and stays the app's wherever it goes");
    CHECK(!g2.shown(), "an app touch never pulls the sheet");
    CHECK(!f2.up().taken, "its release is the app's too");

    Gesture g3;
    Finger f3{g3, 1000};
    CHECK(f3.down(3, 2).taken && f3.down(477, 2).taken, "anywhere across the top");
}

static void test_slop_and_follow()
{
    Gesture g;
    Finger f{g, 1000};
    f.down(300, 10);
    CHECK(f.to(300, 10 + SLOP - 1).taken && !g.shown() && g.edge() == 0, "%d px down: the sheet does not move yet",
          SLOP - 1);
    CHECK(f.to(300, 10 + SLOP).taken && g.shown(), "%d px down: the sheet comes", SLOP);
    CHECK(g.edge() == 10 + SLOP, "its edge is under the finger (%d)", g.edge());
    f.to(300, 150);
    CHECK(g.edge() == 150, "it follows the finger (%d)", g.edge());
    f.to(300, 400);
    CHECK(g.edge() == SHEET_H, "no further than its height (%d)", g.edge());
    CHECK(f.to(300, 380).taken, "every reading of it stays the panel's");
}

static void test_half_way()
{
    // Slow (no flick), past half: it opens.
    Gesture g;
    Finger f{g, 1000};
    f.down(240, 5);
    for (int y = 20; y <= SHEET_H / 2 + 10; y += 5) {
        f.to(240, y, 30);
    }
    f.to(240, SHEET_H / 2 + 10, 200);  // held still
    CHECK(f.up().taken, "the release is the panel's");
    CHECK(g.phase() == Phase::SETTLE, "past half it slides on");
    uint32_t t = f.t;
    settle(g, t);
    CHECK(g.phase() == Phase::OPEN && g.edge() == SHEET_H, "and opens fully");

    // Slow, short of half: it slides back.
    Gesture g2;
    Finger f2{g2, 1000};
    f2.down(240, 5);
    for (int y = 20; y <= SHEET_H / 2 - 10; y += 5) {
        f2.to(240, y, 30);
    }
    f2.to(240, SHEET_H / 2 - 10, 200);
    f2.up();
    t = f2.t;
    settle(g2, t);
    CHECK(g2.phase() == Phase::CLOSED && g2.edge() == 0 && !g2.shown(), "short of half it slides back");
}

static void test_flicks()
{
    // A flick down short of half opens it.
    Gesture g;
    Finger f{g, 1000};
    f.down(240, 5);
    f.to(240, 30, 30);
    f.to(240, 60, 30);
    f.to(240, 90, 30);  // 1 px a ms
    f.up(10);
    uint32_t t = f.t;
    settle(g, t);
    CHECK(g.phase() == Phase::OPEN, "a flick down opens it at %d px", 90);

    // A flick up past half sends it back.
    Gesture g2;
    Finger f2{g2, 1000};
    f2.down(240, 5);
    f2.to(240, 200, 30);
    f2.to(240, 200, 200);
    f2.to(240, 180, 30);
    f2.to(240, 150, 30);
    f2.to(240, 120, 30);
    f2.up(10);
    t = f2.t;
    settle(g2, t);
    CHECK(g2.phase() == Phase::CLOSED, "a flick up closes it");
}

static Gesture open_gesture(uint32_t *t)
{
    Gesture g;
    Finger f{g, *t};
    f.down(240, 5);
    f.to(240, 200, 30);
    f.to(240, 200, 300);
    f.up();
    *t = f.t;
    settle(g, *t);
    return g;
}

static void test_close_cases()
{
    uint32_t t = 1000;
    Gesture g = open_gesture(&t);
    CHECK(g.phase() == Phase::OPEN, "open to start with");

    // A tap below the sheet closes it, and the app never sees the tap.
    {
        Gesture h = g;
        Finger f{h, t};
        CHECK(f.down(240, SHEET_H + 40).taken, "a touch below the open sheet is the panel's");
        CHECK(f.up().taken, "so is its release");
        uint32_t tt = f.t;
        settle(h, tt);
        CHECK(h.phase() == Phase::CLOSED, "and it closes the sheet");
    }
    // A swipe up on the sheet (off the sliders) takes it up and closes it.
    {
        Gesture h = g;
        Finger f{h, t};
        f.down(240, 20);
        f.to(240, 5, 30);
        CHECK(h.edge() == SHEET_H - 15, "the sheet follows the finger up (%d)", h.edge());
        f.to(240, -40, 30);
        f.to(240, -90, 30);
        f.up(10);
        uint32_t tt = f.t;
        settle(h, tt);
        CHECK(h.phase() == Phase::CLOSED, "a swipe up closes it");
    }
    // A slow drag up past half and let go: closes.
    {
        Gesture h = g;
        Finger f{h, t};
        f.down(240, 210);
        f.to(240, 160, 30);
        f.to(240, 90, 30);
        f.to(240, 90, 300);
        f.up();
        uint32_t tt = f.t;
        settle(h, tt);
        CHECK(h.phase() == Phase::CLOSED, "dragged up past half, it closes");
    }
    // Middle: it slides up.
    {
        Gesture h = g;
        h.close(true, t);
        CHECK(h.phase() == Phase::SETTLE && h.shown(), "Middle slides it up");
        uint32_t tt = t;
        settle(h, tt);
        CHECK(h.phase() == Phase::CLOSED && h.edge() == 0, "and it is gone");
    }
    // Home, a turn, the screen going dark: gone at once, and a finger still down stays the panel's until it lifts.
    {
        Gesture h = g;
        Finger f{h, t};
        f.down(240, 86);
        h.close(false, f.t);
        CHECK(h.phase() == Phase::CLOSED && h.edge() == 0 && !h.shown(), "closed at once");
        CHECK(f.to(300, 86).taken && f.last.slider == Slider::NONE, "the finger that was down does nothing more");
        CHECK(f.up().taken && !f.last.released, "not even on its release");
        CHECK(!f.down(240, 300).taken, "the next touch is the app's again");
    }
    // A finger on the sheet while it slides takes it where it is.
    {
        Gesture h = g;
        h.close(true, t);
        h.step(t + 60);
        int e = h.edge();
        Finger f{h, t + 60};
        CHECK(f.down(240, 100).taken, "a touch on the sliding sheet is the panel's");
        f.to(240, 130, 30);
        CHECK(h.phase() == Phase::DRAG && h.edge() == e + 30, "it holds the sheet (%d, was %d)", h.edge(), e);
    }
}

static void test_blocked()
{
    Gesture g;
    g.set_blocked(true);
    Finger f{g, 1000};
    CHECK(!f.down(240, 5).taken, "blocked (Poker before its first frame): the start zone is the app's");
    f.to(240, 200);
    CHECK(!g.shown(), "and nothing opens");
    f.up();
    g.set_blocked(false);
    CHECK(f.down(240, 5).taken, "unblocked it works again");
}

static void test_sliders()
{
    uint32_t t = 1000;
    Gesture g = open_gesture(&t);
    int vol_y = VOLUME_Y + TRACK_H / 2;
    int bri_y = BRIGHTNESS_Y + TRACK_H / 2;
    // A tap sets the value where the finger went down.
    {
        Gesture h = g;
        Finger f{h, t};
        TouchOut o = f.down(TRACK_X + TRACK_W / 4, vol_y);
        CHECK(o.taken && o.slider == Slider::NONE, "a press alone sets nothing yet");
        o = f.up();
        CHECK(o.slider == Slider::VOLUME && o.moved && o.released, "a tap on the volume row sets it");
        CHECK(o.fraction > 0.24f && o.fraction < 0.26f, "to where the finger was (%.3f)", o.fraction);
        CHECK(h.phase() == Phase::OPEN, "the sheet stays open");
    }
    // A sideways drag moves it live and lets go once.
    {
        Gesture h = g;
        Finger f{h, t};
        f.down(TRACK_X + 100, bri_y);
        TouchOut o = f.to(TRACK_X + 100 + SLOP, bri_y + 2);
        CHECK(o.slider == Slider::BRIGHTNESS && o.moved && !o.released, "a sideways move drags the brightness");
        o = f.to(TRACK_X + 300, bri_y + 10);
        CHECK(o.moved && o.fraction > 0.74f && o.fraction < 0.76f, "live (%.3f)", o.fraction);
        o = f.to(TRACK_X + TRACK_W + 40, bri_y + 30);
        CHECK(o.slider == Slider::BRIGHTNESS && o.fraction == 1.0f, "past the end is 100 %% of the track, off the row too");
        o = f.up();
        CHECK(o.released && o.slider == Slider::BRIGHTNESS, "the release lets it go (save)");
        CHECK(h.edge() == SHEET_H, "the sheet never moved");
    }
    // An up move from a slider row drags the sheet and sets nothing.
    {
        Gesture h = g;
        Finger f{h, t};
        f.down(TRACK_X + 200, vol_y);
        TouchOut o = f.to(TRACK_X + 203, vol_y - SLOP - 4);
        CHECK(o.slider == Slider::NONE && h.phase() == Phase::DRAG, "an up move on a slider takes the sheet");
        o = f.up();
        CHECK(!o.released && o.slider == Slider::NONE, "and sets no value");
    }
    CHECK(slider_at(TRACK_X - SLIDER_HIT_PAD - 1, vol_y) == Slider::NONE, "left of the track is no slider");
    CHECK(slider_at(240, VOLUME_Y - SLIDER_HIT_PAD) == Slider::VOLUME, "the volume row reaches %d px above its track",
          SLIDER_HIT_PAD);
    CHECK(slider_at(240, 20) == Slider::NONE, "the top of the sheet is no slider");
}

// ---------- values and saving ----------

static void test_levels_and_saving()
{
    Levels l;
    BrightnessRange sys;
    l.begin(64, 80, sys);
    TouchOut t;
    t.slider = Slider::VOLUME;
    t.moved = true;
    t.fraction = 0.3f;
    LevelAct a = l.apply(t);
    CHECK(a.set_volume && !a.save_volume && l.volume() == 30, "dragging sets the volume live, unsaved");
    t.fraction = 0.0f;
    a = l.apply(t);
    CHECK(a.set_volume && l.volume() == 0, "down to 0 %%");
    t.released = true;
    a = l.apply(t);
    CHECK(!a.set_volume && a.save_volume, "the release saves it once");
    a = l.apply(t);
    CHECK(!a.save_volume, "a release with no change saves nothing");

    TouchOut b;
    b.slider = Slider::BRIGHTNESS;
    b.moved = true;
    b.fraction = 0.0f;
    a = l.apply(b);
    CHECK(a.set_brightness && l.brightness() == 20, "the brightness floor is 20 %%");
    CHECK(l.brightness_fill() == 200, "and its bar is 20 %% full, as its label says (%d)", l.brightness_fill());
    b.fraction = 0.1f;
    a = l.apply(b);
    CHECK(!a.set_brightness && l.brightness() == 20, "below the floor the finger changes nothing");
    b.fraction = 1.0f;
    a = l.apply(b);
    CHECK(l.brightness() == 100 && l.brightness_fill() == 1000, "and its top 100 %%");
    b.fraction = 0.8f;
    b.released = true;
    a = l.apply(b);
    CHECK(a.set_brightness && a.save_brightness && l.brightness() == 80, "released at 80 %% of the bar it is 80 %%, "
          "saved (%d)", l.brightness());
    // The bar always matches the label: fill = percent shown, for every value the finger can give.
    b.released = false;
    bool match = true;
    for (int i = 0; i <= 100; i++) {
        b.fraction = (float)i / 100.0f;
        l.apply(b);
        match = match && (l.brightness_fill() == l.brightness() * 10) &&
                (l.brightness() == ((i < 20) ? 20 : i));
    }
    CHECK(match, "the brightness bar's fill is the share its label shows, all the way from 0 to 100 %%");

    // The Flashlight's light: 50 to 100 %, never saved.
    BrightnessRange light{flashlight::MIN_PERCENT, flashlight::MAX_PERCENT, false};
    l.begin(50, 100, light);
    b.fraction = 0.0f;
    b.released = true;
    a = l.apply(b);
    CHECK(a.set_brightness && !a.save_brightness && l.brightness() == 50, "in the Flashlight: 50 %% and not saved");
    CHECK(l.brightness_fill() == 500, "its bar half full, as its 50 %% label says");
    b.fraction = 0.73f;
    l.apply(b);
    CHECK(l.brightness() == 73 && l.brightness_fill() == 730, "73 %% of the bar is 73 %% light");
    flashlight::Light fl;
    fl.open(40);
    CHECK(fl.set(73) == 73 && fl.level() == 73, "the light takes any level from the slider");
    CHECK(fl.set(10) == 50 && fl.set(130) == 100, "clamped to 50 and 100");
    CHECK(fl.leave() == 40, "and the user's level still comes back when it goes off");
}

static void test_volume_formula()
{
    using namespace volume_level;
    CHECK(codec_volume(90, 100) == 90 && codec_volume(70, 100) == 70, "at 100 %% each app has its own level");
    CHECK(codec_volume(90, 64) == 72, "Orbit at 64 %%: 90 - 36 * 0.5 = 72 (%d)", codec_volume(90, 64));
    CHECK(codec_volume(70, 50) == 45, "the Timer at 50 %%: 45 (%d)", codec_volume(70, 50));
    CHECK(codec_volume(90, 1) == 41, "1 %%: 90 - 49.5 rounds to 41 (%d)", codec_volume(90, 1));
    CHECK(codec_volume(90, 0) == 0 && !speaker_on(0), "0 %% is silent: codec 0, speaker off");
    CHECK(speaker_on(1) && speaker_on(100), "above 0 %% the speaker is on");
    CHECK(clamp(-5) == 0 && clamp(140) == 100 && from_saved(255) == 100, "out of range values come back inside");
    CHECK(DEFAULT_PERCENT == 100, "no saved volume: every app as loud as before");
}

// ---------- keys while it is open ----------

static void test_keys()
{
    using namespace screen_idle;
    IdleScreen idle(IDLE_MS);
    idle.start(Screen::OTHER, 0);
    CHECK(idle.key(1, true, 10) && !idle.key(1, false, 50), "closed: a key reaches the app");
    idle.set_panel(true, 100);
    CHECK(!idle.key(1, true, 120), "open: Middle reads as up");
    CHECK(!idle.key(0, true, 120) && !idle.key(2, true, 120), "First and Last too");
    idle.set_panel(false, 200);  // Middle's release closed it (PanelMiddle), the app's own reading lags
    CHECK(!idle.key(1, true, 210), "still held after the close: still up");
    CHECK(!idle.key(1, false, 230), "its release reaches nothing");
    CHECK(!idle.key(0, false, 230) && !idle.key(2, false, 230), "nor First's and Last's");
    CHECK(!idle.key(1, true, 200 + IdleScreen::PANEL_KEY_GRACE_MS - 10),
          "a press that the app sees just after the close is still the panel's");
    idle.key(1, false, 400);
    CHECK(idle.key(1, true, 400 + IdleScreen::PANEL_KEY_GRACE_MS), "later presses reach the app again");

    PanelMiddle m;
    CHECK(!m.update(true, true), "Middle goes down while open: nothing yet");
    CHECK(m.update(false, true), "its release closes the panel");
    CHECK(!m.update(true, false) && !m.update(false, false), "closed: Middle does not close anything");
    CHECK(!m.update(true, false) && !m.update(false, true), "a press that began before the panel showed does not count");

    // On the launcher Middle sleeps; with the panel open the press is hidden, so it never does.
    IdleScreen idle2(IDLE_MS);
    idle2.start(Screen::LAUNCHER, 0);
    SleepKey sleep;
    idle2.set_panel(true, 0);
    bool seen = idle2.key(1, true, 100);
    CHECK(!sleep.update(seen, Screen::LAUNCHER, 100), "Middle down on the launcher with the panel open");
    idle2.set_panel(false, 150);
    seen = idle2.key(1, false, 200);
    CHECK(!sleep.update(seen, Screen::LAUNCHER, 200), "its release does not put the board to sleep");
}

// ---------- the dim and the clock ----------

static void test_dim_and_clock()
{
    // The dim's level follows the sheet (Sandy, 2026-12-06: "Can the overlay darken as we move it down?"): full
    // brightness while closed and while only the sheet's round corners are down, then one step darker every 12 or 13
    // rows, through every level from 31 to half, half once fully open (the level before), and never lighter as the
    // sheet comes down.
    CHECK(keep_for_edge(0) == 32 && keep_for_edge(-3) == 32, "closed: the app at full brightness");
    CHECK(keep_for_edge(DIM_FROM) == 32 && keep_for_edge(DIM_FROM + 7) == 31,
          "light at the start: full while the sheet is no further down than its corners (%d rows), darker past them",
          DIM_FROM);
    CHECK(KEEP_OPEN == 16 && keep_for_edge(SHEET_H) == KEEP_OPEN && keep_for_edge(SHEET_H + 9) == KEEP_OPEN,
          "fully open: half, the level the board had");
    bool down = true;
    bool seen[33] = {};
    int last = 32;
    int longest = 0;
    int run = 0;
    for (int e = 0; e <= SHEET_H; e++) {
        int k = keep_for_edge(e);
        down = down && (k <= last) && (last - k <= 1);
        seen[k] = true;
        run = (e <= DIM_FROM) ? 0 : ((k == last) ? run + 1 : 1);
        longest = (e > DIM_FROM) ? std::max(longest, run) : longest;
        last = k;
    }
    bool every = true;
    for (int k = KEEP_OPEN; k <= 32; k++) {
        every = every && seen[k];
    }
    CHECK(down, "the level only goes darker as the sheet comes down, one step at a time");
    CHECK(every && (DIM_STEPS == 16), "through every level from 32 to 16 (%d steps)", DIM_STEPS);
    CHECK(longest <= 14, "a step at least every 14 rows of the way past the corners (%d)", longest);

    PauseClock c;
    CHECK(c.now(1000, false) == 1000, "runs with the real clock");
    CHECK(c.now(1500, true) == 1500 && c.now(4000, true) == 1500, "stands still while the panel shows");
    CHECK(c.now(4010, false) == 1500, "goes on from where it stood");
    CHECK(c.now(5000, false) == 2490, "and keeps the difference");
}

// ---------- the look ----------

static uint8_t s_mask[3][ICON * ICON];
static uint8_t s_glyph_px[11][10 * 14];

static Art test_art()
{
    raster_icon(IconKind::SPEAKER, SPEAKER_K, s_mask[0]);
    raster_icon(IconKind::SPEAKER_ZERO, SPEAKER_K, s_mask[1]);
    raster_icon(IconKind::SUN, SUN_K, s_mask[2]);
    Art a;
    a.speaker = s_mask[0];
    a.speaker_zero = s_mask[1];
    a.sun = s_mask[2];
    for (int i = 0; i < 11; i++) {
        memset(s_glyph_px[i], 255, sizeof(s_glyph_px[i]));  // solid 10 x 14 boxes
        Glyph g;
        g.w = 10;
        g.h = 14;
        g.adv = 12;
        g.a8 = s_glyph_px[i];
        if (i < 10) {
            a.digits[i] = g;
        } else {
            a.percent = g;
        }
    }
    a.cap_h = 14;
    return a;
}

constexpr uint16_t APP = rgb565(0xC08040);

static std::vector<uint16_t> screen_of(uint16_t native)
{
    return std::vector<uint16_t>((size_t)SCREEN * SCREEN, swap16(native));
}

static uint16_t at(const std::vector<uint16_t> &s, int x, int y)
{
    return swap16(s[(size_t)y * SCREEN + x]);
}

static int icon_ink(const std::vector<uint16_t> &s, int top, uint16_t ink)
{
    int n = 0;
    for (int y = top + TRACK_H / 2 - ICON / 2; y < top + TRACK_H / 2 + ICON / 2; y++) {
        for (int x = TRACK_X + ICON_DX - ICON / 2; x < TRACK_X + ICON_DX + ICON / 2; x++) {
            n += (at(s, x, y) == ink) ? 1 : 0;
        }
    }
    return n;
}

// The fast half (two pixels a word) gives what darken gives, for every pixel, in either half of the word, and the
// other levels and an odd count still go pixel by pixel.
static void test_darken_row()
{
    bool same = true;
    std::vector<uint16_t> row(65536 + 1);
    for (int keep : {16, 20, 31, 32, 0}) {
        for (int v = 0; v < 65536; v++) {
            row[(size_t)v] = (uint16_t)v;
        }
        row[65536] = 0xA5C3;
        darken_row(row.data(), (int)row.size(), keep);
        for (int v = 0; v < 65536; v++) {
            same = same && (row[(size_t)v] == swap16(darken(swap16((uint16_t)v), keep)));
        }
        same = same && (row[65536] == swap16(darken(swap16(0xA5C3), keep)));
        // Shifted by one, so each pixel sits in the other half of its word.
        for (int v = 0; v < 65536; v++) {
            row[(size_t)v + 1] = (uint16_t)v;
        }
        row[0] = 0x1234;
        darken_row(row.data() + 1, 65536, keep);
        for (int v = 0; v < 65536; v++) {
            same = same && (row[(size_t)v + 1] == swap16(darken(swap16((uint16_t)v), keep)));
        }
        same = same && (row[0] == 0x1234);
    }
    CHECK(same, "darken_row: the same pixels as darken for all 65536 values at 16, 20, 31, 32 and 0");

    // From the screen copy into a bounce buffer, at every level the slide goes through: the same pixels, the source
    // left as it was, aligned or not.
    std::vector<uint16_t> src(65536 + 2), dst(65536 + 2);
    for (int v = 0; v < 65536; v++) {
        src[(size_t)v + 1] = (uint16_t)v;
    }
    bool from = true;
    for (int keep = 0; keep <= 33; keep++) {
        for (int shift : {0, 1}) {
            std::fill(dst.begin(), dst.end(), 0x5A5A);
            darken_row_from(dst.data() + shift, src.data() + 1, 65536, keep);
            for (int v = 0; v < 65536; v += (keep % 3 == 0) ? 1 : 7) {
                from = from && (dst[(size_t)v + shift] == swap16(darken(swap16((uint16_t)v), keep)));
            }
            from = from && (dst[(size_t)65536 + shift] == 0x5A5A) && (src[1] == 0) && (src[65536] == 65535);
        }
    }
    CHECK(from, "darken_row_from: the same pixels as darken at every level 0 to 32, into another row, aligned or not");
}

static void test_paint()
{
    Art art = test_art();
    PaintState closed;
    std::vector<uint16_t> s = screen_of(APP);
    paint(s.data(), 0, 0, SCREEN, SCREEN, closed, art);
    CHECK(at(s, 240, 10) == APP && at(s, 240, 400) == APP, "closed: nothing is drawn");

    PaintState st;
    st.edge = SHEET_H;
    st.keep = KEEP_OPEN;
    st.volume = 64;
    st.brightness = 80;
    st.brightness_fill = 800;
    s = screen_of(APP);
    paint(s.data(), 0, 0, SCREEN, SCREEN, st, art);
    CHECK(at(s, 240, 10) == COLOR_SURFACE, "the sheet's color at the top");
    CHECK(at(s, 240, SHEET_H + 50) == darken(APP, 16) && darken(APP, 16) != APP, "the app below at half brightness");
    int vy = VOLUME_Y + TRACK_H / 2;
    int by = BRIGHTNESS_Y + TRACK_H / 2;
    CHECK(at(s, TRACK_X + 200, vy) == COLOR_FILL, "64 %%: white fill at 200 px of 400");
    CHECK(at(s, TRACK_X + 270, vy) == COLOR_BORDER, "the bare track past it");
    CHECK(at(s, TRACK_X + 310, by) == COLOR_FILL && at(s, TRACK_X + 330, by) == COLOR_BORDER,
          "brightness 80 %%: the bar is 80 %% full (320 px of 400), as its label says");
    CHECK(at(s, TRACK_X - 4, vy) == COLOR_SURFACE, "the sheet round the track");
    CHECK(icon_ink(s, VOLUME_Y, COLOR_SURFACE) > 40, "the speaker in dark over the fill");
    CHECK(icon_ink(s, BRIGHTNESS_Y, COLOR_SURFACE) > 40, "the sun too");
    int label_right = TRACK_X + TRACK_W - LABEL_RIGHT;
    CHECK(at(s, label_right - 3, vy) == COLOR_TEXT2, "the percentage in grey, right aligned at %d", label_right);
    CHECK(at(s, label_right - 3 - 12 * 3, vy) == COLOR_BORDER, "three glyphs wide (\"64%%\")");
    CHECK(at(s, GRABBER_X + GRABBER_W / 2, GRABBER_Y + GRABBER_H / 2) == COLOR_GRABBER, "the grabber");
    CHECK(at(s, 240, SHEET_H - 1) == COLOR_BORDER, "a border along the bottom edge");
    CHECK(at(s, 1, SHEET_H - 1) == darken(APP, 16), "round corners: the dimmed app shows in the bottom corner");
    CHECK(at(s, 0, 100) == COLOR_BORDER && at(s, SCREEN - 1, 100) == COLOR_BORDER, "and the border on the sides");

    // 0 %: no fill, the speaker with the cross in white on the track.
    st.volume = 0;
    s = screen_of(APP);
    paint(s.data(), 0, 0, SCREEN, SCREEN, st, art);
    CHECK(at(s, TRACK_X + 50, vy - 20) == COLOR_BORDER || at(s, TRACK_X + 50, vy - 20) == COLOR_TEXT,
          "0 %%: no white fill at the left end");
    CHECK(icon_ink(s, VOLUME_Y, COLOR_TEXT) > 40 && icon_ink(s, VOLUME_Y, COLOR_SURFACE) == 0,
          "the speaker in white over the bare track");
    bool cross = false;
    for (int i = 0; i < ICON * ICON; i++) {
        cross = cross || (s_mask[1][i] != s_mask[0][i]);
    }
    CHECK(cross, "with the cross, not the waves");

    // Half way down: the sheet's bottom part, the app between.
    st.volume = 64;
    st.edge = SHEET_H / 2;
    st.keep = keep_for_edge(st.edge);
    s = screen_of(APP);
    paint(s.data(), 0, 0, SCREEN, SCREEN, st, art);
    CHECK(at(s, TRACK_X + 310, BRIGHTNESS_Y + TRACK_H / 2 - SHEET_H / 2) == COLOR_FILL,
          "the brightness row moves up with the sheet");
    CHECK((st.keep > KEEP_OPEN) && (st.keep < 32) && (at(s, 240, SHEET_H / 2 + 5) == darken(APP, st.keep)) &&
              (at(s, 240, SCREEN - 1) == darken(APP, st.keep)) && (at(s, 0, 300) == darken(APP, st.keep)),
          "half way: the whole app under it at the level half way (%d of 32), from the sheet's edge to the bottom",
          st.keep);

    // A strip of rows and columns gets the same pixels as the whole screen.
    std::vector<uint16_t> part((size_t)100 * 37, swap16(APP));
    paint(part.data(), 180, 60, 100, 37, st, art);
    bool same = true;
    for (int r = 0; r < 37; r++) {
        for (int c = 0; c < 100; c++) {
            same = same && (part[(size_t)r * 100 + c] == s[(size_t)(60 + r) * SCREEN + 180 + c]);
        }
    }
    CHECK(same, "a strip anywhere on the screen matches the whole screen");
    bool share = true;
    for (int p = 0; p <= 100; p++) {
        share = share && (fill_width(p * 10) == TRACK_W * p / 100);
    }
    CHECK(share && fill_width(0) == 0, "every bar's fill is exactly the share its label shows (none at 0 %%)");
    // A short fill stays inside its share: 5 % is 20 px, a sliver in the track's round end.
    st.volume = 5;
    st.edge = SHEET_H;
    st.keep = KEEP_OPEN;
    s = screen_of(APP);
    paint(s.data(), 0, 0, SCREEN, SCREEN, st, art);
    CHECK(at(s, TRACK_X + 4, vy) == COLOR_FILL, "5 %%: white at the very left of the volume bar");
    bool past = false;
    for (int y = VOLUME_Y; y < VOLUME_Y + TRACK_H; y++) {
        for (int x = TRACK_X + 21; x < TRACK_X + 300; x++) {
            bool icon = (x >= TRACK_X + ICON_DX - ICON / 2) && (x < TRACK_X + ICON_DX + ICON / 2);  // white on the track
            past = past || (!icon && (at(s, x, y) == COLOR_FILL));
        }
    }
    CHECK(!past, "and no white past 20 px (5 %% of 400)");
    CHECK(at(s, TRACK_X + ICON_DX, vy) == COLOR_TEXT || at(s, TRACK_X + ICON_DX, vy) == COLOR_BORDER,
          "the speaker past the sliver is white on the bare track");
    char text[6];
    percent_text(100, text);
    CHECK(strcmp(text, "100%") == 0, "100%%");
    percent_text(7, text);
    CHECK(strcmp(text, "7%") == 0, "7%%");
}

// ---------- the status row ----------

// The real art, as control_panel.cpp's make_art makes it on the board: LVGL's Montserrat 20 for the sliders and the
// status bar's Maison Neue Book 20 for the status row (4 bit glyphs to A8 as lv_font_get_bitmap_fmt_txt does, the
// advance and kerning as lv_font_get_glyph_dsc does), and Brookesia's 36 px battery images scaled to 27 px.
extern "C" lv_font_t lv_font_montserrat_20;
extern "C" lv_font_t esp_brookesia_font_maison_neue_book_20;
extern "C" const lv_image_dsc_t esp_brookesia_image_large_status_bar_battery_level1_36_36;
extern "C" const lv_image_dsc_t esp_brookesia_image_large_status_bar_battery_level2_36_36;
extern "C" const lv_image_dsc_t esp_brookesia_image_large_status_bar_battery_level3_36_36;
extern "C" const lv_image_dsc_t esp_brookesia_image_large_status_bar_battery_level4_36_36;
extern "C" const lv_image_dsc_t esp_brookesia_image_large_status_bar_battery_charge_36_36;

// Glyph ids of printable ASCII (both fonts' first cmap: 32 onwards, from id 1).
static int font_gid(char c)
{
    return ((c >= 32) && (c < 127)) ? c - 32 + 1 : 0;
}

static int font_adv(const lv_font_t &font, char c, char next)
{
    const lv_font_fmt_txt_dsc_t *fd = (const lv_font_fmt_txt_dsc_t *)font.dsc;
    int gid = font_gid(c);
    int kv = 0;
    int gnext = font_gid(next);
    if ((gnext != 0) && (fd->kern_dsc != nullptr)) {
        const lv_font_fmt_txt_kern_classes_t *k = (const lv_font_fmt_txt_kern_classes_t *)fd->kern_dsc;
        int lc = k->left_class_mapping[gid];
        int rc = k->right_class_mapping[gnext];
        if ((lc > 0) && (rc > 0)) {
            kv = ((int)k->class_pair_values[(lc - 1) * k->right_class_cnt + (rc - 1)] * fd->kern_scale) >> 4;
        }
    }
    return ((int)fd->glyph_dsc[gid].adv_w + kv + 8) >> 4;
}

static uint8_t s_real_px[2][TEXT_NCHARS][24 * 24];
static uint8_t s_real_battery[BATTERY_IMAGES][BATTERY_ICON * BATTERY_ICON];
static TextFont s_real_font;

static Glyph font_glyph(const lv_font_t &font, char c, uint8_t *px)
{
    const lv_font_fmt_txt_dsc_t *fd = (const lv_font_fmt_txt_dsc_t *)font.dsc;
    const lv_font_fmt_txt_glyph_dsc_t &gd = fd->glyph_dsc[font_gid(c)];
    Glyph g;
    g.w = gd.box_w;
    g.h = gd.box_h;
    g.ofs_x = gd.ofs_x;
    g.ofs_y = gd.ofs_y;
    g.adv = font_adv(font, c, '\0');
    const uint8_t *in = fd->glyph_bitmap + gd.bitmap_index;
    for (int i = 0; i < g.w * g.h; i++) {
        int nib = (i & 1) ? (in[i >> 1] & 0x0F) : (in[i >> 1] >> 4);
        px[i] = (uint8_t)(nib * 17);
    }
    g.a8 = (g.w * g.h > 0) ? px : nullptr;
    return g;
}

static Art real_art()
{
    Art a = test_art();  // the icons
    const lv_font_t &maison = esp_brookesia_font_maison_neue_book_20;
    for (int i = 0; i < TEXT_NCHARS; i++) {
        char c = TEXT_CHARS[i];
        if ((c >= '0') && (c <= '9')) {
            a.digits[c - '0'] = font_glyph(lv_font_montserrat_20, c, s_real_px[0][i]);
        } else if (c == '%') {
            a.percent = font_glyph(lv_font_montserrat_20, c, s_real_px[0][i]);
        }
        s_real_font.glyphs[i] = font_glyph(maison, c, s_real_px[1][i]);
        for (int j = 0; j < TEXT_NCHARS; j++) {
            s_real_font.kern[i][j] = (int8_t)(font_adv(maison, c, TEXT_CHARS[j]) - font_adv(maison, c, '\0'));
        }
    }
    a.cap_h = a.digits[0].h + a.digits[0].ofs_y;
    s_real_font.line_h = maison.line_height;
    s_real_font.base_line = maison.base_line;
    a.status_font = &s_real_font;
    const lv_image_dsc_t *images[BATTERY_IMAGES] = {
        &esp_brookesia_image_large_status_bar_battery_level1_36_36,
        &esp_brookesia_image_large_status_bar_battery_level2_36_36,
        &esp_brookesia_image_large_status_bar_battery_level3_36_36,
        &esp_brookesia_image_large_status_bar_battery_level4_36_36,
        &esp_brookesia_image_large_status_bar_battery_charge_36_36,
    };
    for (int i = 0; i < BATTERY_IMAGES; i++) {
        scale_alpha(images[i]->data, BATTERY_IMAGE, (int)images[i]->header.stride, BATTERY_ICON, s_real_battery[i]);
        a.battery[i] = s_real_battery[i];
    }
    return a;
}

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

static PaintState open_sheet(int clock, int battery, bool charging, bool label = true)
{
    PaintState st;
    st.edge = SHEET_H;
    st.keep = KEEP_OPEN;
    st.volume = 64;
    st.brightness = 80;
    st.brightness_fill = 800;
    st.clock = clock;
    st.battery = battery;
    st.charging = charging;
    st.battery_label = label;
    return st;
}

// The status row's ink: pixels in its rows that are not the sheet's color (the side borders left out).
struct Ink {
    int x0 = SCREEN, x1 = -1, y0 = SCREEN, y1 = -1, n = 0;
    bool clear = true;      // every ink pixel at least 4 px inside the glass
    int worst = 1000;       // the least room to the glass's edge, px
};

static Ink status_ink(const std::vector<uint16_t> &s, int from_x, int to_x)
{
    Ink k;
    for (int y = 0; y < VOLUME_Y; y++) {
        for (int x = from_x; x < to_x; x++) {
            if ((x == 0) || (x == SCREEN - 1) || (at(s, x, y) == COLOR_SURFACE)) {
                continue;
            }
            k.n++;
            k.x0 = std::min(k.x0, x);
            k.x1 = std::max(k.x1, x);
            k.y0 = std::min(k.y0, y);
            k.y1 = std::max(k.y1, y);
            float edge = visible_x((float)y);
            int room = (int)std::min((float)x - edge, (float)(SCREEN - 1 - x) - edge);
            k.worst = std::min(k.worst, room);
            k.clear = k.clear && (room >= 4);
        }
    }
    return k;
}

static std::vector<uint16_t> painted(const PaintState &st, const Art &art)
{
    std::vector<uint16_t> s = screen_of(APP);
    paint(s.data(), 0, 0, SCREEN, SCREEN, st, art);
    return s;
}

static void test_status_text()
{
    struct Case {
        int minutes;
        const char *text;
    } cases[] = {
        {0, "12:00 AM"}, {5, "12:05 AM"}, {9 * 60 + 41, "9:41 AM"}, {11 * 60 + 59, "11:59 AM"}, {12 * 60, "12:00 PM"},
        {13 * 60 + 7, "1:07 PM"}, {23 * 60 + 14, "11:14 PM"}, {23 * 60 + 59, "11:59 PM"}, {24 * 60 + 1, "12:01 AM"},
    };
    for (const Case &c : cases) {
        char text[12];
        clock_string(c.minutes, text);
        CHECK(strcmp(text, c.text) == 0, "%d min: \"%s\", wanted \"%s\" (12 hour, no leading zero)", c.minutes, text,
              c.text);
    }
    ClockText t = clock_text(23 * 60 + 14);
    CHECK(!strcmp(t.hour, "11") && !strcmp(t.colon, ":") && !strcmp(t.minute, "14") && !strcmp(t.period, " PM"),
          "four labels as the status bar has them: hour, colon, minute, period");
    char text[6];
    for (int p : {0, 1, 7, 77, 100}) {
        percent_text(p, text);
        char want[6];
        snprintf(want, sizeof(want), "%d%%", p);
        CHECK(strcmp(text, want) == 0, "battery %d %%: \"%s\"", p, text);
    }
    CHECK(battery_image(1, false) == 0 && battery_image(25, false) == 0 && battery_image(26, false) == 1 &&
          battery_image(75, false) == 2 && battery_image(77, false) == 3 && battery_image(100, false) == 3,
          "the level icons a quarter each, as Brookesia picks them");
    CHECK(battery_image(0, false) == 0 && battery_image(140, false) == 3, "out of range values keep to the levels");
    CHECK(battery_image(5, true) == 4 && battery_image(100, true) == 4, "the charge icon on USB power");
}

static void test_status_row(const char *out_dir);

// ---------- what goes to the panel ----------

static PaintState sheet_at(int edge, int keep)
{
    PaintState st;
    st.edge = edge;
    st.keep = keep;
    st.volume = 64;
    st.brightness = 80;
    st.brightness_fill = 800;
    st.clock = 23 * 60 + 14;
    st.battery = 77;
    return st;
}

// The sheet as control_panel.cpp's state_now gives it: the dim's level from the edge (closed: idle).
static PaintState sheet_now(int edge)
{
    if (edge <= 0) {
        return PaintState();
    }
    return sheet_at(edge, keep_for_edge(edge));
}

// What a plan's rows look like on the panel: the rows it sends drawn over the app as LVGL or the strips draw them,
// the rest as the panel kept them from before.
static void apply_plan(std::vector<uint16_t> &panel, const SendPlan &p, const PaintState &st, const Art &art,
                       uint16_t app)
{
    std::vector<uint16_t> fresh((size_t)SCREEN * SCREEN, swap16(app));
    paint(fresh.data(), 0, 0, SCREEN, SCREEN, st, art);
    auto take = [&](int y0, int y1) {
        for (int y = y0; y < y1; y++) {
            memcpy(panel.data() + (size_t)y * SCREEN, fresh.data() + (size_t)y * SCREEN, SCREEN * 2);
        }
    };
    take(0, p.direct_rows);
    take(p.app_y0, p.app_y1);
    take(p.dim_y0, p.dim_y1);
}

// Two edges a few rows apart at the same level, and two at different levels.
static void same_level_edges(int *e1, int *e2)
{
    for (int e = 100; e < SHEET_H; e++) {
        if ((keep_for_edge(e) == keep_for_edge(e + 6)) && (keep_for_edge(e + 6) < 32)) {
            *e1 = e;
            *e2 = e + 6;
            return;
        }
    }
    *e1 = *e2 = 0;
}

static void test_send_plan()
{
    PaintState idle;
    CHECK(send_plan(idle, idle).none(), "nothing changed: nothing is sent");

    // The sheet comes, still light (inside its corners' rows): only its rows, no dim, no whole screen.
    SendPlan p = send_plan(idle, sheet_now(22));
    CHECK(p.direct_rows == 0 && p.app_y0 == 0 && p.app_y1 == 22 && p.dim_y1 == p.dim_y0,
          "the sheet comes at 22 rows, the app still light: rows 0 to 21 only (%d, %d to %d)", p.direct_rows,
          p.app_y0, p.app_y1);
    // Past them the level changes: every row under the sheet goes again, at the new level.
    p = send_plan(sheet_now(30), sheet_now(60));
    CHECK(keep_for_edge(60) < keep_for_edge(30) && p.direct_rows == 28 && p.app_y0 == 28 && p.app_y1 == SCREEN,
          "down 30 to 60, a new level (%d): the sheet's rows from the strips, every row under it (%d, %d to %d)",
          keep_for_edge(60), p.direct_rows, p.app_y0, p.app_y1);
    p = send_plan(sheet_now(130), sheet_now(100));
    CHECK(keep_for_edge(100) > keep_for_edge(130) && p.direct_rows == 68 && p.app_y0 == 68 && p.app_y1 == SCREEN,
          "up 130 to 100: lighter, the corners, the rows uncovered and every row under it (%d, %d to %d)",
          p.direct_rows, p.app_y0, p.app_y1);
    // A move at the same level sends nothing below the sheet: the app there looks the same.
    int e1 = 0, e2 = 0;
    same_level_edges(&e1, &e2);
    p = send_plan(sheet_now(e1), sheet_now(e2));
    CHECK((e1 > 0) && p.app_y1 == ((e2 + 1) & ~1) && p.dim_y1 == p.dim_y0,
          "down %d to %d at one level (%d): the sheet's rows and corners, nothing below (%d to %d)", e1, e2,
          keep_for_edge(e2), p.app_y0, p.app_y1);
    p = send_plan(sheet_now(e2), sheet_now(e1));
    CHECK(p.app_y1 == ((e2 + 1) & ~1) && p.dim_y1 == p.dim_y0,
          "and up again: the corners and the rows uncovered, nothing below them (to %d)", p.app_y1);
    bool below_same = true;
    for (int a = 1; a <= SHEET_H; a++) {
        for (int b = 1; b <= SHEET_H; b++) {
            if ((keep_for_edge(a) != keep_for_edge(b)) || (a == b)) {
                continue;
            }
            SendPlan q = send_plan(sheet_now(a), sheet_now(b));
            int lowest = (std::max(a, b) + 1) & ~1;
            below_same = below_same && (q.app_y1 <= lowest) && (q.dim_y1 <= q.dim_y0);
        }
    }
    CHECK(below_same, "for every two edges at one level, nothing below the sheet is sent");
    p = send_plan(sheet_now(100), sheet_now(131));
    CHECK((p.direct_rows % 2 == 0) && (p.app_y0 % 2 == 0) && (p.app_y1 % 2 == 0) && p.app_y1 >= 131,
          "an odd edge: every boundary on a row pair (%d, %d to %d)", p.direct_rows, p.app_y0, p.app_y1);
    p = send_plan(sheet_now(100), sheet_now(131), false);
    CHECK(p.app_y1 == 132 && p.dim_y1 == p.dim_y0, "without the dim: the sheet's part only (to %d)", p.app_y1);

    PaintState open = sheet_now(SHEET_H);
    PaintState later = open;
    later.clock += 1;
    p = send_plan(open, later);
    CHECK(p.direct_rows == 48 && p.app_rows() == 0, "open, a new minute: the status row's 48 rows, nothing else");
    later = open;
    later.volume = 30;
    p = send_plan(open, later);
    CHECK(p.direct_rows == SHEET_H - SHEET_RADIUS && p.app_rows() == 0,
          "open, a slider: the sheet down to its corners, nothing else (%d)", p.direct_rows);

    // Every move: the panel after the plan's rows is the screen drawn whole, so no row the plan leaves out changed.
    Art art;
    bool whole = true;
    std::vector<uint16_t> panel((size_t)SCREEN * SCREEN, swap16(APP));
    PaintState sent;
    const int edges[] = {12, 30, 31, 64, 120, 200, 232, 232, 180, 181, 90, 20, 0, 50, 232, 0};
    for (int e : edges) {
        PaintState st = sheet_now(e);
        SendPlan q = send_plan(sent, st);
        apply_plan(panel, q, st, art, APP);
        std::vector<uint16_t> want((size_t)SCREEN * SCREEN, swap16(APP));
        paint(want.data(), 0, 0, SCREEN, SCREEN, st, art);
        whole = whole && (panel == want);
        sent = st;
    }
    CHECK(whole, "after every move the panel shows the same pixels as the whole screen drawn again");

    // The rows sent from the sheet's own strips need no app pixel: drawn into a strip full of anything they match the
    // same rows drawn over the app.
    bool same = true;
    for (int edge = 34; edge <= SHEET_H; edge += 7) {
        PaintState st = sheet_now(edge);
        p = send_plan(sheet_now(edge - 7), st);
        std::vector<uint16_t> over_app((size_t)SCREEN * SCREEN, swap16(rgb565(0x3080C0)));
        paint(over_app.data(), 0, 0, SCREEN, SCREEN, st, art);
        std::vector<uint16_t> strip((size_t)SCREEN * 16);
        for (int y = 0; y < p.direct_rows; y += 16) {
            int n = (p.direct_rows - y < 16) ? p.direct_rows - y : 16;
            for (size_t i = 0; i < strip.size(); i++) {
                strip[i] = (uint16_t)(i * 2654435761u >> 7);
            }
            paint(strip.data(), 0, y, SCREEN, n, st, art);
            same = same && (memcmp(strip.data(), over_app.data() + (size_t)y * SCREEN, (size_t)n * SCREEN * 2) == 0);
        }
    }
    CHECK(same, "the sheet's own strips draw the same pixels as the sheet over the app");
}

// ---------- the board's time per frame ----------

static void paint_tabled(uint16_t *px, int sx, int sy, int sw, int rows, const PaintState &st, const Art &art);

// Measured on the board (boot-dbg2.log, 2026-12-06, the launcher under the sheet, build 1683dd7 with timing lines):
// - LVGL drawing the app: the "dim on" frame took 110.2 ms from its first flush's start to its last's end, 33.5 ms of
//   it in the draw calls, so LVGL drew the 432 rows after its first strip in 76.7 ms: 0.178 ms a row.
// - The painter over the sheet: 59.9 ms for the open sheet's 232 rows, 0.258 ms a row.
// - The painter's darken: that frame's compose was 22.4 ms, about 22 rows of sheet (5.7 ms) and 458 rows of dim,
//   about 0.036 ms a row.
// - Copying PSRAM rows into the bounce buffers: 0.8 ms for 232 rows.
// The bus sends 20 bytes a microsecond while the CPU works on the next part (lcd_flush_bounce.hpp), so a frame takes
// about the longer of the two.
constexpr double BOARD_SHEET_MS_ROW = 59.9 / 232.0;
constexpr double BOARD_DARKEN_MS_ROW = (22.4 - 22.0 * BOARD_SHEET_MS_ROW) / 458.0;

static double host_ms(const std::function<void()> &f, int reps)
{
    auto t0 = std::chrono::steady_clock::now();
    for (int i = 0; i < reps; i++) {
        f();
    }
    auto t1 = std::chrono::steady_clock::now();
    return std::chrono::duration<double, std::milli>(t1 - t0).count() / reps;
}

// The host's time for the painter over rows [y0, y1) in strips of the bounce buffers' 10 rows, as the board draws it.
using Painter = void (*)(uint16_t *, int, int, int, int, const PaintState &, const Art &);
static double paint_host_ms(Painter painter, const PaintState &st, const Art &art, int y0, int y1, int reps)
{
    if (y1 <= y0) {
        return 0.0;
    }
    static std::vector<uint16_t> buf((size_t)SCREEN * 10);
    return host_ms([&]() {
        for (int y = y0; y < y1; y += 10) {
            int n = (y1 - y < 10) ? y1 - y : 10;
            std::fill(buf.begin(), buf.begin() + (size_t)n * SCREEN, swap16(APP));
            painter(buf.data(), 0, y, SCREEN, n, st, art);
        }
    }, reps);
}

// Host to board: the board's measured painter time for a row over the host's for the same row.
struct Scale {
    double sheet = 0.0;   // board ms per host ms for sheet rows
    double darken = 0.0;  // the same for dimmed rows (the darken before 2026-12-06: one pixel at a time)
};
static Scale s_scale;

static void calibrate(const Art &art)
{
    PaintState open = sheet_now(SHEET_H);
    double sheet = paint_host_ms(paint, open, art, 0, SHEET_H, 40) / SHEET_H;
    std::vector<uint16_t> row((size_t)SCREEN * 10, swap16(APP));
    double dark = host_ms([&]() {
        for (int i = 0; i < 48; i++) {
            for (int k = 0; k < 10; k++) {
                for (int x = 0; x < SCREEN; x++) {
                    uint16_t &px = row[(size_t)k * SCREEN + x];
                    px = swap16(darken(swap16(px), KEEP_OPEN));
                }
            }
            asm volatile("" : : "r"(row.data()) : "memory");
        }
    }, 40) / SCREEN;
    s_scale.sheet = BOARD_SHEET_MS_ROW / sheet;
    s_scale.darken = BOARD_DARKEN_MS_ROW / dark;
    printf("     host painter: %.4f ms a sheet row, %.5f ms a darkened row one pixel at a time (the board: %.3f and "
           "%.3f ms, so x%.0f and x%.0f)\n", sheet, dark, BOARD_SHEET_MS_ROW, BOARD_DARKEN_MS_ROW, s_scale.sheet,
           s_scale.darken);
}

// One tick's time on the board at 40 MHz (measured 2026-12-06, the launcher under the sheet, with timing lines): a
// tick that sent all 480 rows from the screen copy took 31 ms in the draw calls, 23 ms of it pixels on the bus, the
// rest the address commands before each 10 row part (0.17 ms a part); the copy and the painter (about 0.03 ms a row)
// run while the bus sends the part before, so they do not add. A tick of 368 rows took 23.2 to 25.1 ms.
constexpr double BOARD_CMD_MS_PART = (31.0 - 23.0) / 48.0;
static double tick_ms(const TickPlan &t)
{
    int parts = (t.direct_rows + 9) / 10;
    for (int i = 0; i < t.nruns; i++) {
        parts += (t.runs[i].y1 - t.runs[i].y0 + 9) / 10;
    }
    return lcd_flush::bus_ms((size_t)t.rows() * lcd_flush::ROW_BYTES) + parts * BOARD_CMD_MS_PART;
}

// One move of the sheet, tick by tick (15 ms, control_panel.cpp's TICK_MS), the touch read every 30 ms: what each
// tick sends (panel_plan.hpp) and what the panel then shows.
struct Sim {
    const Art &art;
    PanelRows rows;
    PaintState sent;
    PaintState prev;               // the state the tick before
    std::vector<uint16_t> panel = std::vector<uint16_t>((size_t)SCREEN * SCREEN, swap16(APP));
    int ticks = 0;
    int whole = 0;                 // ticks of all 480 rows
    int over_budget = 0;           // ticks over FRAME_ROWS
    bool sheet_right = true;       // the sheet's rows always the sheet as it is now
    bool rows_right = true;        // every row under it the app at the level its PanelRows entry says
    bool one_tick_behind = true;   // that level the one now or the tick before's
    bool below_unchanged = true;   // a tick at the level of the tick before sent nothing below the sheet
    bool level_follows = true;     // the level each tick is keep_for_edge of its edge
    std::vector<int> keeps, edges;
    std::vector<double> times;

    explicit Sim(const Art &a) : art(a) {}

    void tick(const Gesture &g)
    {
        int edge = g.shown() ? g.edge() : 0;
        PaintState st = sheet_now(edge);
        level_follows = level_follows && (st.keep == keep_for_edge(edge));
        bool nothing_lags = (rows.lagging(st) == 0) || (rows.lagging(sent) == 0);
        int lagged = rows.lagging(sent);
        TickPlan t = rows.plan(sent, st);
        if (!t.none()) {
            ticks++;
            whole += (t.rows() >= SCREEN) ? 1 : 0;
            over_budget += (t.rows() > FRAME_ROWS) ? 1 : 0;
            times.push_back(tick_ms(t));
            keeps.push_back(st.keep);
            edges.push_back(edge);
            std::vector<uint16_t> fresh((size_t)SCREEN * SCREEN, swap16(APP));
            paint(fresh.data(), 0, 0, SCREEN, SCREEN, st, art);
            auto take = [&](int y0, int y1) {
                memcpy(panel.data() + (size_t)y0 * SCREEN, fresh.data() + (size_t)y0 * SCREEN,
                       (size_t)(y1 - y0) * SCREEN * 2);
            };
            take(0, t.direct_rows);
            int lowest = (std::max(sent.edge, st.edge) + 1) & ~1;
            for (int i = 0; i < t.nruns; i++) {
                take(t.runs[i].y0, t.runs[i].y1);
                if ((st.keep == sent.keep) && (lagged == 0)) {
                    below_unchanged = below_unchanged && (t.runs[i].y1 <= lowest);
                }
            }
        }
        (void)nothing_lags;
        std::vector<uint16_t> want((size_t)SCREEN * SCREEN, swap16(APP));
        paint(want.data(), 0, 0, SCREEN, SCREEN, st, art);
        int under = (edge + 1) & ~1;
        sheet_right = sheet_right && (memcmp(panel.data(), want.data(), (size_t)under * SCREEN * 2) == 0);
        for (int y = under; y < SCREEN; y++) {
            int k = rows.keep_at(y);
            rows_right = rows_right && (k <= 32) && (at(panel, 7, y) == darken(APP, k)) &&
                         (at(panel, 400, y) == darken(APP, k));
            one_tick_behind = one_tick_behind && ((k == st.keep) || (k == prev.keep) || (k == sent.keep));
        }
        prev = sent;
        sent = st;
    }

    bool settled() const
    {
        return rows.lagging(sent) == 0;
    }
};

static void run_ticks(Sim &sim, Gesture &g, uint32_t &t, uint32_t until)
{
    while (t < until) {
        t += 15;
        g.step(t);
        sim.tick(g);
    }
}

static void print_sim(const char *what, const Sim &sim)
{
    std::string line;
    double worst = 0.0;
    for (size_t i = 0; i < sim.times.size(); i++) {
        char part[48];
        snprintf(part, sizeof(part), "%s%.0f (%d/%d)", (i == 0) ? "" : " ", sim.times[i], sim.edges[i], sim.keeps[i]);
        line += part;
        worst = std::max(worst, sim.times[i]);
    }
    printf("     %-15s %2d ticks, %d whole screens, longest %.1f ms; ms (edge/level) a tick: %s\n", what, sim.ticks,
           sim.whole, worst, line.c_str());
}

static void check_sim(const char *what, const Sim &sim)
{
    CHECK(sim.whole == 0 && sim.over_budget == 0, "%s: no tick sends the whole screen or more than %d rows",
          what, FRAME_ROWS);
    CHECK(sim.sheet_right, "%s: the sheet's rows are always the sheet as it is now", what);
    CHECK(sim.rows_right && sim.one_tick_behind,
          "%s: every row under it is the app at the level now or a tick before, never further behind", what);
    CHECK(sim.below_unchanged, "%s: a tick at the level before sends nothing below the sheet", what);
    CHECK(sim.level_follows, "%s: the level each tick is the sheet's edge's (keep_for_edge)", what);
    CHECK(sim.settled(), "%s: once it stops, every row is at the level", what);
    double worst = 0.0;
    for (double t : sim.times) {
        worst = std::max(worst, t);
    }
    CHECK(worst <= 25.0, "%s: every tick under 25 ms on the board at 40 MHz (longest %.1f ms)", what, worst);
}

// The level never goes the wrong way: darker or the same each tick as the sheet comes down, lighter or the same as it
// goes up, the edge's level on every tick.
static bool monotone(const Sim &sim, bool opening)
{
    for (size_t i = 1; i < sim.keeps.size(); i++) {
        bool down = sim.edges[i] >= sim.edges[i - 1];
        if (opening != down) {
            continue;
        }
        if (down && (sim.keeps[i] > sim.keeps[i - 1])) {
            return false;
        }
        if (!down && (sim.keeps[i] < sim.keeps[i - 1])) {
            return false;
        }
    }
    return true;
}

static void test_frames_per_move()
{
    Art art = real_art();
    calibrate(art);
    // A flick open: down in the start zone, 85 px in 90 ms, let go, the slide does the rest.
    Sim open(art);
    Gesture g;
    Finger f{g, 1000};
    uint32_t t = 1000;
    f.down(240, 5);
    run_ticks(open, g, t, f.t + 30);
    f.to(240, 30, 30);
    run_ticks(open, g, t, f.t + 30);
    f.to(240, 60, 30);
    run_ticks(open, g, t, f.t + 30);
    f.to(240, 90, 30);
    run_ticks(open, g, t, f.t + 10);
    f.up(10);
    run_ticks(open, g, t, f.t + 400);
    CHECK(g.phase() == Phase::OPEN, "the flick opened the sheet");
    check_sim("flick open", open);
    CHECK(monotone(open, true) && open.keeps.back() == KEEP_OPEN,
          "flick open: the level only darkens with the sheet and ends at half (%d)", open.keeps.back());
    CHECK(open.times[0] < 5.0, "the first tick, still light, is only the sheet's rows (%.1f ms)", open.times[0]);

    // A drag: the finger pulls the sheet down slowly, 20 px a reading, up 60 px, down again, then lets go open.
    Sim drag(art);
    Gesture g2;
    Finger f2{g2, 1000};
    t = 1000;
    f2.down(240, 5);
    std::vector<int> ys;
    for (int y = 25; y <= 185; y += 20) {
        ys.push_back(y);
    }
    for (int y = 165; y >= 105; y -= 20) {
        ys.push_back(y);
    }
    for (int y = 125; y <= 245; y += 20) {
        ys.push_back(y);
    }
    for (int y : ys) {
        run_ticks(drag, g2, t, f2.t + 30);
        f2.to(240, y, 30);
    }
    run_ticks(drag, g2, t, f2.t + 30);
    f2.up(30);
    run_ticks(drag, g2, t, f2.t + 400);
    CHECK(g2.phase() == Phase::OPEN, "the drag opened the sheet");
    check_sim("drag", drag);
    bool follows = true;
    for (size_t i = 1; i < drag.keeps.size(); i++) {
        bool down = drag.edges[i] > drag.edges[i - 1];
        bool up = drag.edges[i] < drag.edges[i - 1];
        follows = follows && !(down && (drag.keeps[i] > drag.keeps[i - 1])) &&
                  !(up && (drag.keeps[i] < drag.keeps[i - 1]));
    }
    CHECK(follows && drag.keeps.back() == KEEP_OPEN,
          "drag: darker as the finger pulls down, lighter as it pushes up, half once open");

    // Middle closes it: the slide up, lighter on the way, the app as it is at the end.
    Sim close(art);
    close.sent = sheet_now(SHEET_H);
    close.prev = close.sent;
    close.rows.plan(PaintState(), close.sent, SCREEN * 2);
    {
        std::vector<uint16_t> want((size_t)SCREEN * SCREEN, swap16(APP));
        paint(want.data(), 0, 0, SCREEN, SCREEN, close.sent, art);
        close.panel = want;
    }
    g.close(true, t);
    run_ticks(close, g, t, t + 400);
    CHECK(g.phase() == Phase::CLOSED, "Middle closed the sheet");
    check_sim("close (Middle)", close);
    CHECK(monotone(close, false) && close.keeps.back() == 32,
          "close: the level only lightens as the sheet goes up, and the app is at full brightness at the end");
    CHECK(close.panel == screen_of(APP), "closed: the panel shows the app as it is, every row");

    printf("ok   ticks per move of the sheet (at most %d rows a tick; board ms at %u MHz QSPI from the measured bus and "
           "command times):\n", FRAME_ROWS, (unsigned)(lcd_flush::QSPI_HZ / 1000000));
    print_sim("flick open", open);
    print_sim("drag", drag);
    print_sim("close (Middle)", close);
}

// PanelRows on its own: a level change goes out over two ticks when it does not fit one, from where the last stopped.
static void test_tick_plan()
{
    PanelRows r;
    PaintState idle;
    CHECK(r.plan(idle, idle).none(), "closed and nothing behind: nothing is sent");
    PaintState a = sheet_now(30);
    TickPlan t = r.plan(idle, a);
    CHECK(t.rows() == 30 && t.nruns == 1 && t.runs[0].y0 == 0 && t.runs[0].y1 == 30,
          "the sheet at 30 rows, still light: its 30 rows only (%d)", t.rows());
    PaintState b = sheet_now(60);
    t = r.plan(a, b);
    CHECK(t.rows() == FRAME_ROWS && t.direct_rows == 28 && t.runs[0].y0 == 28,
          "a new level at 60 rows: the sheet, then rows under it up to %d rows in all (%d)", FRAME_ROWS, t.rows());
    int stopped = t.runs[t.nruns - 1].y1;
    CHECK(r.lagging(b) * 2 == SCREEN - stopped && r.keep_at(SCREEN - 1) == 32 && r.keep_at(stopped - 1) == b.keep,
          "the rows past row %d still at the level before", stopped);
    t = r.plan(b, b);
    CHECK(t.direct_rows == 0 && t.nruns == 1 && t.runs[0].y0 == stopped && t.runs[0].y1 == SCREEN &&
              r.lagging(b) == 0,
          "the tick after sends those, and only those (%d to %d)", t.runs[0].y0, t.runs[0].y1);
    CHECK(r.plan(b, b).none(), "then nothing until something changes");
    // A level change while rows are behind: from where the last tick stopped, then the top.
    PaintState c = sheet_now(90);
    t = r.plan(b, c);
    PaintState d = sheet_now(120);
    TickPlan u = r.plan(c, d);
    CHECK(u.rows() <= FRAME_ROWS && r.lagging(d) * 2 < SCREEN - 120, "each tick stays inside its budget");
    // Back from a task that owned the panel: every row as LVGL draws it.
    r.reset(32);
    CHECK(r.plan(idle, idle).none() && r.keep_at(0) == 32, "reset: nothing behind while closed");
}

// ---------- the fast painter ----------

static PaintTables s_tables;

static void paint_tabled(uint16_t *px, int sx, int sy, int sw, int rows, const PaintState &st, const Art &art)
{
    paint_fast(px, sx, sy, sw, rows, st, art, &s_tables);
}

// An app with a different pixel everywhere, so the corners and the dim show any pixel mixed wrong.
static std::vector<uint16_t> busy_app()
{
    std::vector<uint16_t> s((size_t)SCREEN * SCREEN);
    for (size_t i = 0; i < s.size(); i++) {
        s[i] = (uint16_t)((i * 2654435761u) >> 9);
    }
    return s;
}

// The windows and strips the board's senders use: whole rows in strips of the bounce buffers' 10 rows, LVGL's
// partial areas (anywhere, any size), single columns at the edges and corners.
struct Window {
    int sx, sw, strip;
};
static const Window WINDOWS[] = {{0, SCREEN, 10}, {0, SCREEN, 7}, {180, 100, 37}, {0, 1, 480}, {SCREEN - 1, 1, 480},
                                 {20, 40, 13}, {430, 50, 9}, {0, 33, 25}, {447, 33, 25}, {31, 2, 5}, {100, 300, 64}};

// Draws st with both painters over the same app, whole and through each window; true when every pixel matches.
static bool same_as_paint(const PaintState &st, const Art &art, const std::vector<uint16_t> &app, bool windows,
                          int *bad_x = nullptr, int *bad_y = nullptr)
{
    std::vector<uint16_t> want = app;
    paint(want.data(), 0, 0, SCREEN, SCREEN, st, art);
    int nwin = windows ? (int)(sizeof(WINDOWS) / sizeof(WINDOWS[0])) : 1;
    for (int w = 0; w < nwin; w++) {
        const Window &win = WINDOWS[w];
        std::vector<uint16_t> part((size_t)win.sw * win.strip);
        for (int y0 = 0; y0 < SCREEN; y0 += win.strip) {
            int n = (SCREEN - y0 < win.strip) ? SCREEN - y0 : win.strip;
            for (int k = 0; k < n; k++) {
                memcpy(part.data() + (size_t)k * win.sw, app.data() + (size_t)(y0 + k) * SCREEN + win.sx,
                       (size_t)win.sw * 2);
            }
            paint_fast(part.data(), win.sx, y0, win.sw, n, st, art, &s_tables);
            for (int k = 0; k < n; k++) {
                const uint16_t *got = part.data() + (size_t)k * win.sw;
                const uint16_t *exp = want.data() + (size_t)(y0 + k) * SCREEN + win.sx;
                if (memcmp(got, exp, (size_t)win.sw * 2) != 0) {
                    for (int x = 0; x < win.sw; x++) {
                        if ((got[x] != exp[x]) && (bad_x != nullptr)) {
                            *bad_x = win.sx + x;
                            *bad_y = y0 + k;
                            break;
                        }
                    }
                    return false;
                }
            }
        }
    }
    return true;
}

static void test_paint_fast()
{
    make_tables(&s_tables);
    std::vector<uint16_t> app = busy_app();
    for (int which = 0; which < 2; which++) {
        Art art = (which == 0) ? test_art() : real_art();
        const char *name = (which == 0) ? "test art" : "the board's art";
        int states = 0;
        int bad = 0;
        int bx = -1, by = -1;
        PaintState first_bad;
        auto check = [&](const PaintState &st, bool windows) {
            states++;
            int x = -1, y = -1;
            if (!same_as_paint(st, art, app, windows, &x, &y)) {
                if (bad == 0) {
                    first_bad = st;
                    bx = x;
                    by = y;
                }
                bad++;
            }
        };
        // Every place of the sheet, with the dim's reach and level as the board has them and as they were.
        for (int e = 0; e <= SHEET_H; e++) {
            PaintState st = sheet_now(e);
            check(st, (e % 23 == 0) || (e >= SHEET_H - SHEET_RADIUS - 1) || (e <= SHEET_RADIUS + 1));
            st = sheet_at(e, (e == 0) ? 32 : KEEP_OPEN);
            check(st, false);
            for (int k : {17, 20, 23, 29, 31}) {
                st.keep = k;
                check(st, false);
            }
        }
        // Every volume and every brightness fill (with its label), open and part way.
        for (int edge : {SHEET_H, 150}) {
            for (int v = 0; v <= 100; v++) {
                PaintState st = sheet_now(edge);
                st.volume = v;
                check(st, (v % 10 == 0) || (v < 4));
            }
            for (int b = 0; b <= 1000; b++) {
                PaintState st = sheet_now(edge);
                st.brightness_fill = b;
                st.brightness = b / 10;
                check(st, b % 100 == 0);
            }
        }
        // Out of range values are kept to the track as paint keeps them.
        for (int v : {-5, 101, 250}) {
            PaintState st = sheet_now(SHEET_H);
            st.volume = v;
            st.brightness_fill = v * 10;
            st.brightness = v;
            check(st, true);
        }
        // The status row: every minute of a day, the battery's levels and the charge icon, with and without the
        // label.
        for (int m = 0; m < 1440; m++) {
            PaintState st = sheet_now(SHEET_H);
            st.clock = m;
            check(st, m % 97 == 0);
        }
        for (int b = -1; b <= 101; b++) {
            for (int c = 0; c < 2; c++) {
                for (int l = 0; l < 2; l++) {
                    PaintState st = sheet_now((b % 3 == 0) ? SHEET_H : 200);
                    st.battery = b;
                    st.charging = (c == 1);
                    st.battery_label = (l == 1);
                    check(st, (b % 25 == 0) && (l == 1));
                }
            }
        }
        CHECK(bad == 0,
              "the fast painter gives paint()'s pixels with %s: %d of %d states differ (the first at edge %d, volume "
              "%d, fill %d, clock %d, battery %d, pixel %d, %d)", name, bad, states, first_bad.edge,
              first_bad.volume, first_bad.brightness_fill, first_bad.clock, first_bad.battery, bx, by);
    }
    // Without tables it is paint().
    Art art = test_art();
    PaintState st = sheet_now(SHEET_H);
    std::vector<uint16_t> a = app, b = app;
    paint(a.data(), 0, 0, SCREEN, SCREEN, st, art);
    paint_fast(b.data(), 0, 0, SCREEN, SCREEN, st, art, nullptr);
    CHECK(a == b, "with no tables (no PSRAM for them) the fast painter is paint()");
    PaintState idle;
    a = app;
    paint_fast(a.data(), 0, 0, SCREEN, SCREEN, idle, art, &s_tables);
    CHECK(a == app, "closed: nothing is drawn");
    // From the screen copy: the same pixels as copying it in and painting, in parts of 10 rows as the board sends
    // them, at every edge (so every level), closed included.
    bool from = true;
    for (int e = 0; e <= SHEET_H; e += 3) {
        PaintState s2 = sheet_now(e);
        std::vector<uint16_t> want = app;
        paint_fast(want.data(), 0, 0, SCREEN, SCREEN, s2, art, &s_tables);
        std::vector<uint16_t> got((size_t)SCREEN * SCREEN, 0x1357);
        for (int y = 0; y < SCREEN; y += 10) {
            paint_fast_from(got.data() + (size_t)y * SCREEN, app.data() + (size_t)y * SCREEN, 0, y, SCREEN, 10, s2, art,
                            &s_tables);
        }
        from = from && (got == want);
    }
    CHECK(from, "paint_fast_from gives the copy painted over, at every edge and level");
    CHECK(sizeof(PaintTables) == 34088, "the tables are %zu bytes (34 KB of PSRAM on the board)", sizeof(PaintTables));
}

// The host's time for one frame of each kind, old painter and fast, and the board's time it stands for.
static void bench_paint()
{
    Art art = real_art();
    struct Case {
        const char *what;
        PaintState st;
        int y0, y1;
    };
    PaintState open = sheet_now(SHEET_H);
    PaintState first = sheet_now(22);
    Case cases[] = {
        {"the open sheet's 232 rows (a slide frame)", open, 0, SHEET_H},
        {"a slider dragged (rows 0 to 199)", open, 0, SHEET_H - SHEET_RADIUS},
        {"the first frame's 22 rows (still light)", first, 0, 22},
        {"a whole screen at the sheet's 22 rows", sheet_at(22, KEEP_OPEN), 0, SCREEN},
    };
    printf("ok   the painter on the host and on the board (host time x%.0f for sheet rows, x%.0f for dimmed rows):\n",
           s_scale.sheet, s_scale.darken);
    for (const Case &c : cases) {
        int sheet_end = std::min(c.y1, std::max(c.st.edge, 0));
        double old_sheet = paint_host_ms(paint, c.st, art, c.y0, sheet_end, 60);
        double new_sheet = paint_host_ms(paint_tabled, c.st, art, c.y0, sheet_end, 60);
        double old_dim = paint_host_ms(paint, c.st, art, sheet_end, c.y1, 60);
        double new_dim = paint_host_ms(paint_tabled, c.st, art, sheet_end, c.y1, 60);
        double before = old_sheet * s_scale.sheet + (c.y1 - sheet_end) * BOARD_DARKEN_MS_ROW;
        double after = new_sheet * s_scale.sheet + new_dim * s_scale.darken;
        // The old painter's rate is mostly float work, which the board's CPU does slowly; the new one is integer
        // work and stores, closer to the old darken's rate, so it likely lands between the two.
        double after_int = (new_sheet + new_dim) * s_scale.darken;
        printf("     %-44s host %.3f ms before, %.3f ms now (%.1fx); board about %.1f ms before, %.1f ms now (%.1f ms "
               "at the darken's rate)\n", c.what, old_sheet + old_dim, new_sheet + new_dim,
               (old_sheet + old_dim) / (new_sheet + new_dim), before, after, after_int);
        if (c.y1 == SHEET_H) {
            // The budget is the 15 ms LVGL refresh tick: at 80 MHz the bus needs only 5.6 ms for the sheet, so the
            // painter may set the pace, but a frame must still fit one tick.
            CHECK(after < 15.0,
                  "the open sheet paints inside the 15 ms refresh tick (about %.1f ms on the board; %.1f ms on the "
                  "bus)", after, lcd_flush::bus_ms((size_t)SHEET_H * lcd_flush::ROW_BYTES));
        }
    }
}

// ---------- the wiring ----------

static void test_wiring()
{
    std::string flush = read_file("../../main/lcd_flush.cpp");
    std::string draw = span_of(flush, "esp_err_t send(");
    std::string bounced = span_of(flush, "esp_err_t send_bounced(");
    CHECK(has(draw, "control_panel_compose(") && (draw.find("control_panel_compose(") < draw.find("esp_lcd_panel_draw_bitmap(")),
          "every row sent to the panel gets the control panel drawn over it");
    CHECK(has(span_of(flush, "esp_err_t draw_bitmap("), "send(disp, panel, x_start, y_start, x_end, y_end, color_map, From::LVGL)") &&
              has(body_of(flush, "bool lcd_flush_send_sheet("), "From::SHEET") &&
              has(body_of(flush, "bool lcd_flush_send_copy("), "From::COPY") &&
              has(body_of(flush, "bool lcd_flush_send_copy("), "s_copy.holds(y, y + rows)"),
          "LVGL's flushes, the sheet's own rows and the app's rows from the copy go through that same draw call");
    // The screen copy: LVGL's rows go into it before the panel is drawn over them, every other sender's rows leave it,
    // and it is made once at boot in PSRAM.
    CHECK(has(draw, "s_copy.from_other(y_start, y_end)") && has(bounced, "s_copy.from_lvgl(x_start, x_end, y, n, buf)") &&
              (bounced.find("s_copy.from_lvgl(") < bounced.find("control_panel_compose((uint16_t *)buf")) &&
              has(bounced, "control_panel_compose_from("),
          "LVGL's rows go into the screen copy before the panel is drawn over them; others' rows leave it");
    CHECK(has(body_of(flush, "bool lcd_flush_install("), "lcd_flush::ScreenCopy::BYTES") &&
              has(body_of(flush, "bool lcd_flush_install("), "MALLOC_CAP_SPIRAM"),
          "the screen copy is made once, in PSRAM, when the flush is installed");
    // PSRAM rows go out through the internal bounce buffers, the panel drawn over each part there; the 16 KB calls
    // are only for a board without those buffers, and DMA never reads PSRAM (it underflowed, lcd_flush_bounce.hpp).
    CHECK(has(draw, "(psram || own) ? send_bounced(") && has(bounced, "lcd_flush::send_bounced(") &&
          has(bounced, "memcpy(buf,") && has(bounced, "control_panel_compose((uint16_t *)buf") &&
          has(bounced, "esp_lcd_panel_draw_bitmap(panel, x_start, y, x_end, y + n, buf)"),
          "PSRAM rows go through the bounce buffers, the panel drawn over each part on its way");
    size_t fallback = draw.find("if (ret == ESP_ERR_NOT_SUPPORTED)");
    size_t chunks = draw.find("draw_in_chunks(");
    CHECK((fallback != std::string::npos) && (chunks != std::string::npos) && (fallback < chunks),
          "the 16 KB calls only when there are no bounce buffers");
    CHECK(has(body_of(flush, "bool lcd_flush_install("), "MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL") &&
          has(body_of(flush, "bool lcd_flush_install("), "lcd_flush::BOUNCE_BYTES"),
          "the two bounce buffers are internal DMA RAM, made once when the flush is installed");
    std::string io = read_file("../../main/lcd_io.cpp");
    CHECK(!has(io, "psram_dma_direct = 1") && !has(io, "SPI_TRANS_DMA_USE_PSRAM"),
          "the display's IO never sends by DMA straight from PSRAM");
    CHECK(has(span_of(io, "extern \"C\" esp_err_t __wrap_spi_device_get_trans_result("), "lcd_io::keep_result(") &&
          has(span_of(io, "extern \"C\" esp_err_t __wrap_spi_device_get_trans_result("), "handle != s_dev") &&
          has(span_of(io, "extern \"C\" esp_err_t __wrap_spi_bus_add_device("), "s_making_display_io"),
          "a failed transfer of the display's own SPI device comes back to esp_lcd as done, and is counted");
    CHECK(has(body_of(flush, "void log_cb("), "redraw_failed();") &&
          has(body_of(flush, "void redraw_failed("), "lcd_io_failed_count()") &&
          has(body_of(flush, "void redraw_failed("), "lv_obj_invalidate_area("),
          "and the flush's timer draws the failed rows again");
    std::string main_cmake = read_file("../../main/CMakeLists.txt");
    CHECK(has(main_cmake, "-Wl,--wrap=esp_lcd_new_panel_io_spi") &&
          has(main_cmake, "-Wl,--wrap=esp_lcd_panel_io_register_event_callbacks") &&
          has(main_cmake, "-Wl,--wrap=spi_bus_add_device") && has(main_cmake, "-Wl,--wrap=spi_device_get_trans_result") &&
          has(main_cmake, "\"lcd_io.cpp\""),
          "and the link wraps those calls");
    CHECK(has(span_of(io, "extern \"C\" esp_err_t __wrap_esp_lcd_new_panel_io_spi("),
              "cfg.pclk_hz = display_tuning::QSPI_HZ;"),
          "the display's QSPI clock is display_tuning's, not the BSP's 40 MHz");
    CHECK(has(main_cmake, "-Wl,--wrap=esp_lv_adapter_register_display") &&
              has(span_of(io, "extern \"C\" lv_display_t *__wrap_esp_lv_adapter_register_display("),
                  "cfg.profile.buffer_height = (uint16_t)display_tuning::DRAW_ROWS;") &&
              has(span_of(io, "extern \"C\" lv_display_t *__wrap_esp_lv_adapter_register_display("), "s_io"),
          "LVGL's draw strips for the display are display_tuning's height, not the BSP's 50 rows");
    CHECK(has(body_of(flush, "void log_cb("), "format_frame(") && has(body_of(flush, "void frame_close("), "s_frame.panel"),
          "the per frame timing line is logged for frames with the panel on them");
    std::string main_cpp = read_file("../../main/main.cpp");
    size_t idle_at = main_cpp.find("screen_idle_start(disp, idle_cfg)");
    size_t panel_at = main_cpp.find("control_panel_start(disp, panel_cfg)");
    CHECK((idle_at != std::string::npos) && (panel_at != std::string::npos) && (panel_at > idle_at),
          "main.cpp starts the panel after screen_idle (a touch on it counts as activity)");
    CHECK(has(main_cpp, "system_volume_load()"), "main.cpp loads the saved volume");
    CHECK(has(main_cpp, "panel_cfg.send_sheet = lcd_flush_send_sheet") &&
          has(main_cpp, "panel_cfg.copy_run = lcd_flush_copy_run") &&
          has(main_cpp, "panel_cfg.send_copy = lcd_flush_send_copy") &&
          has(main_cpp, "panel_cfg.frame_begin = lcd_flush_frame_begin") &&
          has(main_cpp, "panel_cfg.frame_end = lcd_flush_frame_end"),
          "main.cpp gives the panel the flush's send and frame calls");

    std::string idle = read_file("../../components/screen_idle/screen_idle.cpp");
    CHECK(has(body_of(idle, "void poll_cb("), "s_panel_middle.update("), "Middle closes the panel on every screen");
    CHECK(has(body_of(idle, "void screen_idle_set_panel("), "s_idle.set_panel("), "the keys read as up while it is open");
    for (const char *app : {"../../components/brookesia_app_aerials/esp_brookesia_app_aerials.cpp",
                            "../../components/brookesia_app_photos/esp_brookesia_app_photos.cpp"}) {
        CHECK(has(body_of(read_file(app), "void keys_cb("), "screen_idle_key_level("),
              "%s passes its keys through screen_idle (up while the panel is open)", app);
    }

    std::string orbit = read_file("../../components/brookesia_app_orbit/esp_brookesia_app_orbit.cpp");
    CHECK(has(body_of(orbit, "void tick_cb("), "control_panel_shown()"), "Orbit Duet's game stands still under the panel");
    CHECK(has(body_of(orbit, "bool whole_frame("), "control_panel_shown()") &&
          has(body_of(orbit, "bool shake_frame("), "control_panel_shown()"),
          "and sends no still frames of its own over it");
    std::string poker = read_file("../../components/brookesia_app_poker/esp_brookesia_app_poker.cpp");
    CHECK(has(body_of(poker, "uint32_t now_ms("), "s_clock.now("), "Poker's clock stands still under the panel");
    CHECK(has(body_of(poker, "void tick_cb("), "control_panel_shown()"), "Poker's table stands still under it");
    CHECK(has(body_of(poker, "void hold_panel("), "control_panel_block(true)") &&
          has(body_of(poker, "void tick_cb("), "control_panel_block(s.held"),
          "the panel cannot open before Poker's first frame");

    std::string player = read_file("../../components/brookesia_app_video/video_player.cpp");
    CHECK(has(body_of(player, "void show_task("), "control_panel_take_repaint("),
          "the video player sends the panel's rows again when paused or around a small video");
    std::string blit = body_of(player, "bool blit(Player *p");
    CHECK(has(blit, "} else {") && has(blit, "memset(p->strip"),
          "black rows are cleared for each part (the panel is drawn into the strip it sends)");
    std::string cams = read_file("../../components/brookesia_app_cameras/esp_brookesia_app_cameras.cpp");
    CHECK(has(body_of(cams, "void show_task("), "control_panel_take_repaint(") &&
          has(body_of(cams, "void show_task("), "display_brightness_apply_pending()"),
          "Cameras sends the panel's rows again and the brightness it set");

    std::string orbit_audio = read_file("../../components/brookesia_app_orbit/orbit_audio.cpp");
    std::string timer_audio = read_file("../../components/brookesia_app_timer/timer_audio.cpp");
    CHECK(has(body_of(orbit_audio, "void audio_task("), "system_volume_apply(codec.dev, CODEC_VOLUME"),
          "Orbit's sound follows the system volume live");
    CHECK(has(body_of(timer_audio, "void chime_task("), "system_volume_apply(a.dev, VOLUME"),
          "the Timer's chime follows it live");
    CHECK(!has(orbit_audio, "esp_codec_dev_set_out_vol(") && !has(timer_audio, "esp_codec_dev_set_out_vol("),
          "no app sets the codec level past the system volume");

    std::string light = read_file("../../components/brookesia_app_flashlight/esp_brookesia_app_flashlight.cpp");
    CHECK(has(body_of(light, "bool Flashlight::run("), "control_panel_set_brightness(&PANEL_LIGHT)") &&
          has(body_of(light, "bool Flashlight::close("), "control_panel_set_brightness(nullptr)") &&
          has(body_of(light, "bool Flashlight::pause("), "control_panel_set_brightness(nullptr)"),
          "in the Flashlight the slider moves the light, and gives it back when it leaves");
    std::string settings = read_file("../../components/brookesia_app_settings/esp_brookesia_app_settings.cpp");
    CHECK(!has(settings, "display_brightness_") && !has(settings, "lv_slider_create(") &&
          !has(settings, "Page::DISPLAY"),
          "Settings has no Display page or brightness slider: the panel is the one place to set it");
    CHECK(!has(settings, "Auto rotate") && !has(settings, "\"Screen\"") && !has(settings, "orientation_"),
          "Settings' first page has no Screen section and no Auto rotate switch");
    std::string glue = read_file("../../components/control_panel/control_panel.cpp");
    CHECK(has(body_of(glue, "void set_brightness("), "display_brightness_set_later("),
          "while another task owns the panel the brightness is left for it to send");
    CHECK(has(body_of(glue, "void act_on("), "display_brightness_save()") &&
          has(body_of(glue, "void act_on("), "system_volume_save()"),
          "saves go through settings_store (display_brightness_save, system_volume_save), never NVS on the LVGL task");
    CHECK(!has(glue, "nvs_"), "the panel never writes NVS itself");

    // The status row reads the battery task's last view (no second poller, and the status bar keeps its changes) and
    // the same local time as the status bar, when the sheet shows and once a second while it does.
    std::string status = body_of(glue, "void read_status(");
    CHECK(has(status, "battery_view_now(") && has(status, "localtime_r("),
          "the status row reads the battery's view and the local time");
    CHECK(!has(glue, "battery_take_view(") && !has(glue, "xTaskCreate") && !has(glue, "i2c_"),
          "without taking the status bar's battery changes, and with no task or bus reads of its own");
    CHECK(has(body_of(glue, "void tick_cb("), "now - s_status_ms >= STATUS_READ_MS") && has(glue, "STATUS_READ_MS = 1000"),
          "once a second while the sheet shows");
    CHECK(has(body_of(glue, "void sync("), "read_status(") && has(body_of(glue, "void sync("), "repaint_rows("),
          "read again the moment it shows, and only the rows that changed are sent again");
    // While LVGL owns the panel a tick sends PanelRows' plan (at most FRAME_ROWS rows): the sheet's own rows painted
    // whole, the app's rows from the screen copy, and through LVGL only the rows the copy does not hold; sync never
    // invalidates the sheet's rows.
    std::string push = body_of(glue, "void push(");
    CHECK(has(push, "s_rows.plan(s_sent, now)") && has(push, "s_cfg.send_sheet(0, p.direct_rows)") &&
          has(push, "send_app_rows(p.runs[i].y0, p.runs[i].y1)") && has(push, "lv_refr_now(s_disp)") &&
          has(push, "s_rows.reset(32)"),
          "a tick sends the plan: the sheet's rows, then the app's rows, LVGL's in the same tick");
    std::string app_rows = body_of(glue, "bool send_app_rows(");
    CHECK(has(app_rows, "s_cfg.copy_run(y, y1, &held)") && has(app_rows, "s_cfg.send_copy(y, end - y)") &&
          has(app_rows, "lvgl_draw_rows(y, end)"),
          "the app's rows come from the screen copy where it holds them, from LVGL where it does not");
    CHECK(has(body_of(glue, "PaintState state_now("), "st.keep = keep_for_edge(st.edge)") &&
              !has(glue, "dim_for_edge"),
          "the dim's level follows the sheet's edge, over the whole screen");
    CHECK(has(body_of(glue, "void control_panel_compose_from("), "paint_fast_from(px, src, x, y, w, h, st, s_art, s_tables)"),
          "rows from the copy are darkened on their way in one pass");
    CHECK(has(body_of(glue, "void control_panel_compose("), "paint_fast(px, x, y, w, h, st, s_art, s_tables)") &&
              has(body_of(glue, "bool control_panel_start("), "make_tables(tables)") &&
              has(body_of(glue, "bool control_panel_start("), "heap_caps_malloc(sizeof(PaintTables), MALLOC_CAP_SPIRAM"),
          "every row is drawn by the fast painter, from tables made once at boot in PSRAM");
    CHECK(has(body_of(glue, "void tick_cb("), "push();") && !has(body_of(glue, "void sync("), "lv_obj_invalidate_area("),
          "only the tick sends, and sync never invalidates the sheet's rows");
    CHECK(!has(glue, "SEND_ROWS") && !has(glue, "s_send_buf"),
          "no strip of its own any more: the sheet's rows are painted straight into the bounce buffers");
    CHECK(has(body_of(glue, "bool make_status_art("), "esp_brookesia_font_maison_neue_book_20") &&
          has(body_of(glue, "bool make_status_art("), "esp_brookesia_image_large_status_bar_battery_charge_36_36"),
          "in the status bar's font and with its battery images");
    std::string battery = read_file("../../components/battery/battery.cpp");
    CHECK(has(body_of(battery, "bool battery_view_now("), "s_view.load()") &&
          !has(body_of(battery, "bool battery_view_now("), "s_taken_seq"),
          "battery_view_now reads the last view and leaves battery_take_view's changes alone");
    CHECK(has(main_cpp, "battery_take_view(&battery)"), "the status bar still takes its own changes");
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

// The whole screen as the panel shows it: an app under the open sheet (a launcher like picture), painted in strips
// of 40 rows as the LVGL flush sends them, and black past the glass's rounded corners.
static bool write_sheet_png(const std::string &path, const PaintState &st, const Art &art)
{
    std::vector<uint16_t> s((size_t)SCREEN * SCREEN);
    for (int y = 0; y < SCREEN; y++) {
        for (int x = 0; x < SCREEN; x++) {
            uint32_t rgb;
            if (y < 40) {
                rgb = 0x38393A;  // the launcher's own status bar, under the sheet
            } else {
                int r = 0x10 + (x * 0x30) / SCREEN;
                int g = 0x20 + (y * 0x50) / SCREEN;
                int b = 0x60 + ((x + y) * 0x60) / (2 * SCREEN);
                rgb = ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
                int cx = x % 160, cy = (y - 120) % 170;
                if ((y > 120) && (cx > 40) && (cx < 120) && (cy > 10) && (cy < 90)) {
                    rgb = 0xE8E8EC;  // app icons
                }
            }
            s[(size_t)y * SCREEN + x] = swap16(rgb565(rgb));
        }
    }
    for (int y = 0; y < SCREEN; y += 40) {
        paint(s.data() + (size_t)y * SCREEN, 0, y, SCREEN, 40, st, art);
    }
    std::vector<uint8_t> rgb((size_t)SCREEN * SCREEN * 3);
    for (int y = 0; y < SCREEN; y++) {
        float edge_y = (float)((y < SCREEN / 2) ? y : SCREEN - 1 - y);
        float edge = visible_x(edge_y);
        for (int x = 0; x < SCREEN; x++) {
            uint16_t c = at(s, x, y);
            bool outside = ((float)x + 0.5f < edge) || ((float)(SCREEN - 1 - x) + 0.5f < edge);
            uint8_t *o = &rgb[((size_t)y * SCREEN + x) * 3];
            o[0] = outside ? 0 : (uint8_t)(((c >> 11) & 0x1F) * 255 / 31);
            o[1] = outside ? 0 : (uint8_t)(((c >> 5) & 0x3F) * 255 / 63);
            o[2] = outside ? 0 : (uint8_t)((c & 0x1F) * 255 / 31);
        }
    }
    return write_png(path, SCREEN, SCREEN, rgb);
}

static void test_status_row(const char *out_dir)
{
    Art art = real_art();
    const TextFont &tf = *art.status_font;
    const Glyph &one = tf.glyphs[text_index('1')];
    printf("     status font: \"1\" %dx%d adv %d, \"0\" adv %d, \":\" adv %d, line %d base %d\n", one.w, one.h, one.adv,
           tf.glyphs[0].adv, tf.glyphs[text_index(':')].adv, tf.line_h, tf.base_line);
    CHECK(tf.line_h == 23 && tf.base_line == 4, "the status bar's Maison Neue 20: a 23 px line, its baseline 4 px up");

    PaintState st = open_sheet(23 * 60 + 14, 77, false);
    StatusLayout l = status_layout(st, art);
    CHECK(l.clock_x == STATUS_SIDE && STATUS_SIDE == 32, "the clock 32 px in from the left, as the launcher's");
    CHECK(l.icon_x + BATTERY_ICON == SCREEN - 32 && BATTERY_ICON == 27, "the 27 px battery icon 32 px in from the right");
    CHECK(l.label_x + label_width(tf, "77%") == l.icon_x - STATUS_PAD && STATUS_PAD == 4,
          "the percentage right next to it, 4 px apart");
    CHECK(l.baseline == STATUS_Y + 27 && l.icon_y == STATUS_Y + 6, "the text and the icon centered on the 40 px row");
    CHECK(strcmp(l.label, "77%") == 0, "\"77%%\"");

    std::vector<uint16_t> s = painted(st, art);
    Ink clock = status_ink(s, 0, SCREEN / 2);
    Ink right = status_ink(s, SCREEN / 2, SCREEN);
    CHECK(clock.n > 100 && clock.x0 >= 32 && clock.x0 <= 34 && clock.y0 == STATUS_Y + 13 && clock.y1 == STATUS_Y + 26,
          "\"11:14 PM\" drawn from x %d, rows %d to %d (the launcher's 13 to 26, %d lower)", clock.x0, clock.y0,
          clock.y1, STATUS_Y);
    CHECK(right.n > 100 && right.x1 <= SCREEN - 32 && right.x1 >= SCREEN - 36, "the battery drawn up to x %d", right.x1);
    CHECK(at(s, 240, STATUS_Y + 20) == COLOR_SURFACE, "nothing between the clock and the battery");
    CHECK(clock.y1 < VOLUME_Y - SLIDER_HIT_PAD && right.y1 < VOLUME_Y - SLIDER_HIT_PAD,
          "the row ends above the volume slider (rows to %d, the slider's touch from %d)", std::max(clock.y1, right.y1),
          VOLUME_Y - SLIDER_HIT_PAD);
    CHECK(at(s, TRACK_X + 200, VOLUME_Y + TRACK_H / 2) == COLOR_FILL && at(s, GRABBER_X + 4, GRABBER_Y + 3) == COLOR_GRABBER,
          "the sliders and the grabber where they were");

    // Clear of the rounded corners in every state: the widest clock and battery, charging and not.
    int worst = 1000;
    bool clear = true;
    for (int minutes : {0, 10 * 60 + 58, 22 * 60 + 58, 23 * 60 + 59}) {
        for (int pct : {1, 8, 48, 100}) {
            for (bool chg : {false, true}) {
                std::vector<uint16_t> t = painted(open_sheet(minutes, pct, chg), art);
                Ink k = status_ink(t, 0, SCREEN);
                clear = clear && k.clear;
                worst = std::min(worst, k.worst);
            }
        }
    }
    CHECK(clear, "every pixel of the row at least 4 px inside the glass's rounded corners (least room %d px)", worst);
    // The launcher's own rows (STATUS_Y 0) would not be: its clock starts on the glass's edge.
    CHECK(visible_x(13.0f) > 32.0f, "the launcher's clock row at 13 px is cut at x %.1f", visible_x(13.0f));

    // The battery icon: the level, or the charge icon on USB power; no percentage without a battery.
    auto icon_differs = [&](const PaintState &a, const PaintState &b) {
        std::vector<uint16_t> pa = painted(a, art), pb = painted(b, art);
        int n = 0;
        for (int y = l.icon_y; y < l.icon_y + BATTERY_ICON; y++) {
            for (int x = l.icon_x; x < l.icon_x + BATTERY_ICON; x++) {
                n += (at(pa, x, y) != at(pb, x, y)) ? 1 : 0;
            }
        }
        return n;
    };
    CHECK(icon_differs(open_sheet(0, 77, false), open_sheet(0, 77, true)) > 20, "charging: the charge icon");
    CHECK(icon_differs(open_sheet(0, 77, false), open_sheet(0, 20, false)) > 20, "20 %%: a lower level than 77 %%");
    CHECK(icon_differs(open_sheet(0, 77, false), open_sheet(0, 99, false)) == 0, "77 and 99 %%: the same top level");
    std::vector<uint16_t> nolabel = painted(open_sheet(0, 77, false, false), art);
    Ink nl = status_ink(nolabel, SCREEN / 2, l.icon_x);
    CHECK(nl.n == 0, "without a battery: the icon only, no percentage");
    Ink wl = status_ink(s, SCREEN / 2, l.icon_x);
    CHECK(wl.n > 50 && wl.x1 < l.icon_x - 2, "with one: the percentage left of the icon");
    bool full_charge = false;
    for (int i = 0; i < BATTERY_ICON * BATTERY_ICON; i++) {
        full_charge = full_charge || (art.battery[4][i] > 200);
    }
    CHECK(full_charge, "the charge image scaled to a solid mask");

    // A strip of rows and columns through the row matches the whole screen.
    std::vector<uint16_t> part((size_t)50 * 230, swap16(APP));
    paint(part.data(), 250, 0, 230, 50, st, art);
    bool same = true;
    for (int r = 0; r < 50; r++) {
        for (int c = 0; c < 230; c++) {
            same = same && (part[(size_t)r * 230 + c] == s[(size_t)r * SCREEN + 250 + c]);
        }
    }
    CHECK(same, "a strip through the status row matches the whole screen");

    // While it is open only the status row is sent again when the time or the battery changes.
    PaintState later = st;
    later.clock += 1;
    CHECK(repaint_rows(st, later) == STATUS_Y + STATUS_H && STATUS_Y + STATUS_H == 48, "a new minute: rows 0 to 47");
    later = st;
    later.charging = true;
    later.battery = 78;
    CHECK(repaint_rows(st, later) == 48, "the battery: the same rows");
    later = st;
    later.volume = 65;
    CHECK(repaint_rows(st, later) == SHEET_H, "a slider: the sheet's rows, as before");
    later.clock += 1;
    CHECK(repaint_rows(st, later) == SHEET_H, "a slider and the time: the sheet's rows");
    later = st;
    later.keep = 20;
    CHECK(repaint_rows(st, later) == SCREEN, "the dim: every row, as before");
    PaintState half = st;
    half.edge = 200;
    later = half;
    later.clock += 1;
    CHECK(repaint_rows(half, later) == 16, "part way down: the row's rows on screen (to %d)", repaint_rows(half, later));
    half.edge = 20;
    later = half;
    later.clock += 1;
    CHECK(repaint_rows(half, later) == 0, "the row still above the screen: none");
    PaintState moved = st;
    moved.edge = 150;
    moved.clock += 1;
    CHECK(repaint_rows(st, moved) == SHEET_H, "the sheet moved: its rows then and now");

    if (out_dir != nullptr) {
        std::string dir(out_dir);
        CHECK(write_sheet_png(dir + "/control_panel_sheet.png", open_sheet(23 * 60 + 14, 77, false), art),
              "wrote %s/control_panel_sheet.png", out_dir);
        CHECK(write_sheet_png(dir + "/control_panel_sheet_charging.png", open_sheet(9 * 60 + 41, 100, true), art),
              "wrote %s/control_panel_sheet_charging.png", out_dir);
    }
}

int main(int argc, char **argv)
{
    const char *out_dir = (argc > 1) ? argv[1] : nullptr;
    test_start_zone();
    test_slop_and_follow();
    test_half_way();
    test_flicks();
    test_close_cases();
    test_blocked();
    test_sliders();
    test_levels_and_saving();
    test_volume_formula();
    test_keys();
    test_dim_and_clock();
    test_send_plan();
    test_tick_plan();
    test_paint_fast();
    test_frames_per_move();
    bench_paint();
    test_darken_row();
    test_paint();
    test_status_text();
    test_status_row(out_dir);
    test_wiring();
    if (s_failures != 0) {
        printf("control panel: %d check(s) failed\n", s_failures);
        return 1;
    }
    printf("ok   control panel: the pull from the top, the sheet, the sliders and saving, the volume, the keys, the "
           "look, the status row (time and battery), the pauses and the wiring\n");
    return 0;
}
