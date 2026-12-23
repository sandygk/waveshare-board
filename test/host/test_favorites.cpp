// Video favorites of Aerials and the Timer: the list file on the card (load, toggle, save, missing and stale
// names, the safe write and its recovery), the favorites only mode (its fallback to all videos with no
// favorite), next and previous under favorites only (each favorite once a round, the empty list fallback, the
// video unmarked while it plays ending first, the pin), First and Last together (the 100 ms wait, a single press
// never also firing with the chord, the Timer's holds), the heart's tap and long press, where the heart
// and pill sit, and how the heart and the pill are drawn. Saves fav_screen.png and fav_pin_heart.png in the folder given.
#include <cmath>
#include <cstdio>
#include <cstring>
#include <set>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>
#include <zlib.h>
#include "aerials_keys.hpp"
#include "aerials_layout.hpp"
#include "aerials_shuffle.hpp"
#include "fav_pill.hpp"
#include "heart_icon.hpp"
#include "pin_icon.hpp"
#include "timer_layout.hpp"
#include "timer_logic.hpp"
#include "video_favorites.hpp"
#include "video_pin.hpp"

namespace aerials = esp_brookesia::apps::aerials;
namespace timer = esp_brookesia::apps::timer;
using aerials::Favorites;
using aerials::KeyChord;
using aerials::ShuffleOrder;
using aerials::VideoPin;

static int s_failures = 0;

#define CHECK(cond, ...) do { if (!(cond)) { s_failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static const std::vector<std::string> NAMES = {"a.mjpeg", "b.mjpeg", "c.mjpeg", "d.mjpeg", "e.mjpeg", "f.mjpeg",
                                               "g.mjpeg", "h.mjpeg"};

static void match(Favorites &f, const std::vector<std::string> &names = NAMES)
{
    f.match((int)names.size(), [&](int i) {
        return names[(size_t)i].c_str();
    });
}

static Favorites make(const char *text, const std::vector<std::string> &names = NAMES)
{
    Favorites f;
    f.parse(text, strlen(text));
    match(f, names);
    return f;
}

static std::string read_file(const std::string &path)
{
    FILE *f = fopen(path.c_str(), "rb");
    if (f == nullptr) {
        return "<missing>";
    }
    std::string s;
    char buf[256];
    size_t n;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) {
        s.append(buf, n);
    }
    fclose(f);
    return s;
}

static void write_file(const std::string &path, const std::string &text)
{
    FILE *f = fopen(path.c_str(), "wb");
    fwrite(text.data(), 1, text.size(), f);
    fclose(f);
}

static bool exists(const std::string &path)
{
    struct stat st;
    return stat(path.c_str(), &st) == 0;
}

/* ---------- the list ---------- */

static void test_parse_and_match()
{
    Favorites f = make("c.mjpeg\r\n  e.mjpeg \n\n\tgone.mjpeg\nc.mjpeg\na.mjpeg");
    CHECK(f.names() == 4, "four names (blank line and repeat dropped), got %d", f.names());
    CHECK(f.is_favorite(0) && f.is_favorite(2) && f.is_favorite(4), "a, c and e are favorites (trimmed, CRLF, no newline at the end)");
    CHECK(!f.is_favorite(1) && !f.is_favorite(3) && !f.is_favorite(7), "the others are not");
    CHECK(f.present() == 3, "gone.mjpeg is not on the card: 3 present, got %d", f.present());
    CHECK(!f.is_favorite(-1) && !f.is_favorite(99), "out of range: not a favorite");
    Favorites none = make("gone.mjpeg\nalso-gone.mjpeg\n");
    CHECK(none.present() == 0 && none.names() == 2, "only stale names: no favorites on the card, the names kept");
    Favorites empty = make("");
    CHECK(empty.present() == 0 && empty.names() == 0, "an empty file: no favorites");
    std::string long_name(aerials::PIN_NAME_MAX, 'x');
    Favorites lng = make((long_name + "\nb.mjpeg\n").c_str());
    CHECK(lng.names() == 1 && lng.is_favorite(1), "a name too long to keep is dropped, the rest kept");
    Favorites exact = make("A.MJPEG\n");
    CHECK(exact.present() == 0, "names compare exactly, as the apps save them");
    printf("ok   the list: one name per line, trimmed, repeats and blanks dropped, stale names ignored\n");
}

static void test_toggle()
{
    Favorites f = make("gone.mjpeg\nb.mjpeg\n");
    CHECK(f.toggle(3, "d.mjpeg") && f.is_favorite(3) && f.present() == 2, "a tap marks d");
    CHECK(!f.toggle(1, "b.mjpeg") && !f.is_favorite(1) && f.present() == 1, "a tap unmarks b");
    CHECK(f.toggle(1, "b.mjpeg") && f.present() == 2, "and marks it again (a mistaken tap undone)");
    CHECK(f.names() == 3, "the stale name stays in the list: gone, d, b, got %d", f.names());
    CHECK(!f.toggle(-1, "x.mjpeg") && !f.toggle(99, "x.mjpeg") && f.names() == 3, "no video: nothing changes");
    std::string long_name(aerials::PIN_NAME_MAX, 'y');
    CHECK(!f.toggle(5, long_name.c_str()) && !f.is_favorite(5), "a name too long to keep is not marked");
    // Many marks and unmarks keep the list right (the text buffer is compacted now and then).
    for (int i = 0; i < 500; i++) {
        f.toggle(6, "g.mjpeg");
    }
    CHECK(!f.is_favorite(6) && f.names() == 3 && f.present() == 2, "500 taps on g: back where it was");
    CHECK(strcmp(f.name(0), "gone.mjpeg") == 0 && strcmp(f.name(1), "d.mjpeg") == 0 && strcmp(f.name(2), "b.mjpeg") == 0,
          "the names survive the compaction in order");
    printf("ok   a tap marks or unmarks the video; stale names are kept\n");
}

