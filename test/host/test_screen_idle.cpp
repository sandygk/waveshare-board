#include <cstdint>
#include <cstdio>
#include <fstream>
#include <initializer_list>
#include <sstream>
#include <string>
#include "battery_logic.hpp"
#include "brightness_level.hpp"
#include "screen_idle_logic.hpp"
#include "timer_logic.hpp"
#include "volume_level.hpp"

using screen_idle::IdleScreen;
using screen_idle::Power;
using screen_idle::KeyLevel;
using screen_idle::Screen;

static int s_failures = 0;

#define CHECK(cond, ...) do { if (!(cond)) { s_failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

constexpr uint32_t T0 = 1000;
constexpr uint32_t IDLE = screen_idle::IDLE_MS;
constexpr uint32_t USB_OFF = screen_idle::USB_SCREEN_OFF_MS;
constexpr uint32_t DAY = screen_idle::USB_HIBERNATE_MS;
constexpr uint32_t MINUTE = 60 * 1000;

static void test_idle_time_is_five_minutes()
{
    CHECK(screen_idle::IDLE_MS == 300000u, "the idle time is %u ms, not 5 minutes", (unsigned)screen_idle::IDLE_MS);
}

static void test_which_screens_may_turn_off()
{
    CHECK(screen_idle::may_turn_off(Screen::LAUNCHER), "the launcher should turn off");
    CHECK(screen_idle::may_turn_off(Screen::SETTINGS), "Settings should turn off");
    CHECK(screen_idle::may_turn_off(Screen::TIMER_STOPPED), "the set or paused Timer should turn off");
    CHECK(!screen_idle::may_turn_off(Screen::TIMER_BUSY), "the running or ringing Timer must stay on");
    CHECK(!screen_idle::may_turn_off(Screen::OTHER), "Aerials and Video must stay on");
    CHECK(screen_idle::may_turn_off(Screen::POKER), "Poker should turn off (and power off) like Settings");
    CHECK(screen_idle::may_turn_off(Screen::ORBIT), "Orbit Duet should turn off like Poker");
}

static void test_classify_from_brookesia()
{
    CHECK(screen_idle::classify(nullptr, false) == Screen::LAUNCHER, "no active app is the launcher");
    CHECK(screen_idle::classify("Settings", false) == Screen::SETTINGS, "Settings");
    CHECK(screen_idle::classify("Aerials Timer", true) == Screen::TIMER_STOPPED, "a set or paused Timer");
    CHECK(screen_idle::classify("Aerials Timer", false) == Screen::TIMER_BUSY, "a running or ringing Timer");
    CHECK(screen_idle::classify("Aerials", true) == Screen::OTHER, "Aerials is busy whatever the Timer says");
    CHECK(screen_idle::classify("Video", false) == Screen::OTHER, "Video is busy");
    // Brookesia's active app name is the launcher label: "Aerials Clock" and "Album Clock", not the registry
    // names. Both keep the screen on, as videos and photos do.
    CHECK(screen_idle::classify("Aerials Clock", false) == Screen::OTHER, "Aerials Clock stays on");
    CHECK(screen_idle::classify("Album Clock", false) == Screen::OTHER, "Album Clock stays on");
    CHECK(screen_idle::classify("Photos", false) == Screen::OTHER, "Photos stays on");
    CHECK(screen_idle::classify("Poker", false) == Screen::POKER && screen_idle::classify("Poker", true) == Screen::POKER,
          "Poker is its own quiet screen");
    CHECK(!screen_idle::may_turn_off(screen_idle::classify("Album Clock", true)), "Album Clock never idles");
    CHECK(screen_idle::classify("Orbit Duet", false) == Screen::ORBIT && screen_idle::classify("Orbit Duet", true) == Screen::ORBIT,
          "Orbit Duet is one quiet screen, in the menu and in a game");
    CHECK(!screen_idle::reads_keys_itself(Screen::ORBIT) && !screen_idle::middle_sleeps(Screen::ORBIT),
          "Orbit Duet reads its own keys: Middle on its menu turns the sound on or off, it does not sleep");
    CHECK(screen_idle::classify("4 in a Row", false) == Screen::DROP_FOUR && screen_idle::may_turn_off(Screen::DROP_FOUR),
          "4 in a Row turns off after the idle time like Poker");
    CHECK(!screen_idle::reads_keys_itself(Screen::DROP_FOUR) && !screen_idle::middle_sleeps(Screen::DROP_FOUR),
          "4 in a Row reads its own keys: Middle drops a disc, it does not sleep");
}

