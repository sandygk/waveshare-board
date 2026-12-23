#include "orientation.hpp"
#include <atomic>
#include <cstdio>
#include <cstring>
#include "bsp/esp-bsp.h"
#include "driver/i2c_master.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_lv_adapter.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"

using orientation::Rotation;

namespace {

const char *TAG = "Orientation";
const char *SCAN_TAG = "I2C scan";

constexpr int I2C_TIMEOUT_MS = 20;
constexpr uint32_t SAMPLE_MS = 100;
constexpr int SCREEN = BSP_LCD_H_RES;


enum class Chip {
    NONE,
    QMI8658,
    QMA7981,
};

// QMI8658 registers, from QST's datasheet as used by Waveshare's SensorLib (SensorQMI8658.hpp and
// QMI8658Constants.h in the vendor examples).
constexpr uint8_t QMI_WHO_AM_I = 0x00;
constexpr uint8_t QMI_WHO_AM_I_VALUE = 0x05;
constexpr uint8_t QMI_CTRL1 = 0x02;      // bit 6: register address auto increment
constexpr uint8_t QMI_CTRL2 = 0x03;      // accelerometer range (bits 6:4) and output rate (bits 3:0)
constexpr uint8_t QMI_CTRL7 = 0x08;      // bit 0: accelerometer on
constexpr uint8_t QMI_AX_L = 0x35;       // X, Y, Z, 16 bit little endian
constexpr uint8_t QMI_RESET = 0x60;
constexpr uint8_t QMI_RESET_VALUE = 0xB0;
constexpr uint8_t QMI_CTRL2_2G_62HZ = (0 << 4) | 7;
constexpr int QMI_LSB_PER_G = 16384;     // +-2 g

// QMA7981 registers (QST datasheet, as used by github.com/timksf/QMA7981): 14 bit data, left aligned.
constexpr uint8_t QMA_CHIP_ID = 0x00;
constexpr uint8_t QMA_DX_L = 0x01;       // X, Y, Z: L then H
constexpr uint8_t QMA_RANGE = 0x0F;      // low 4 bits: 0b0001 is +-2 g
constexpr uint8_t QMA_PM = 0x11;         // bit 7: active mode
constexpr int QMA_LSB_PER_G = 4096;      // +-2 g, 14 bit

i2c_master_dev_handle_t s_dev = nullptr;
Chip s_chip = Chip::NONE;
orientation::Filter s_filter;
std::atomic<uint8_t> s_board{orientation::ROT_0};
std::atomic<uint8_t> s_wanted{orientation::ROT_0};
std::atomic<uint8_t> s_applied{orientation::ROT_0};
std::atomic<bool> s_locked{false};
std::atomic<uint8_t> s_lock{orientation::ROT_0};
std::atomic<bool> s_screen_rotates{false};
// Set when the screen's turning changed: the next turn goes at once (the gate's waits skipped) until it is done.
bool s_snap = false;
lv_display_t *s_disp = nullptr;
lv_indev_read_cb_t s_touch_read = nullptr;

// The touch state and the last turn, fed by the LVGL task (touch reads) and read by whichever task owns the
// panel (LVGL, or the video player while LVGL's flushes are off).
orientation::TurnGate s_gate;
portMUX_TYPE s_gate_lock = portMUX_INITIALIZER_UNLOCKED;

uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

// True when the panel should go to want now; only one caller gets true for a turn.
bool take_turn(Rotation want, bool at_once)
{
    taskENTER_CRITICAL(&s_gate_lock);
    bool ok = s_gate.try_turn(want, (Rotation)s_applied.load(), now_ms(), at_once);
    taskEXIT_CRITICAL(&s_gate_lock);
    return ok;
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

bool add_device(i2c_master_bus_handle_t bus, uint8_t addr)
{
    i2c_device_config_t cfg = {};
    cfg.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    cfg.device_address = addr;
    cfg.scl_speed_hz = 400000;
    if (i2c_master_bus_add_device(bus, &cfg, &s_dev) != ESP_OK) {
        s_dev = nullptr;
        return false;
    }
    return true;
}

void drop_device(void)
{
    if (s_dev != nullptr) {
        i2c_master_bus_rm_device(s_dev);
        s_dev = nullptr;
    }
}

bool init_qmi8658(i2c_master_bus_handle_t bus, uint8_t addr)
{
    if (!add_device(bus, addr)) {
        return false;
    }
    uint8_t id = 0;
    if (!reg_read(QMI_WHO_AM_I, &id, 1) || (id != QMI_WHO_AM_I_VALUE)) {
        ESP_LOGW(TAG, "0x%02X answers but WHO_AM_I is 0x%02X, not 0x%02X: not a QMI8658", addr, id, QMI_WHO_AM_I_VALUE);
        drop_device();
        return false;
    }
    reg_write(QMI_RESET, QMI_RESET_VALUE);
    vTaskDelay(pdMS_TO_TICKS(30));
    uint8_t ctrl1 = 0;
    bool ok = reg_read(QMI_CTRL1, &ctrl1, 1) && reg_write(QMI_CTRL1, ctrl1 | 0x40) &&
              reg_write(QMI_CTRL2, QMI_CTRL2_2G_62HZ) && reg_write(QMI_CTRL7, 0x01);
    if (!ok) {
        ESP_LOGW(TAG, "QMI8658 at 0x%02X did not take its settings", addr);
        drop_device();
        return false;
    }
    ESP_LOGI(TAG, "QMI8658 at 0x%02X: accelerometer on, +-2 g, 62.5 Hz", addr);
    s_chip = Chip::QMI8658;
    return true;
}

bool init_qma7981(i2c_master_bus_handle_t bus, uint8_t addr)
{
    if (!add_device(bus, addr)) {
        return false;
    }
    uint8_t id = 0;
    if (!reg_read(QMA_CHIP_ID, &id, 1) || ((id & 0xF0) != 0xE0)) {
        ESP_LOGW(TAG, "0x%02X answers but its chip id is 0x%02X, not 0xE_: not a QMA7981", addr, id);
        drop_device();
        return false;
    }
    uint8_t range = 0;
    uint8_t pm = 0;
    bool ok = reg_read(QMA_RANGE, &range, 1) && reg_write(QMA_RANGE, (range & 0xF0) | 0x01) &&
              reg_read(QMA_PM, &pm, 1) && reg_write(QMA_PM, pm | 0x80);
    if (!ok) {
        ESP_LOGW(TAG, "QMA7981 at 0x%02X did not take its settings", addr);
        drop_device();
        return false;
    }
    ESP_LOGI(TAG, "QMA7981 at 0x%02X (chip id 0x%02X): active, +-2 g", addr, id);
    s_chip = Chip::QMA7981;
    return true;
}

// Reads the acceleration in milli g, sensor axes.
bool read_mg(int out[3])
{
    if (s_chip == Chip::QMI8658) {
        uint8_t b[6];
        if (!reg_read(QMI_AX_L, b, 6)) {
            return false;
        }
        for (int i = 0; i < 3; i++) {
            int16_t raw = (int16_t)(b[2 * i] | (b[2 * i + 1] << 8));
            out[i] = raw * 1000 / QMI_LSB_PER_G;
        }
        return true;
    }
    if (s_chip == Chip::QMA7981) {
        for (int i = 0; i < 3; i++) {
            uint8_t lo = 0;
            uint8_t hi = 0;
            if (!reg_read(QMA_DX_L + 2 * i, &lo, 1) || !reg_read(QMA_DX_L + 2 * i + 1, &hi, 1)) {
                return false;
            }
            int16_t raw = (int16_t)(lo | (hi << 8));
            out[i] = (raw >> 2) * 1000 / QMA_LSB_PER_G;
        }
        return true;
    }
    return false;
}

void update_wanted(void)
{
    s_wanted.store(orientation::wanted_rotation((Rotation)s_board.load(), s_locked.load(), (Rotation)s_lock.load(),
                   s_screen_rotates.load()));
}

void sensor_task(void *arg)
{
    (void)arg;
    float fx = 0;
    float fy = 0;
    float fz = 0;
    bool primed = false;
    int failures = 0;
    while (true) {
        int a[3];
        if (read_mg(a)) {
            failures = 0;
            int dx = 0;
            int dy = 0;
            orientation::sensor_to_screen_down(orientation::BOARD_AXES, a, &dx, &dy);
            int dz = -a[2];
            if (!primed) {
                fx = dx;
                fy = dy;
                fz = dz;
                primed = true;
                ESP_LOGI(TAG, "First reading: sensor x %d, y %d, z %d mg; down on screen x %d, y %d mg",
                         a[0], a[1], a[2], dx, dy);
            }
            fx += 0.4f * (dx - fx);
            fy += 0.4f * (dy - fy);
            fz += 0.4f * (dz - fz);
            uint32_t now = now_ms();
            if (s_filter.update((int)fx, (int)fy, now)) {
                ESP_LOGI(TAG, "Board turned: picture rotation %d degrees (down on screen x %d, y %d, z %d mg)",
                         90 * (int)s_filter.rotation(), (int)fx, (int)fy, (int)fz);
            }
            s_board.store(s_filter.rotation());
            update_wanted();
        } else if (++failures == 20) {
            ESP_LOGW(TAG, "The accelerometer stopped answering, rotation stays where it is");
        }
        vTaskDelay(pdMS_TO_TICKS(SAMPLE_MS));
    }
}

void apply(Rotation r)
{
    bsp_display_rotation_t bsp_rot = (bsp_display_rotation_t)orientation::bsp_rotation_for(r);
    esp_err_t ret = bsp_display_rotation_set(bsp_rot);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "Could not set the panel rotation: %s", esp_err_to_name(ret));
        return;
    }
    s_applied.store(r);
    ESP_LOGI(TAG, "Screen turned to %d degrees", 90 * (int)r);
}

