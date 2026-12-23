#include <algorithm>
#include <cstdio>
#include <set>
#include <string>
#include <vector>
#include "aerials_caption.hpp"
#include "aerials_clock.hpp"
#include "aerials_compare.hpp"
#include "aerials_index.hpp"
#include "aerials_input.hpp"
#include "aerials_keys.hpp"
#include "aerials_layout.hpp"
#include "aerials_shuffle.hpp"

using namespace esp_brookesia::apps::aerials;

static int s_failures = 0;

#define CHECK(cond, ...) do { if (!(cond)) { s_failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void test_each_round_plays_every_video_once()
{
    for (uint32_t seed = 1; seed < 40; seed++) {
        ShuffleOrder order(seed);
        const size_t n = 7;
        order.reset(n);
        for (int round = 0; round < 6; round++) {
            std::set<int> seen;
            for (size_t i = 0; i < n; i++) {
                int v = order.next();
                CHECK(v >= 0 && v < (int)n, "seed %u: index %d out of range", seed, v);
                seen.insert(v);
            }
            CHECK(seen.size() == n, "seed %u round %d: %zu distinct of %zu", seed, round, seen.size(), n);
        }
    }
    printf("ok   every round plays each of the videos once before any repeat\n");
}

static void test_no_video_twice_in_a_row_across_rounds()
{
    int repeats = 0;
    for (uint32_t seed = 1; seed < 500; seed++) {
        ShuffleOrder order(seed);
        order.reset(3);
        int last = -1;
        for (int i = 0; i < 60; i++) {
            int v = order.next();
            if (v == last) {
                repeats++;
            }
            last = v;
        }
    }
    CHECK(repeats == 0, "%d back to back repeats", repeats);
    ShuffleOrder two(9);
    two.reset(2);
    int last = two.next();
    for (int i = 0; i < 50; i++) {
        int v = two.next();
        CHECK(v != last, "two videos: %d twice in a row at step %d", v, i);
        last = v;
    }
    printf("ok   a reshuffle never starts with the video that just played\n");
}

static void test_order_is_not_fixed()
{
    std::set<std::vector<int>> orders;
    for (uint32_t seed = 1; seed < 30; seed++) {
        ShuffleOrder order(seed);
        order.reset(6);
        std::vector<int> o;
        for (int i = 0; i < 6; i++) {
            o.push_back(order.next());
        }
        orders.insert(o);
    }
    CHECK(orders.size() > 20, "only %zu different orders from 29 seeds", orders.size());
    printf("ok   different seeds give different orders\n");
}

static void test_prev_walks_history_and_next_comes_back()
{
    ShuffleOrder order(5);
    order.reset(10);
    int a = order.next();
    int b = order.next();
    int c = order.next();
    CHECK(order.prev() == b, "prev after c should be b");
    CHECK(order.prev() == a, "prev again should be a");
    CHECK(order.prev() == a, "prev at the oldest stays there");
    CHECK(order.next() == b, "next after going back replays b");
    CHECK(order.next() == c, "then c");
    int d = order.next();
    CHECK(d != a && d != b && d != c, "a new video after the history: %d", d);
    CHECK(order.current() == d, "current is the one playing");
    printf("ok   previous steps back through what played, next returns along the same path\n");
}

static void test_single_and_empty()
{
    ShuffleOrder order(3);
    order.reset(0);
    CHECK(order.next() == -1, "no videos gives -1");
    order.reset(1);
    CHECK(order.next() == 0 && order.next() == 0, "one video repeats itself");
    printf("ok   zero and one video\n");
}

static void test_parse_index()
{
    std::string text =
        "# made by make_aerials_index.py\n"
        "apple-great-wall-china.mjpeg\tGreat Wall\tChina\r\n"
        "\n"
        "apple-nile-delta-iss.mjpeg\tNile Delta\tISS\n"
        "only-title.mjpeg\tJust a Title\n"
        "\tno file\tx\n"
        "no-tabs-line\n"
        "apple-nile-delta-iss.mjpeg\tNile Delta Night\tISS, Earth\n"
        "café.mjpeg\tCafé Olé\tMéxico";
    auto idx = parse_index(text);
    CHECK(idx.size() == 4, "%zu entries", idx.size());
    CHECK(idx["apple-great-wall-china.mjpeg"].title == "Great Wall", "title with CRLF");
    CHECK(idx["apple-great-wall-china.mjpeg"].place == "China", "place with CRLF: '%s'",
          idx["apple-great-wall-china.mjpeg"].place.c_str());
    CHECK(idx["apple-nile-delta-iss.mjpeg"].title == "Nile Delta Night", "later line wins");
    CHECK(idx["apple-nile-delta-iss.mjpeg"].place == "ISS, Earth", "comma in place");
    CHECK(idx["only-title.mjpeg"].title == "Just a Title" && idx["only-title.mjpeg"].place.empty(),
          "missing place is empty");
    CHECK(idx["café.mjpeg"].place == "México", "UTF-8 kept, last line without newline");
    CHECK(idx.count("no-tabs-line") == 0, "a line without a tab is skipped");
    printf("ok   index lines: comments, blank lines, CRLF, missing place, duplicates, UTF-8\n");
}

