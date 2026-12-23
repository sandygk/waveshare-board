#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <initializer_list>
#include <new>
#include <sstream>
#include <string>
#include <type_traits>
#include "screen_idle_logic.hpp"
#include "sleep_logic.hpp"
#include "timer_logic.hpp"

using screen_idle::IdleScreen;
using screen_idle::KeyLevel;
using screen_idle::Screen;
using screen_idle::SleepKey;
using esp_brookesia::apps::timer::Key;
using esp_brookesia::apps::timer::KeyEvent;
using esp_brookesia::apps::timer::KeyHold;
using esp_brookesia::apps::timer::MINUTE_MS;
using esp_brookesia::apps::timer::TimerModel;
using esp_brookesia::apps::timer::TimerState;

static int s_failures = 0;

#define CHECK(cond, ...) do { if (!(cond)) { s_failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

constexpr uint32_t T0 = 1000;
constexpr uint32_t IDLE = screen_idle::IDLE_MS;
constexpr int MIDDLE = sleep_logic::MIDDLE;

/* ---------- when to sleep ---------- */

static void test_idle_sleeps_only_on_the_quiet_screens()
{
    for (Screen screen : {Screen::LAUNCHER, Screen::SETTINGS, Screen::TIMER_STOPPED}) {
        IdleScreen idle;
        idle.start(screen, T0);
        idle.update(screen, T0 + IDLE - 1);
        CHECK(!idle.off(), "screen %d: asleep before 5 minutes", (int)screen);
        idle.update(screen, T0 + IDLE);
        CHECK(idle.off(), "screen %d: not asleep after 5 minutes", (int)screen);
    }
    for (Screen screen : {Screen::TIMER_BUSY, Screen::OTHER}) {
        IdleScreen idle;
        idle.start(screen, T0);
        idle.update(screen, T0 + 10 * IDLE);
        CHECK(!idle.off(), "screen %d (a video, a running or ringing Timer) went to sleep", (int)screen);
    }
}

static void test_usb_upload_keeps_it_awake()
{
    IdleScreen idle;
    idle.start(Screen::LAUNCHER, T0);
    idle.activity(T0 + IDLE - 10);
    idle.update(Screen::LAUNCHER, T0 + IDLE);
    CHECK(!idle.off(), "slept during an upload");
    idle.update(Screen::LAUNCHER, T0 + 2 * IDLE - 10);
    CHECK(idle.off(), "did not sleep 5 minutes after the upload ended");
}

static void test_never_sleeps_with_a_key_down()
{
    bool none[3] = {false, false, false};
    CHECK(sleep_logic::keys_at_rest(none), "all keys up is at rest");
    for (int i = 0; i < 3; i++) {
        bool down[3] = {false, false, false};
        down[i] = true;
        CHECK(!sleep_logic::keys_at_rest(down), "key %d down is not at rest", i);
    }
}

/* ---------- Middle: sleep now ---------- */

// Feeds Middle's level every 20 ms: held for held_ms, then up. Returns true when it asked for sleep.
static bool press_middle(SleepKey &key, Screen screen, uint32_t start, uint32_t held_ms, Screen release_on)
{
    bool slept = false;
    uint32_t t = start;
    for (; t < start + held_ms; t += 20) {
        slept = key.update(true, screen, t) || slept;
    }
    slept = key.update(false, release_on, t) || slept;
    slept = key.update(false, release_on, t + 20) || slept;
    return slept;
}

// Settings: a short Middle press powers the board off. On the launcher Middle opens the highlighted folder or app
// (main/launcher_nav.hpp) since 2026-12-06, so it no longer sleeps there.
static void test_short_middle_sleeps_in_settings()
{
    SleepKey key;
    CHECK(press_middle(key, Screen::SETTINGS, T0, 200, Screen::SETTINGS), "a short Middle press in Settings did not sleep");
    SleepKey launcher;
    CHECK(!press_middle(launcher, Screen::LAUNCHER, T0, 200, Screen::LAUNCHER),
          "a short Middle press on the launcher put it to sleep: it opens the highlighted tile instead");
    CHECK(!screen_idle::middle_sleeps(Screen::LAUNCHER) && screen_idle::middle_sleeps(Screen::SETTINGS),
          "Middle sleeps in Settings only");
}