static void test_file(const std::string &dir)
{
    std::string txt = dir + "/" + aerials::FAV_FILE;
    std::string tmp = dir + "/" + aerials::FAV_TMP_FILE;
    unlink(txt.c_str());
    unlink(tmp.c_str());
    char buf[aerials::FAV_FILE_MAX];
    Favorites f;
    CHECK(!f.load(dir.c_str(), buf, sizeof(buf)), "no file: load says so");
    match(f);
    CHECK(f.present() == 0 && f.names() == 0, "no file: no favorites");

    write_file(txt, "e.mjpeg\nold.mjpeg\n");
    CHECK(f.load(dir.c_str(), buf, sizeof(buf)), "the file is read");
    match(f);
    CHECK(f.is_favorite(4) && f.present() == 1 && f.names() == 2, "e is a favorite, old.mjpeg kept but ignored");
    f.toggle(0, "a.mjpeg");
    CHECK(f.save(dir.c_str()), "saved");
    CHECK(read_file(txt) == "e.mjpeg\nold.mjpeg\na.mjpeg\n", "the file holds every name, one per line, got '%s'",
          read_file(txt).c_str());
    CHECK(!exists(tmp), "the temporary file is gone after the rename");
    f.toggle(4, "e.mjpeg");
    CHECK(f.save(dir.c_str()) && read_file(txt) == "old.mjpeg\na.mjpeg\n", "an unmark is saved at once, got '%s'",
          read_file(txt).c_str());

    // The other app reads what this one saved.
    Favorites other;
    other.load(dir.c_str(), buf, sizeof(buf));
    match(other, {"x.mjpeg", "a.mjpeg"});
    CHECK(other.is_favorite(1) && other.present() == 1, "the Timer's list (other order, fewer videos) finds a");

    // A save stopped after favorites.txt was removed: only the complete favorites.tmp is there.
    unlink(txt.c_str());
    write_file(tmp, "c.mjpeg\n");
    CHECK(f.load(dir.c_str(), buf, sizeof(buf)), "only favorites.tmp: it is read");
    match(f);
    CHECK(f.is_favorite(2) && f.present() == 1, "the list from favorites.tmp");
    CHECK(f.save(dir.c_str()) && read_file(txt) == "c.mjpeg\n" && !exists(tmp), "the next save puts it back as favorites.txt");
    // A save stopped while writing favorites.tmp: favorites.txt is still the list.
    write_file(tmp, "half");
    f.load(dir.c_str(), buf, sizeof(buf));
    match(f);
    CHECK(f.is_favorite(2) && f.names() == 1, "favorites.txt wins over a half written favorites.tmp");
    CHECK(f.save(dir.c_str()) && read_file(txt) == "c.mjpeg\n" && !exists(tmp), "and the next save replaces it");
    // A file larger than the buffer is read up to it.
    std::string big;
    for (int i = 0; i < 2000; i++) {
        big += "video_" + std::to_string(i) + ".mjpeg\n";
    }
    write_file(txt, big + "a.mjpeg\n");
    CHECK(f.load(dir.c_str(), buf, 256), "a long file loads");
    CHECK(f.names() > 0 && f.names() < 20, "up to the buffer, got %d names", f.names());
    unlink(txt.c_str());
    unlink(tmp.c_str());
    printf("ok   favorites.txt: missing means none, written whole through favorites.tmp, recovered from it\n");
}

/* ---------- the mode ---------- */

static void test_mode()
{
    Favorites some = make("b.mjpeg\n");
    Favorites none = make("gone.mjpeg\n");
    bool fell = true;
    CHECK(aerials::fav_mode_at_open(true, some, &fell) && !fell, "saved on with a favorite: favorites only");
    CHECK(!aerials::fav_mode_at_open(true, none, &fell) && fell, "saved on, no favorite on the card: all videos, said");
    CHECK(!aerials::fav_mode_at_open(false, some, &fell) && !fell, "saved off: all videos, nothing to say");
    CHECK(aerials::fav_mode_switch(false, some), "switch from all videos: favorites only");
    CHECK(!aerials::fav_mode_switch(true, some), "switch from favorites only: all videos");
    CHECK(!aerials::fav_mode_switch(false, none), "switch on with no favorite: stays all videos");
    Favorites one = make("b.mjpeg\n");
    one.toggle(1, "b.mjpeg");
    CHECK(!aerials::fav_mode_after_toggle(true, one, &fell) && fell, "the last favorite unmarked: all videos, said");
    Favorites two = make("b.mjpeg\nc.mjpeg\n");
    two.toggle(1, "b.mjpeg");
    CHECK(aerials::fav_mode_after_toggle(true, two, &fell) && !fell, "one left: still favorites only");
    CHECK(!aerials::fav_mode_after_toggle(false, one, &fell) && !fell, "all videos stays all videos");
    CHECK(strcmp(aerials::FAV_NVS_NAMESPACE, "videos") == 0 && strcmp(aerials::FAV_NVS_KEY_ONLY, "fav_only") == 0 &&
          strlen(aerials::FAV_NVS_KEY_ONLY) <= 15, "one NVS key for both apps");
    printf("ok   the mode: favorites only needs a favorite on the card, else all videos\n");
}

/* ---------- picks ---------- */

static void test_picks()
{
    Favorites f = make("b.mjpeg\ne.mjpeg\ng.mjpeg\n");
    for (uint32_t seed = 1; seed < 40; seed++) {
        ShuffleOrder o(seed);
        o.reset(NAMES.size());
        std::vector<int> got;
        for (int i = 0; i < 30; i++) {
            got.push_back(aerials::fav_next(o, f, true));
        }
        for (int v : got) {
            CHECK(f.is_favorite(v), "seed %u: only favorites play, got %d", (unsigned)seed, v);
        }
        for (int r = 0; r < 10; r++) {
            std::set<int> round(got.begin() + 3 * r, got.begin() + 3 * r + 3);
            CHECK(round.size() == 3, "seed %u: each favorite once a round (round %d)", (unsigned)seed, r);
        }
        for (size_t i = 1; i < got.size(); i++) {
            CHECK(got[i] != got[i - 1], "seed %u: never the same favorite twice in a row", (unsigned)seed);
        }
        // Previous walks back through favorites only.
        int now = o.current();
        int back = aerials::fav_prev(o, f, true);
        CHECK(back == got[got.size() - 2], "seed %u: previous is the favorite before (%d), got %d", (unsigned)seed,
              got[got.size() - 2], back);
        CHECK(aerials::fav_next(o, f, true) == now, "seed %u: next comes forward again", (unsigned)seed);
    }
    // Switched to favorites only after playing all videos: previous skips what is not a favorite.
    ShuffleOrder o(7);
    o.reset(NAMES.size());
    std::vector<int> all;
    for (size_t i = 0; i < NAMES.size(); i++) {
        all.push_back(aerials::fav_next(o, f, false));
    }
    std::set<int> every(all.begin(), all.end());
    CHECK(every.size() == NAMES.size(), "all videos: every video once a round");
    int last_fav_before = -1;
    for (size_t i = 0; i + 1 < all.size(); i++) {
        if (f.is_favorite(all[i])) {
            last_fav_before = all[i];
        }
    }
    int pv = aerials::fav_prev(o, f, true);
    if (last_fav_before >= 0) {
        CHECK(pv == last_fav_before, "previous in favorites only skips back to the last favorite played (%d), got %d",
              last_fav_before, pv);
    }
    // Back in all videos the round goes on with the videos favorites only skipped.
    ShuffleOrder m(3);
    m.reset(NAMES.size());
    std::set<int> seen;
    seen.insert(aerials::fav_next(m, f, true));
    seen.insert(aerials::fav_next(m, f, true));
    for (size_t i = 0; i < NAMES.size() - 2; i++) {
        seen.insert(aerials::fav_next(m, f, false));
    }
    CHECK(seen.size() == NAMES.size(), "two favorites, then all videos: the round still holds every video");

    // No favorite: the pick falls back to all videos rather than nothing.
    Favorites none = make("gone.mjpeg\n");
    ShuffleOrder e(5);
    e.reset(NAMES.size());
    int v = aerials::fav_next(e, none, true);
    CHECK(v >= 0 && v < (int)NAMES.size(), "favorites only with no favorite: a video still plays, got %d", v);
    CHECK(aerials::fav_prev(e, none, true) >= 0, "and previous too");
    ShuffleOrder z(5);
    z.reset(0);
    CHECK(aerials::fav_next(z, f, true) == -1, "no videos: nothing");

    // One favorite: it plays again and again.
    Favorites one = make("d.mjpeg\n");
    ShuffleOrder s1(9);
    s1.reset(NAMES.size());
    for (int i = 0; i < 5; i++) {
        CHECK(aerials::fav_next(s1, one, true) == 3, "one favorite: d every time");
    }
    printf("ok   next and previous play only favorites in favorites only, each once a round\n");
}

