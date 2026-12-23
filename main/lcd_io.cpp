#include "lcd_io.hpp"
#include "display_tuning.hpp"
#include <atomic>
#include "driver/spi_master.h"
#include "esp_attr.h"
#include "esp_lcd_io_spi.h"
#include "esp_lcd_panel_io.h"
#include "esp_lv_adapter_display.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "lcd_io_recover.hpp"

// The display's panel IO is made by the BSP (managed_components/waveshare__esp32_s3_touch_amoled_2_16, bsp_display_new),
// which the component manager overwrites, so it is changed here at the link instead (main/CMakeLists.txt wraps the
// functions below):
// - the color done callback the LVGL adapter registers on that IO goes through a trampoline that notes when each
//   transfer ended (the per frame timing line);
// - the SPI device esp_lcd adds for it is noted, and a transfer of that device that the SPI driver flagged as failed
//   comes back to esp_lcd as done, counted here (lcd_io_recover.hpp says why: esp_lcd otherwise waits forever);
// - its pixel clock is display_tuning::QSPI_HZ, and LVGL's draw strips are display_tuning::DRAW_ROWS tall (the BSP's
//   bsp_display_lcd_init sets 50 in the display it registers with the LVGL adapter).
//
// No psram_dma_direct: DMA straight from PSRAM underflowed under load (lcd_flush_bounce.hpp). PSRAM rows go out
// through lcd_flush.cpp's internal RAM buffers instead, so every transfer the DMA reads is in internal RAM.

extern "C" {
esp_err_t __real_esp_lcd_new_panel_io_spi(esp_lcd_spi_bus_handle_t bus, const esp_lcd_panel_io_spi_config_t *io_config,
                                          esp_lcd_panel_io_handle_t *ret_io);
esp_err_t __real_esp_lcd_panel_io_register_event_callbacks(esp_lcd_panel_io_handle_t io,
                                                           const esp_lcd_panel_io_callbacks_t *cbs, void *user_ctx);
esp_err_t __real_spi_bus_add_device(spi_host_device_t host_id, const spi_device_interface_config_t *dev_config,
                                    spi_device_handle_t *handle);
esp_err_t __real_spi_device_get_trans_result(spi_device_handle_t handle, spi_transaction_t **trans_desc,
                                             TickType_t ticks_to_wait);
esp_err_t __wrap_esp_lcd_new_panel_io_spi(esp_lcd_spi_bus_handle_t bus, const esp_lcd_panel_io_spi_config_t *io_config,
                                          esp_lcd_panel_io_handle_t *ret_io);
esp_err_t __wrap_esp_lcd_panel_io_register_event_callbacks(esp_lcd_panel_io_handle_t io,
                                                           const esp_lcd_panel_io_callbacks_t *cbs, void *user_ctx);
esp_err_t __wrap_spi_bus_add_device(spi_host_device_t host_id, const spi_device_interface_config_t *dev_config,
                                    spi_device_handle_t *handle);
esp_err_t __wrap_spi_device_get_trans_result(spi_device_handle_t handle, spi_transaction_t **trans_desc,
                                             TickType_t ticks_to_wait);
lv_display_t *__real_esp_lv_adapter_register_display(const esp_lv_adapter_display_config_t *config);
lv_display_t *__wrap_esp_lv_adapter_register_display(const esp_lv_adapter_display_config_t *config);
}

namespace {

const char *TAG = "LcdIo";

constexpr uint32_t RING = 32;
constexpr uint32_t DMA_FAIL_FLAGS = (uint32_t)SPI_TRANS_DMA_TX_FAIL | (uint32_t)SPI_TRANS_DMA_RX_FAIL;

esp_lcd_panel_io_handle_t s_io = nullptr;
bool s_making_display_io = false;
spi_device_handle_t s_dev = nullptr;
std::atomic<uint32_t> s_failed{0};
esp_lcd_panel_io_color_trans_done_cb_t s_cb = nullptr;
void *s_cb_ctx = nullptr;
volatile uint32_t s_done_n = 0;
DRAM_ATTR volatile uint32_t s_done_us[RING] = {};

IRAM_ATTR bool on_done(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t *edata, void *user_ctx)
{
    (void)user_ctx;
    uint32_t n = s_done_n + 1;
    s_done_us[n % RING] = (uint32_t)esp_timer_get_time();
    s_done_n = n;
    esp_lcd_panel_io_color_trans_done_cb_t cb = s_cb;
    return (cb != nullptr) ? cb(io, edata, s_cb_ctx) : false;
}

} // namespace