static void test_middle_sleeps_on_release_not_on_press()
{
    SleepKey key;
    bool on_press = false;
    for (uint32_t t = T0; t < T0 + 300; t += 20) {
        on_press = key.update(true, Screen::SETTINGS, t) || on_press;
    }
    CHECK(!on_press, "slept while Middle was still down");
    CHECK(key.update(false, Screen::SETTINGS, T0 + 300), "did not sleep on the release");
}

static void test_long_middle_never_sleeps()
{
    SleepKey key;
    CHECK(SleepKey::LONG_MS == KeyHold::LONG_MS, "the sleep key's long press (%u ms) differs from the Timer's (%u)",
          (unsigned)SleepKey::LONG_MS, (unsigned)KeyHold::LONG_MS);
    CHECK(!press_middle(key, Screen::SETTINGS, T0, SleepKey::LONG_MS, Screen::SETTINGS),
          "a press of %u ms put it to sleep", (unsigned)SleepKey::LONG_MS);
    CHECK(!press_middle(key, Screen::SETTINGS, T0 + 5000, 3000, Screen::SETTINGS), "a 3 s press put it to sleep");
    CHECK(press_middle(key, Screen::SETTINGS, T0 + 10000, SleepKey::LONG_MS - 40, Screen::SETTINGS),
          "a press just under the long press did not sleep");
}

static void test_middle_does_not_sleep_elsewhere()
{
    for (Screen screen : {Screen::TIMER_STOPPED, Screen::TIMER_BUSY, Screen::OTHER}) {
        SleepKey key;
        CHECK(!press_middle(key, screen, T0, 200, screen), "Middle on screen %d put it to sleep", (int)screen);
    }
    SleepKey key;
    CHECK(!press_middle(key, Screen::SETTINGS, T0, 200, Screen::OTHER),
          "a press that started in Settings and ended in an app put it to sleep");
    CHECK(!press_middle(key, Screen::OTHER, T0 + 1000, 200, Screen::SETTINGS),
          "a press that started in an app and ended in Settings put it to sleep");
}

/* ---------- the key that turned the board on is swallowed ---------- */

// A power on by Middle: the press may still be down when the launcher's polling starts. Fed as screen_idle
// feeds it (KeyLevel from the saved resting level, IdleScreen's filter, then the sleep key), that press
// must neither power the board off again nor reach anything, and the next press must.
static void test_waking_middle_does_not_sleep_again()
{
    for (int rest : {0, 1}) {
        IdleScreen idle;
        idle.start(Screen::SETTINGS, T0);
        idle.swallow_wake_key(MIDDLE);
        KeyLevel level;
        SleepKey key;
        int pressed = 1 - rest;
        level.start_known(rest, pressed);
        CHECK(idle.key_swallowed(), "rest %d: the waking key should count as held", rest);
        bool slept = false;
        bool seen_down = false;
        uint32_t t = T0;
        for (int i = 0; i < 6; i++, t += 20) {
            bool seen = idle.key(MIDDLE, level.update(pressed), t);
            seen_down = seen_down || seen;
            slept = key.update(seen, Screen::SETTINGS, t) || slept;
        }
        CHECK(idle.key_swallowed(), "rest %d: the swallow ended while the key was still held", rest);
        for (int i = 0; i < 4; i++, t += 20) {
            bool seen = idle.key(MIDDLE, level.update(rest), t);
            seen_down = seen_down || seen;
            slept = key.update(seen, Screen::SETTINGS, t) || slept;
        }
        CHECK(!seen_down, "rest %d: the waking Middle press reached the screen", rest);
        CHECK(!slept, "rest %d: the waking Middle press put it back to sleep", rest);
        CHECK(!idle.key_swallowed(), "rest %d: still swallowing after the release", rest);
        for (int i = 0; i < 6; i++, t += 20) {
            slept = key.update(idle.key(MIDDLE, level.update(pressed), t), Screen::SETTINGS, t) || slept;
        }
        for (int i = 0; i < 4; i++, t += 20) {
            slept = key.update(idle.key(MIDDLE, level.update(rest), t), Screen::SETTINGS, t) || slept;
        }
        CHECK(slept, "rest %d: the next short press of Middle did not sleep", rest);
    }
}