static void test_title_from_name()
{
    CHECK(title_from_name("apple-great-wall-china.mjpeg") == "Great Wall China", "'%s'",
          title_from_name("apple-great-wall-china.mjpeg").c_str());
    CHECK(title_from_name("sunset_beach.mjpeg") == "Sunset Beach", "'%s'", title_from_name("sunset_beach.mjpeg").c_str());
    CHECK(title_from_name("clip.mjpeg") == "Clip", "'%s'", title_from_name("clip.mjpeg").c_str());
    CHECK(title_from_name("amazon--fish.MJPEG") == "Fish", "'%s'", title_from_name("amazon--fish.MJPEG").c_str());
    printf("ok   titles from file names when the index has no line\n");
}

// One finger on the › button that the touch controller reports as three touches 30 to 60 ms apart.
static void test_bouncing_touch_is_one_tap()
{
    TapFilter f;
    int taps = 0;
    uint32_t t = 1000;
    for (int i = 0; i < 3; i++) {
        bool counted = f.press(t);
        t += 40;
        taps += (f.release(t) && counted) ? 1 : 0;
        t += 30;
    }
    CHECK(taps == 1, "a bouncing touch gave %d taps", taps);
    t += 300;
    bool counted = f.press(t);
    CHECK(counted && f.release(t + 80), "a real second tap 300 ms later was dropped");
    printf("ok   a touch that bounces counts once, a later tap counts again\n");
}

static void test_first_press_counts()
{
    TapFilter f;
    CHECK(f.press(5), "the very first press (even at tick 5) must count");
    CHECK(f.release(60), "the very first release must count");
    printf("ok   the first touch after start counts\n");
}

// The player: a switch stays pending until a frame of the new file is shown.
struct FakePlayer {
    bool pending = false;
    int switches = 0;
    void switch_to(int)
    {
        pending = true;
        switches++;
    }
};

static void test_skips_while_switch_pending_collapse_to_one()
{
    ShuffleOrder order(7);
    order.reset(10);
    int first = order.next();
    SkipGate gate;
    FakePlayer player;
    uint32_t t = 2000;
    for (int i = 0; i < 5; i++) {
        if (gate.try_skip(player.pending, t)) {
            player.switch_to(order.next());
        }
        t += 20;
    }
    CHECK(player.switches == 1, "5 next requests during one switch made %d switches", player.switches);
    CHECK(gate.dropped() == 4, "dropped %u", (unsigned)gate.dropped());
    CHECK(order.prev() == first, "the playlist moved more than one video");
    order.next();
    player.pending = false;  // the new file's first frame is on the screen
    t += 400;
    CHECK(gate.try_skip(player.pending, t), "next after the frame showed was dropped");
    printf("ok   next requests while a switch is pending move one video\n");
}

static void test_stuck_switch_stops_blocking()
{
    SkipGate gate;
    CHECK(gate.try_skip(false, 100), "first skip dropped");
    CHECK(!gate.try_skip(true, 600), "skip during a pending switch went through");
    CHECK(gate.try_skip(true, 100 + SkipGate::MAX_WAIT_MS), "a switch that never shows a frame blocks forever");
    printf("ok   a switch that shows nothing stops blocking after %u ms\n", (unsigned)SkipGate::MAX_WAIT_MS);
}

static void expect_lines(const char *title, const char *place, const char *want_title, const char *want_place)
{
    CaptionLines c = caption_lines(title, place);
    CHECK((c.title == want_title) && (c.place == want_place), "(\"%s\", \"%s\") gave (\"%.*s\", \"%.*s\"), want (\"%s\", \"%s\")",
          title, place, (int)c.title.size(), c.title.data(), (int)c.place.size(), c.place.data(), want_title,
          want_place);
}