// The Timer states that allow it, as timer_app_lets_screen_off reads them.
static void test_timer_states()
{
    using esp_brookesia::apps::timer::Key;
    using esp_brookesia::apps::timer::KeyEvent;
    using esp_brookesia::apps::timer::TimerModel;
    using esp_brookesia::apps::timer::TimerState;
    auto lets_off = [](const TimerModel &m) {
        return (m.state() == TimerState::SET) || (m.state() == TimerState::PAUSED);
    };
    TimerModel m(1);
    CHECK(lets_off(m), "a set Timer lets the screen off");
    m.on_key(Key::MIDDLE, KeyEvent::PRESS, 0);
    CHECK(m.state() == TimerState::RUNNING && !lets_off(m), "a running Timer keeps the screen on");
    m.on_key(Key::MIDDLE, KeyEvent::PRESS, 1000);
    CHECK(m.state() == TimerState::PAUSED && lets_off(m), "a paused Timer lets the screen off");
    m.on_key(Key::MIDDLE, KeyEvent::PRESS, 2000);
    m.tick(2000 + 61 * 1000);
    CHECK(m.state() == TimerState::RINGING && !lets_off(m), "a ringing Timer keeps the screen on");
}

static void test_off_after_idle_time_on_each_quiet_screen()
{
    Screen quiet[] = {Screen::LAUNCHER, Screen::SETTINGS, Screen::TIMER_STOPPED};
    for (Screen screen : quiet) {
        IdleScreen idle;
        idle.start(screen, T0);
        idle.update(screen, T0 + IDLE - 1);
        CHECK(!idle.off(), "screen %d went off before 5 minutes", (int)screen);
        idle.update(screen, T0 + IDLE);
        CHECK(idle.off(), "screen %d did not go off after 5 minutes", (int)screen);
    }
}

static void test_busy_screens_never_turn_off()
{
    Screen busy[] = {Screen::TIMER_BUSY, Screen::OTHER};
    for (Screen screen : busy) {
        IdleScreen idle;
        idle.start(screen, T0);
        for (uint32_t t = T0; t < T0 + 3 * IDLE; t += 1000) {
            idle.update(screen, t);
        }
        CHECK(!idle.off(), "screen %d went off with no input for 15 minutes", (int)screen);
    }
}

static void test_busy_screen_turns_it_on_at_once()
{
    Screen busy[] = {Screen::TIMER_BUSY, Screen::OTHER};
    for (Screen screen : busy) {
        IdleScreen idle;
        idle.start(Screen::TIMER_STOPPED, T0);
        idle.update(Screen::TIMER_STOPPED, T0 + IDLE);
        CHECK(idle.off(), "setup: the stopped Timer should be off");
        idle.update(screen, T0 + IDLE + 20);
        CHECK(!idle.off(), "screen %d did not turn the screen on", (int)screen);
    }
}

static void test_quiet_screen_after_busy_one_starts_the_idle_time_again()
{
    IdleScreen idle;
    idle.start(Screen::OTHER, T0);
    idle.update(Screen::OTHER, T0 + 2 * IDLE);
    idle.update(Screen::LAUNCHER, T0 + 2 * IDLE + 20);
    CHECK(!idle.off(), "the launcher went off at once after a long video");
    idle.update(Screen::LAUNCHER, T0 + 3 * IDLE + 19);
    CHECK(!idle.off(), "the launcher went off before 5 minutes there");
    idle.update(Screen::LAUNCHER, T0 + 3 * IDLE + 20);
    CHECK(idle.off(), "the launcher did not go off after 5 minutes there");
}

static void test_moving_between_quiet_screens_keeps_the_idle_time()
{
    IdleScreen idle;
    idle.start(Screen::LAUNCHER, T0);
    idle.update(Screen::SETTINGS, T0 + IDLE / 2);
    idle.update(Screen::SETTINGS, T0 + IDLE);
    CHECK(idle.off(), "the idle time should count across the launcher and Settings");
}