// The power key already released when polling starts (the usual case: the boot takes about 3 s), or a
// boot that USB started: nothing to swallow, the next press acts.
static void test_waking_key_released_before_polling()
{
    IdleScreen idle;
    idle.start(Screen::LAUNCHER, T0);
    idle.swallow_wake_key(0);
    KeyLevel level;
    level.start_known(1, 1);
    CHECK(!idle.key(0, level.update(1), T0), "an up key reads up");
    CHECK(!idle.key_swallowed(), "the swallow should end at the first up reading");
    level.update(0);
    CHECK(idle.key(0, level.update(0), T0 + 40), "the next press of First must act");
}

// With the resting level known, a key held from the power on reads held at once; started from its first
// level (when no level was ever saved) it would be taken for the rest and its release for a press.
static void test_known_resting_level_reads_a_held_key()
{
    KeyLevel k;
    k.start_known(0, 1);
    CHECK(k.update(1), "Middle resting low and held at boot reads held");
    k.update(0);
    CHECK(!k.update(0), "and its release reads up");
    KeyLevel first;
    first.start_known(1, 0);
    CHECK(first.update(0), "First resting high and held at boot reads held");
}

/* ---------- what is saved in flash, and how it comes back ---------- */

// NVS as the tests see it: blobs by key, and switches to make a write or an erase fail.
class FakeStore : public sleep_logic::Store {
public:
    static constexpr int MAX = 4;
    struct Entry {
        char key[16] = {};
        uint8_t data[64] = {};
        size_t len = 0;
        bool used = false;
    };
    Entry entries[MAX];
    bool fail_write = false;
    bool fail_erase = false;
    int reads = 0;
    int erases = 0;

    Entry *find(const char *key)
    {
        for (Entry &e : entries) {
            if (e.used && (strcmp(e.key, key) == 0)) {
                return &e;
            }
        }
        return nullptr;
    }

    bool has(const char *key)
    {
        return find(key) != nullptr;
    }

    bool read(const char *key, void *buf, size_t len) override
    {
        reads++;
        Entry *e = find(key);
        if ((e == nullptr) || (e->len != len)) {
            return false;
        }
        memcpy(buf, e->data, len);
        return true;
    }

    bool write(const char *key, const void *buf, size_t len) override
    {
        if (fail_write || (len > sizeof(Entry::data))) {
            return false;
        }
        Entry *e = find(key);
        for (int i = 0; (e == nullptr) && (i < MAX); i++) {
            if (!entries[i].used) {
                e = &entries[i];
                e->used = true;
                snprintf(e->key, sizeof(e->key), "%s", key);
            }
        }
        if (e == nullptr) {
            return false;
        }
        memcpy(e->data, buf, len);
        e->len = len;
        return true;
    }

    bool erase(const char *key) override
    {
        erases++;
        if (fail_erase) {
            return false;
        }
        Entry *e = find(key);
        if (e != nullptr) {
            e->used = false;
        }
        return true;
    }
};

constexpr int RESTING[3] = {1, 0, 1};

static sleep_logic::TimerSave paused_timer(int minutes, int64_t left)
{
    sleep_logic::TimerSave t;
    t.paused = true;
    t.full_minutes = minutes;
    t.remaining_ms = left;
    return t;
}

