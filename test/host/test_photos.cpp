// The Photos app (launcher name "Album Clock"): the shuffle and its history, the 30 second timer, the plain
// cut to the next photo, the date title from the file name, the clock and title text (the
// same fonts, opacities, shadow and places as Aerials Clock), and the lent frame buffers. With a folder
// given, it also renders the screen in each display mode (clock and title, clock only, title only, nothing)
// over a made up picture and saves them there as photos_*.png, the analog clock at 10:10:30, 10:41:15, 3:00:45, 10:49, 10:50 and 11:58 too. The text is drawn from the real Aerials font
// files the way LVGL places a label's glyphs.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <vector>
#include <zlib.h>
#include "lvgl.h"
#include "aerials_analog.hpp"
#include "aerials_text.hpp"
#include "aerials_text_fonts.hpp"
#include "frame_pool.hpp"
#include "photos_cut.hpp"
#include "photos_date.hpp"
#include "photos_layout.hpp"
#include "photos_order.hpp"
#include "photos_timing.hpp"
#include "photos_still.hpp"
#include "still_frame.hpp"

using namespace esp_brookesia::apps::photos;
using namespace esp_brookesia::apps::aerials;

static int s_failures = 0;

#define CHECK(cond, ...) do { if (!(cond)) { s_failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static std::string read_file(const char *path)
{
    std::ifstream f(path);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

// One RGB565 pixel: a over b at opa (0..255), as LVGL mixes a label over the screen. For the host render.
static uint16_t mix565(uint16_t top, uint16_t bottom, uint8_t opa)
{
    int r = (((top >> 11) & 0x1F) * opa + ((bottom >> 11) & 0x1F) * (255 - opa) + 127) / 255;
    int g = (((top >> 5) & 0x3F) * opa + ((bottom >> 5) & 0x3F) * (255 - opa) + 127) / 255;
    int b = ((top & 0x1F) * opa + (bottom & 0x1F) * (255 - opa) + 127) / 255;
    return (uint16_t)((r << 11) | (g << 5) | b);
}

static int text_width(const lv_font_t &font, const char *text);

/* ---------- order ---------- */

static void test_every_photo_once_per_round()
{
    const size_t sizes[] = {1, 2, 3, 7, 50, 333};
    for (size_t n : sizes) {
        for (uint32_t seed = 1; seed < 30; seed++) {
            PhotoOrder<> order(seed);
            order.reset(n);
            for (int round = 0; round < 5; round++) {
                std::set<int> seen;
                for (size_t i = 0; i < n; i++) {
                    int v = order.next();
                    CHECK(v >= 0 && v < (int)n, "n %zu seed %u: index %d out of range", n, seed, v);
                    CHECK(seen.count(v) == 0, "n %zu seed %u round %d: photo %d repeated before all %zu showed", n,
                          seed, round, v, n);
                    seen.insert(v);
                }
                CHECK(seen.size() == n, "n %zu seed %u round %d: %zu distinct of %zu", n, seed, round, seen.size(), n);
            }
        }
    }
    printf("ok   every round shows each photo once before any repeats\n");
}

static void test_new_round_does_not_start_with_last()
{
    int checked = 0;
    for (size_t n = 2; n < 12; n++) {
        for (uint32_t seed = 1; seed < 200; seed++) {
            PhotoOrder<> order(seed);
            order.reset(n);
            int last = -1;
            for (int round = 0; round < 8; round++) {
                for (size_t i = 0; i < n; i++) {
                    int v = order.next();
                    if (i == 0 && last >= 0) {
                        CHECK(v != last, "n %zu seed %u: round %d starts with %d, the photo that just showed", n, seed,
                              round, v);
                        checked++;
                    }
                    last = v;
                }
            }
        }
    }
    printf("ok   a new shuffle never starts with the photo that just showed (%d round changes)\n", checked);
}

static void test_previous_retraces_history()
{
    for (uint32_t seed = 1; seed < 20; seed++) {
        PhotoOrder<> order(seed);
        order.reset(9);
        std::vector<int> shown;
        for (int i = 0; i < 25; i++) {
            shown.push_back(order.next());
        }
        // Back through every photo in the order they showed, newest first.
        for (int i = (int)shown.size() - 2; i >= 0; i--) {
            int v = order.prev();
            CHECK(v == shown[(size_t)i], "seed %u: previous gave %d, history has %d at %d", seed, v, shown[(size_t)i], i);
            CHECK(order.current() == v, "seed %u: current %d after previous %d", seed, order.current(), v);
        }
        // At the oldest it stays.
        CHECK(order.prev() == shown[0], "seed %u: previous at the oldest moved", seed);
        // Next walks forward through the same history.
        for (size_t i = 1; i < shown.size(); i++) {
            int v = order.next();
            CHECK(v == shown[i], "seed %u: next after previous gave %d, history has %d at %zu", seed, v, shown[i], i);
        }
        // Then new photos again, still with no repeat inside the round in progress.
        int fresh = order.next();
        CHECK(fresh >= 0 && fresh < 9, "seed %u: new photo %d", seed, fresh);
    }
    PhotoOrder<> empty;
    empty.reset(0);
    CHECK(empty.next() == -1 && empty.prev() == -1 && empty.peek_next() == -1, "an empty folder gives -1");
    PhotoOrder<> fresh(5);
    fresh.reset(4);
    int first = fresh.prev();
    CHECK(first >= 0 && fresh.current() == first, "previous before any photo shows the first one");
    printf("ok   previous goes back through the history in order and next walks forward through it again\n");
}

static void test_peek_matches_next()
{
    for (uint32_t seed = 1; seed < 50; seed++) {
        PhotoOrder<> order(seed);
        order.reset(6);
        uint32_t r = seed * 2654435761u;
        for (int step = 0; step < 300; step++) {
            r = r * 1664525u + 1013904223u;
            if ((r >> 28) < 4) {
                int want = order.peek_prev();
                int got = order.prev();
                CHECK((want == -1) || (want == got), "seed %u step %d: peek_prev %d, prev %d", seed, step, want, got);
            } else {
                int want = order.peek_next();
                int got = order.next();
                CHECK(want == got, "seed %u step %d: peek_next %d, next %d", seed, step, want, got);
            }
        }
    }
    printf("ok   the photo decoded ahead (peek) is the one next and previous then show\n");
}

static void test_history_cap()
{
    PhotoOrder<> order(3);
    order.reset(40);
    const size_t total = PhotoOrder<>::MAX_HISTORY + 120;
    std::vector<int> shown;
    for (size_t i = 0; i < total; i++) {
        shown.push_back(order.next());
    }
    size_t steps = 0;
    int v = order.current();
    while (steps < PhotoOrder<>::MAX_HISTORY + 10) {
        int p = order.prev();
        if (p == v && steps > 0) {
            break;
        }
        v = p;
        steps++;
        CHECK(v == shown[total - 1 - steps], "history step %zu: %d, expected %d", steps, v, shown[total - 1 - steps]);
    }
    CHECK(steps == PhotoOrder<>::MAX_HISTORY - 1, "previous went back %zu steps, the history keeps %zu", steps,
          PhotoOrder<>::MAX_HISTORY);
    printf("ok   the history keeps the last %zu photos\n", PhotoOrder<>::MAX_HISTORY);
}

/* ---------- timing and the cut ---------- */

static void test_slide_timer()
{
    const int64_t BASE = 1800000000000LL;  // a multiple of 30000, so BASE is exactly at :00
    CHECK(BASE % 30000 == 0, "test base is not on a boundary");
    const uint32_t starts[] = {0, 12345, 0xFFFFFF00u};  // the last wraps past 2^32 during the hold
    for (uint32_t t0 : starts) {
        SlideTimer t;
        CHECK(!t.advance_due(t0) && !t.preload_due(t0), "a stopped timer is never due");

        // Time set, photo appeared 12 s after :00: due at :30, 18 s later; decode ahead 10 s before that.
        t.shown(t0, BASE + 12000);
        CHECK(t.hold_ms() == 18000, "hold %u ms, expected 18000 to :30", t.hold_ms());
        CHECK(!t.advance_due(t0 + 17999), "t0 %u: due before :30", t0);
        CHECK(t.advance_due(t0 + 18000), "t0 %u: not due at :30", t0);
        CHECK(!t.preload_due(t0 + 7999) && t.preload_due(t0 + 8000), "t0 %u: decode ahead is not 10 s before :30", t0);

        // Appeared 5 s after :30: due at :00 (25 s later).
        t.shown(t0, BASE + 35000);
        CHECK(t.hold_ms() == 25000, "hold %u ms, expected 25000 to :00", t.hold_ms());

        // Appeared at exactly :00 (the change itself): the next boundary is :30, a full 30 s.
        t.shown(t0, BASE);
        CHECK(t.hold_ms() == 30000, "hold %u ms from :00, expected 30000", t.hold_ms());
        // A hair before the boundary (clock jitter): never a photo of a few ms.
        t.shown(t0, BASE + 29998);
        CHECK(t.hold_ms() == 30000 + 2, "hold %u ms just before :30, expected the one after", t.hold_ms());

        // Time not set (year before 2024, or unknown): 30 s from when the photo appeared.
        t.shown(t0, -1);
        CHECK(t.hold_ms() == 30000, "unset time: hold %u, expected 30000", t.hold_ms());
        t.shown(t0, 1600000000000LL + 12000);
        CHECK(t.hold_ms() == 30000, "year 2020: hold %u, expected the fallback 30000", t.hold_ms());
        CHECK(!t.advance_due(t0 + 29999) && t.advance_due(t0 + 30000), "t0 %u: fallback is not 30 s", t0);
        CHECK(t.preload_due(t0 + 20000) && !t.preload_due(t0 + 19999), "t0 %u: fallback decode ahead", t0);

        // A manual change 20 s before the boundary keeps it; 9.999 s before skips it; exactly 10 s keeps it.
        t.shown(t0, BASE + 10000, true);
        CHECK(t.hold_ms() == 20000, "manual, 20 s before :30: hold %u", t.hold_ms());
        t.shown(t0, BASE + 20000, true);
        CHECK(t.hold_ms() == 10000, "manual, 10 s before :30: hold %u, expected 10000", t.hold_ms());
        t.shown(t0, BASE + 20001, true);
        CHECK(t.hold_ms() == 39999, "manual, 9.999 s before :30: hold %u, expected 39999 (skip :30)", t.hold_ms());
        t.shown(t0, BASE + 29000, true);
        CHECK(t.hold_ms() == 31000, "manual, 1 s before :30: hold %u, expected 31000 (:00 after)", t.hold_ms());
        // The same moment, not manual, keeps the near boundary.
        t.shown(t0, BASE + 29000, false);
        CHECK(t.hold_ms() == 1000, "automatic, 1 s before :30: hold %u, expected 1000", t.hold_ms());

        t.stop();
        CHECK(!t.advance_due(t0 + 60000), "t0 %u: a stopped timer is due", t0);
    }
    CHECK(HOLD_MS == 30000, "period %u ms, not 30 seconds", HOLD_MS);
    CHECK(PRELOAD_LEAD_MS == 10000, "decode ahead %u ms, expected 10 s", PRELOAD_LEAD_MS);

    // The app's loop, ticking every 100 ms for 5 minutes from a start near the tick's wrap, with the wall clock
    // starting 7.3 s after :00: changes land exactly at :30, :00, :30 ... (22.7 s, then every 30 s), each one
    // decoded ahead once, 10 s before.
    PhotoOrder<> order(7);
    order.reset(4);
    SlideTimer slide;
    uint32_t tick0 = 0xFFF00000u;
    int64_t wall0 = BASE + 7300;
    std::vector<uint32_t> changes;
    std::vector<uint32_t> preload_at;
    bool preload_done = false;
    order.next();
    slide.shown(tick0, wall0);
    for (uint32_t ms = 0; ms <= 5u * 60 * 1000; ms += 100) {
        uint32_t now = tick0 + ms;
        if (slide.advance_due(now)) {
            order.next();
            slide.shown(now, wall0 + ms);
            preload_done = false;
            changes.push_back(ms);
        } else if (!preload_done && slide.preload_due(now)) {
            order.peek_next();
            preload_done = true;
            preload_at.push_back(ms);
        }
    }
    CHECK(changes.size() == 10, "%zu changes in 5 minutes, expected 10", changes.size());
    for (size_t i = 0; i < changes.size(); i++) {
        uint32_t want = 22700u + (uint32_t)i * 30000u;
        CHECK(((wall0 + changes[i]) % 30000) == 0, "change %zu at wall :%u, not on :00 or :30", i, (unsigned)((wall0 + changes[i]) % 30000));
        CHECK(changes[i] == want, "change %zu at %u ms, expected %u", i, changes[i], want);
    }
    CHECK(preload_at.size() == 10, "%zu decodes ahead, expected 10", preload_at.size());
    for (size_t i = 0; i < preload_at.size() && i < changes.size(); i++) {
        CHECK(preload_at[i] == changes[i] - 10000, "decode %zu at %u ms, expected %u", i, preload_at[i], changes[i] - 10000);
    }
    printf("ok   photos change at :00 and :30 by the wall clock (30 s without it, a manual change skips a boundary under 10 s), decoded 10 s ahead, across the tick's wrap\n");
}

// The next photo replaces the one on screen in one step: after cut_to the new layer is the only one shown,
// at full opacity, with no state in between. A fade coming back would need more than this one step.
static void test_cut()
{
    Layers l;
    CHECK(l.front == -1 && !l.visible[0] && !l.visible[1], "nothing shows before the first photo");
    int first = back_layer(l);
    l = cut_to(l, first);
    CHECK(l.front == first && l.visible[first] && !l.visible[1 - first], "the first photo shows alone");
    for (int n = 0; n < 6; n++) {
        int old = l.front;
        int next = back_layer(l);
        CHECK(next != old, "step %d: the next photo goes into the layer on screen", n);
        // The decode ahead goes into the hidden layer and changes nothing on screen.
        CHECK(!l.visible[next], "step %d: the decode ahead layer is visible", n);
        Layers after = cut_to(l, next);
        CHECK(after.front == next && after.visible[next] && !after.visible[old],
              "step %d: after one call the new photo is not the only one shown", n);
        l = after;
    }
    l = hide_all(l);
    CHECK(l.front == -1 && !l.visible[0] && !l.visible[1], "a message hides both layers");

    // The app keeps no fade: no fade timer, no opacity on the photo layers, no fade times.
    std::string app = read_file("../../components/brookesia_app_photos/esp_brookesia_app_photos.cpp");
    std::string timing = read_file("../../components/brookesia_app_photos/photos_timing.hpp");
    CHECK(!app.empty() && !timing.empty(), "could not read the Photos sources");
    std::regex fade("fade|image_opa|FADE", std::regex::icase);
    CHECK(!std::regex_search(app, fade), "the Photos app fades again");
    CHECK(!std::regex_search(timing, fade), "photos_timing.hpp has fade times again");
    CHECK(app.find("cut_to(") != std::string::npos, "the Photos app does not switch with cut_to");
    printf("ok   the next photo and its title replace the one on screen in one step, with no fade\n");
}

/* ---------- date title ---------- */

static std::string title(const char *name)
{
    char buf[40];
    title_from_name(name, buf, sizeof(buf));
    return buf;
}

static void test_dates()
{
    struct Case {
        const char *name;
        const char *want;
    } cases[] = {
        {"20230803_ab12.jpg", "August 3, 2023"},
        {"20231225_x.JPG", "December 25, 2023"},
        {"19990101_old.jpg", "January 1, 1999"},
        {"20240229_leap.jpg", "February 29, 2024"},
        {"20000229_leap.jpg", "February 29, 2000"},
        {"20230803.jpg", "August 3, 2023"},
        {"20230803", "August 3, 2023"},
        {"20230229_x.jpg", ""},
        {"19000229_x.jpg", ""},
        {"20231301_x.jpg", ""},
        {"20230001_x.jpg", ""},
        {"20230800_x.jpg", ""},
        {"20230431_x.jpg", ""},
        {"18991231_x.jpg", ""},
        {"21000101_x.jpg", ""},
        {"202308031.jpg", ""},
        {"2023080_x.jpg", ""},
        {"IMG_1234.jpg", ""},
        {"2023-08-03_x.jpg", ""},
        {"", ""},
    };
    for (const Case &c : cases) {
        std::string got = title(c.name);
        CHECK(got == c.want, "%s: \"%s\", expected \"%s\"", c.name, got.c_str(), c.want);
    }
    PhotoDate d = {};
    CHECK(date_from_name("20230803_ab12.jpg", &d) && d.year == 2023 && d.month == 8 && d.day == 3, "fields");
    CHECK(!date_from_name(nullptr, &d), "no name");
    printf("ok   the title is the date from YYYYMMDD_ at the start of the name (\"August 3, 2023\"), or none\n");
}

/* ---------- layout ---------- */

// The text both apps draw, from aerials_text.hpp: the fonts and opacities Sandy chose, and the places as
// Aerials Clock worked them out before the two shared one header (its label alignment in its overlay boxes).
static void test_text_style()
{
    struct Want {
        TextRole role;
        const lv_font_t *font;
        int opa;
        const char *name;
    } want[] = {
        {TextRole::CORNER_TIME, &aerials_font_clock_80, 199, "corner time"},
        {TextRole::CORNER_AMPM, &aerials_font_26, 153, "corner AM/PM"},
        {TextRole::CORNER_DATE, &aerials_font_26, 153, "corner date"},
        {TextRole::CENTER_TIME, &aerials_font_clock_160, 255, "center time"},
        {TextRole::CENTER_AMPM, &aerials_font_32, 204, "center AM/PM"},
        {TextRole::CENTER_DATE, &aerials_font_32, 204, "center date"},
        {TextRole::TITLE, &aerials_font_26, 199, "title"},
        {TextRole::PLACE, &aerials_font_20, 153, "place"},
    };
    for (const Want &w : want) {
        CHECK(text_font(w.role) == w.font, "%s: another font", w.name);
        CHECK(text_style(w.role).opa == w.opa, "%s: opacity %d, expected %d", w.name, text_style(w.role).opa, w.opa);
    }
    CHECK(OPA_SHADOW == 96 && SHADOW_DX == 1 && SHADOW_DY == 2 && TEXT_COLOR == 0xFFFFFF && SHADOW_COLOR == 0,
          "the shadow changed");
    CHECK(TEXT_MARGIN == 24, "margin %d", TEXT_MARGIN);

    const char *times[] = {"9:41", "12:59", "1:05", "10:10"};
    const char *ampms[] = {"AM", "PM"};
    for (const char *hm : times) {
        for (const char *ampm : ampms) {
            const char *short_date = "Wed, Dec 2";
            const char *long_date = "Wednesday, Dec 2";
            // Corner: labels right aligned 24 px in from the right of a box at x 160, y 0.
            const lv_font_t &big = aerials_font_clock_80;
            const lv_font_t &small = aerials_font_26;
            int clock_top = 24 - 21;
            int baseline = clock_top + (big.line_height - big.base_line);
            int ampm_w = text_width(small, ampm);
            int hm_w = text_width(big, hm);
            int date_w = text_width(small, short_date);
            CornerClock c = corner_clock(text_metrics(TextRole::CORNER_TIME), text_metrics(TextRole::CORNER_AMPM),
                                         hm_w, ampm_w, date_w);
            CHECK(c.ampm.x == 456 - ampm_w && c.ampm.y == baseline - (small.line_height - small.base_line),
                  "%s %s: corner AM/PM at (%d, %d)", hm, ampm, c.ampm.x, c.ampm.y);
            CHECK(c.time.x == 456 - ampm_w - 5 - hm_w && c.time.y == clock_top, "%s %s: corner time at (%d, %d)", hm,
                  ampm, c.time.x, c.time.y);
            CHECK(c.date.x == 456 - date_w && c.date.y == baseline + 12, "%s: corner date at (%d, %d)", hm, c.date.x,
                  c.date.y);
            // Center: a 480 x 200 box at y 140, the digits' label top at 10 - 44 in it, AM/PM 6 px after the
            // time, both centered together, the date centered 14 px under the baseline.
            const lv_font_t &cbig = aerials_font_clock_160;
            const lv_font_t &csmall = aerials_font_32;
            int top = 140 + 10 - 44;
            int cbase = top + (cbig.line_height - cbig.base_line);
            int chm_w = text_width(cbig, hm);
            int campm_w = text_width(csmall, ampm);
            int cdate_w = text_width(csmall, long_date);
            int left = (480 - (chm_w + 6 + campm_w)) / 2;
            CenterClock m = center_clock(text_metrics(TextRole::CENTER_TIME), text_metrics(TextRole::CENTER_AMPM),
                                         chm_w, campm_w, cdate_w);
            CHECK(m.time.x == left && m.time.y == top, "%s %s: center time at (%d, %d)", hm, ampm, m.time.x, m.time.y);
            CHECK(m.ampm.x == left + chm_w + 6 && m.ampm.y == cbase - (csmall.line_height - csmall.base_line),
                  "%s %s: center AM/PM at (%d, %d)", hm, ampm, m.ampm.x, m.ampm.y);
            CHECK(m.date.x == (480 - cdate_w) / 2 && m.date.y == cbase + 14, "%s: center date at (%d, %d)", hm,
                  m.date.x, m.date.y);
        }
    }
    // The title alone: bottom left, 24 px in.
    Spot at = title_spot(text_metrics(TextRole::TITLE));
    CHECK(at.x == 24 && at.y == 480 - 24 - (int)aerials_font_26.line_height, "title at (%d, %d)", at.x, at.y);

    // Both apps take every font, opacity and place from the shared header and keep none of their own.
    const char *sources[] = {
        "../../components/brookesia_app_aerials/esp_brookesia_app_aerials.cpp",
        "../../components/brookesia_app_photos/esp_brookesia_app_photos.cpp",
        "../../components/brookesia_app_photos/photos_layout.hpp",
    };
    std::regex own_opa("\\bOPA_(78|60|65|80|SHADOW)\\b\\s*=");
    std::regex own_font("LV_FONT_DECLARE\\(aerials_font_");
    std::regex literal_opa("text_opa\\([^,]*,\\s*[0-9]");
    for (const char *path : sources) {
        std::string src = read_file(path);
        CHECK(!src.empty(), "could not read %s", path);
        CHECK(!std::regex_search(src, own_opa), "%s keeps an opacity of its own", path);
        CHECK(!std::regex_search(src, own_font), "%s declares the fonts itself", path);
        CHECK(!std::regex_search(src, literal_opa), "%s sets a text opacity by number", path);
    }
    for (int i = 0; i < 2; i++) {
        std::string src = read_file(sources[i]);
        CHECK(src.find("#include \"aerials_text.hpp\"") != std::string::npos, "%s does not read aerials_text.hpp",
              sources[i]);
        CHECK(src.find("corner_clock(") != std::string::npos && src.find("center_clock(") != std::string::npos &&
              src.find("title_spot(") != std::string::npos, "%s places its text another way", sources[i]);
    }
    printf("ok   Aerials Clock and Album Clock draw the clock, date and title with the same fonts, opacities, "
           "shadow and places (center time 100%%, center AM/PM and date 80%%)\n");
}

static void test_visible()
{
    struct Case {
        bool clock, title, valid, date;
        Visible want;
    } cases[] = {
        {true, true, true, true, {true, false, true}},
        {true, true, true, false, {true, false, false}},
        {true, false, true, true, {false, true, false}},
        {false, true, true, true, {false, false, true}},
        {false, true, true, false, {false, false, false}},
        {false, false, true, true, {false, false, false}},
        {true, true, false, true, {false, false, true}},
        {true, false, false, true, {false, false, false}},
    };
    for (const Case &c : cases) {
        Visible v = visible_for(c.clock, c.title, c.valid, c.date);
        CHECK(v.corner_clock == c.want.corner_clock && v.center_clock == c.want.center_clock && v.title == c.want.title,
              "clock %d title %d valid %d date %d: corner %d center %d title %d", c.clock, c.title, c.valid, c.date,
              v.corner_clock, v.center_clock, v.title);
    }
    printf("ok   the middle key's modes: clock in the corner with the date title, center clock, title only, nothing\n");
}

/* ---------- lent buffers ---------- */

static void test_lent_buffers()
{
    using Pool = esp_brookesia::apps::video::FramePool<4, 2>;
    Pool pool;
    int allocs = 0;
    std::vector<void *> blocks;
    auto alloc = [&](size_t bytes, size_t) {
        allocs++;
        void *p = malloc(bytes);
        blocks.push_back(p);
        return p;
    };
    CHECK(pool.reserve(alloc, 128 * 1024, 480 * 480 * 2), "reserve");
    uint16_t *f0 = pool.out(0);
    uint16_t *f1 = pool.out(1);
    for (int i = 0; i < 20; i++) {
        // Photos opens: it borrows the pool; a video cannot start meanwhile.
        CHECK(pool.acquire(), "open %d: Photos could not borrow the buffers", i);
        CHECK(!pool.acquire(), "open %d: a video started while Photos holds the buffers", i);
        CHECK(pool.out(0) == f0 && pool.out(1) == f1, "open %d: other frames", i);
        // Photos closes: they go back, and Aerials or the Timer can play.
        pool.release();
        CHECK(pool.acquire(), "open %d: the player could not get the buffers after Photos closed", i);
        pool.release();
        pool.reserve(alloc, 128 * 1024, 480 * 480 * 2);
    }
    CHECK(allocs == 6, "%d allocations over 20 opens, expected the 6 made once", allocs);
    CHECK(pool.out_bytes() >= (size_t)SCREEN * SCREEN * 2, "a frame holds a full photo");
    for (void *p : blocks) {
        free(p);
    }
    printf("ok   Photos borrows the video frames kept from boot and gives them back on close (no new blocks)\n");
}

/* ---------- render ---------- */

struct Glyph {
    int adv;  // whole pixels, rounded per glyph as LVGL does
    int box_w, box_h, ofs_x, ofs_y;
    const uint8_t *bits;
};

static bool glyph(const lv_font_t &font, char c, Glyph *g)
{
    const lv_font_fmt_txt_dsc_t *fd = (const lv_font_fmt_txt_dsc_t *)font.dsc;
    unsigned cp = (unsigned char)c;
    for (int i = 0; i < fd->cmap_num; i++) {
        const lv_font_fmt_txt_cmap_t &cm = fd->cmaps[i];
        if (cp >= cm.range_start && cp < cm.range_start + cm.range_length) {
            const lv_font_fmt_txt_glyph_dsc_t &gd = fd->glyph_dsc[cm.glyph_id_start + (cp - cm.range_start)];
            g->adv = (int)((gd.adv_w + 8) >> 4);
            g->box_w = gd.box_w;
            g->box_h = gd.box_h;
            g->ofs_x = gd.ofs_x;
            g->ofs_y = gd.ofs_y;
            g->bits = fd->glyph_bitmap + gd.bitmap_index;
            return true;
        }
    }
    return false;
}

static int text_width(const lv_font_t &font, const char *text)
{
    int w = 0;
    for (const char *p = text; *p; p++) {
        Glyph g;
        if (glyph(font, *p, &g)) {
            w += g.adv;
        }
    }
    return w;
}

struct Screen {
    std::vector<uint16_t> px = std::vector<uint16_t>((size_t)SCREEN * SCREEN);
    std::vector<uint8_t> text = std::vector<uint8_t>((size_t)SCREEN * SCREEN);  // where text or shadow drew
};

// LVGL's label drawing: each glyph's box at the pen plus ofs_x, its bottom ofs_y above the baseline, which
// sits line_height - base_line under the label's top; 4 bit coverage times the label's opacity.
static void draw_label(Screen &s, const lv_font_t &font, const char *text, int x, int y, uint16_t color, uint8_t opa)
{
    int pen = x;
    for (const char *p = text; *p; p++) {
        Glyph g;
        if (!glyph(font, *p, &g)) {
            continue;
        }
        int gx = pen + g.ofs_x;
        int gy = y + (int)(font.line_height - font.base_line) - g.box_h - g.ofs_y;
        for (int row = 0; row < g.box_h; row++) {
            for (int col = 0; col < g.box_w; col++) {
                int sx = gx + col;
                int sy = gy + row;
                if (sx < 0 || sx >= SCREEN || sy < 0 || sy >= SCREEN) {
                    continue;
                }
                size_t i = (size_t)row * g.box_w + col;
                int nib = (g.bits[i / 2] >> ((i & 1) ? 0 : 4)) & 0x0F;
                if (nib == 0) {
                    continue;
                }
                int a = nib * 17 * opa / 255;
                uint16_t &d = s.px[(size_t)sy * SCREEN + sx];
                d = mix565(color, d, (uint8_t)a);
                s.text[(size_t)sy * SCREEN + sx] = 1;
            }
        }
        pen += g.adv;
    }
}

static void draw_shadowed(Screen &s, TextRole role, const char *text, Spot at)
{
    const lv_font_t &font = *text_font(role);
    draw_label(s, font, text, at.x + SHADOW_DX, at.y + SHADOW_DY, 0x0000, OPA_SHADOW);
    draw_label(s, font, text, at.x, at.y, 0xFFFF, text_style(role).opa);
}

// A made up photo (no real photo goes into the repo): a sky, a sun and two hills. Light near the top
// right, so the corner clock's shadow matters.
static void make_photo(std::vector<uint16_t> &px, int variant)
{
    for (int y = 0; y < SCREEN; y++) {
        for (int x = 0; x < SCREEN; x++) {
            float t = y / (float)SCREEN;
            int r = (int)(90 + 150 * t);
            int g = (int)(150 + 80 * t);
            int b = (int)(235 - 60 * t);
            if (variant == 1) {
                r = (int)(240 - 40 * t);
                g = (int)(150 + 30 * t);
                b = (int)(90 + 40 * t);
            }
            int dx = x - 340;
            int dy = y - 150;
            if (dx * dx + dy * dy < 45 * 45) {
                r = 255;
                g = 235;
                b = 170;
            }
            int hill1 = 330 + (int)(50 * __builtin_sinf(x / 70.0f));
            int hill2 = 380 + (int)(30 * __builtin_sinf(x / 45.0f + 1.0f));
            if (y > hill1) {
                r = 60;
                g = 110 - (y - hill1) / 4;
                b = 70;
            }
            if (y > hill2) {
                r = 35;
                g = 75;
                b = 45;
            }
            r = std::clamp(r, 0, 255);
            g = std::clamp(g, 0, 255);
            b = std::clamp(b, 0, 255);
            px[(size_t)y * SCREEN + x] = (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
        }
    }
}

// How far in from the side the glass starts at each distance from the top or bottom edge
// (references/board.md of the waveshare-board skill, from the board's drawing).
static int glass_inset(int d)
{
    static const int D[] = {0, 4, 8, 16, 24, 32, 48, 64, 80};
    static const int IN[] = {95, 54, 42, 29, 20, 14, 6, 2, 0};
    if (d >= 80) {
        return 0;
    }
    for (int i = 0; i < 8; i++) {
        if (d >= D[i] && d < D[i + 1]) {
            return IN[i] + (IN[i + 1] - IN[i]) * (d - D[i]) / (D[i + 1] - D[i]);
        }
    }
    return 0;
}

static bool on_glass(int x, int y)
{
    int d = std::min(y, SCREEN - 1 - y);
    int in = glass_inset(d);
    return x >= in && x < SCREEN - in;
}

static bool write_png(const std::string &path, const std::vector<uint8_t> &rgb)
{
    const int w = SCREEN;
    const int h = SCREEN;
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

static void save(const Screen &s, const char *dir, const char *name)
{
    if (dir == nullptr) {
        return;
    }
    std::vector<uint8_t> rgb((size_t)SCREEN * SCREEN * 3);
    for (int y = 0; y < SCREEN; y++) {
        for (int x = 0; x < SCREEN; x++) {
            uint16_t c = s.px[(size_t)y * SCREEN + x];
            uint8_t *o = &rgb[((size_t)y * SCREEN + x) * 3];
            bool glass = on_glass(x, y);
            o[0] = glass ? (uint8_t)(((c >> 11) & 0x1F) * 255 / 31) : 0;
            o[1] = glass ? (uint8_t)(((c >> 5) & 0x3F) * 255 / 63) : 0;
            o[2] = glass ? (uint8_t)((c & 0x1F) * 255 / 31) : 0;
        }
    }
    std::string path = std::string(dir) + "/" + name;
    CHECK(write_png(path, rgb), "wrote %s", path.c_str());
    printf("     saved %s\n", path.c_str());
}

// The screen as the app lays it out: the clock 9:41 AM on Wed, Dec 2, the photo's title August 3, 2023.
static Screen render(bool show_clock, bool show_title, int photo_variant)
{
    Screen s;
    make_photo(s.px, photo_variant);
    const char *hm = "9:41";
    const char *ampm = "AM";
    const char *short_date = "Wed, Dec 2";
    const char *long_date = "Wednesday, Dec 2";
    const char *title_text = "August 3, 2023";
    Visible v = visible_for(show_clock, show_title, true, true);
    if (v.corner_clock) {
        CornerClock c = corner_clock(text_metrics(TextRole::CORNER_TIME), text_metrics(TextRole::CORNER_AMPM),
                                     text_width(*text_font(TextRole::CORNER_TIME), hm),
                                     text_width(*text_font(TextRole::CORNER_AMPM), ampm),
                                     text_width(*text_font(TextRole::CORNER_DATE), short_date));
        draw_shadowed(s, TextRole::CORNER_AMPM, ampm, c.ampm);
        draw_shadowed(s, TextRole::CORNER_TIME, hm, c.time);
        draw_shadowed(s, TextRole::CORNER_DATE, short_date, c.date);
    }
    if (v.center_clock) {
        CenterClock c = center_clock(text_metrics(TextRole::CENTER_TIME), text_metrics(TextRole::CENTER_AMPM),
                                     text_width(*text_font(TextRole::CENTER_TIME), hm),
                                     text_width(*text_font(TextRole::CENTER_AMPM), ampm),
                                     text_width(*text_font(TextRole::CENTER_DATE), long_date));
        draw_shadowed(s, TextRole::CENTER_TIME, hm, c.time);
        draw_shadowed(s, TextRole::CENTER_AMPM, ampm, c.ampm);
        draw_shadowed(s, TextRole::CENTER_DATE, long_date, c.date);
    }
    if (v.title) {
        draw_shadowed(s, TextRole::TITLE, title_text, title_spot(text_metrics(TextRole::TITLE)));
    }
    return s;
}

struct Box {
    int x0 = SCREEN, y0 = SCREEN, x1 = -1, y1 = -1;
    int off_glass = 0;
    int count = 0;
};

static Box text_box(const Screen &s)
{
    Box b;
    for (int y = 0; y < SCREEN; y++) {
        for (int x = 0; x < SCREEN; x++) {
            if (!s.text[(size_t)y * SCREEN + x]) {
                continue;
            }
            b.count++;
            b.x0 = std::min(b.x0, x);
            b.y0 = std::min(b.y0, y);
            b.x1 = std::max(b.x1, x);
            b.y1 = std::max(b.y1, y);
            b.off_glass += on_glass(x, y) ? 0 : 1;
        }
    }
    return b;
}

static void test_render(const char *dir)
{
    Screen both = render(true, true, 0);
    Box b = text_box(both);
    CHECK(b.count > 0 && b.off_glass == 0, "clock and title: %d text pixels off the glass", b.off_glass);
    CHECK(b.x1 <= SCREEN - TEXT_MARGIN + SHADOW_DX && b.y1 <= SCREEN - TEXT_MARGIN + SHADOW_DY + 8,
          "clock and title reach (%d, %d)", b.x1, b.y1);
    // The corner clock is in the top right, the title in the bottom left.
    int top_right = 0;
    int bottom_left = 0;
    int middle = 0;
    for (int y = 0; y < SCREEN; y++) {
        for (int x = 0; x < SCREEN; x++) {
            if (!both.text[(size_t)y * SCREEN + x]) {
                continue;
            }
            top_right += (x > SCREEN / 2 && y < 140) ? 1 : 0;
            bottom_left += (x < SCREEN / 2 && y > SCREEN - 80) ? 1 : 0;
            middle += (y >= 160 && y < 340) ? 1 : 0;
        }
    }
    CHECK(top_right > 0 && bottom_left > 0 && middle == 0, "clock and title: top right %d, bottom left %d, middle %d",
          top_right, bottom_left, middle);
    save(both, dir, "photos_clock_title.png");

    Screen center = render(true, false, 0);
    b = text_box(center);
    CHECK(b.count > 0 && b.off_glass == 0, "center clock: %d text pixels off the glass", b.off_glass);
    CHECK(b.y0 >= CENTER_BAND_Y && b.y1 < CENTER_BAND_Y + CENTER_BAND_H, "center clock spans rows %d to %d, outside its band", b.y0,
          b.y1);
    CHECK(std::abs((b.x0 + b.x1) / 2 - SCREEN / 2) <= 4, "center clock not centered: %d to %d", b.x0, b.x1);
    save(center, dir, "photos_clock_center.png");

    Screen title_only = render(false, true, 0);
    b = text_box(title_only);
    CHECK(b.count > 0 && b.off_glass == 0 && b.y0 > SCREEN - 80 && b.x0 >= TEXT_MARGIN - 2,
          "title only: rows %d to %d, from x %d, %d off the glass", b.y0, b.y1, b.x0, b.off_glass);
    save(title_only, dir, "photos_title_only.png");

    Screen none = render(false, false, 0);
    CHECK(text_box(none).count == 0, "nothing mode drew %d text pixels", text_box(none).count);
    save(none, dir, "photos_no_clock.png");

    printf("ok   the clock and title sit where Aerials puts them, inside the visible glass, in each mode\n");
}

/* ---------- the analog clock ---------- */

static bool analog_lookup(TextFont font, char c, AnalogGlyph *out)
{
    Glyph g;
    if (!glyph(*text_font(font), c, &g)) {
        return false;
    }
    const lv_font_fmt_txt_dsc_t *fd = (const lv_font_fmt_txt_dsc_t *)text_font(font)->dsc;
    unsigned cp = (unsigned char)c;
    for (int i = 0; i < fd->cmap_num; i++) {
        const lv_font_fmt_txt_cmap_t &cm = fd->cmaps[i];
        if (cp >= cm.range_start && cp < cm.range_start + cm.range_length) {
            out->adv_16 = (int)fd->glyph_dsc[cm.glyph_id_start + (cp - cm.range_start)].adv_w;
        }
    }
    out->box_w = g.box_w;
    out->box_h = g.box_h;
    out->ofs_x = g.ofs_x;
    out->ofs_y = g.ofs_y;
    out->bits = g.bits;
    return true;
}

// Puts a finished analog picture (gray and alpha 0..255) over the screen, as LVGL draws an RGB565A8 image.
static void blend_analog(Screen &s, const AnalogBox &b, const std::vector<uint8_t> &gray, const std::vector<uint8_t> &alpha)
{
    for (int row = 0; row < b.h; row++) {
        for (int col = 0; col < b.w; col++) {
            size_t i = (size_t)row * b.w + col;
            if (alpha[i] == 0) {
                continue;
            }
            size_t d = (size_t)(b.y + row) * SCREEN + (b.x + col);
            s.px[d] = mix565(analog_gray565(gray[i]), s.px[d], alpha[i]);
            s.text[d] = 1;
        }
    }
}

static void finish_into(Screen &s, const AnalogBox &b, std::vector<uint8_t> &cov)
{
    std::vector<uint8_t> gray(cov.size()), alpha(cov.size());
    analog_finish(cov.data(), b.w, b.h, [&](int col, int row, int g, int a) {
        gray[(size_t)row * b.w + col] = (uint8_t)g;
        alpha[(size_t)row * b.w + col] = (uint8_t)a;
    });
    blend_analog(s, b, gray, alpha);
}

// The analog mode as both apps draw it: the marks, then the hands and hub, then the seconds hand's bands, over
// the photo.
static AnalogMarks s_marks;

static Screen render_analog(int hour, int minute, int second, int photo_variant)
{
    Screen s;
    make_photo(s.px, photo_variant);
    AnalogFace f = analog_face(hour, minute, second);
    analog_marks(f, analog_lookup, &s_marks);
    for (int p = 0; p < s_marks.count; p++) {
        const AnalogBox &b = s_marks.pic[p].box;
        std::vector<uint8_t> cov((size_t)b.w * b.h);
        analog_mark_coverage(f, s_marks, s_marks.pic[p], cov.data(), analog_lookup);
        finish_into(s, b, cov);
    }
    AnalogBox b = analog_shape_box(f);
    std::vector<uint8_t> cov((size_t)b.w * b.h);
    analog_shape_coverage(f, b, cov.data());
    finish_into(s, b, cov);
    AnalogSeconds sec;
    analog_seconds_bands(f, &sec);
    for (int i = 0; i < sec.count; i++) {
        const AnalogBox &band = sec.band[i];
        std::vector<uint8_t> gray((size_t)band.w * band.h), alpha((size_t)band.w * band.h);
        analog_seconds_pixels(f, band, [&](int col, int row, int g, int a) {
            gray[(size_t)row * band.w + col] = (uint8_t)g;
            alpha[(size_t)row * band.w + col] = (uint8_t)a;
        });
        blend_analog(s, band, gray, alpha);
    }
    return s;
}

static void test_analog_render(const char *dir)
{
    struct Shot {
        int h, m, sec;
        const char *name;
    } shots[] = {{10, 10, 30, "photos_analog_101030.png"}, {10, 41, 15, "photos_analog_104115.png"},
        {3, 0, 45, "photos_analog_030045.png"}, {10, 49, 0, "photos_analog_1049.png"},
        {10, 50, 0, "photos_analog_1050.png"}, {11, 58, 0, "photos_analog_1158.png"}};
    for (const Shot &sh : shots) {
        Screen s = render_analog(sh.h, sh.m, sh.sec, 0);
        Box b = text_box(s);
        CHECK(b.count > 0 && b.off_glass == 0, "%s: %d pixels off the glass", sh.name, b.off_glass);
        save(s, dir, sh.name);
    }
    printf("ok   the analog clock renders inside the visible glass (photos_analog_*.png)\n");
}

/* ---------- the change in one step ---------- */

// A model of LVGL on this board and of the panel. While redraws are not held, a change marks rows dirty;
// LVGL's refresh then draws the dirty rows in its 50 row strips and sends each one as it is drawn (the wipe).
// The still path sends the whole screen in its own blits. The panel records every write in order.
struct PanelWrite {
    bool still;  // from player_show_still, not an LVGL strip
    int y;
    int rows;
};

struct FakeDisplay {
    static constexpr int H = 480;
    static constexpr int W = 480;
    static constexpr int LVGL_STRIP = 50;  // the BSP's buffer_height
    int inv_en = 1;                        // LVGL's inv_en_cnt: dirty areas are recorded while it is above 0
    bool dirty[H] = {};
    bool panel_taken = false;
    bool render_ok = true;
    bool take_ok = true;
    int fail_blit_at = -1;
    int strip_lines = 24;  // the display strip's lines (player_memory.hpp's first choice)
    std::vector<PanelWrite> writes;

    void invalidate(int y, int rows)
    {
        if (inv_en <= 0) {
            return;
        }
        for (int r = y; r < y + rows && r < H; r++) {
            dirty[r] = true;
        }
    }
    // LVGL's refresh: the dirty rows in strips of at most 50, each sent as soon as it is drawn.
    void refresh()
    {
        if (panel_taken) {
            return;  // dummy draw: LVGL draws to nowhere
        }
        int y = 0;
        while (y < H) {
            if (!dirty[y]) {
                y++;
                continue;
            }
            int n = 0;
            while ((y + n < H) && dirty[y + n] && (n < LVGL_STRIP)) {
                dirty[y + n] = false;
                n++;
            }
            writes.push_back({false, y, n});
            y += n;
        }
    }
    int lvgl_strips() const
    {
        int n = 0;
        for (const PanelWrite &w : writes) {
            n += w.still ? 0 : 1;
        }
        return n;
    }
    // True when the still writes cover every row once, top to bottom, with nothing else between them.
    bool one_still_frame() const
    {
        int y = 0;
        for (const PanelWrite &w : writes) {
            if (!w.still || (w.y != y)) {
                return false;
            }
            y += w.rows;
        }
        return y == H;
    }
};

// player_show_still's steps (video_player.cpp) on the fake panel, as send_still orders them.
struct FakeStillOps {
    FakeDisplay *d;
    bool take_panel()
    {
        d->panel_taken = d->take_ok;
        return d->take_ok;
    }
    bool blit(int y, int n)
    {
        if (!d->panel_taken || (n > d->strip_lines) || (n <= 0)) {
            return false;
        }
        if ((d->fail_blit_at >= 0) && (y >= d->fail_blit_at)) {
            return false;
        }
        d->writes.push_back({true, y, n});
        return true;
    }
    void hold_redraws(bool hold)
    {
        d->inv_en += hold ? -1 : 1;
    }
    void give_panel()
    {
        // esp_lv_adapter_set_dummy_draw(false) asks for a full redraw: lv_obj_invalidate of the screen.
        d->panel_taken = false;
        d->invalidate(0, FakeDisplay::H);
    }
};

// show_photo's steps (esp_brookesia_app_photos.cpp) on the fake display: the cut marks the whole screen, the
// title its rows at the bottom.
struct FakeChangeOps {
    FakeDisplay *d;
    bool hold = true;  // false: the old way, the change made with LVGL's dirty areas recorded
    void hold_redraws(bool h)
    {
        if (hold) {
            d->inv_en += h ? -1 : 1;
        }
    }
    void change()
    {
        d->invalidate(0, FakeDisplay::H);
        d->invalidate(420, 40);
    }
    bool render_into_spare()
    {
        return d->render_ok;
    }
    bool send_spare()
    {
        FakeStillOps ops{d};
        return esp_brookesia::apps::video::send_still(ops, FakeDisplay::H, d->strip_lines);
    }
    void redraw_all()
    {
        d->invalidate(0, FakeDisplay::H);
    }
};

static void test_change_in_one_step()
{
    // The change, then LVGL's next refreshes: the panel gets the whole screen once, top to bottom, and no LVGL
    // strip follows (LVGL's screen already shows what went out).
    {
        FakeDisplay d;
        FakeChangeOps ops{&d};
        bool ok = change_in_one_step(ops);
        d.refresh();
        d.refresh();
        CHECK(ok, "the change was not sent in one step");
        CHECK(d.one_still_frame(), "the panel did not get the whole new screen at once (%zu writes)", d.writes.size());
        CHECK(d.lvgl_strips() == 0, "LVGL drew the change again in %d strips after it was shown", d.lvgl_strips());
        CHECK(d.writes.size() == 20, "the still went out in %zu blits, not 20 of the strip's 24 lines", d.writes.size());
        CHECK(d.inv_en == 1 && !d.panel_taken, "LVGL's dirty areas are still held or the panel was not given back");
        // Later changes (the clock, the seconds hand) are LVGL's again, as small areas.
        d.invalidate(100, 20);
        d.refresh();
        CHECK(d.lvgl_strips() == 1, "a later small change was not drawn by LVGL (%d strips)", d.lvgl_strips());
    }
    // With less internal RAM the strip has fewer lines: still the whole screen at once, in more blits.
    {
        FakeDisplay d;
        d.strip_lines = 8;
        FakeChangeOps ops{&d};
        CHECK(change_in_one_step(ops) && d.one_still_frame() && d.writes.size() == 60, "an 8 line strip did not send "
              "the whole screen at once (%zu blits)", d.writes.size());
    }
    // The old way, the change made with LVGL's dirty areas recorded, is the wipe: LVGL's strips, top to bottom.
    // The model sees it, so the check above fails if the photo is shown in strips again.
    {
        FakeDisplay d;
        FakeChangeOps ops{&d};
        ops.hold = false;
        ops.change();
        d.refresh();
        CHECK(d.lvgl_strips() == 10 && !d.one_still_frame(), "the model does not show the old wipe (%d strips)",
              d.lvgl_strips());
    }
    // The render fails: nothing goes to the panel from the still path, the whole screen is LVGL's to draw.
    {
        FakeDisplay d;
        d.render_ok = false;
        FakeChangeOps ops{&d};
        CHECK(!change_in_one_step(ops), "a failed render counts as shown");
        CHECK(d.writes.empty() && !d.panel_taken, "a failed render sent something");
        d.refresh();
        CHECK(d.lvgl_strips() == 10, "after a failed render LVGL did not draw the whole screen");
        CHECK(d.inv_en == 1, "redraws stay held after a failed render");
    }
    // The display cannot be taken: nothing is sent and LVGL draws the change.
    {
        FakeDisplay d;
        d.take_ok = false;
        FakeChangeOps ops{&d};
        CHECK(!change_in_one_step(ops), "a failed takeover counts as shown");
        CHECK(d.writes.empty(), "a failed takeover sent something");
        d.refresh();
        CHECK(d.lvgl_strips() == 10 && d.inv_en == 1, "after a failed takeover LVGL did not draw the screen");
    }
    // A blit fails half way: the panel goes back to LVGL, which draws the whole screen.
    {
        FakeDisplay d;
        d.fail_blit_at = 240;
        FakeChangeOps ops{&d};
        CHECK(!change_in_one_step(ops), "a failed blit counts as shown");
        CHECK(!d.panel_taken && d.inv_en == 1, "after a failed blit the panel or the redraws were not given back");
        size_t still = d.writes.size();
        d.refresh();
        CHECK(d.lvgl_strips() == 10 && d.writes.size() == still + 10, "after a failed blit LVGL did not redraw");
    }

    // The app and the player use these steps.
    std::string app = read_file("../../components/brookesia_app_photos/esp_brookesia_app_photos.cpp");
    std::string player = read_file("../../components/brookesia_app_video/video_player.cpp");
    CHECK(app.find("change_in_one_step(ops)") != std::string::npos, "show_photo does not change in one step");
    CHECK(app.find("video::player_show_still(") != std::string::npos, "Photos does not send the change as a still");
    CHECK(app.find("lv_snapshot_take_to_draw_buf(") != std::string::npos, "Photos does not render the screen first");
    CHECK(player.find("send_still(ops, SCREEN_H, lines)") != std::string::npos, "player_show_still skips send_still");
    printf("ok   a photo change goes to the panel as one whole screen, with no LVGL strips after it\n");
}

int main(int argc, char **argv)
{
    test_every_photo_once_per_round();
    test_new_round_does_not_start_with_last();
    test_previous_retraces_history();
    test_peek_matches_next();
    test_history_cap();
    test_slide_timer();
    test_cut();
    test_change_in_one_step();
    test_dates();
    test_text_style();
    test_visible();
    test_lent_buffers();
    test_render((argc > 1) ? argv[1] : nullptr);
    test_analog_render((argc > 1) ? argv[1] : nullptr);
    if (s_failures != 0) {
        printf("%d check(s) failed\n", s_failures);
        return 1;
    }
    return 0;
}