static void test_unmark_keeps_playing()
{
    // Favorites only, d plays and is unmarked by a tap: nothing is picked by the tap itself, and when d ends the
    // next favorite plays. A second tap before it ends marks it back.
    Favorites f = make("b.mjpeg\nd.mjpeg\nf.mjpeg\n");
    ShuffleOrder o(11);
    o.reset(NAMES.size());
    int cur = -1;
    do {
        cur = aerials::fav_next(o, f, true);
    } while (cur != 3);
    VideoPin pin;
    pin.load(false, "", (int)NAMES.size(), [](int i) {
        return NAMES[(size_t)i].c_str();
    });
    CHECK(!f.toggle(cur, "d.mjpeg"), "the tap unmarks d");
    bool fell = true;
    bool only = aerials::fav_mode_after_toggle(true, f, &fell);
    CHECK(only && !fell, "two favorites left: still favorites only");
    CHECK(o.current() == 3, "the tap picks nothing: d is still the video playing");
    int after = aerials::video_after_end(pin, cur, false, [&]() {
        return aerials::fav_next(o, f, only);
    });
    CHECK(after != 3 && f.is_favorite(after), "d ended: the next favorite plays (%d), not d", after);
    for (int i = 0; i < 20; i++) {
        CHECK(aerials::fav_next(o, f, only) != 3, "d does not come back while it is not a favorite");
    }
    // Previous twice, then the video after it is unmarked: next skips it in the history too.
    Favorites h = make("a.mjpeg\nc.mjpeg\ne.mjpeg\ng.mjpeg\n");
    ShuffleOrder w(21);
    w.reset(NAMES.size());
    int p0 = aerials::fav_next(w, h, true);
    int p1 = aerials::fav_next(w, h, true);
    int p2 = aerials::fav_next(w, h, true);
    CHECK(aerials::fav_prev(w, h, true) == p1 && aerials::fav_prev(w, h, true) == p0, "back to the first favorite");
    h.toggle(p1, NAMES[(size_t)p1].c_str());
    CHECK(aerials::fav_next(w, h, true) == p2, "next skips the unmarked video in the history (%d), got the next", p1);
    // The undo: a second tap while it plays marks it again, and it stays in the rounds.
    Favorites g = make("b.mjpeg\nd.mjpeg\n");
    g.toggle(3, "d.mjpeg");
    CHECK(g.toggle(3, "d.mjpeg") && g.is_favorite(3), "the second tap marks d back");

    // Pinned on a video that is not a favorite: it keeps playing while pinned, in favorites only too.
    VideoPin pinned;
    pinned.load(true, "c.mjpeg", (int)NAMES.size(), [](int i) {
        return NAMES[(size_t)i].c_str();
    });
    int nexts = 0;
    CHECK(aerials::video_after_end(pinned, 2, false, [&]() {
        nexts++;
        return aerials::fav_next(o, f, true);
    }) == 2 && nexts == 0, "pinned on c (not a favorite): c plays again");
    ShuffleOrder p(13);
    p.reset(0);
    CHECK(aerials::fav_first_video(pinned, p, NAMES.size(), f, true) == 2, "pinned on c: the app opens on c");
    CHECK(p.current() == 2, "and the order starts from c");
    // Not pinned: the saved video in all videos, or in favorites only when it is a favorite; else a favorite.
    VideoPin last;
    last.load(false, "c.mjpeg", (int)NAMES.size(), [](int i) {
        return NAMES[(size_t)i].c_str();
    });
    ShuffleOrder q(17);
    q.reset(0);
    CHECK(aerials::fav_first_video(last, q, NAMES.size(), f, false) == 2, "all videos: opens on the last video, c");
    ShuffleOrder r(17);
    r.reset(0);
    int first = aerials::fav_first_video(last, r, NAMES.size(), f, true);
    CHECK(first != 2 && f.is_favorite(first), "favorites only, c not a favorite: opens on a favorite, got %d", first);
    VideoPin fav_last;
    fav_last.load(false, "f.mjpeg", (int)NAMES.size(), [](int i) {
        return NAMES[(size_t)i].c_str();
    });
    ShuffleOrder t(17);
    t.reset(0);
    CHECK(aerials::fav_first_video(fav_last, t, NAMES.size(), f, true) == 5, "favorites only, f a favorite: opens on f");
    printf("ok   an unmarked video keeps playing until it ends; the pin keeps its video in favorites only\n");
}

/* ---------- First and Last together ---------- */

struct KeyRun {
    KeyChord chord;
    bool prev[2] = {false, false};
    int first_presses = 0;
    int last_presses = 0;
    int chords = 0;
    int first_at = -1;  // time of the first press of First the key's own action saw
    // One 20 ms poll at time t with the debounced levels.
    void poll(bool a, bool b, uint32_t t)
    {
        if (chord.update(a, b, t)) {
            chords++;
        }
        if (chord.first() && !prev[0]) {
            first_presses++;
            if (first_at < 0) {
                first_at = (int)t;
            }
        }
        if (chord.last() && !prev[1]) {
            last_presses++;
        }
        prev[0] = chord.first();
        prev[1] = chord.last();
    }
};

// Polls every 20 ms from t0 to t1 with First down in [a0, a1) and Last down in [b0, b1).
static void run(KeyRun &k, int a0, int a1, int b0, int b1, int t1 = 1500)
{
    for (int t = 0; t < t1; t += 20) {
        k.poll((t >= a0) && (t < a1), (t >= b0) && (t < b1), (uint32_t)t);
    }
}