// The Timer as the Timer app saves it, through a power off and the next boot.
static bool roundtrip(const TimerModel &before, int64_t now, TimerModel *after, sleep_logic::BootState *out)
{
    sleep_logic::TimerSave save;
    if (!before.sleep_save(now, &save.paused, &save.full_minutes, &save.remaining_ms)) {
        return false;
    }
    FakeStore flash;
    sleep_logic::PowerOffSave saved = sleep_logic::save_before_power_off(flash, RESTING, &save);
    if (!saved.timer_saved) {
        return false;
    }
    *out = sleep_logic::take_at_boot(flash);
    if (!out->has_timer) {
        return false;
    }
    after->restore(out->timer.full_minutes, out->timer.remaining_ms, out->timer.paused);
    return true;
}

static void test_paused_timer_comes_back_paused_at_the_time_left()
{
    TimerModel m(10);
    m.on_key(Key::MIDDLE, KeyEvent::PRESS, 0);
    m.on_key(Key::MIDDLE, KeyEvent::PRESS, 157000);  // paused at 7:23
    CHECK(m.state() == TimerState::PAUSED, "setup: paused");
    TimerModel back;
    sleep_logic::BootState r;
    CHECK(roundtrip(m, 900000, &back, &r), "a paused Timer was not saved");
    CHECK(back.state() == TimerState::PAUSED, "came back in state %d, not paused", (int)back.state());
    CHECK(back.remaining_ms(0) == 443000, "came back with %lld ms left, not 443000", (long long)back.remaining_ms(0));
    CHECK(back.full_minutes() == 10, "full time %d, not 10", back.full_minutes());
    CHECK(fabsf(back.ring_fraction(0) - m.ring_fraction(900000)) < 1e-6f, "the ring moved: %f, was %f",
          back.ring_fraction(0), m.ring_fraction(900000));
    // Middle then goes on from the time left.
    back.on_key(Key::MIDDLE, KeyEvent::PRESS, 1000000);
    CHECK(back.state() == TimerState::RUNNING && back.remaining_ms(1000000 + 3000) == 440000,
          "Middle did not go on from the time left");
}

static void test_set_timer_comes_back_at_its_full_time()
{
    TimerModel m(10);
    m.on_key(Key::LAST, KeyEvent::PRESS, 0);  // 11:00, set
    TimerModel back;
    sleep_logic::BootState r;
    CHECK(roundtrip(m, 5000, &back, &r), "a set Timer was not saved");
    CHECK(!r.timer.paused, "a set Timer came back paused");
    CHECK(back.state() == TimerState::SET, "came back in state %d, not set", (int)back.state());
    CHECK(back.full_minutes() == 11 && back.remaining_ms(0) == 11 * MINUTE_MS, "came back at %d min, %lld ms",
          back.full_minutes(), (long long)back.remaining_ms(0));
    CHECK(back.ring_fraction(0) == 0.0f, "a set Timer's ring is empty");
}

static void test_paused_at_full_time_comes_back_the_same()
{
    TimerModel m(20);
    m.on_key(Key::MIDDLE, KeyEvent::PRESS, 0);
    m.on_key(Key::MIDDLE, KeyEvent::PRESS, 60000);
    m.on_key(Key::FIRST, KeyEvent::PRESS, 61000);  // paused, back at the full time
    TimerModel back;
    sleep_logic::BootState r;
    CHECK(roundtrip(m, 70000, &back, &r), "not saved");
    CHECK(back.state() == m.state() && back.remaining_ms(0) == m.remaining_ms(70000),
          "came back %d with %lld ms, was %d with %lld", (int)back.state(), (long long)back.remaining_ms(0),
          (int)m.state(), (long long)m.remaining_ms(70000));
}

