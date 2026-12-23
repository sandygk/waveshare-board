#include "screen_idle.hpp"
#include "bsp/esp-bsp.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_lv_adapter.h"
#include "display_brightness.hpp"
#include "system_volume.hpp"

using screen_idle::Power;
using screen_idle::Screen;

namespace {

const char *TAG = "ScreenIdle";

// For a quick check on the board: true powers off on battery and turns the screen off on USB after 20 s, and
// hibernates on USB after 60 s. Only for a local build; the image then says -dirty, and it is never committed on.
constexpr bool QUICK_TEST = false;
screen_idle::IdleTimes idle_times(void)
{
    screen_idle::IdleTimes t;
    if (QUICK_TEST) {
        t.battery_off_ms = 20 * 1000;
        t.usb_off_ms = 20 * 1000;
        t.usb_hibernate_ms = 60 * 1000;
    }
    return t;
}
constexpr uint32_t POLL_MS = 20;

// The three keys, in the order the logic counts them. GPIO0 and GPIO18 have 10K pull ups; GPIO16 is the
// power key through a BSS138. The same set up as the Aerials and Timer apps, which read them while open.
constexpr gpio_num_t KEY_GPIOS[screen_idle::KEY_COUNT] = {GPIO_NUM_0, GPIO_NUM_16, GPIO_NUM_18};

screen_idle::IdleScreen s_idle(idle_times());
screen_idle::KeyLevel s_keys[screen_idle::KEY_COUNT];
screen_idle::SleepKey s_sleep_key;
bool s_keys_ready = false;
bool s_keys_configured = false;
lv_display_t *s_disp = nullptr;
ScreenIdleConfig s_cfg;
lv_indev_read_cb_t s_touch_read = nullptr;
bool s_applied_off = false;
// Why the screen turned off when it was not the idle time (Middle in Settings on USB), for the log once.
const char *s_off_why = nullptr;
bool s_sleeping = false;
bool s_panel_shown = false;
void (*s_panel_close)(void) = nullptr;
screen_idle::PanelMiddle s_panel_middle;

static_assert(sleep_logic::KEY_COUNT == screen_idle::KEY_COUNT, "the saved key levels and the idle logic count the keys alike");

// While a video plays, the player's display task owns the panel and sends the change before its next frame.
bool lvgl_owns_panel(void)
{
    return (s_disp != nullptr) && !esp_lv_adapter_get_dummy_draw_enabled(s_disp);
}

// On the LVGL task: passes a change of the off state to display_brightness and, while LVGL owns the
// panel, to the panel.
void sync(const char *why)
{
    bool off = s_idle.off();
    if (off != s_applied_off) {
        s_applied_off = off;
        display_brightness_set_screen_off(off);
        system_volume_set_muted(off);
        if (off && (s_off_why != nullptr)) {
            ESP_LOGI(TAG, "Screen off %s on %s, sound muted, the board keeps running (%d time(s) since boot)", s_off_why,
                     screen_idle::screen_name(s_idle.screen()), s_idle.off_count());
            s_off_why = nullptr;
        } else if (off) {
            char after[16];
            screen_idle::duration_text(s_idle.off_ms(), after, sizeof(after));
            ESP_LOGI(TAG, "Screen off after %s with no touch or key on %s, sound muted, on %s (%d time(s) since boot)",
                     after, screen_idle::screen_name(s_idle.screen()),
                     (s_idle.power() == Power::USB) ? "USB power: the board keeps running" : "battery",
                     s_idle.off_count());
        } else {
            ESP_LOGI(TAG, "Screen on (%s), brightness %d %%", why, display_brightness_get());
        }
    }
    if (lvgl_owns_panel()) {
        display_brightness_apply_pending();
    }
}

void configure_keys(void)
{
    uint64_t mask = 0;
    for (gpio_num_t gpio : KEY_GPIOS) {
        mask |= 1ULL << gpio;
    }
    gpio_config_t cfg = {};
    cfg.pin_bit_mask = mask;
    cfg.mode = GPIO_MODE_INPUT;
    cfg.pull_up_en = GPIO_PULLUP_ENABLE;
    cfg.pull_down_en = GPIO_PULLDOWN_DISABLE;
    cfg.intr_type = GPIO_INTR_DISABLE;
    s_keys_configured = (gpio_config(&cfg) == ESP_OK);
    if (!s_keys_configured) {
        ESP_LOGW(TAG, "Could not set up the key GPIOs: only touch turns the screen on");
    }
}

// With a sleep callback, idle and Middle put the board to sleep on battery; without one, idle turns the screen off.
bool sleeps(void)
{
    return s_cfg.sleep != nullptr;
}

// True while idle only turns the screen off (and the sound): without a sleep callback, or on USB power.
bool screen_only(void)
{
    return !sleeps() || (s_idle.power() == Power::USB);
}

// True when the screen's off state must go to the panel and the sound: whenever idle only turns the screen off,
// and on battery to turn back on a screen that went off on USB (unplugged, then a touch before the power off).
bool needs_sync(void)
{
    return screen_only() || (s_applied_off && !s_idle.off());
}

// Follows the AXP2101's VBUS good bit: a plug or unplug switches the rule at once, on the idle time so far.
void follow_power(void)
{
    if (s_cfg.usb_power == nullptr) {
        return;
    }
    Power power = s_cfg.usb_power(s_cfg.ctx) ? Power::USB : Power::BATTERY;
    if (power == s_idle.power()) {
        return;
    }
    s_idle.set_power(power);
    char off[16];
    char hib[16];
    screen_idle::duration_text(s_idle.times().usb_off_ms, off, sizeof(off));
    screen_idle::duration_text(s_idle.times().usb_hibernate_ms, hib, sizeof(hib));
    char bat[16];
    screen_idle::duration_text(s_idle.times().battery_off_ms, bat, sizeof(bat));
    char idle[16];
    screen_idle::duration_text(s_idle.idle_for(), idle, sizeof(idle));
    if (power == Power::USB) {
        ESP_LOGI(TAG, "USB power on (VBUS good): screen off at %s idle, hibernate at %s (idle %s so far, screen %s)",
                 off, hib, idle, s_idle.off() ? "off" : "on");
    } else {
        ESP_LOGI(TAG, "USB power gone, on battery: power off at %s idle (idle %s so far, screen %s)", bat, idle,
                 s_idle.off() ? "off" : "on");
    }
}

// Darkens the screen at once, by whoever owns the panel now (the player's display task while the Timer's
// video plays), and hands over to the sleep callback (or the hibernate one). Input is ignored from here on.
void start_sleep(const char *why, bool hibernate)
{
    s_sleeping = true;
    s_applied_off = true;
    display_brightness_set_screen_off(true);
    system_volume_set_muted(true);
    if (lvgl_owns_panel()) {
        display_brightness_apply_pending();
    }
    if (hibernate) {
        s_cfg.hibernate(s_cfg.ctx, why);
    } else {
        s_cfg.sleep(s_cfg.ctx, why);
    }
}

void touch_read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
    s_touch_read(indev, data);
    if (s_sleeping) {
        data->state = LV_INDEV_STATE_RELEASED;
        return;
    }
    bool pressed = (data->state == LV_INDEV_STATE_PRESSED);
    if (s_idle.touch(pressed, lv_tick_get())) {
        data->state = LV_INDEV_STATE_RELEASED;
    }
    if (needs_sync()) {
        sync("touch");
    }
}