static void test_chord()
{
    CHECK(KeyChord::CHORD_MS == 100, "the chord waits about 100 ms");
    {
        KeyRun k;
        run(k, 200, 600, 200, 600);
        CHECK(k.chords == 1 && k.first_presses == 0 && k.last_presses == 0, "both down together: the chord only");
    }
    {
        KeyRun k;
        run(k, 200, 600, 280, 700);
        CHECK(k.chords == 1 && k.first_presses == 0 && k.last_presses == 0,
              "Last 80 ms after First: the chord, and First does not also go back a video");
    }
    {
        KeyRun k;
        run(k, 300, 700, 220, 800);
        CHECK(k.chords == 1 && k.first_presses == 0 && k.last_presses == 0, "Last first, then First: the chord too");
    }
    {
        KeyRun k;
        run(k, 200, 600, 0, 0);
        CHECK(k.chords == 0 && k.first_presses == 1 && k.last_presses == 0, "First alone: one press");
        CHECK(k.first_at == 300, "it acts 100 ms after it went down (at 300), got %d", k.first_at);
    }
    {
        KeyRun k;
        run(k, 200, 260, 0, 0);
        CHECK(k.first_presses == 1 && k.chords == 0, "a quick press (60 ms): acts once, as it comes up");
        CHECK(k.first_at == 260, "at its release (260), got %d", k.first_at);
    }
    {
        KeyRun k;
        run(k, 200, 600, 340, 700);
        CHECK(k.chords == 0 && k.first_presses == 1 && k.last_presses == 1,
              "Last 140 ms after First: two single presses, no chord");
    }
    {
        KeyRun k;
        // The chord, then First let go and pressed again while Last is held: nothing until both are up.
        for (int t = 0; t < 2000; t += 20) {
            bool a = ((t >= 200) && (t < 500)) || ((t >= 600) && (t < 800));
            bool b = (t >= 200) && (t < 1000);
            k.poll(a, b, (uint32_t)t);
        }
        CHECK(k.chords == 1 && k.first_presses == 0 && k.last_presses == 0,
              "after the chord neither key acts until both are up");
        k.poll(true, false, 2000);
        k.poll(true, false, 2020);
        k.poll(true, false, 2120);
        CHECK(k.first_presses == 1 && k.chords == 1, "then First alone works again");
    }
    {
        // The Timer: KeyHold fed with the chord's levels. A single press is one PRESS; a hold repeats; a chord
        // sends nothing to either key.
        timer::KeyHold first(false);
        KeyChord chord;
        int presses = 0;
        int repeats = 0;
        for (int t = 0; t < 2000; t += 20) {
            bool a = (t >= 100) && (t < 1500);
            chord.update(a, false, (uint32_t)t);
            timer::KeyEvent ev;
            if (first.update(chord.first(), (uint32_t)t, &ev)) {
                (ev == timer::KeyEvent::PRESS) ? presses++ : repeats++;
            }
        }
        CHECK(presses == 1 && repeats >= 2, "Timer: First held 1.4 s: one press then repeats (%d, %d)", presses, repeats);
        timer::KeyHold f2(false);
        timer::KeyHold l2(false);
        KeyChord c2;
        int events = 0;
        int chords = 0;
        for (int t = 0; t < 2000; t += 20) {
            bool a = (t >= 100) && (t < 1500);
            bool b = (t >= 140) && (t < 1500);
            chords += c2.update(a, b, (uint32_t)t) ? 1 : 0;
            timer::KeyEvent ev;
            events += f2.update(c2.first(), (uint32_t)t, &ev) ? 1 : 0;
            events += l2.update(c2.last(), (uint32_t)t, &ev) ? 1 : 0;
        }
        CHECK(chords == 1 && events == 0, "Timer: First and Last held together: the chord, no minute change or repeat");
    }
    printf("ok   First and Last together: the chord within 100 ms, a single press 100 ms late and never with the chord\n");
}

/* ---------- the heart's touch ---------- */

static void test_heart_press()
{
    aerials::HeartPress h;
    h.press(true, 1000);
    CHECK(!h.hold(false, 1300), "held 300 ms: nothing yet");
    CHECK(h.release(true, 1350), "released at 350 ms: a tap, it marks or unmarks");
    h.press(true, 2000);
    CHECK(!h.hold(false, 2500) && h.hold(false, 2000 + aerials::HEART_LONG_MS), "held 600 ms: the mode switches");
    CHECK(!h.hold(false, 3500), "only once per press");
    CHECK(!h.release(true, 3600), "its release does not also mark");
    h.press(true, 4000);
    CHECK(!h.hold(true, 4100) && !h.hold(false, 4800), "a finger that moved (a swipe) never switches");
    CHECK(!h.release(true, 4850), "nor marks");
    h.press(false, 5000);
    CHECK(!h.hold(false, 5700) && !h.release(true, 5100), "the heart was hidden when the finger went down: nothing");
    h.press(true, 6000);
    CHECK(!h.release(false, 6100), "a swipe that started on the heart: nothing");
    printf("ok   the heart: a tap marks, a 600 ms hold switches the mode once, a swipe does nothing\n");
}

/* ---------- where things sit ---------- */

// The panel's visible edge (test_pin.cpp's table): for rows 0, 4, 8, ... from the top or bottom, the first
// visible x from the side.
static const float VISIBLE_X[] = {95.4f, 53.5f, 42.4f, 34.8f, 28.8f, 23.9f, 19.8f, 16.5f, 13.6f, 11.1f, 9.1f, 7.3f,
                                  5.8f, 4.5f, 3.4f, 2.5f, 1.8f, 1.2f, 0.8f, 0.5f, 0.2f, 0.1f, 0.0f, 0.0f};

static float visible_from(int row_from_edge)
{
    int i = row_from_edge / 4;
    int n = (int)(sizeof(VISIBLE_X) / sizeof(VISIBLE_X[0]));
    return (i < n) ? VISIBLE_X[i] : 0.0f;
}

struct Pic {
    int w = 0;
    int h = 0;
    std::vector<uint16_t> color;
    std::vector<uint8_t> alpha;
    std::vector<uint16_t> span;
    int a(int c, int r) const
    {
        return alpha[(size_t)r * w + c];
    }
    int gray(int c, int r) const
    {
        return ((color[(size_t)r * w + c] >> 5) & 0x3F) * 255 / 63;
    }
};

// The favorites heart exactly as both apps draw it.
static Pic fav_heart_pic(bool filled, int alpha_max = 255)
{
    Pic p;
    p.w = p.h = aerials::PIN_PIC;
    p.color.assign((size_t)p.w * p.h, 0);
    p.alpha.assign((size_t)p.w * p.h, 0);
    p.span.assign((size_t)p.h * 2, 0);
    aerials::draw_fav_heart_overlay(filled, p.color.data(), p.alpha.data(), p.span.data(), alpha_max);
    return p;
}

// The box of a picture's white ink (the line, not its shadow): x0, y0, x1, y1 inclusive.
struct Ink {
    int x0 = 1 << 30, y0 = 1 << 30, x1 = -1, y1 = -1;
};

static Ink ink_box(const Pic &p)
{
    Ink b;
    for (int y = 0; y < p.h; y++) {
        for (int x = 0; x < p.w; x++) {
            if ((p.a(x, y) >= 60) && (p.gray(x, y) > 200)) {
                b.x0 = std::min(b.x0, x);
                b.y0 = std::min(b.y0, y);
                b.x1 = std::max(b.x1, x);
                b.y1 = std::max(b.y1, y);
            }
        }
    }
    return b;
}