static void test_caption_lines()
{
    expect_lines("Patagonia River", "", "Patagonia River", "");          // 1: no place
    expect_lines("Patagonia River", "   ", "Patagonia River", "");       // 1: blank place
    expect_lines("Earth at Night", "ISS", "Earth at Night", "");          // 2
    expect_lines("Kelp Forest", "undersea", "Kelp Forest", "");           // 2, any case
    expect_lines("China Paddy Field", "China", "China Paddy Field", "");  // 3
    expect_lines("china paddy field", "CHINA", "china paddy field", "");  // 3, any case
    expect_lines("Caribbean", "Caribbean Day", "Caribbean Day", "");      // 4: the place as the title
    expect_lines("Hong Kong", "Hong Kong", "Hong Kong", "");              // equal: rule 3
    expect_lines("  New York from Above ", " New York ", "New York from Above", "");  // trimmed, then 3
    expect_lines("Patagonia Range", "Chile", "Patagonia Range", "Chile");  // 5: both
    printf("ok   caption lines follow the TV launcher rule\n");
}

static void test_key_debounce()
{
    KeyDebounce k;
    k.start(1);  // pulled up, active low
    int presses = 0;
    // A press with contact bounce: 1 0 1 0 0 0 ... then release with bounce.
    const int levels[] = {1, 0, 1, 0, 0, 0, 0, 1, 0, 1, 1, 1, 1};
    for (int level : levels) {
        presses += k.update(level) ? 1 : 0;
    }
    CHECK(presses == 1, "a bouncing press counted %d times", presses);
    CHECK(!k.pressed(), "key still pressed after release");
    CHECK(!k.update(1) && !k.update(1), "idle samples must not press");

    KeyDebounce high;
    high.start(0);  // a key that reads 0 at rest (the power key may be wired this way)
    int count = 0;
    const int high_levels[] = {0, 1, 1, 1, 0, 0, 1, 1, 0, 0};
    for (int level : high_levels) {
        count += high.update(level) ? 1 : 0;
    }
    CHECK(count == 2, "an active high key pressed twice counted %d", count);
    printf("ok   keys debounce and count one press each, active low or high\n");
}

static void test_display_mode_cycle()
{
    DisplayMode m = {true, true};
    m = next_display_mode(m);
    CHECK(m.show_clock && !m.show_title && !m.analog, "clock and title should go to clock only");
    m = next_display_mode(m);
    CHECK(m.show_clock && !m.show_title && m.analog, "clock only should go to the analog clock");
    m = next_display_mode(m);
    CHECK(!m.show_clock && m.show_title && !m.analog, "the analog clock should go to title only");
    m = next_display_mode(m);
    CHECK(!m.show_clock && !m.show_title, "title only should go to nothing");
    m = next_display_mode(m);
    CHECK(m.show_clock && m.show_title, "nothing should go back to clock and title");
    printf("ok   the mode key cycles clock and title, clock only, the analog clock, title only, nothing\n");
}

static void test_layout_for()
{
    Layout l = layout_for(true, true);
    CHECK(l.clock == ClockPlacement::CORNER && l.title, "clock and title: corner clock and title");
    l = layout_for(true, false);
    CHECK(l.clock == ClockPlacement::CENTER && !l.title, "clock only: centered clock, no title");
    l = layout_for(false, true);
    CHECK(l.clock == ClockPlacement::NONE && l.title, "title only: no clock, title");
    l = layout_for(false, false);
    CHECK(l.clock == ClockPlacement::NONE && !l.title, "both off: nothing");
    printf("ok   the layout covers all four clock and title combinations\n");
}