static void test_touch_and_keys_reset_the_idle_time()
{
    IdleScreen idle;
    idle.start(Screen::LAUNCHER, T0);
    idle.touch(true, T0 + IDLE - 10);
    idle.touch(false, T0 + IDLE - 5);
    idle.update(Screen::LAUNCHER, T0 + IDLE);
    CHECK(!idle.off(), "went off right after a touch");
    idle.key(2, true, T0 + 2 * IDLE - 10);
    idle.key(2, false, T0 + 2 * IDLE - 5);
    idle.update(Screen::LAUNCHER, T0 + 2 * IDLE);
    CHECK(!idle.off(), "went off right after a key");
    idle.update(Screen::LAUNCHER, T0 + 2 * IDLE - 10 + IDLE);
    CHECK(idle.off(), "did not go off 5 minutes after the last key");
}

static void test_a_held_touch_keeps_it_on()
{
    IdleScreen idle;
    idle.start(Screen::SETTINGS, T0);
    for (uint32_t t = T0; t < T0 + 2 * IDLE; t += 20) {
        CHECK(!idle.touch(true, t), "a touch on a lit screen was swallowed at %u", (unsigned)t);
        idle.update(Screen::SETTINGS, t);
    }
    CHECK(!idle.off(), "went off under a held finger");
}

static IdleScreen off_on_launcher()
{
    IdleScreen idle;
    idle.start(Screen::LAUNCHER, T0);
    idle.update(Screen::LAUNCHER, T0 + IDLE);
    return idle;
}

static void test_waking_touch_is_swallowed_until_lifted()
{
    IdleScreen idle = off_on_launcher();
    CHECK(idle.off(), "setup: should be off");
    uint32_t t = T0 + IDLE + 100;
    CHECK(idle.touch(true, t), "the waking press reached LVGL");
    CHECK(!idle.off(), "the touch did not turn the screen on");
    // The finger stays down and moves (a swipe up would go home): LVGL still sees no touch.
    for (int i = 1; i <= 30; i++) {
        idle.update(Screen::LAUNCHER, t + i * 20);
        CHECK(idle.touch(true, t + i * 20), "the held waking touch reached LVGL after %d reads", i);
    }
    CHECK(!idle.touch(false, t + 700), "the release is passed on as it is");
    CHECK(!idle.touch(true, t + 900), "the next touch must act");
    CHECK(!idle.touch(true, t + 920), "the next touch must keep acting while held");
}

static void test_touch_on_a_lit_screen_acts()
{
    IdleScreen idle;
    idle.start(Screen::LAUNCHER, T0);
    CHECK(!idle.touch(true, T0 + 10), "a touch on a lit screen was swallowed");
}

static void test_waking_key_reads_up_until_released()
{
    IdleScreen idle = off_on_launcher();
    uint32_t t = T0 + IDLE + 100;
    CHECK(!idle.key(1, true, t), "the waking key reached the app");
    CHECK(!idle.off(), "the key did not turn the screen on");
    CHECK(!idle.key(1, true, t + 400), "the waking key reached the app while held");
    CHECK(!idle.key(1, false, t + 500), "a released key reads up");
    CHECK(idle.key(1, true, t + 800), "the next press of the key must act");
}

static void test_other_keys_act_once_the_screen_is_on()
{
    IdleScreen idle = off_on_launcher();
    uint32_t t = T0 + IDLE + 100;
    idle.key(0, true, t);
    CHECK(idle.key(2, true, t + 100), "a second key pressed after waking is a new input and acts");
    CHECK(!idle.key(0, true, t + 120), "the waking key still reads up");
}

// The Timer reads Middle on release (a short press). Fed through the filter, the waking press of Middle
// must not start the paused Timer, neither on the press nor on the release.
static void test_waking_middle_key_does_not_toggle_the_timer()
{
    using esp_brookesia::apps::timer::Key;
    using esp_brookesia::apps::timer::KeyEvent;
    using esp_brookesia::apps::timer::KeyHold;
    using esp_brookesia::apps::timer::TimerModel;
    using esp_brookesia::apps::timer::TimerState;
    IdleScreen idle;
    idle.start(Screen::TIMER_STOPPED, T0);
    idle.update(Screen::TIMER_STOPPED, T0 + IDLE);
    CHECK(idle.off(), "setup: the stopped Timer should be off");
    TimerModel model(10);
    KeyHold hold(true);
    int events = 0;
    uint32_t t = T0 + IDLE + 20;
    bool levels[] = {false, true, true, true, true, true, false, false};
    for (bool level : levels) {
        KeyEvent ev;
        if (hold.update(idle.key(1, level, t), t, &ev)) {
            model.on_key(Key::MIDDLE, ev, t);
            events++;
        }
        t += 20;
    }
    CHECK(events == 0, "the waking Middle key gave the Timer %d event(s)", events);
    CHECK(model.state() == TimerState::SET, "the waking Middle key changed the Timer");
    CHECK(!idle.off(), "the Middle key did not turn the screen on");
    // A second short press, with the screen on, starts it.
    for (bool level : {true, true, false}) {
        KeyEvent ev;
        if (hold.update(idle.key(1, level, t), t, &ev)) {
            model.on_key(Key::MIDDLE, ev, t);
        }
        t += 20;
    }
    CHECK(model.state() == TimerState::RUNNING, "the next Middle press did not start the Timer");
}