static Pic pin_pic(bool filled, int alpha_max = 255)
{
    Pic p;
    p.w = p.h = aerials::PIN_PIC;
    p.color.assign((size_t)p.w * p.h, 0);
    p.alpha.assign((size_t)p.w * p.h, 0);
    p.span.assign((size_t)p.h * 2, 0);
    aerials::draw_pin_overlay(filled, p.color.data(), p.alpha.data(), p.span.data(), alpha_max);
    return p;
}

// Every white pixel of a heart picture at (x0, y0) sits on the visible glass, 32 px from the top and bottom.
static void check_visible(const char *what, const Pic &p, int x0, int y0)
{
    const int S = aerials::LAYOUT_SCREEN;
    for (int r = 0; r < p.h; r++) {
        for (int c = 0; c < p.w; c++) {
            if ((p.a(c, r) < 60) || (p.gray(c, r) < 200)) {
                continue;
            }
            int sx = x0 + c;
            int sy = y0 + r;
            int from_tb = std::min(sy, S - 1 - sy);
            int from_side = std::min(sx, S - 1 - sx);
            CHECK(from_tb >= 32, "%s: pixel (%d, %d) within 32 px of the top or bottom", what, sx, sy);
            CHECK(from_side + 0.5f >= visible_from(from_tb) + 8.0f, "%s: pixel (%d, %d) too close to the round corner",
                  what, sx, sy);
        }
    }
}

static bool boxes_overlap(int ax0, int ay0, int ax1, int ay1, int bx0, int by0, int bx1, int by1)
{
    return (ax0 < bx1) && (bx0 < ax1) && (ay0 < by1) && (by0 < ay1);
}

// Every white pixel of the Timer's heart at (x0, y0) is inside the ring's inner edge (the ringing ring, the
// wider one: center line 20 px in, 20 px wide, 56 px corner radius) with 2 px to spare.
static void check_inside_ring(const Pic &p, int x0, int y0)
{
    const int S = timer::SCREEN;
    const float inset = 20.0f;
    const float r = 56.0f;
    const float inner = inset + 10.0f + 2.0f;
    for (int y = 0; y < p.h; y++) {
        for (int x = 0; x < p.w; x++) {
            if ((p.a(x, y) < 60) || (p.gray(x, y) < 200)) {
                continue;
            }
            float sx = x0 + x + 0.5f;
            float sy = y0 + y + 0.5f;
            // The top right corner's arc is centered (S - inset - r, inset + r).
            float cx = S - inset - r;
            float cy = inset + r;
            bool ok;
            if ((sx > cx) && (sy < cy)) {
                ok = hypotf(sx - cx, sy - cy) <= r - (inner - inset);
            } else {
                ok = (sy >= inner) && (sx <= S - inner);
            }
            CHECK(ok, "Timer heart pixel (%.0f, %.0f) is not inside the ring", sx, sy);
        }
    }
}

static void test_layout()
{
    const int S = aerials::LAYOUT_SCREEN;
    // Aerials: the heart mirrors the pin into the top right, or into the bottom right beside the corner clock.
    CHECK(aerials::HEART_CX == S - aerials::PIN_CX && aerials::HEART_TOP_CY == aerials::PIN_CY &&
          aerials::HEART_BOTTOM_CY == S - aerials::PIN_CY, "Aerials: the heart's two places mirror the pin's inset");
    struct Mode {
        const char *name;
        bool clock, title, analog;
        bool bottom;
    };
    const Mode modes[] = {
        {"corner clock and caption", true, true, false, true},
        {"center clock", true, false, false, false},
        {"analog clock", true, false, true, false},
        {"caption only", false, true, false, false},
        {"nothing", false, false, false, false},
    };
    for (const Mode &m : modes) {
        aerials::Layout l = aerials::layout_for(m.clock, m.title, m.analog);
        bool bottom = aerials::heart_at_bottom(l);
        CHECK(bottom == m.bottom, "Aerials %s: the heart in the %s right", m.name, m.bottom ? "bottom" : "top");
        int cy = aerials::heart_cy(bottom);
        int hx0 = aerials::HEART_CX - aerials::PIN_PIC / 2;
        int hy0 = cy - aerials::PIN_PIC / 2;
        // Clear of the clock this mode shows.
        if (l.clock == aerials::ClockPlacement::CORNER) {
            CHECK(!boxes_overlap(hx0, hy0, hx0 + aerials::PIN_PIC, hy0 + aerials::PIN_PIC, S - aerials::CLOCK_W, 0, S,
                                 aerials::CLOCK_H), "Aerials %s: the heart is clear of the corner clock", m.name);
        }
        if (l.clock == aerials::ClockPlacement::CENTER) {
            CHECK(!boxes_overlap(hx0, hy0, hx0 + aerials::PIN_PIC, hy0 + aerials::PIN_PIC, aerials::CENTER_X,
                                 aerials::CENTER_Y, aerials::CENTER_X + aerials::CENTER_W,
                                 aerials::CENTER_Y + aerials::CENTER_H), "Aerials %s: clear of the center clock", m.name);
        }
        aerials::PinZone hz = aerials::heart_zone(bottom);
        aerials::PinZone pz = aerials::pin_zone();
        CHECK(hz.x0 == S - pz.x1 && hz.x1 == S, "Aerials %s: the target mirrors the pin's across", m.name);
        CHECK(bottom ? (hz.y0 == S - pz.y1 && hz.y1 == S) : (hz.y0 == 0 && hz.y1 == pz.y1),
              "Aerials %s: and up or down", m.name);
        CHECK(aerials::on_heart(aerials::HEART_CX, cy, bottom) && !aerials::on_heart(aerials::HEART_CX, cy, !bottom) &&
              !aerials::on_pin(aerials::HEART_CX, cy) && !aerials::on_heart(aerials::PIN_CX, aerials::PIN_CY, bottom),
              "Aerials %s: a tap on the heart hits it (only where it is), not the pin", m.name);
        for (bool filled : {false, true}) {
            check_visible("Aerials heart", fav_heart_pic(filled), hx0, hy0);
        }
    }
    // Timer: the heart mirrors the Timer pin into the top right, inside the ring, with nothing else there.
    CHECK(timer::HEART_CX == timer::SCREEN - timer::PIN_CX && timer::HEART_CY == timer::PIN_CY,
          "Timer: the heart mirrors the pin's top left inset into the top right (%d, %d)", timer::HEART_CX,
          timer::HEART_CY);
    for (bool filled : {false, true}) {
        Pic p = fav_heart_pic(filled);
        check_visible("Timer heart", p, timer::HEART_PIC_X, timer::HEART_PIC_Y);
        check_inside_ring(p, timer::HEART_PIC_X, timer::HEART_PIC_Y);
    }
    const int hx1 = timer::HEART_PIC_X + aerials::PIN_PIC;
    const int hy1 = timer::HEART_PIC_Y + aerials::PIN_PIC;
    CHECK(!boxes_overlap(timer::HEART_PIC_X, timer::HEART_PIC_Y, hx1, hy1, timer::DIGITS_X, timer::DIGITS_Y,
                         timer::DIGITS_X + timer::DIGITS_W, timer::DIGITS_Y + timer::DIGITS_H) &&
          !boxes_overlap(timer::HEART_PIC_X, timer::HEART_PIC_Y, hx1, hy1, timer::BTN_PIC_X, timer::BTN_PIC_Y,
                         timer::BTN_PIC_X + timer::BTN_PIC_W, timer::BTN_PIC_Y + timer::BTN_PIC_H) &&
          !boxes_overlap(timer::HEART_PIC_X, timer::HEART_PIC_Y, hx1, hy1, timer::PIN_PIC_X, timer::PIN_PIC_Y,
                         timer::PIN_PIC_X + aerials::PIN_PIC, timer::PIN_PIC_Y + aerials::PIN_PIC),
          "Timer: the top right holds only the heart (clear of the digits, the controls and the pin)");
    timer::HitZone hz = timer::heart_zone();
    timer::HitZone pz = timer::pin_zone();
    CHECK(hz.x0 == timer::SCREEN - pz.x1 && hz.x1 == timer::SCREEN && hz.y0 == 0 && hz.y1 == pz.y1,
          "Timer: the target mirrors the pin's");
    CHECK(timer::button_at(timer::HEART_CX, timer::HEART_CY) == timer::Button::HEART &&
          timer::button_at(timer::SCREEN - 1, 0) == timer::Button::HEART, "Timer: a tap on the heart hits it");
    // The next chevron's target is as it was before the favorites: the full row height, out to the edge.
    timer::HitZone nz = timer::button_zone(timer::Button::NEXT);
    int cx = timer::button_center_x(timer::Button::NEXT);
    CHECK(nz.x0 == cx - timer::BTN_TARGET_W / 2 && nz.x1 == timer::SCREEN &&
          nz.y0 == timer::BTN_CENTER_Y - timer::BTN_TARGET_H / 2 && nz.y1 == timer::BTN_CENTER_Y + timer::BTN_TARGET_H / 2,
          "Timer: next's target is back to its own %d x %d", nz.x1 - nz.x0, nz.y1 - nz.y0);
    for (int y = nz.y0; y < nz.y1; y++) {
        CHECK(timer::button_at(timer::SCREEN - 1, y) == timer::Button::NEXT, "Timer: (479, %d) is next", y);
    }
    CHECK(!boxes_overlap(hz.x0, hz.y0, hz.x1, hz.y1, nz.x0, nz.y0, nz.x1, nz.y1), "Timer: the heart's target is far from next's");
    // The pill: centered, near the bottom (about y 360), clear of the center clock and inside the glass.
    int pw = aerials::pill_width(aerials::PillText::FAVORITES_ONLY);
    int pa = aerials::pill_width(aerials::PillText::ALL_VIDEOS);
    CHECK(pw > pa && pw + 2 * aerials::PILL_MARGIN <= aerials::PILL_PIC_W, "both pills fit their picture (%d, %d of %d)", pw,
          pa, aerials::PILL_PIC_W);
    CHECK(aerials::PILL_TOP >= aerials::CENTER_Y + aerials::CENTER_H && aerials::PILL_TOP + aerials::PILL_H <= S - 32,
          "Aerials: the pill sits under the center clock and 32 px from the bottom");
    int ring_inner = timer::SCREEN - 20 - 10;  // the ringing ring's inner edge, the wider one
    CHECK(timer::PILL_TOP + aerials::PILL_H < ring_inner, "Timer: the pill ends above the ring's bottom (%d < %d)",
          timer::PILL_TOP + aerials::PILL_H, ring_inner);
    CHECK(timer::PILL_TOP > timer::BTN_CENTER_Y + timer::BTN_CHEV_H_PX / 2, "Timer: the pill is below the controls row");
    printf("ok   Aerials: the heart top right, bottom right beside the corner clock; Timer: top right inside the ring; "
           "next's target as before\n");
}