static void test_running_and_ringing_timers_are_not_saved()
{
    bool paused;
    int minutes;
    int64_t left;
    TimerModel m(1);
    m.on_key(Key::MIDDLE, KeyEvent::PRESS, 0);
    CHECK(!m.sleep_save(1000, &paused, &minutes, &left), "a running Timer was saved");
    m.tick(61000);
    CHECK(m.state() == TimerState::RINGING, "setup: ringing");
    CHECK(!m.sleep_save(61000, &paused, &minutes, &left), "a ringing Timer was saved");
}

// The saved Timer comes back at the next boot only, never at the one after.
static void test_saved_timer_comes_back_once()
{
    FakeStore flash;
    sleep_logic::TimerSave t = paused_timer(10, 300000);
    sleep_logic::save_before_power_off(flash, RESTING, &t);
    sleep_logic::BootState first = sleep_logic::take_at_boot(flash);
    CHECK(first.has_timer && first.timer.paused && first.timer.remaining_ms == 300000,
          "the first boot did not get the paused Timer back");
    sleep_logic::BootState second = sleep_logic::take_at_boot(flash);
    CHECK(!second.has_timer && !second.found_timer, "the Timer came back a second time");
}

// Reading it erases it from flash at once (before the Timer opens), so a crash or a pull of the battery
// after that boot cannot bring it back either.
static void test_reading_erases_flash()
{
    FakeStore flash;
    sleep_logic::TimerSave t = paused_timer(5, 120000);
    sleep_logic::save_before_power_off(flash, RESTING, &t);
    CHECK(flash.has(sleep_logic::TIMER_KEY), "setup: the Timer is in flash");
    sleep_logic::BootState b = sleep_logic::take_at_boot(flash);
    CHECK(b.has_timer, "the Timer did not come back");
    CHECK(b.erased && !flash.has(sleep_logic::TIMER_KEY), "the Timer is still in flash after it was read");
}

// A power off that saved nothing (the power key held, an empty battery) after a boot that brought a Timer
// back: the next boot brings back nothing, not that older Timer.
static void test_power_off_without_a_save_restores_nothing()
{
    FakeStore flash;
    sleep_logic::TimerSave t = paused_timer(10, 300000);
    sleep_logic::save_before_power_off(flash, RESTING, &t);
    CHECK(sleep_logic::take_at_boot(flash).has_timer, "setup: the first boot gets the Timer");
    // ... the board runs, then the power key is held: no save.
    sleep_logic::BootState b = sleep_logic::take_at_boot(flash);
    CHECK(!b.has_timer, "a power off without a save brought back the older Timer");
    // And on a board that never saved, nothing either.
    FakeStore empty;
    sleep_logic::BootState e = sleep_logic::take_at_boot(empty);
    CHECK(!e.has_timer && !e.found_timer && e.erased, "an empty flash brought a Timer back");
}

// A power off with no Timer set (idle on the launcher) leaves no Timer in flash, even one some earlier
// boot could not erase.
static void test_power_off_without_a_timer_clears_flash()
{
    FakeStore flash;
    sleep_logic::TimerSave t = paused_timer(10, 300000);
    sleep_logic::save_before_power_off(flash, RESTING, &t);
    sleep_logic::PowerOffSave s = sleep_logic::save_before_power_off(flash, RESTING, nullptr);
    CHECK(s.cleared && !s.timer_saved, "no Timer: the save should only clear");
    CHECK(!sleep_logic::take_at_boot(flash).has_timer, "a power off without a Timer brought one back");
}

// The newest save wins: a second power off with another Timer replaces the first.
static void test_newest_save_wins()
{
    FakeStore flash;
    sleep_logic::TimerSave a = paused_timer(10, 300000);
    sleep_logic::TimerSave b = paused_timer(25, 60000);
    sleep_logic::save_before_power_off(flash, RESTING, &a);
    sleep_logic::save_before_power_off(flash, RESTING, &b);
    sleep_logic::BootState r = sleep_logic::take_at_boot(flash);
    CHECK(r.has_timer && r.timer.full_minutes == 25 && r.timer.remaining_ms == 60000, "got %d min, %lld ms",
          r.timer.full_minutes, (long long)r.timer.remaining_ms);
}

