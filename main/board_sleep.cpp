#include "board_sleep.hpp"
#include <cstdio>
#include <cstring>
#include <type_traits>
#include "battery.hpp"
#include "bsp/esp-bsp.h"
#include "driver/gpio.h"
#include "driver/rtc_io.h"
#include "driver/i2c_master.h"
#include "esp_lcd_panel_ops.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_lv_adapter.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "esp_brookesia_app_timer.hpp"
#include "lcd_flush.hpp"

using namespace esp_brookesia::systems;

namespace {

const char *TAG = "Sleep";

// Waits this long after closing the app, so its close and the launcher's frame finish before the panel
// goes dark.
constexpr uint32_t SETTLE_MS = 300;

// When the board still runs this long after the power off write, the power off did not happen (the chip
// ignored it, or USB keeps the board up): it restarts instead, and the saved Timer comes back then.
constexpr uint32_t POWER_OFF_WAIT_MS = 3000;

constexpr uint8_t CODEC_ADDR = 0x18;  // ES8311

constexpr const char *NVS_NAMESPACE = "power";

constexpr gpio_num_t KEY_GPIOS[sleep_logic::KEY_COUNT] = {GPIO_NUM_0, GPIO_NUM_16, GPIO_NUM_18};

// For a quick check on the board: the hibernate timer looks at VBUS every 30 s instead of 15 minutes. Only for a
// local build; the image then says -dirty, and it is never committed on.
constexpr bool QUICK_TEST = false;
constexpr uint64_t HIBERNATE_CHECK_US = (QUICK_TEST ? 30ULL * 1000 : (uint64_t)sleep_logic::HIBERNATE_CHECK_MS) * 1000ULL;

// The wake plan of the hibernate in progress, kept in RTC memory over the deep sleep, so a timer wake sleeps again
// with the same keys and levels without touching NVS.
constexpr uint32_t RTC_MAGIC = 0x48494231;  // "HIB1"
struct HibernateRtc {
    uint32_t magic;
    sleep_logic::WakePlan plan;
    uint32_t checks;  // timer wakes in this hibernate, for the log
};
// Trivial, so no constructor runs at boot over what the deep sleep kept.
static_assert(std::is_trivially_default_constructible<HibernateRtc>::value, "s_rtc must survive the deep sleep");
RTC_DATA_ATTR HibernateRtc s_rtc;

// NVS behind sleep_logic's Store. Only from tasks with their stack in internal RAM (not the LVGL task).
class NvsStore : public sleep_logic::Store {
public:
    bool read(const char *key, void *buf, size_t len) override
    {
        nvs_handle_t h;
        if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &h) != ESP_OK) {
            return false;  // the namespace does not exist until the first save
        }
        size_t size = len;
        esp_err_t ret = nvs_get_blob(h, key, buf, &size);
        nvs_close(h);
        return (ret == ESP_OK) && (size == len);
    }

    bool write(const char *key, const void *buf, size_t len) override
    {
        nvs_handle_t h;
        if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h) != ESP_OK) {
            return false;
        }
        esp_err_t ret = nvs_set_blob(h, key, buf, len);
        if (ret == ESP_OK) {
            ret = nvs_commit(h);
        }
        nvs_close(h);
        return ret == ESP_OK;
    }

    bool erase(const char *key) override
    {
        nvs_handle_t h;
        esp_err_t ret = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h);
        if (ret == ESP_ERR_NVS_NOT_FOUND) {
            return true;  // no namespace: nothing saved
        }
        if (ret != ESP_OK) {
            return false;
        }
        ret = nvs_erase_key(h, key);
        if (ret == ESP_OK) {
            ret = nvs_commit(h);
        } else if (ret == ESP_ERR_NVS_NOT_FOUND) {
            ret = ESP_OK;
        }
        nvs_close(h);
        return ret == ESP_OK;
    }
};

NvsStore s_store;

sleep_logic::BootState s_boot;
int s_wake = sleep_logic::WAKE_NONE;
bool s_timer_taken = false;
char s_boot_text[96] = "Boot";

// Filled on the LVGL task by board_sleep_start, saved by the power off task.
int s_resting[sleep_logic::KEY_COUNT] = {1, 1, 1};
bool s_hibernate = false;
bool s_has_timer = false;
sleep_logic::TimerSave s_timer;

bool i2c_write(i2c_master_dev_handle_t dev, uint8_t a, uint8_t b)
{
    uint8_t buf[2] = {a, b};
    return i2c_master_transmit(dev, buf, sizeof(buf), 50) == ESP_OK;
}