/* ---------- drawing ---------- */

// The app sources, to check what they do with the heart's slot.
static std::string source(const char *path)
{
    return read_file(std::string(COMPONENTS_DIR) + "/" + path);
}

static void test_heart_drawing()
{
    const int P = aerials::PIN_PIC;
    Pic outline = fav_heart_pic(false);
    Pic filled = fav_heart_pic(true);
    Pic pin = pin_pic(false);
    Pic pin_f = pin_pic(true);
    int c = P / 2;
    CHECK(outline.a(c, c) == 0 || outline.gray(c, c) < 100, "outline: the middle is empty (only shadow)");
    const int a60 = (int)(aerials::PIN_OPACITY * 255.0f + 0.5f);
    CHECK(filled.gray(c, c) > 240 && filled.a(c, c) == a60, "filled: the middle is white at 60%%, got gray %d alpha %d",
          filled.gray(c, c), filled.a(c, c));
    // The same opacity as the pin: no pixel of either look is more opaque than the pin's line.
    int heart_max = 0;
    int pin_max = 0;
    int opaque_outline = 0;
    int opaque_filled = 0;
    for (int i = 0; i < P * P; i++) {
        heart_max = std::max({heart_max, (int)outline.alpha[(size_t)i], (int)filled.alpha[(size_t)i]});
        pin_max = std::max({pin_max, (int)pin.alpha[(size_t)i], (int)pin_f.alpha[(size_t)i]});
        opaque_outline += (outline.alpha[(size_t)i] >= 150) ? 1 : 0;
        opaque_filled += (filled.alpha[(size_t)i] >= 150) ? 1 : 0;
    }
    CHECK(heart_max == pin_max && heart_max == a60, "the heart is never more opaque than the pin's 60%% (%d, %d)",
          heart_max, pin_max);
    CHECK(opaque_filled > 2 * opaque_outline, "filled covers much more than the outline (%d, %d)", opaque_filled,
          opaque_outline);
    // Overlay pictures (alpha 0..32) too: at most the pin's 19 of 32, filled or not.
    for (bool f : {false, true}) {
        Pic o = fav_heart_pic(f, 32);
        Pic po = pin_pic(f, 32);
        int hm = 0;
        int pm = 0;
        for (int i = 0; i < P * P; i++) {
            hm = std::max(hm, (int)o.alpha[(size_t)i]);
            pm = std::max(pm, (int)po.alpha[(size_t)i]);
        }
        CHECK(hm == pm && hm < 32, "overlay %s: the heart's top alpha %d is the pin's %d, never 32", f ? "filled" : "outline",
              hm, pm);
    }
    // No flash: neither app changes the heart's slot fade or brightens it; a tap only redraws the fill.
    for (const char *app : {"brookesia_app_aerials/esp_brookesia_app_aerials.cpp",
                            "brookesia_app_timer/esp_brookesia_app_timer.cpp"}) {
        std::string src = source(app);
        CHECK(src.size() > 1000, "read %s", app);
        CHECK(src.find("set_fade(IMG_HEART") == std::string::npos && src.find("set_fade(PIC_HEART") == std::string::npos,
              "%s: the heart's slot is never faded (no brighten flash)", app);
        CHECK(src.find("FLASH") == std::string::npos && src.find("flash_until") == std::string::npos,
              "%s: no flash timing", app);
        CHECK(src.find("draw_fav_heart") != std::string::npos, "%s: draws the heart with draw_fav_heart", app);
    }
    // The same size as the pin: as tall as the pin's ink, centered on the same spot, in the heart's own proportions
    // (one scale both ways, no stretch).
    aerials::HeartScale k = aerials::heart_pin_scale();
    CHECK(k.sx == k.sy, "the heart is scaled evenly (%.3f, %.3f)", k.sx, k.sy);
    aerials::GridBox g = aerials::heart_grid_box();
    const float grid_aspect = (g.x1 - g.x0) / (g.y1 - g.y0);
    for (bool f : {false, true}) {
        Ink h = ink_box(fav_heart_pic(f));
        Ink pb = ink_box(pin_pic(f));
        int hh = h.y1 - h.y0;
        int ph = pb.y1 - pb.y0;
        CHECK(std::abs(hh - ph) <= 1, "%s: the heart's ink is as tall as the pin's (%d, %d)", f ? "filled" : "outline", hh,
              ph);
        CHECK(std::abs((h.y0 + h.y1) - (pb.y0 + pb.y1)) <= 2 && std::abs((h.x0 + h.x1) - (pb.x0 + pb.x1)) <= 2,
              "%s: centered on the pin's spot", f ? "filled" : "outline");
        // The ink's own aspect: the outline's grid aspect, with the 3 px stroke added both ways.
        float want = ((g.x1 - g.x0) * k.sx + aerials::PIN_STROKE) / ((g.y1 - g.y0) * k.sy + aerials::PIN_STROKE);
        float got = (float)(h.x1 - h.x0 + 1) / (float)(hh + 1);
        CHECK(std::fabs(got - want) < 0.06f, "%s: the heart keeps its proportions (w/h %.3f, want %.3f; outline %.3f)",
              f ? "filled" : "outline", got, want, grid_aspect);
    }
    // The stroke is 3 px across: along a row through the lobes.
    Ink hb = ink_box(outline);
    int row = hb.y0 + (hb.y1 - hb.y0) / 3;
    int run = 0;
    int best = 0;
    for (int x = 0; x < P / 2; x++) {
        bool white = (outline.a(x, row) >= 85) && (outline.gray(x, row) > 200);
        run = white ? run + 1 : 0;
        best = std::max(best, run);
    }
    CHECK(best >= 2 && best <= 5, "the stroke is about 3 px wide, got %d", best);
    // The shadow: below the heart's bottom tip there is dark, partly opaque shade.
    Ink fb = ink_box(filled);
    CHECK(filled.a(P / 2, fb.y1 + 2) > 0 && filled.gray(P / 2, fb.y1 + 2) < 60, "a soft dark shadow under it");
    printf("ok   the heart: the pin's 3 px white stroke, 60%% and shadow, as tall as the pin in its own proportions; no flash\n");
}

