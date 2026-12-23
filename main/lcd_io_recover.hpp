#pragma once

#include <cstdint>

// Keeping the display's SPI IO alive after a transfer that failed (lcd_io.cpp). Host tested
// (test/host/test_lcd_flush.cpp, with a model of esp_lcd's recycle loop).
//
// ESP-IDF 5.5.6: when a DMA transfer from PSRAM underflows, spi_master flags it (SPI_TRANS_DMA_TX_FAIL) and
// spi_device_get_trans_result hands the transfer back with ESP_ERR_INVALID_STATE. esp_lcd's SPI panel IO
// (esp_lcd_panel_io_spi.c) recycles its queued transfers in a loop that stops at that error before it counts the
// transfer as recycled ("recycle spi transactions failed"), so its in flight count stays one too high for good: the
// next draw call waits forever for a transfer that already came back, with the SPI bus taken. That froze the LVGL
// task (and every task that draws or takes the LVGL lock) 2.7 s after boot.
//
// The fix at the link: for the display's device, a transfer flagged as failed comes back as ESP_OK with the flags
// cleared, so esp_lcd's count stays right, and the failure is counted instead (lcd_io_failed_count); lcd_flush.cpp
// then redraws the screen once and logs it.
namespace lcd_io {

// What spi_device_get_trans_result returns for the display: ret unchanged, except a transfer that came back with
// fail_flags set and invalid_state (ESP_ERR_INVALID_STATE), which returns 0 (ESP_OK) with those flags cleared and
// *failed set.
inline int keep_result(int ret, uint32_t *flags, uint32_t fail_flags, int invalid_state, bool *failed)
{
    *failed = false;
    if ((ret == invalid_state) && (flags != nullptr) && ((*flags & fail_flags) != 0)) {
        *flags &= ~fail_flags;
        *failed = true;
        return 0;
    }
    return ret;
}

} // namespace lcd_io