bool lvgl_owns_panel(void)
{
    return (s_disp != nullptr) && !esp_lv_adapter_get_dummy_draw_enabled(s_disp);
}

void redraw_all(void)
{
    lv_obj_invalidate(lv_screen_active());
    lv_obj_invalidate(lv_layer_top());
    lv_obj_invalidate(lv_layer_sys());
}

// On the LVGL task: applies a change of the wanted rotation while LVGL owns the panel, once the turn gate
// lets it (at_once: the screen's turning or a lock changed). While the video player owns the panel, its display task
// applies it before the next frame.
void apply_wanted_on_lvgl(bool at_once)
{
    Rotation want = (Rotation)s_wanted.load();
    if ((want != s_applied.load()) && lvgl_owns_panel() && take_turn(want, at_once)) {
        apply(want);
        redraw_all();
    }
}

void lvgl_apply_timer_cb(lv_timer_t *t)
{
    (void)t;
    apply_wanted_on_lvgl(s_snap);
    if (s_wanted.load() == s_applied.load()) {
        s_snap = false;
    }
}

void touch_read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
    s_touch_read(indev, data);
    bool pressed = (data->state == LV_INDEV_STATE_PRESSED);
    taskENTER_CRITICAL(&s_gate_lock);
    s_gate.touch(pressed, now_ms());
    taskEXIT_CRITICAL(&s_gate_lock);
    Rotation r = (Rotation)s_applied.load();
    if (r != orientation::ROT_0) {
        int x = 0;
        int y = 0;
        orientation::touch_to_picture(r, SCREEN, data->point.x, data->point.y, &x, &y);
        data->point.x = x;
        data->point.y = y;
    }
}

} // namespace