// A PNG of w x h RGB pixels.
static bool write_png(const std::string &path, int w, int h, const std::vector<uint8_t> &rgb)
{
    std::vector<uint8_t> raw;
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

// Blends a picture (alpha 0..alpha_max) at (x0, y0) over an RGB background of width w.
static void blend(std::vector<uint8_t> &rgb, int w, const Pic &p, int x0, int y0, int alpha_max)
{
    for (int r = 0; r < p.h; r++) {
        for (int c = 0; c < p.w; c++) {
            int a = p.a(c, r);
            if (a == 0) {
                continue;
            }
            uint16_t v = p.color[(size_t)r * p.w + c];
            int cr = ((v >> 11) & 0x1F) * 255 / 31;
            int cg = ((v >> 5) & 0x3F) * 255 / 63;
            int cb = (v & 0x1F) * 255 / 31;
            uint8_t *d = &rgb[((size_t)(y0 + r) * w + (x0 + c)) * 3];
            d[0] = (uint8_t)((d[0] * (alpha_max - a) + cr * a) / alpha_max);
            d[1] = (uint8_t)((d[1] * (alpha_max - a) + cg * a) / alpha_max);
            d[2] = (uint8_t)((d[2] * (alpha_max - a) + cb * a) / alpha_max);
        }
    }
}

static Pic pill_pic(aerials::PillText which, int alpha_max)
{
    Pic p;
    p.w = aerials::PILL_PIC_W;
    p.h = aerials::PILL_PIC_H;
    p.color.assign((size_t)p.w * p.h, 0);
    p.alpha.assign((size_t)p.w * p.h, 0);
    p.span.assign((size_t)p.h * 2, 0);
    aerials::draw_fav_pill(which, p.color.data(), p.alpha.data(), p.span.data(), alpha_max);
    return p;
}

static void test_pill_drawing(const char *out_dir)
{
    for (aerials::PillText which : {aerials::PillText::FAVORITES_ONLY, aerials::PillText::ALL_VIDEOS}) {
        bool fav = (which == aerials::PillText::FAVORITES_ONLY);
        Pic p = pill_pic(which, 32);
        int pw = aerials::pill_width(which);
        int x0 = (p.w - pw) / 2;
        int y0 = aerials::PILL_MARGIN;
        int cy = y0 + aerials::PILL_H / 2;
        CHECK(p.a(0, 0) == 0 && p.a(p.w - 1, 0) == 0, "%s: the picture's corners are clear", fav ? "fav" : "all");
        CHECK(p.a(x0 + 2, y0 + 2) < 32, "%s: the pill's corner is rounded off", fav ? "fav" : "all");
        CHECK(p.a(x0 + pw / 2, y0 + 1) == 32 && p.a(x0 + 1, cy) >= 24, "%s: the pill is opaque, fully rounded",
              fav ? "fav" : "all");
        CHECK(p.a(x0 + pw / 2, y0 + aerials::PILL_H + 3) > 0 && p.a(x0 + pw / 2, y0 + aerials::PILL_H + 3) < 20,
              "%s: a soft shadow under it", fav ? "fav" : "all");
        // Dark text on white: dark pixels in the text, white at the pill's ends.
        int dark = 0;
        for (int x = x0; x < x0 + pw; x++) {
            for (int y = y0; y < y0 + aerials::PILL_H; y++) {
                dark += ((p.a(x, y) == 32) && (p.gray(x, y) < 60)) ? 1 : 0;
            }
        }
        CHECK(dark > 300, "%s: dark text, %d dark pixels", fav ? "fav" : "all", dark);
        CHECK(p.gray(x0 + 6, cy) > 240, "%s: white at its end", fav ? "fav" : "all");
        // The heart: dark in the middle of its box, before the text.
        int hx = x0 + aerials::PILL_PAD_X + aerials::PILL_HEART_BOX / 2;
        if (fav) {
            CHECK(p.gray(hx, cy) < 60 && p.gray(hx, cy - 9) > 200, "fav: the dark heart in its box, between its lobes' tops");
        }
        // The dark parts start PILL_PAD_X in.
        int first_dark = pw;
        for (int x = x0; x < x0 + pw; x++) {
            for (int y = y0; y < y0 + aerials::PILL_H; y++) {
                if ((p.a(x, y) == 32) && (p.gray(x, y) < 60)) {
                    first_dark = std::min(first_dark, x - x0);
                }
            }
        }
        // The heart's ink starts 5 of its box's 24 grid units in (the mockup's path).
        int want = aerials::PILL_PAD_X + (fav ? 5 * aerials::PILL_HEART_BOX / 24 : 0);
        CHECK(first_dark >= want - 1 && first_dark <= want + 2, "%s: the content starts %d px in, got %d",
              fav ? "fav" : "all", want, first_dark);
        // Its spans are right: nothing outside them.
        for (int r = 0; r < p.h; r++) {
            for (int c = 0; c < p.w; c++) {
                if ((p.a(c, r) != 0) && ((c < p.span[2 * r]) || (c >= p.span[2 * r + 1]))) {
                    CHECK(false, "pixel (%d, %d) outside its row's span", c, r);
                    r = p.h;
                    break;
                }
            }
        }
    }
    CHECK(aerials::FAV_PILL_SHOW_MS == 2000, "the pill shows about 2 s");
    if (out_dir == nullptr) {
        return;
    }
    // A sky colored 480 x 480 screen with both pills (Aerials' place, and the Timer's), the pin and
    // the heart, to look at.
    const int S = 480;
    std::vector<uint8_t> rgb((size_t)S * S * 3);
    for (int y = 0; y < S; y++) {
        for (int x = 0; x < S; x++) {
            uint8_t *d = &rgb[((size_t)y * S + x) * 3];
            d[0] = (uint8_t)(110 + y * 100 / S);
            d[1] = (uint8_t)(160 + y * 50 / S);
            d[2] = (uint8_t)(220 - y * 60 / S);
        }
    }
    blend(rgb, S, pill_pic(aerials::PillText::FAVORITES_ONLY, 255), (S - aerials::PILL_PIC_W) / 2,
          aerials::PILL_TOP - aerials::PILL_MARGIN, 255);
    blend(rgb, S, pill_pic(aerials::PillText::ALL_VIDEOS, 255), (S - aerials::PILL_PIC_W) / 2,
          timer::PILL_TOP - aerials::PILL_MARGIN, 255);
    blend(rgb, S, pin_pic(true), aerials::PIN_CX - aerials::PIN_PIC / 2, aerials::PIN_CY - aerials::PIN_PIC / 2, 255);
    // The heart top right (every mode but the corner clock's), and at the bottom right (the corner clock mode's
    // place) filled, with an outlined one beside it.
    blend(rgb, S, fav_heart_pic(false), aerials::HEART_CX - aerials::PIN_PIC / 2,
          aerials::HEART_TOP_CY - aerials::PIN_PIC / 2, 255);
    blend(rgb, S, fav_heart_pic(true), aerials::HEART_CX - aerials::PIN_PIC / 2,
          aerials::HEART_BOTTOM_CY - aerials::PIN_PIC / 2, 255);
    blend(rgb, S, fav_heart_pic(false), aerials::HEART_CX - aerials::PIN_PIC / 2 - 60,
          aerials::HEART_BOTTOM_CY - aerials::PIN_PIC / 2, 255);
    std::string path = std::string(out_dir) + "/fav_screen.png";
    CHECK(write_png(path, S, S, rgb), "wrote %s", path.c_str());
    // The pin and the heart side by side at 4x on a mid gray, outlined then filled, to compare their sizes:
    // pin, heart, pin, heart.
    const int P = aerials::PIN_PIC;
    const int Z = 4;
    std::vector<uint8_t> row((size_t)4 * P * P * 3, 0);
    for (size_t i = 0; i < row.size(); i++) {
        row[i] = 96;
    }
    const Pic pics[4] = {pin_pic(false), fav_heart_pic(false), pin_pic(true), fav_heart_pic(true)};
    for (int k = 0; k < 4; k++) {
        blend(row, 4 * P, pics[k], k * P, 0, 255);
    }
    std::vector<uint8_t> big((size_t)4 * P * Z * P * Z * 3);
    for (int y = 0; y < P * Z; y++) {
        for (int x = 0; x < 4 * P * Z; x++) {
            const uint8_t *src = &row[((size_t)(y / Z) * 4 * P + x / Z) * 3];
            uint8_t *d = &big[((size_t)y * 4 * P * Z + x) * 3];
            d[0] = src[0];
            d[1] = src[1];
            d[2] = src[2];
        }
    }
    path = std::string(out_dir) + "/fav_pin_heart.png";
    CHECK(write_png(path, 4 * P * Z, P * Z, big), "wrote %s", path.c_str());
}

// The small heart next to the pin in favorites only is gone: nothing in the two apps names it, and the
// Timer's picture bits run on from the heart straight to the pill.
static void test_no_badge()
{
    const char *files[] = {
        "../../components/brookesia_app_aerials/esp_brookesia_app_aerials.cpp",
        "../../components/brookesia_app_aerials/aerials_layout.hpp",
        "../../components/brookesia_app_aerials/heart_icon.hpp",
        "../../components/brookesia_app_timer/esp_brookesia_app_timer.cpp",
        "../../components/brookesia_app_timer/timer_layout.hpp",
        "../../components/brookesia_app_timer/timer_redraw.hpp",
    };
    for (const char *path : files) {
        std::string text = read_file(path);
        CHECK(text != "<missing>", "no badge: %s is readable", path);
        size_t at = 0;
        int found = 0;
        while ((at = text.find("BADGE", at)) != std::string::npos) {
            size_t b = text.rfind('\n', at);
            size_t e = text.find('\n', at);
            std::string line = text.substr((b == std::string::npos) ? 0 : b, e - ((b == std::string::npos) ? 0 : b));
            if ((line.find("COMPARE") == std::string::npos) && (line.find("OPA_BADGE_BORDER") == std::string::npos)) {
                found++;
            }
            at += 5;
        }
        CHECK(found == 0, "no badge: %s names a favorites badge %d time(s)", path, found);
    }
    printf("ok   no favorites badge in Aerials or the Timer\n");
}

int main(int argc, char **argv)
{
    const char *out_dir = (argc > 1) ? argv[1] : nullptr;
    std::string dir = std::string((out_dir != nullptr) ? out_dir : ".") + "/fav_card";
    mkdir(dir.c_str(), 0755);
    test_parse_and_match();
    test_toggle();
    test_file(dir);
    test_mode();
    test_picks();
    test_unmark_keeps_playing();
    test_chord();
    test_heart_press();
    test_layout();
    test_heart_drawing();
    test_pill_drawing(out_dir);
    test_no_badge();
    if (s_failures != 0) {
        printf("%d favorites check(s) failed\n", s_failures);
        return 1;
    }
    printf("all favorites checks passed\n");
    return 0;
}