// The ES8311's standby, the register sequence of esp_codec_dev's es8311_suspend: outputs muted, the
// analog blocks and clocks off, so the speaker does not pop as the power drops. The Timer's chime leaves it
// this way already; this covers a codec that was never opened since power on.
bool codec_standby(void)
{
    static const uint8_t SEQ[][2] = {
        {0x32, 0x00}, {0x17, 0x00}, {0x0E, 0xFF}, {0x12, 0x02}, {0x14, 0x00}, {0x0D, 0xFA}, {0x15, 0x00},
        {0x02, 0x10}, {0x00, 0x00}, {0x00, 0x1F}, {0x01, 0x30}, {0x01, 0x00}, {0x45, 0x00}, {0x0D, 0xFC},
        {0x02, 0x00},
    };
    i2c_master_bus_handle_t bus = bsp_i2c_get_handle();
    if (bus == nullptr) {
        return false;
    }
    i2c_device_config_t cfg = {};
    cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    cfg.device_address = CODEC_ADDR;
    cfg.scl_speed_hz = 400000;
    i2c_master_dev_handle_t dev = nullptr;
    if (i2c_master_bus_add_device(bus, &cfg, &dev) != ESP_OK) {
        return false;
    }
    bool ok = true;
    for (const auto &w : SEQ) {
        ok = i2c_write(dev, w[0], w[1]) && ok;
    }
    i2c_master_bus_rm_device(dev);
    return ok;
}

// The panel: brightness 0, display off, then sleep in, the AMOLED's own power off order, so it shows no
// stray picture while its supply drops.
bool panel_sleep(void)
{
    bsp_display_brightness_set(0);
    esp_lcd_panel_handle_t panel = lcd_flush_panel();
    if (panel == nullptr) {
        return false;
    }
    bool ok = (esp_lcd_panel_disp_on_off(panel, false) == ESP_OK);
    ok = (esp_lcd_panel_disp_sleep(panel, true) == ESP_OK) && ok;
    return ok;
}

// Hibernate: the ESP32-S3's deep sleep with the AXP2101 left on (USB power keeps it up anyway). Wakes on Middle
// (ext0) or Last (ext1) at the level opposite their rest, and on the timer that checks VBUS. The keys keep the pull
// ups they had when their resting levels were read (RTC_PERIPH stays on for them). Does not return.
[[noreturn]] void deep_sleep(const sleep_logic::WakePlan &plan)
{
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
    gpio_num_t ext0 = (gpio_num_t)plan.ext0_gpio;
    gpio_num_t ext1 = KEY_GPIOS[sleep_logic::LAST];
    bool ok = true;
    for (gpio_num_t g : {ext0, ext1}) {
        ok = (rtc_gpio_init(g) == ESP_OK) && ok;
        ok = (rtc_gpio_set_direction(g, RTC_GPIO_MODE_INPUT_ONLY) == ESP_OK) && ok;
        ok = (rtc_gpio_pullup_en(g) == ESP_OK) && ok;
        ok = (rtc_gpio_pulldown_dis(g) == ESP_OK) && ok;
    }
    ok = (esp_sleep_pd_config(ESP_PD_DOMAIN_RTC_PERIPH, ESP_PD_OPTION_ON) == ESP_OK) && ok;
    ok = (esp_sleep_enable_ext0_wakeup(ext0, plan.ext0_level) == ESP_OK) && ok;
    ok = (esp_sleep_enable_ext1_wakeup_io(plan.ext1_mask,
                                          plan.ext1_high ? ESP_EXT1_WAKEUP_ANY_HIGH : ESP_EXT1_WAKEUP_ANY_LOW) == ESP_OK) && ok;
    ok = (esp_sleep_enable_timer_wakeup(HIBERNATE_CHECK_US) == ESP_OK) && ok;
    ESP_LOGI(TAG, "Hibernate: deep sleep, wake on Middle (GPIO%d %s) or Last (GPIO%d %s), VBUS check every %u s%s",
             plan.ext0_gpio, plan.ext0_level ? "high" : "low", (int)ext1, plan.ext1_high ? "high" : "low",
             (unsigned)(HIBERNATE_CHECK_US / 1000000ULL), ok ? "" : " (a wake source FAILED to set up)");
    fflush(stdout);
    vTaskDelay(pdMS_TO_TICKS(50));
    esp_deep_sleep_start();
}