static void test_turns_off_again_after_waking()
{
    IdleScreen idle = off_on_launcher();
    uint32_t t = T0 + IDLE + 100;
    idle.touch(true, t);
    idle.touch(false, t + 100);
    // The idle time counts from the last reading with the finger down.
    idle.update(Screen::LAUNCHER, t + IDLE - 1);
    CHECK(!idle.off(), "went off again too soon");
    idle.update(Screen::LAUNCHER, t + IDLE);
    CHECK(idle.off(), "did not go off again after another 5 minutes");
    CHECK(idle.off_count() == 2, "off count %d, expected 2", idle.off_count());
}

static void test_tick_wraps()
{
    IdleScreen idle;
    uint32_t start = 0xFFFFFFFFu - 1000;
    idle.start(Screen::LAUNCHER, start);
    idle.update(Screen::LAUNCHER, start + IDLE - 1);
    CHECK(!idle.off(), "went off early across the tick wrap");
    idle.update(Screen::LAUNCHER, start + IDLE);
    CHECK(idle.off(), "did not go off across the tick wrap");
}

static void test_restore_brings_back_the_setting()
{
    CHECK(brightness_level::panel_percent(60, true) == 0, "off should send 0 to the panel");
    CHECK(brightness_level::panel_percent(60, false) == 60, "on should restore the Settings level exactly");
    CHECK(brightness_level::panel_percent(20, false) == 20, "on at the lowest setting");
    CHECK(brightness_level::panel_percent(100, false) == 100, "on at full brightness");
    CHECK(brightness_level::panel_percent(5, false) == brightness_level::MIN_PERCENT,
          "on never goes below the Settings minimum");
}

static void test_key_level_debounce()
{
    KeyLevel k;
    k.start(1);  // pulled up: 1 is released
    CHECK(!k.update(1), "released at rest");
    CHECK(!k.update(0), "one low sample is not a press yet");
    CHECK(k.update(0), "two low samples are a press");
    CHECK(k.update(1), "one high sample is not a release yet");
    CHECK(!k.update(1), "two high samples are a release");
    KeyLevel power;
    power.start(0);  // the power key may rest low
    power.update(1);
    CHECK(power.update(1), "the power key's press is the level away from its rest");
    CHECK(power.update(1), "stays held");
    power.update(0);
    power.update(1);
    CHECK(power.update(1), "a one sample bounce is ignored");
}

// Poker idles like Settings: no input for 5 minutes turns it off (with the sleep callback, powers the board off),
// and its keys, read by the app and passed through key(), and touches start the 5 minutes again. Middle is Check,
// Call and Deal there, so a short Middle press never puts the board to sleep, and this component does not read
// the keys itself.
static void test_poker_idles_like_settings()
{
    using screen_idle::IdleScreen;
using screen_idle::Power;
    using screen_idle::SleepKey;
    IdleScreen idle(1000);
    idle.start(Screen::POKER, 0);
    idle.update(Screen::POKER, 999);
    CHECK(!idle.off(), "Poker: still on just under the idle time");
    idle.update(Screen::POKER, 1000);
    CHECK(idle.off(), "Poker: off after the idle time with no input");
    IdleScreen keys(1000);
    keys.start(Screen::POKER, 0);
    keys.key(1, true, 800);
    keys.key(1, false, 850);
    keys.update(Screen::POKER, 1500);
    CHECK(!keys.off(), "Poker: a key press at 0.8 s starts the idle time again");
    keys.update(Screen::POKER, 1850);
    CHECK(keys.off(), "Poker: off 1 s after that press");
    IdleScreen touch(1000);
    touch.start(Screen::POKER, 0);
    touch.touch(true, 900);
    touch.touch(false, 950);
    touch.update(Screen::POKER, 1800);
    CHECK(!touch.off(), "Poker: a touch starts the idle time again");
    CHECK(!screen_idle::reads_keys_itself(Screen::POKER), "Poker reads its own keys");
    CHECK(!screen_idle::middle_sleeps(Screen::POKER), "a short Middle press in Poker does not sleep");
    SleepKey mid;
    mid.update(true, Screen::POKER, 0);
    CHECK(!mid.update(false, Screen::POKER, 100), "Middle released after 0.1 s in Poker: no sleep");
    printf("ok   Poker idles and powers off like Settings; its keys and touches keep it on; Middle never sleeps\n");
}

