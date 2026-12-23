#include "battery.hpp"
#include <atomic>
#include "bsp/esp-bsp.h"
#include "driver/i2c_master.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"

using namespace battery_logic;

namespace {

const char *TAG = "Battery";

constexpr int I2C_TIMEOUT_MS = 20;

i2c_master_dev_handle_t s_dev = nullptr;
VoltageFilter s_filter;
View s_last_logged;
bool s_logged_once = false;
int s_failures = 0;

// The view packed in one word for the LVGL task: bit 31 set once a reading exists, bit 8 charge icon,
// bit 9 label shown, bits 7:0 percent. s_seq counts changes.
std::atomic<uint32_t> s_view{0};
std::atomic<uint32_t> s_seq{0};
uint32_t s_taken_seq = 0;
std::atomic<bool> s_usb{false};

uint32_t pack(const View &v)
{
    return (1u << 31) | (v.charging_icon ? (1u << 8) : 0) | (v.show_label ? (1u << 9) : 0) |
           (uint32_t)(v.percent & 0xFF);
}

View unpack(uint32_t w)
{
    View v;
    v.percent = (int)(w & 0xFF);
    v.charging_icon = (w & (1u << 8)) != 0;
    v.show_label = (w & (1u << 9)) != 0;
    return v;
}

bool reg_read(uint8_t reg, uint8_t *buf, size_t len)
{
    return i2c_master_transmit_receive(s_dev, &reg, 1, buf, len, I2C_TIMEOUT_MS) == ESP_OK;
}

bool reg_write(uint8_t reg, uint8_t value)
{
    uint8_t buf[2] = {reg, value};
    return i2c_master_transmit(s_dev, buf, 2, I2C_TIMEOUT_MS) == ESP_OK;
}

// Turns on the battery voltage measurement and the fuel gauge if they are off, leaving every other bit
// (and the charger settings) as they are.
void enable_measurements(void)
{
    uint8_t adc = 0;
    if (reg_read(REG_ADC_CTRL, &adc, 1) && !(adc & 0x01)) {
        if (reg_write(REG_ADC_CTRL, adc | 0x01)) {
            ESP_LOGI(TAG, "Battery voltage measurement turned on (ADC control 0x%02X)", adc | 0x01);
        }
    }
    uint8_t gauge = 0;
    if (reg_read(REG_GAUGE_CTRL, &gauge, 1) && !(gauge & 0x08)) {
        if (reg_write(REG_GAUGE_CTRL, gauge | 0x08)) {
            ESP_LOGI(TAG, "Fuel gauge turned on (control 0x%02X)", gauge | 0x08);
        }
    }
}

bool read_once(Reading *out)
{
    uint8_t status[2] = {};
    uint8_t vbat[2] = {};
    uint8_t percent = 0xFF;
    if (!reg_read(REG_STATUS1, status, 2) || !reg_read(REG_VBAT_H, vbat, 2) || !reg_read(REG_PERCENT, &percent, 1)) {
        return false;
    }
    *out = decode(status[0], status[1], vbat[0], vbat[1], percent);
    return true;
}

void poll(void)
{
    Reading r;
    if (!read_once(&r)) {
        if (++s_failures == 3) {
            ESP_LOGW(TAG, "The AXP2101 stopped answering, the status bar keeps the last reading");
        }
        return;
    }
    s_failures = 0;
    s_usb.store(r.usb_power);
    int smoothed = s_filter.update(r.voltage_mv);
    View v = view_for(r, smoothed);
    if (!s_logged_once || (v != s_last_logged)) {
        ESP_LOGI(TAG, "%d %% (%s), %d mV, USB %s, %s, charger %s", v.percent,
                 !r.battery_present ? "no battery" : (r.gauge_percent >= 0 ? "fuel gauge" : "voltage curve"),
                 r.voltage_mv, r.usb_power ? "on" : "off", r.charging ? "charging" : "not charging",
                 charger_name(r.charger));
        s_last_logged = v;
        s_logged_once = true;
    }
    uint32_t packed = pack(v);
    if (s_view.exchange(packed) != packed) {
        s_seq.fetch_add(1);
    }
}

void battery_task(void *arg)
{
    (void)arg;
    enable_measurements();
    // The ADC needs a moment after it is turned on before the first voltage is real.
    vTaskDelay(pdMS_TO_TICKS(200));
    while (true) {
        poll();
        vTaskDelay(pdMS_TO_TICKS(BATTERY_POLL_MS));
    }
}

// Adds the AXP2101 to the BSP's I2C bus once (s_dev). why_not: the reason for the log when it fails.
bool open_device(const char **why_not)
{
    if (s_dev != nullptr) {
        return true;
    }
    i2c_master_bus_handle_t bus = bsp_i2c_get_handle();
    if (bus == nullptr) {
        *why_not = "No I2C bus handle from the BSP";
        return false;
    }
    if (i2c_master_probe(bus, ADDRESS, I2C_TIMEOUT_MS) != ESP_OK) {
        *why_not = "No AXP2101 at 0x34";
        return false;
    }
    i2c_device_config_t cfg = {};
    cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    cfg.device_address = ADDRESS;
    cfg.scl_speed_hz = 400000;
    if (i2c_master_bus_add_device(bus, &cfg, &s_dev) != ESP_OK) {
        s_dev = nullptr;
        *why_not = "Could not add the AXP2101 to the I2C bus";
        return false;
    }
    return true;
}

} // namespace