void power_off_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(SETTLE_MS));
    const char *what = s_hibernate ? "Hibernate" : "Power off";
    // First, while everything still runs: what comes back at the next power on.
    sleep_logic::PowerOffSave saved =
        sleep_logic::save_before_power_off(s_store, s_resting, s_has_timer ? &s_timer : nullptr);
    if (s_has_timer) {
        ESP_LOGI(TAG, "%s: %s the %s Timer, %d min, %lld ms left", what, saved.timer_saved ? "saved" : "COULD NOT save",
                 s_timer.paused ? "paused" : "set", s_timer.full_minutes, (long long)s_timer.remaining_ms);
    } else {
        ESP_LOGI(TAG, "%s: no Timer to save%s", what, saved.cleared ? "" : " (an older one could not be erased)");
    }
    esp_err_t wifi = esp_wifi_stop();
    // With the LVGL lock held, nothing else draws or reads the touch from here on.
    esp_lv_adapter_lock(-1);
    bool panel = panel_sleep();
    bool codec = codec_standby();
    ESP_LOGI(TAG, "%s: keys %s, panel %s, codec %s, Wi-Fi %s", what, saved.keys_saved ? "saved" : "NOT saved",
             panel ? "dark and asleep" : "NOT asleep", codec ? "in standby" : "NOT in standby",
             (wifi == ESP_OK) ? "stopped" : esp_err_to_name(wifi));
    fflush(stdout);
    vTaskDelay(pdMS_TO_TICKS(50));
    if (s_hibernate) {
        s_rtc.magic = RTC_MAGIC;
        s_rtc.plan = sleep_logic::hibernate_wake_plan(s_resting);
        s_rtc.checks = 0;
        deep_sleep(s_rtc.plan);
    }
    bool sent = battery_power_off();
    if (!sent) {
        // One more try: the battery task may have held the bus.
        vTaskDelay(pdMS_TO_TICKS(20));
        sent = battery_power_off();
    }
    if (sent) {
        vTaskDelay(pdMS_TO_TICKS(POWER_OFF_WAIT_MS));
        ESP_LOGE(TAG, "Still on %u ms after the AXP2101 power off: restarting instead", (unsigned)POWER_OFF_WAIT_MS);
    } else {
        ESP_LOGE(TAG, "The AXP2101 did not take the power off: restarting instead");
    }
    fflush(stdout);
    vTaskDelay(pdMS_TO_TICKS(50));
    esp_restart();
}

const char *key_name(int key)
{
    return (key == sleep_logic::MIDDLE) ? "Middle" : ((key == sleep_logic::LAST) ? "Last" : "First");
}

} // namespace

void board_sleep_boot(void)
{
    s_boot = sleep_logic::take_at_boot(s_store);
    esp_reset_reason_t reason = esp_reset_reason();
    // A power on by the AXP2101 is a power on reset for the ESP32-S3. The press of Middle that did it may
    // still be down when the keys are first read; swallowing it is harmless when it is already up.
    s_wake = (reason == ESP_RST_POWERON) ? sleep_logic::MIDDLE : sleep_logic::WAKE_NONE;
    if (reason == ESP_RST_DEEPSLEEP) {
        // A wake from hibernate by a key: its press, if still held, does nothing else.
        esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();
        s_wake = sleep_logic::hibernate_wake_key(cause == ESP_SLEEP_WAKEUP_EXT0, cause == ESP_SLEEP_WAKEUP_EXT1,
                                                 esp_sleep_get_ext1_wakeup_status());
        snprintf(s_boot_text, sizeof(s_boot_text), "Wake from hibernate by %s (%u VBUS check(s) asleep)",
                 (s_wake == sleep_logic::WAKE_NONE) ? "no key" : key_name(s_wake),
                 (unsigned)s_rtc.checks);
        s_rtc.magic = 0;
    } else if (reason == ESP_RST_POWERON) {
        snprintf(s_boot_text, sizeof(s_boot_text), "Power on");
    } else {
        snprintf(s_boot_text, sizeof(s_boot_text), "Boot after a reset (reason %d)", (int)reason);
    }
    ESP_LOGI(TAG, "%s; %s%s; key resting levels %s", s_boot_text,
             s_boot.has_timer ? (s_boot.timer.paused ? "a paused Timer saved" : "a set Timer saved") :
             (s_boot.found_timer ? "a saved Timer DROPPED" : "no Timer saved"),
             s_boot.erased ? ", flash cleared" : ", flash NOT cleared",
             s_boot.resting_known ? "known" : "not saved yet");
}

void board_sleep_log_power_on(void)
{
    BatteryPowerStatus st;
    if (!battery_read_power_status(&st)) {
        ESP_LOGW(TAG, "Could not read the AXP2101's power on source");
        return;
    }
    if (esp_reset_reason() == ESP_RST_POWERON) {
        snprintf(s_boot_text, sizeof(s_boot_text), "Power on by %s", battery_logic::power_on_source_name(st.on_source));
    }
    ESP_LOGI(TAG, "AXP2101: on by %s (0x%02X), last off by %s (0x%02X), power key on after %d ms, off after "
             "%d ms (%s)", battery_logic::power_on_source_name(st.on_source), st.on_source,
             battery_logic::power_off_source_name(st.off_source), st.off_source,
             battery_logic::power_on_hold_ms(st.levels), battery_logic::power_off_hold_ms(st.levels),
             (st.off_enable & 0x02) ? "on" : "off");
}