// When flash cannot erase it, the Timer is not opened: it could come back again at a later boot.
static void test_timer_that_cannot_be_erased_is_dropped()
{
    FakeStore flash;
    sleep_logic::TimerSave t = paused_timer(10, 300000);
    sleep_logic::save_before_power_off(flash, RESTING, &t);
    flash.fail_erase = true;
    sleep_logic::BootState b = sleep_logic::take_at_boot(flash);
    CHECK(b.found_timer && !b.erased, "setup: found but not erased");
    CHECK(!b.has_timer, "a Timer still in flash was opened: it would come back twice");
}

static void test_failed_write_is_reported()
{
    FakeStore flash;
    flash.fail_write = true;
    sleep_logic::TimerSave t = paused_timer(10, 300000);
    sleep_logic::PowerOffSave s = sleep_logic::save_before_power_off(flash, RESTING, &t);
    CHECK(!s.timer_saved && !s.keys_saved, "a failed write read as saved");
    flash.fail_write = false;
    CHECK(!sleep_logic::take_at_boot(flash).has_timer, "a failed write brought a Timer back");
}

static void test_damaged_record_is_ignored_and_erased()
{
    FakeStore flash;
    sleep_logic::TimerSave t = paused_timer(10, 300000);
    sleep_logic::save_before_power_off(flash, RESTING, &t);
    flash.find(sleep_logic::TIMER_KEY)->data[8] ^= 0x40;  // a byte of remaining_ms
    sleep_logic::BootState b = sleep_logic::take_at_boot(flash);
    CHECK(!b.has_timer && !b.found_timer, "a record with a changed byte was read");
    CHECK(!flash.has(sleep_logic::TIMER_KEY), "the damaged record stayed in flash");
}

// A blob of another size (an older firmware's) is not read, and is erased all the same.
static void test_other_size_is_ignored_and_erased()
{
    FakeStore flash;
    uint8_t old[20] = {1, 2, 3};
    flash.write(sleep_logic::TIMER_KEY, old, sizeof(old));
    sleep_logic::BootState b = sleep_logic::take_at_boot(flash);
    CHECK(!b.has_timer, "a blob of another size was read");
    CHECK(!flash.has(sleep_logic::TIMER_KEY), "the old blob stayed in flash");
}

// The keys' resting levels are the board's, not a state: they stay across boots and power offs without
// a save, so a power key still held at boot reads as held.
static void test_resting_levels_stay()
{
    FakeStore flash;
    sleep_logic::BootState none = sleep_logic::take_at_boot(flash);
    CHECK(!none.resting_known, "resting levels known before any save");
    sleep_logic::save_before_power_off(flash, RESTING, nullptr);
    for (int boot = 0; boot < 3; boot++) {
        sleep_logic::BootState b = sleep_logic::take_at_boot(flash);
        CHECK(b.resting_known, "boot %d: resting levels lost", boot);
        CHECK(b.resting[0] == 1 && b.resting[1] == 0 && b.resting[2] == 1, "boot %d: resting levels %d %d %d", boot,
              b.resting[0], b.resting[1], b.resting[2]);
    }
}

static void test_record_limits()
{
    sleep_logic::TimerSave t = paused_timer(10, 11 * MINUTE_MS);
    sleep_logic::TimerSave out;
    CHECK(sleep_logic::read_timer_record(sleep_logic::make_timer_record(t), &out), "not read");
    CHECK(out.paused && out.remaining_ms == 10 * MINUTE_MS, "more left than the full time: %lld",
          (long long)out.remaining_ms);
    t.remaining_ms = 0;
    sleep_logic::read_timer_record(sleep_logic::make_timer_record(t), &out);
    CHECK(!out.paused && out.remaining_ms == 10 * MINUTE_MS, "a paused Timer with nothing left opens set");
    t.full_minutes = 150;
    t.paused = false;
    sleep_logic::read_timer_record(sleep_logic::make_timer_record(t), &out);
    CHECK(out.full_minutes == 99, "full minutes %d, not 99", out.full_minutes);
    sleep_logic::TimerRecord zero;
    memset(&zero, 0, sizeof(zero));
    CHECK(!sleep_logic::read_timer_record(zero, &out), "a zero record read as saved");
}