void orientation_start(void)
{
    i2c_master_bus_handle_t bus = bsp_i2c_get_handle();
    if (bus == nullptr) {
        ESP_LOGW(SCAN_TAG, "No I2C bus handle from the BSP, skipping the scan");
        ESP_LOGW(TAG, "No accelerometer: the rotation stays fixed");
        return;
    }
    char found[160] = "";
    int count = 0;
    bool qmi_6b = false;
    bool qmi_6a = false;
    bool qma = false;
    for (uint8_t addr = 0x08; addr < 0x78; addr++) {
        if (i2c_master_probe(bus, addr, I2C_TIMEOUT_MS) == ESP_OK) {
            size_t used = strlen(found);
            snprintf(found + used, sizeof(found) - used, "%s0x%02X", count ? ", " : "", addr);
            count++;
            qmi_6b |= (addr == 0x6B);
            qmi_6a |= (addr == 0x6A);
            qma |= (addr == 0x12);
        }
    }
    ESP_LOGI(SCAN_TAG, "%d device(s) answered on SDA %d, SCL %d: %s", count, (int)BSP_I2C_SDA, (int)BSP_I2C_SCL,
             count ? found : "none");

    bool ok = (qmi_6b && init_qmi8658(bus, 0x6B)) || (qmi_6a && init_qmi8658(bus, 0x6A)) ||
              (qma && init_qma7981(bus, 0x12));
    if (!ok) {
        ESP_LOGW(TAG, "No QMI8658 (0x6A, 0x6B) or QMA7981 (0x12) answered: the rotation stays fixed");
        return;
    }
    TaskHandle_t handle = nullptr;
    BaseType_t created = xTaskCreatePinnedToCoreWithCaps(sensor_task, "orient", 3072, nullptr, 2, &handle,
                         tskNO_AFFINITY, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (created != pdPASS) {
        created = xTaskCreate(sensor_task, "orient", 3072, nullptr, 2, &handle);
    }
    if (created != pdPASS) {
        ESP_LOGW(TAG, "Could not start the sensor task: the rotation stays fixed");
        s_chip = Chip::NONE;
    }
}

void orientation_lvgl_start(lv_display_t *disp)
{
    s_disp = disp;
    lv_indev_t *indev = bsp_display_get_input_dev();
    if (indev != nullptr) {
        s_touch_read = lv_indev_get_read_cb(indev);
        if (s_touch_read != nullptr) {
            lv_indev_set_read_cb(indev, touch_read_cb);
        }
    }
    if (s_touch_read == nullptr) {
        ESP_LOGW(TAG, "No touch input to wrap, touch would not follow the rotation, so it stays fixed");
        s_chip = Chip::NONE;
        return;
    }
    lv_timer_create(lvgl_apply_timer_cb, 100, nullptr);
}

void orientation_lock(Rotation r)
{
    s_lock.store(r);
    s_locked.store(true);
    ESP_LOGI(TAG, "Locked at %d degrees", 90 * (int)r);
    update_wanted();
    apply_wanted_on_lvgl(true);
}

void orientation_unlock(void)
{
    if (!s_locked.load()) {
        return;
    }
    s_locked.store(false);
    ESP_LOGI(TAG, "Unlocked: the screen follows the board again");
    update_wanted();
    apply_wanted_on_lvgl(true);
}

void orientation_set_screen_rotates(bool rotates)
{
    if (rotates == s_screen_rotates.load()) {
        return;
    }
    s_screen_rotates.store(rotates);
    ESP_LOGI(TAG, "%s", rotates ? "This app turns with the board" : "Normal orientation: this screen does not turn");
    if (!orientation_available()) {
        return;
    }
    s_snap = true;
    update_wanted();
    apply_wanted_on_lvgl(true);
    if (s_wanted.load() == s_applied.load()) {
        s_snap = false;
    }
}

bool orientation_available(void)
{
    return s_chip != Chip::NONE;
}

Rotation orientation_current(void)
{
    return (Rotation)s_applied.load();
}

bool orientation_apply_from_owner(void)
{
    Rotation want = (Rotation)s_wanted.load();
    if ((want == s_applied.load()) || !take_turn(want, false)) {
        return false;
    }
    apply(want);
    return true;
}