void poll_cb(lv_timer_t *t)
{
    (void)t;
    if (s_sleeping) {
        return;
    }
    uint32_t now = lv_tick_get();
    Screen screen = s_cfg.screen_now(s_cfg.ctx);
    follow_power();
    if ((s_cfg.busy != nullptr) && s_cfg.busy(s_cfg.ctx)) {
        s_idle.activity(now);
    }
    s_idle.update(screen, now);
    if (needs_sync()) {
        sync("the screen changed");
    }
    const char *why = nullptr;
    bool down[screen_idle::KEY_COUNT] = {};
    bool seen_keys[screen_idle::KEY_COUNT] = {};
    if (s_keys_configured) {
        // The levels are followed on every screen, so they are current when a quiet screen comes back, but
        // passed on only where no app reads the keys itself.
        for (int i = 0; i < screen_idle::KEY_COUNT; i++) {
            int level = gpio_get_level(KEY_GPIOS[i]);
            if (!s_keys_ready) {
                if (s_cfg.resting_known) {
                    s_keys[i].start_known(s_cfg.resting[i], level);
                } else {
                    s_keys[i].start(level);
                }
            }
            down[i] = s_keys[i].update(level);
            bool seen = false;
            if (screen_idle::reads_keys_itself(screen)) {
                seen = s_idle.key(i, down[i], now);
            }
            seen_keys[i] = seen;
            if ((i == sleep_logic::MIDDLE) && s_sleep_key.update(seen, screen, now)) {
                why = "after Middle";
            }
        }
        s_keys_ready = true;
        if (s_cfg.launcher_keys != nullptr) {
            s_cfg.launcher_keys(s_cfg.ctx, screen == Screen::LAUNCHER, seen_keys, now);
        }
        // Middle closes the control panel, whatever reads the keys on this screen.
        if (s_panel_middle.update(down[sleep_logic::MIDDLE], s_panel_shown) && (s_panel_close != nullptr)) {
            s_panel_close();
        }
    }
    if (!sleeps()) {
        sync("key");
        return;
    }
    if (s_idle.power() == Power::USB) {
        // On USB power Middle in Settings turns the screen off only (a power off would not stick: it restarted).
        if ((why != nullptr) && !s_idle.off()) {
            s_off_why = "at a short press of Middle in Settings on USB power";
            s_idle.turn_off_now();
        }
        if (s_idle.hibernate_due() && (s_cfg.hibernate != nullptr) && sleep_logic::keys_at_rest(down)) {
            start_sleep("after a day idle on USB power", true);
            return;
        }
        sync("key");
        return;
    }
    if (needs_sync()) {
        sync("key");
    }
    if ((why == nullptr) && s_idle.power_off_due()) {
        why = "after idle";
    }
    if ((why != nullptr) && sleep_logic::keys_at_rest(down)) {
        start_sleep(why, false);
    }
}

} // namespace