// Orbit Duet in play counts like any app: only touches and keys (passed through key()) reset the idle time. A
// run that keeps dying and restarting with no input does not keep the board awake.
static void test_orbit_game_idles_out_unless_pressed()
{
    IdleScreen idle;
    Screen game = screen_idle::classify("Orbit Duet", false);
    idle.start(game, T0);
    for (uint32_t t = T0; t < T0 + IDLE - 1; t += 1000) {
        idle.update(game, t);
    }
    idle.update(game, T0 + IDLE - 1);
    CHECK(!idle.off(), "Orbit Duet: still on just under 5 minutes");
    idle.update(game, T0 + IDLE);
    CHECK(idle.off(), "Orbit Duet: a game with no press turns off after the normal 5 minutes");
    IdleScreen pressed;
    pressed.start(game, T0);
    pressed.key(0, true, T0 + IDLE - 1000);
    pressed.key(0, false, T0 + IDLE - 900);
    pressed.update(game, T0 + IDLE + 5000);
    CHECK(!pressed.off(), "Orbit Duet: a key press resets the idle time");
    pressed.update(game, T0 + IDLE - 1000 + IDLE);
    CHECK(pressed.off(), "Orbit Duet: off 5 minutes after the last press");
    IdleScreen touch;
    touch.start(game, T0);
    touch.touch(true, T0 + IDLE - 10);
    touch.touch(false, T0 + IDLE - 5);
    touch.update(game, T0 + IDLE + 100);
    CHECK(!touch.off(), "Orbit Duet: a touch resets the idle time");
    Screen poker = screen_idle::classify("Poker", false);
    IdleScreen hand;
    hand.start(poker, T0);
    for (uint32_t t = T0; t < T0 + IDLE; t += 1000) {
        hand.update(poker, t);
    }
    hand.update(poker, T0 + IDLE);
    CHECK(hand.off(), "Poker: a hand with no key or touch turns off at the normal 5 minutes, whatever phase it is in");
    printf("ok   Orbit Duet idles out in play at the normal timeout; a key or touch resets it\n");
}


/* ---------- USB power (external power: a charger or the Mac) ---------- */

static IdleScreen on_usb(Screen screen, uint32_t now)
{
    IdleScreen idle;
    idle.set_power(Power::USB);
    idle.start(screen, now);
    return idle;
}

static void test_usb_times()
{
    CHECK(USB_OFF == 600000u, "the USB screen off time is %u ms, not 10 minutes", (unsigned)USB_OFF);
    CHECK(DAY == 86400000u, "the USB hibernate time is %u ms, not 1 day", (unsigned)DAY);
    IdleScreen idle;
    CHECK(idle.power() == Power::BATTERY && idle.off_ms() == IDLE,
          "before the AXP2101 is read the battery rule (5 minutes) applies");
}

static void test_usb_screen_off_at_ten_minutes_keeps_running_and_mutes()
{
    Screen quiet[] = {Screen::LAUNCHER, Screen::SETTINGS, Screen::TIMER_STOPPED, Screen::POKER, Screen::ORBIT,
                      Screen::DROP_FOUR};
    for (Screen screen : quiet) {
        IdleScreen idle = on_usb(screen, T0);
        idle.update(screen, T0 + IDLE);
        CHECK(!idle.off() && !idle.power_off_due(), "screen %d: on USB nothing happens at 5 minutes", (int)screen);
        idle.update(screen, T0 + USB_OFF - 1);
        CHECK(!idle.off(), "screen %d went off before 10 minutes on USB", (int)screen);
        idle.update(screen, T0 + USB_OFF);
        CHECK(idle.off(), "screen %d did not go off at 10 minutes on USB", (int)screen);
        CHECK(!idle.power_off_due() && !idle.hibernate_due(),
              "screen %d: at 10 minutes on USB the board keeps running (no power off, no hibernate)", (int)screen);
        // The sound follows the screen: screen_idle mutes while off (volume_level::effective_percent).
        CHECK(volume_level::effective_percent(70, idle.off()) == 0 &&
              volume_level::codec_volume(90, volume_level::effective_percent(70, idle.off())) == 0 &&
              !volume_level::speaker_on(volume_level::effective_percent(70, idle.off())),
              "screen %d: the sound is muted while the screen is off", (int)screen);
    }
}