int board_sleep_wake_source(void)
{
    return s_wake;
}

bool board_sleep_resting_levels(int out[sleep_logic::KEY_COUNT])
{
    if (!s_boot.resting_known) {
        return false;
    }
    for (int i = 0; i < sleep_logic::KEY_COUNT; i++) {
        out[i] = s_boot.resting[i];
    }
    return true;
}

bool board_sleep_has_timer(void)
{
    return s_boot.has_timer && !s_timer_taken;
}

bool board_sleep_take_timer(sleep_logic::TimerSave *out)
{
    if (!board_sleep_has_timer()) {
        return false;
    }
    s_timer_taken = true;
    *out = s_boot.timer;
    return true;
}

const char *board_sleep_boot_text(void)
{
    return s_boot_text;
}

namespace {

void start(phone::Phone *phone, const char *why, bool hibernate)
{
    s_hibernate = hibernate;
    ESP_LOGI(TAG, "Sleep: %s %s", hibernate ? "hibernate" : "power off", why);
    // Every key is at rest now (screen_idle waits for it), so these are the resting levels.
    for (int i = 0; i < sleep_logic::KEY_COUNT; i++) {
        s_resting[i] = gpio_get_level(KEY_GPIOS[i]);
    }
    base::Manager &manager = phone->getManager();
    base::App *active = manager.getActiveApp();
    s_has_timer = (active != nullptr) && (strcmp(active->getName(), "Aerials Timer") == 0) &&
                  esp_brookesia::apps::timer_app_snapshot(&s_timer);
    ESP_LOGI(TAG, "Sleep: key resting levels GPIO0 %d, GPIO16 %d, GPIO18 %d", s_resting[0], s_resting[1],
             s_resting[2]);
    // The close_on_home path: the app on screen stops and frees what it holds (the Timer its video buffers).
    if (active != nullptr) {
        ESP_LOGI(TAG, "Sleep: closing %s", active->getName());
        base::Context::AppEventData event = {
            .id = active->getId(),
            .type = base::Context::AppEventType::STOP,
            .data = nullptr,
        };
        if (!phone->sendAppEvent(&event)) {
            ESP_LOGE(TAG, "Could not close %s", active->getName());
        }
    }
    // The NVS write needs a task whose stack is in internal RAM (the LVGL task's is in PSRAM).
    if (xTaskCreatePinnedToCore(power_off_task, "power_off", 4096, nullptr, 5, nullptr, 0) != pdPASS) {
        // Input is off now and nothing was saved: boot again.
        ESP_LOGE(TAG, "Could not start the power off task: restarting instead");
        esp_restart();
    }
}

} // namespace

void board_sleep_start(phone::Phone *phone, const char *why)
{
    start(phone, why, false);
}

void board_sleep_hibernate(phone::Phone *phone, const char *why)
{
    start(phone, why, true);
}

void board_sleep_after_hibernate_timer(void)
{
    if ((esp_reset_reason() != ESP_RST_DEEPSLEEP) || (esp_sleep_get_wakeup_cause() != ESP_SLEEP_WAKEUP_TIMER) ||
        (s_rtc.magic != RTC_MAGIC)) {
        return;
    }
    s_rtc.checks++;
    bool usb = false;
    bool read_ok = battery_read_usb_power_now(&usb);
    sleep_logic::TimerWake next = sleep_logic::after_timer_wake(read_ok, usb);
    if (next == sleep_logic::TimerWake::SLEEP_AGAIN) {
        ESP_LOGI(TAG, "Hibernate check %u: USB power still on, back to deep sleep", (unsigned)s_rtc.checks);
        deep_sleep(s_rtc.plan);
    }
    if (next == sleep_logic::TimerWake::POWER_OFF) {
        ESP_LOGI(TAG, "Hibernate check %u: USB power gone, powering off as on battery", (unsigned)s_rtc.checks);
        fflush(stdout);
        vTaskDelay(pdMS_TO_TICKS(50));
        if (battery_power_off()) {
            vTaskDelay(pdMS_TO_TICKS(POWER_OFF_WAIT_MS));
        }
        ESP_LOGE(TAG, "Hibernate check: still on after the power off, booting instead");
    } else {
        ESP_LOGW(TAG, "Hibernate check %u: could not read the AXP2101, booting instead", (unsigned)s_rtc.checks);
    }
    s_rtc.magic = 0;
}