bool screen_idle_start(lv_display_t *disp, const ScreenIdleConfig &config)
{
    if ((disp == nullptr) || (config.screen_now == nullptr)) {
        return false;
    }
    s_disp = disp;
    s_cfg = config;
    lv_indev_t *indev = bsp_display_get_input_dev();
    if (indev != nullptr) {
        s_touch_read = lv_indev_get_read_cb(indev);
    }
    if (s_touch_read == nullptr) {
        ESP_LOGW(TAG, "No touch input to wrap: the screen stays on");
        return false;
    }
    lv_indev_set_read_cb(indev, touch_read_cb);
    configure_keys();
    s_idle.start(s_cfg.screen_now(s_cfg.ctx), lv_tick_get());
    // The press that turned the board on does nothing else: it reads as up until released.
    if ((s_cfg.wake_source >= 0) && (s_cfg.wake_source < screen_idle::KEY_COUNT) && s_keys_configured) {
        s_idle.swallow_wake_key(s_cfg.wake_source);
    }
    if (lv_timer_create(poll_cb, POLL_MS, nullptr) == nullptr) {
        lv_indev_set_read_cb(indev, s_touch_read);
        return false;
    }
    // One line with every rule, the quiet screens from may_turn_off itself.
    char quiet[160];
    screen_idle::quiet_screens_text(quiet, sizeof(quiet));
    const screen_idle::IdleTimes &t = s_idle.times();
    char bat[16];
    char off[16];
    char hib[16];
    screen_idle::duration_text(t.battery_off_ms, bat, sizeof(bat));
    screen_idle::duration_text(t.usb_off_ms, off, sizeof(off));
    screen_idle::duration_text(t.usb_hibernate_ms, hib, sizeof(hib));
    if (sleeps()) {
        ESP_LOGI(TAG, "Idle with no touch or key on %s. USB on: screen off at %s (sound muted, the board keeps "
                 "running), %s at %s. Battery: power off at %s. A short press of Middle in Settings powers off on "
                 "battery, turns the screen off on USB. USB power is read from the AXP2101 (VBUS good)%s",
                 quiet, off, (s_cfg.hibernate != nullptr) ? "hibernate" : "no hibernate", hib, bat,
                 (s_cfg.usb_power != nullptr) ? "" : ": NOT wired, the battery rule always applies");
    } else {
        ESP_LOGI(TAG, "Idle with no touch or key on %s: the screen turns off (sound muted) at %s on USB, at %s on "
                 "battery", quiet, off, bat);
    }
    return true;
}

bool screen_idle_key_level(int gpio, bool down)
{
    if (s_sleeping) {
        return false;
    }
    for (int i = 0; i < screen_idle::KEY_COUNT; i++) {
        if ((int)KEY_GPIOS[i] == gpio) {
            bool seen = s_idle.key(i, down, lv_tick_get());
            if (needs_sync()) {
                sync("key");
            }
            return seen;
        }
    }
    return down;
}

bool screen_idle_screen_off(void)
{
    return s_sleeping || s_idle.off();
}

bool screen_idle_wake_key_held(void)
{
    return s_idle.key_swallowed();
}

void screen_idle_set_panel(bool shown, void (*close)(void))
{
    s_panel_shown = shown;
    s_panel_close = close;
    s_idle.set_panel(shown, lv_tick_get());
}