static void test_usb_wake_brings_screen_and_sound_back_and_swallows_the_input()
{
    IdleScreen idle = on_usb(Screen::LAUNCHER, T0);
    idle.update(Screen::LAUNCHER, T0 + USB_OFF);
    CHECK(idle.off(), "setup: off at 10 minutes");
    CHECK(idle.touch(true, T0 + USB_OFF + 100), "the waking touch is swallowed");
    CHECK(!idle.off(), "a touch turns the screen on again");
    CHECK(volume_level::effective_percent(70, idle.off()) == 70, "and the sound comes back at the level set");
    CHECK(idle.touch(true, T0 + USB_OFF + 120), "still swallowed while the finger stays down");
    CHECK(!idle.touch(false, T0 + USB_OFF + 200), "the lift ends it");
    CHECK(!idle.touch(true, T0 + USB_OFF + 300), "the next touch acts");
    idle.touch(false, T0 + USB_OFF + 350);

    // A key the same way, from the next screen off.
    uint32_t t = T0 + USB_OFF + 350;
    idle.update(Screen::LAUNCHER, t + USB_OFF);
    CHECK(idle.off(), "setup: off again 10 minutes after the last touch");
    CHECK(!idle.key(1, true, t + USB_OFF + 10), "the waking key reads as up");
    CHECK(!idle.off(), "a key turns the screen on again");
    CHECK(!idle.key(1, true, t + USB_OFF + 30), "still up while held");
    CHECK(!idle.key(1, false, t + USB_OFF + 50), "its release does nothing");
    CHECK(idle.key(1, true, t + USB_OFF + 80), "the next press acts");
}

static void test_usb_hibernate_after_one_day()
{
    IdleScreen idle = on_usb(Screen::SETTINGS, T0);
    for (uint32_t t = T0; t < T0 + DAY - MINUTE; t += 10 * MINUTE) {
        idle.update(Screen::SETTINGS, t);
        CHECK(!idle.hibernate_due(), "hibernate before a day, at %u ms", (unsigned)(t - T0));
    }
    idle.update(Screen::SETTINGS, T0 + DAY - 1);
    CHECK(idle.off() && !idle.hibernate_due(), "the screen is off and the board runs until a full day");
    idle.update(Screen::SETTINGS, T0 + DAY);
    CHECK(idle.hibernate_due() && !idle.power_off_due(), "hibernate at a day idle on USB, never a power off");

    // A touch on the way restarts the day.
    IdleScreen again = on_usb(Screen::LAUNCHER, T0);
    again.update(Screen::LAUNCHER, T0 + DAY / 2);
    again.touch(true, T0 + DAY / 2 + 1);
    again.touch(false, T0 + DAY / 2 + 2);
    again.update(Screen::LAUNCHER, T0 + DAY + 10);
    CHECK(!again.hibernate_due(), "a touch half way through restarts the day");
    again.update(Screen::LAUNCHER, T0 + DAY / 2 + 2 + DAY);
    CHECK(again.hibernate_due(), "a day after that touch it hibernates");

    // Across the tick wrap.
    uint32_t start = 0xFFFFFFFFu - 1000;
    IdleScreen wrap = on_usb(Screen::LAUNCHER, start);
    wrap.update(Screen::LAUNCHER, start + DAY - 1);
    CHECK(!wrap.hibernate_due(), "hibernate early across the tick wrap");
    wrap.update(Screen::LAUNCHER, start + DAY);
    CHECK(wrap.hibernate_due(), "no hibernate across the tick wrap");
}

static void test_battery_rule_unchanged()
{
    IdleScreen idle;
    idle.set_power(Power::BATTERY);
    idle.start(Screen::LAUNCHER, T0);
    idle.update(Screen::LAUNCHER, T0 + IDLE - 1);
    CHECK(!idle.off() && !idle.power_off_due(), "on battery nothing before 5 minutes");
    idle.update(Screen::LAUNCHER, T0 + IDLE);
    CHECK(idle.off() && idle.power_off_due(), "on battery the board powers off at 5 minutes, as before");
    CHECK(!idle.hibernate_due(), "and never hibernates");
}