/* ---------- hibernate on USB power ---------- */

static std::string read_text_file(const char *path)
{
    std::ifstream f(path);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

static void test_hibernate_wakes_on_middle_and_last_at_the_level_opposite_their_rest()
{
    int high[3] = {1, 1, 1};
    sleep_logic::WakePlan p = sleep_logic::hibernate_wake_plan(high);
    CHECK(p.ext0_gpio == 16 && p.ext0_level == 0, "Middle (GPIO16) resting high wakes on low");
    CHECK(p.ext1_mask == (1ULL << 18) && !p.ext1_high, "Last (GPIO18) resting high wakes on any low");
    CHECK(!(p.ext1_mask & 1ULL), "First (GPIO0, the boot strapping pin) never wakes it");
    int mixed[3] = {1, 0, 1};
    p = sleep_logic::hibernate_wake_plan(mixed);
    CHECK(p.ext0_gpio == 16 && p.ext0_level == 1, "Middle resting low (through its BSS138) wakes on high");
    CHECK(!p.ext1_high, "while Last still wakes on low");
    int last_low[3] = {1, 1, 0};
    p = sleep_logic::hibernate_wake_plan(last_low);
    CHECK(p.ext0_level == 0 && p.ext1_high, "each key keeps its own level: ext0 and ext1 are separate");
}

static void test_hibernate_wake_plan_survives_the_deep_sleep()
{
    // On the board a timer wake slept again with Middle's wake level reset to low (its rest), and woke at once:
    // the plan's default member initializers ran as a constructor at boot over the RTC copy.
    CHECK(std::is_trivially_default_constructible<sleep_logic::WakePlan>::value,
          "the wake plan is a plain struct, so RTC memory keeps it over the deep sleep");
    struct Rtc {
        uint32_t magic;
        sleep_logic::WakePlan plan;
        uint32_t checks;
    };
    CHECK(std::is_trivially_default_constructible<Rtc>::value, "and so is board_sleep's RTC record around it");
    // What a boot's default construction leaves in memory the deep sleep kept: nothing is written.
    alignas(Rtc) unsigned char mem[sizeof(Rtc)];
    int rest[3] = {1, 0, 1};
    Rtc kept = {0x48494231u, sleep_logic::hibernate_wake_plan(rest), 1};
    memcpy(mem, &kept, sizeof(kept));
    Rtc *after_boot = new (mem) Rtc;
    CHECK(after_boot->plan.ext0_level == 1 && after_boot->plan.ext1_mask == (1ULL << 18) && after_boot->checks == 1,
          "a boot leaves the kept plan as it was (Middle still wakes on high)");
    std::string src = read_text_file("../../main/board_sleep.cpp");
    CHECK(src.find("static_assert(std::is_trivially_default_constructible<HibernateRtc>") != std::string::npos,
          "board_sleep.cpp checks its RTC record at compile time");
}

static void test_hibernate_wake_key_is_swallowed_like_a_power_on()
{
    CHECK(sleep_logic::hibernate_wake_key(true, false, 0) == sleep_logic::MIDDLE, "ext0 is Middle");
    CHECK(sleep_logic::hibernate_wake_key(false, true, 1ULL << 18) == sleep_logic::LAST, "ext1 on GPIO18 is Last");
    CHECK(sleep_logic::hibernate_wake_key(false, true, 0) == sleep_logic::WAKE_NONE, "ext1 without its bit is none");
    CHECK(sleep_logic::hibernate_wake_key(false, false, 0) == sleep_logic::WAKE_NONE, "the timer is no key");
    // The woken key's press does nothing else, as after a power on by Middle.
    IdleScreen idle;
    idle.start(Screen::LAUNCHER, T0);
    idle.swallow_wake_key(sleep_logic::LAST);
    CHECK(!idle.key(sleep_logic::LAST, true, T0 + 20), "Last that woke the board reads as up");
    CHECK(!idle.key(sleep_logic::LAST, false, T0 + 40), "and its release does nothing");
    CHECK(idle.key(sleep_logic::LAST, true, T0 + 60), "the next press acts");
}

static void test_hibernate_timer_wake_follows_vbus()
{
    CHECK(sleep_logic::HIBERNATE_CHECK_MS == 15u * 60 * 1000, "VBUS is checked every 15 minutes in hibernate");
    CHECK(sleep_logic::after_timer_wake(true, true) == sleep_logic::TimerWake::SLEEP_AGAIN,
          "still on USB power: back to sleep");
    CHECK(sleep_logic::after_timer_wake(true, false) == sleep_logic::TimerWake::POWER_OFF,
          "unplugged while hibernating: the battery rule powers off");
    CHECK(sleep_logic::after_timer_wake(false, true) == sleep_logic::TimerWake::BOOT,
          "the AXP2101 did not answer: boot, the idle rules take over");
}

static void test_hibernate_keeps_the_timer_like_a_power_off()
{
    // The hibernate runs the same save as a power off, and a key wake is a boot that takes it back.
    FakeStore store;
    int rest[3] = {1, 1, 1};
    sleep_logic::TimerSave t;
    t.paused = true;
    t.full_minutes = 25;
    t.remaining_ms = 12 * 60 * 1000;
    sleep_logic::PowerOffSave saved = sleep_logic::save_before_power_off(store, rest, &t);
    CHECK(saved.timer_saved && saved.keys_saved, "the hibernate saves the paused Timer and the keys");
    sleep_logic::BootState boot = sleep_logic::take_at_boot(store);
    CHECK(boot.has_timer && boot.timer.paused && boot.timer.remaining_ms == 12 * 60 * 1000 && boot.resting_known,
          "the wake boot brings the paused Timer back where it was");
}

int main()
{
    test_idle_sleeps_only_on_the_quiet_screens();
    test_usb_upload_keeps_it_awake();
    test_never_sleeps_with_a_key_down();
    test_short_middle_sleeps_in_settings();
    test_middle_sleeps_on_release_not_on_press();
    test_long_middle_never_sleeps();
    test_middle_does_not_sleep_elsewhere();
    test_waking_middle_does_not_sleep_again();
    test_waking_key_released_before_polling();
    test_known_resting_level_reads_a_held_key();
    test_paused_timer_comes_back_paused_at_the_time_left();
    test_set_timer_comes_back_at_its_full_time();
    test_paused_at_full_time_comes_back_the_same();
    test_running_and_ringing_timers_are_not_saved();
    test_saved_timer_comes_back_once();
    test_reading_erases_flash();
    test_power_off_without_a_save_restores_nothing();
    test_power_off_without_a_timer_clears_flash();
    test_newest_save_wins();
    test_timer_that_cannot_be_erased_is_dropped();
    test_failed_write_is_reported();
    test_damaged_record_is_ignored_and_erased();
    test_other_size_is_ignored_and_erased();
    test_resting_levels_stay();
    test_record_limits();
    test_hibernate_wakes_on_middle_and_last_at_the_level_opposite_their_rest();
    test_hibernate_wake_plan_survives_the_deep_sleep();
    test_hibernate_wake_key_is_swallowed_like_a_power_on();
    test_hibernate_timer_wake_follows_vbus();
    test_hibernate_keeps_the_timer_like_a_power_off();
    if (s_failures != 0) {
        printf("test_sleep: %d failure(s)\n", s_failures);
        return 1;
    }
    printf("test_sleep: all passed\n");
    return 0;
}