void battery_start(void)
{
    const char *why_not = "";
    if (!open_device(&why_not)) {
        ESP_LOGW(TAG, "%s: the battery stays unknown", why_not);
        return;
    }
    TaskHandle_t handle = nullptr;
    BaseType_t created = xTaskCreatePinnedToCoreWithCaps(battery_task, "battery", 3072, nullptr, 1, &handle,
                         tskNO_AFFINITY, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (created != pdPASS) {
        ESP_LOGW(TAG, "Could not start the battery task: the battery stays unknown");
        i2c_master_bus_rm_device(s_dev);
        s_dev = nullptr;
        return;
    }
    ESP_LOGI(TAG, "AXP2101 found at 0x%02X, polling every %d s", ADDRESS, BATTERY_POLL_MS / 1000);
}

bool battery_usb_power(void)
{
    return s_usb.load();
}

bool battery_read_usb_power_now(bool *usb)
{
    const char *why_not = "";
    if (!open_device(&why_not)) {
        ESP_LOGW(TAG, "%s: USB power unknown", why_not);
        return false;
    }
    uint8_t status1 = 0;
    if (!reg_read(REG_STATUS1, &status1, 1)) {
        return false;
    }
    *usb = external_power(status1);
    s_usb.store(*usb);
    return true;
}

bool battery_take_view(View *out)
{
    uint32_t seq = s_seq.load();
    if (seq == s_taken_seq) {
        return false;
    }
    uint32_t w = s_view.load();
    if (!(w & (1u << 31))) {
        return false;
    }
    s_taken_seq = seq;
    *out = unpack(w);
    return true;
}

bool battery_view_now(View *out)
{
    uint32_t w = s_view.load();
    if (!(w & (1u << 31))) {
        return false;
    }
    *out = unpack(w);
    return true;
}

bool battery_read_power_status(BatteryPowerStatus *out)
{
    if (s_dev == nullptr) {
        return false;
    }
    uint8_t status[3] = {};
    uint8_t levels = 0;
    if (!reg_read(REG_PWRON_STATUS, status, 3) || !reg_read(REG_ONOFF_LEVEL, &levels, 1)) {
        return false;
    }
    out->on_source = status[0];
    out->off_source = status[1];
    out->off_enable = status[2];
    out->levels = levels;
    return true;
}

bool battery_power_off(void)
{
    if (s_dev == nullptr) {
        return false;
    }
    uint8_t config = 0;
    if (!reg_read(REG_COMMON_CONFIG, &config, 1)) {
        return false;
    }
    return reg_write(REG_COMMON_CONFIG, power_off_value(config));
}