static void test_busy_apps_never_idle_on_usb()
{
    for (Screen screen : {Screen::TIMER_BUSY, Screen::OTHER}) {
        IdleScreen idle = on_usb(screen, T0);
        for (uint32_t t = T0; t <= T0 + 2 * DAY; t += 5 * MINUTE) {
            idle.update(screen, t);
        }
        CHECK(!idle.off() && !idle.hibernate_due() && !idle.power_off_due(),
              "screen %d: a busy app stays on for 2 days on USB", (int)screen);
    }
}

static void test_unplug_while_the_screen_is_off_powers_off_at_once()
{
    IdleScreen idle = on_usb(Screen::LAUNCHER, T0);
    idle.update(Screen::LAUNCHER, T0 + 12 * MINUTE);
    CHECK(idle.off() && !idle.power_off_due(), "setup: screen off on USB, the board runs");
    idle.set_power(Power::BATTERY);
    idle.update(Screen::LAUNCHER, T0 + 12 * MINUTE + 20);
    CHECK(idle.power_off_due(), "unplugged with the screen off: the battery rule powers off at once");
}

static void test_unplug_with_the_screen_on_takes_the_battery_time()
{
    IdleScreen idle = on_usb(Screen::SETTINGS, T0);
    idle.update(Screen::SETTINGS, T0 + 3 * MINUTE);
    idle.set_power(Power::BATTERY);
    idle.update(Screen::SETTINGS, T0 + IDLE - 1);
    CHECK(!idle.off(), "unplugged at 3 minutes idle: still on before 5");
    idle.update(Screen::SETTINGS, T0 + IDLE);
    CHECK(idle.power_off_due(), "and powers off at 5 minutes idle, counted from the last input");

    IdleScreen late = on_usb(Screen::SETTINGS, T0);
    late.update(Screen::SETTINGS, T0 + 7 * MINUTE);
    CHECK(!late.off(), "setup: still on at 7 minutes on USB");
    late.set_power(Power::BATTERY);
    late.update(Screen::SETTINGS, T0 + 7 * MINUTE + 20);
    CHECK(late.power_off_due(), "unplugged at 7 minutes idle: past the battery time, it powers off at once");
}

static void test_plug_in_while_idle_takes_the_usb_rule()
{
    IdleScreen idle;
    idle.start(Screen::LAUNCHER, T0);
    idle.update(Screen::LAUNCHER, T0 + 4 * MINUTE);
    idle.set_power(Power::USB);
    idle.update(Screen::LAUNCHER, T0 + IDLE + 1000);
    CHECK(!idle.off() && !idle.power_off_due(), "plugged in at 4 minutes: no power off at 5");
    idle.update(Screen::LAUNCHER, T0 + USB_OFF);
    CHECK(idle.off() && !idle.power_off_due(), "the screen turns off at 10 minutes idle and the board runs");
}

static void test_middle_in_settings_on_usb_turns_the_screen_off_now()
{
    IdleScreen idle = on_usb(Screen::SETTINGS, T0);
    idle.update(Screen::SETTINGS, T0 + MINUTE);
    idle.turn_off_now();
    CHECK(idle.off() && !idle.power_off_due() && !idle.hibernate_due(),
          "turned off at once: no power off, no hibernate yet");
    CHECK(idle.touch(true, T0 + MINUTE + 10) && !idle.off(), "a touch turns it on again, swallowed");
}