extern "C" esp_err_t __wrap_esp_lcd_new_panel_io_spi(esp_lcd_spi_bus_handle_t bus,
                                                     const esp_lcd_panel_io_spi_config_t *io_config,
                                                     esp_lcd_panel_io_handle_t *ret_io)
{
    if ((io_config == nullptr) || !io_config->flags.quad_mode) {
        return __real_esp_lcd_new_panel_io_spi(bus, io_config, ret_io);
    }
    // The display (the board's only QSPI device).
    esp_lcd_panel_io_spi_config_t cfg = *io_config;
    s_cb = cfg.on_color_trans_done;
    s_cb_ctx = cfg.user_ctx;
    cfg.on_color_trans_done = on_done;
    cfg.user_ctx = nullptr;
    cfg.pclk_hz = display_tuning::QSPI_HZ;
    s_making_display_io = true;
    esp_err_t ret = __real_esp_lcd_new_panel_io_spi(bus, &cfg, ret_io);
    s_making_display_io = false;
    if ((ret == ESP_OK) && (ret_io != nullptr)) {
        s_io = *ret_io;
        ESP_LOGI(TAG, "Display IO: %d MHz QSPI, %s", (int)(cfg.pclk_hz / 1000000),
                 (s_dev != nullptr) ? "failed transfers recover" : "its SPI device was not seen");
    }
    return ret;
}

extern "C" esp_err_t __wrap_spi_bus_add_device(spi_host_device_t host_id, const spi_device_interface_config_t *dev_config,
                                               spi_device_handle_t *handle)
{
    esp_err_t ret = __real_spi_bus_add_device(host_id, dev_config, handle);
    if (s_making_display_io && (ret == ESP_OK) && (handle != nullptr)) {
        s_dev = *handle;
    }
    return ret;
}

extern "C" esp_err_t __wrap_spi_device_get_trans_result(spi_device_handle_t handle, spi_transaction_t **trans_desc,
                                                        TickType_t ticks_to_wait)
{
    esp_err_t ret = __real_spi_device_get_trans_result(handle, trans_desc, ticks_to_wait);
    if ((handle == nullptr) || (handle != s_dev) || (trans_desc == nullptr) || (*trans_desc == nullptr)) {
        return ret;
    }
    bool failed = false;
    uint32_t flags = (*trans_desc)->flags;
    ret = (esp_err_t)lcd_io::keep_result((int)ret, &flags, DMA_FAIL_FLAGS, (int)ESP_ERR_INVALID_STATE, &failed);
    if (failed) {
        (*trans_desc)->flags = flags;
        s_failed.fetch_add(1);
    }
    return ret;
}

extern "C" esp_err_t __wrap_esp_lcd_panel_io_register_event_callbacks(esp_lcd_panel_io_handle_t io,
                                                                      const esp_lcd_panel_io_callbacks_t *cbs,
                                                                      void *user_ctx)
{
    if ((io == nullptr) || (io != s_io) || (cbs == nullptr)) {
        return __real_esp_lcd_panel_io_register_event_callbacks(io, cbs, user_ctx);
    }
    s_cb = nullptr;
    s_cb_ctx = user_ctx;
    s_cb = cbs->on_color_trans_done;
    esp_lcd_panel_io_callbacks_t mine = *cbs;
    mine.on_color_trans_done = on_done;
    return __real_esp_lcd_panel_io_register_event_callbacks(io, &mine, nullptr);
}

extern "C" lv_display_t *__wrap_esp_lv_adapter_register_display(const esp_lv_adapter_display_config_t *config)
{
    if ((config == nullptr) || (config->panel_io != s_io) || (s_io == nullptr)) {
        return __real_esp_lv_adapter_register_display(config);
    }
    esp_lv_adapter_display_config_t cfg = *config;
    cfg.profile.buffer_height = (uint16_t)display_tuning::DRAW_ROWS;
    lv_display_t *disp = __real_esp_lv_adapter_register_display(&cfg);
    ESP_LOGI(TAG, "LVGL draw strips: 2 of %d rows (%u bytes each, %s)", (int)cfg.profile.buffer_height,
             (unsigned)display_tuning::draw_strip_bytes(cfg.profile.buffer_height),
             cfg.profile.use_psram ? "PSRAM" : "internal RAM");
    return disp;
}

uint32_t lcd_io_failed_count(void)
{
    return s_failed.load();
}

uint32_t lcd_io_color_done_count(void)
{
    return s_done_n;
}

bool lcd_io_color_done_at(uint32_t n, uint32_t *us)
{
    uint32_t done = s_done_n;
    if (((int32_t)(done - n) < 0) || (done - n >= RING - 1)) {
        return false;
    }
    *us = s_done_us[n % RING];
    return true;
}