static void test_compare_files_play_in_name_order()
{
    // What readdir might return, in card order.
    std::vector<std::string> listing = {"03-night-dubai-fixed-q4.mjpeg", "compare.tsv", "01-night-dubai-old.mjpeg",
                                        "._01-night-dubai-old.mjpeg", "10-sky-fixed-q3.MJPEG", "02-night-dubai-fixed-q6.mjpg",
                                        "notes.txt", "B.mjpeg", "a.mjpeg", "A.mjpeg", ".mjpeg"};
    std::vector<std::string> files;
    for (const auto &n : listing) {
        if (is_compare_file(n)) {
            files.push_back(n);
        }
    }
    std::sort(files.begin(), files.end(), [](const std::string & a, const std::string & b) {
        return compare_name_less(a, b);
    });
    std::vector<std::string> want = {"01-night-dubai-old.mjpeg", "02-night-dubai-fixed-q6.mjpg",
                                     "03-night-dubai-fixed-q4.mjpeg", "10-sky-fixed-q3.MJPEG", "A.mjpeg", "a.mjpeg",
                                     "B.mjpeg"};
    CHECK(files == want, "compare order: got %zu files, first '%s'", files.size(), files.empty() ? "" : files[0].c_str());

    StepOrder order;
    order.reset(files.size());
    CHECK(order.current() == -1, "nothing plays before the first next");
    for (int i = 0; i < (int)files.size(); i++) {
        CHECK(order.next() == i, "next %d plays file %d in name order", i, i);
    }
    CHECK(order.next() == 0, "next after the last file is the first");
    CHECK(order.prev() == (int)files.size() - 1, "previous before the first file is the last");
    CHECK(order.prev() == (int)files.size() - 2, "previous again steps back one");
    CHECK(order.current() == (int)files.size() - 2, "current follows the steps");
    StepOrder empty;
    empty.reset(0);
    CHECK(empty.next() == -1 && empty.prev() == -1, "an empty folder plays nothing");
    StepOrder one;
    one.reset(1);
    CHECK(one.next() == 0 && one.next() == 0 && one.prev() == 0, "one file stays on itself");
    printf("ok   compare mode plays the folder's .mjpeg files in name order, next and previous wrap\n");
}

static void test_caption_one_line_fit()
{
    // Rough widths: Lato 26 px about 13 px a letter, Lato 20 px about 10 px.
    auto w26 = [](const char *t) {
        return (int)std::string(t).size() * 13;
    };
    auto w20 = [](const char *t) {
        return (int)std::string(t).size() * 10;
    };
    int full = caption_max_width(480, 24, false);
    int corner = caption_max_width(480, 24, true);
    CHECK(full == 432, "full width is the screen less both margins: %d", full);
    CHECK(corner == 432 - CAPTION_CORNER_RESERVE, "the corner layout keeps clear of the clock column: %d", corner);
    CHECK(caption_fits_one_line(w26("Night"), w20("Dubai"), full), "a short pair fits on one line");
    CHECK(caption_fits_one_line(w26("Greenland Evening"), w20("Greenland"), full),
          "Greenland Evening and Greenland fit on one line (221 + 12 + 90)");
    CHECK(!caption_fits_one_line(w26("Approaching Burj Khalifa"), w20("Dubai, United Arab Emirates"), full),
          "a long pair wraps to two lines");
    CHECK(caption_fits_one_line(300, 120, full) && !caption_fits_one_line(300, 121, full),
          "the 12 px gap counts: 300 + 12 + 120 fits 432, one more pixel wraps");
    CHECK(caption_fits_one_line(300, 72, corner) && !caption_fits_one_line(300, 73, corner),
          "the corner layout wraps sooner");
    CHECK(!caption_fits_one_line(w26("Patagonia River"), 0, full), "no place is not a one line pair");
    printf("ok   title and place share one line only when both fit with the gap\n");
}

static void expect_clock(int hour, int minute, const char *want_hm, const char *want_ampm)
{
    ClockText t = clock_text(hour, minute);
    CHECK(std::string(t.hm) == want_hm && std::string(t.ampm) == want_ampm, "%d:%02d gave '%s %s', want '%s %s'",
          hour, minute, t.hm, t.ampm, want_hm, want_ampm);
}

static void test_clock_text()
{
    expect_clock(0, 5, "12:05", "AM");
    expect_clock(0, 0, "12:00", "AM");
    expect_clock(9, 7, "9:07", "AM");
    expect_clock(11, 59, "11:59", "AM");
    expect_clock(12, 0, "12:00", "PM");
    expect_clock(12, 30, "12:30", "PM");
    expect_clock(13, 0, "1:00", "PM");
    expect_clock(23, 59, "11:59", "PM");
    printf("ok   the clocks show 12 hour time with no leading zero and AM or PM\n");
}

int main()
{
    test_each_round_plays_every_video_once();
    test_no_video_twice_in_a_row_across_rounds();
    test_order_is_not_fixed();
    test_prev_walks_history_and_next_comes_back();
    test_single_and_empty();
    test_parse_index();
    test_title_from_name();
    test_caption_lines();
    test_caption_one_line_fit();
    test_key_debounce();
    test_display_mode_cycle();
    test_layout_for();
    test_bouncing_touch_is_one_tap();
    test_first_press_counts();
    test_skips_while_switch_pending_collapse_to_one();
    test_stuck_switch_stops_blocking();
    test_compare_files_play_in_name_order();
    test_clock_text();
    if (s_failures) {
        printf("%d aerials checks failed\n", s_failures);
        return 1;
    }
    printf("all aerials checks passed\n");
    return 0;
}