static std::string read_text(const char *path)
{
    std::ifstream f(path);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

static void test_a_charger_without_a_data_link_uses_the_usb_rule()
{
    // REG_STATUS1 from a wall charger: VBUS good (bit 5) and the battery (bit 3), no data link of any kind.
    const uint8_t charger = (1 << 5) | (1 << 3);
    const uint8_t battery_only = (1 << 3);
    CHECK(battery_logic::external_power(charger), "VBUS good from a charger is external power");
    CHECK(!battery_logic::external_power(battery_only), "no VBUS is battery");
    CHECK(battery_logic::decode(charger, 0, 0x0F, 0xA0, 80).usb_power, "the battery reading says USB power too");
    IdleScreen idle;
    idle.set_power(battery_logic::external_power(charger) ? Power::USB : Power::BATTERY);
    idle.start(Screen::LAUNCHER, T0);
    idle.update(Screen::LAUNCHER, T0 + IDLE);
    CHECK(!idle.power_off_due(), "on a charger with no data link the board does not power off at 5 minutes");
    idle.update(Screen::LAUNCHER, T0 + USB_OFF);
    CHECK(idle.off() && !idle.power_off_due(), "it turns the screen off at 10 minutes and keeps running");
    // The signal is the AXP2101's bit alone: nothing reads the USB data link.
    for (const char *path : {"../../components/screen_idle/screen_idle.cpp", "../../components/battery/battery.cpp",
                             "../../main/main.cpp", "../../main/board_sleep.cpp"}) {
        std::string src = read_text(path);
        CHECK(!src.empty(), "could not read %s", path);
        CHECK(src.find("usb_serial_jtag_is_connected") == std::string::npos && src.find("tud_mounted") == std::string::npos &&
              src.find("tud_connected") == std::string::npos,
              "%s must not take a USB data link as the power signal", path);
    }
    std::string main_cpp = read_text("../../main/main.cpp");
    CHECK(main_cpp.find("idle_cfg.usb_power = usb_power_now") != std::string::npos &&
          main_cpp.find("return battery_usb_power();") != std::string::npos,
          "main.cpp gives screen_idle the AXP2101's VBUS reading");
}

static void test_boot_log_texts()
{
    char buf[200];
    screen_idle::quiet_screens_text(buf, sizeof(buf));
    CHECK(std::string(buf) == "the launcher, Settings, the stopped Timer, Poker, Orbit Duet and 4 in a Row",
          "the quiet screens for the boot log: '%s'", buf);
    char d[16];
    screen_idle::duration_text(IDLE, d, sizeof(d));
    CHECK(std::string(d) == "5 min", "5 minutes reads '%s'", d);
    screen_idle::duration_text(USB_OFF, d, sizeof(d));
    CHECK(std::string(d) == "10 min", "10 minutes reads '%s'", d);
    screen_idle::duration_text(DAY, d, sizeof(d));
    CHECK(std::string(d) == "1 day", "a day reads '%s'", d);
    screen_idle::duration_text(20 * 1000, d, sizeof(d));
    CHECK(std::string(d) == "20 s", "20 s reads '%s'", d);
    std::string idle_cpp = read_text("../../components/screen_idle/screen_idle.cpp");
    CHECK(idle_cpp.find("quiet_screens_text(quiet") != std::string::npos &&
          idle_cpp.find("on the launcher, Settings and the") == std::string::npos,
          "the boot line lists the quiet screens from may_turn_off, not a list of its own");
}

int main()
{
    test_idle_time_is_five_minutes();
    test_which_screens_may_turn_off();
    test_classify_from_brookesia();
    test_timer_states();
    test_off_after_idle_time_on_each_quiet_screen();
    test_busy_screens_never_turn_off();
    test_busy_screen_turns_it_on_at_once();
    test_quiet_screen_after_busy_one_starts_the_idle_time_again();
    test_moving_between_quiet_screens_keeps_the_idle_time();
    test_touch_and_keys_reset_the_idle_time();
    test_a_held_touch_keeps_it_on();
    test_waking_touch_is_swallowed_until_lifted();
    test_touch_on_a_lit_screen_acts();
    test_waking_key_reads_up_until_released();
    test_other_keys_act_once_the_screen_is_on();
    test_waking_middle_key_does_not_toggle_the_timer();
    test_turns_off_again_after_waking();
    test_tick_wraps();
    test_restore_brings_back_the_setting();
    test_key_level_debounce();
    test_poker_idles_like_settings();
    test_orbit_game_idles_out_unless_pressed();
    test_usb_times();
    test_usb_screen_off_at_ten_minutes_keeps_running_and_mutes();
    test_usb_wake_brings_screen_and_sound_back_and_swallows_the_input();
    test_usb_hibernate_after_one_day();
    test_battery_rule_unchanged();
    test_busy_apps_never_idle_on_usb();
    test_unplug_while_the_screen_is_off_powers_off_at_once();
    test_unplug_with_the_screen_on_takes_the_battery_time();
    test_plug_in_while_idle_takes_the_usb_rule();
    test_middle_in_settings_on_usb_turns_the_screen_off_now();
    test_a_charger_without_a_data_link_uses_the_usb_rule();
    test_boot_log_texts();
    if (s_failures) {
        printf("%d screen idle checks failed\n", s_failures);
        return 1;
    }
    printf("all screen idle checks passed\n");
    return 0;
}
