#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>

// Sending PSRAM rows to the panel through two small internal RAM buffers (lcd_flush.cpp). Host tested
// (test/host/test_lcd_flush.cpp).
//
// Why: with psram_dma_direct the SPI DMA read the rows straight from PSRAM, but the PSRAM also feeds the code
// (CONFIG_SPIRAM_XIP_FROM_PSRAM), LVGL, the video decoder and Wi-Fi, and when the DMA waited too long for it the SPI
// FIFO ran dry mid transfer ("DMA TX underflow detected"). DMA from internal RAM never waits on PSRAM: the CPU copies
// each part into a buffer here while the bus sends the other one.
namespace lcd_flush {

// Full width rows (480 RGB565) per buffer: two of them are 19200 bytes of internal DMA RAM, made once at boot. Ten
// rows split LVGL's 50 row strips and the control panel's 20 row strips evenly.
constexpr int BOUNCE_ROWS = 10;
constexpr size_t BOUNCE_BYTES = (size_t)BOUNCE_ROWS * 480 * 2;

// Rows of an area width px wide that fit one buffer: even, since the CO5300 takes areas of whole row pairs. 0 when
// not even two rows fit.
inline int bounce_rows(int width, int bytes_per_px, size_t buf_bytes)
{
    if ((width <= 0) || (bytes_per_px <= 0)) {
        return 0;
    }
    size_t row_bytes = (size_t)width * (size_t)bytes_per_px;
    int rows = (int)(buf_bytes / row_bytes) & ~1;
    return (rows >= 2) ? rows : 0;
}

struct BounceResult {
    int error = 0;
    int calls = 0;
    int rows_sent = 0;
};

// Sends rows [y_start, y_end) in parts of at most rows_per rows: copy(buf, y, n) fills a buffer, draw(buf, y, n)
// sends it. The buffers take turns, and next (kept across calls) is the one to fill next. That is safe because each
// draw call first waits for the transfer before it (esp_lcd's SPI IO recycles every queued transfer before the
// address commands), so when draw(k) returns, the buffer of part k - 1 is free again, and part k + 1 is copied into
// it while part k is on the bus. A failed draw stops the area and keeps next on the buffer that failed, which is not
// on the bus (the other one may still be).
template <typename Copy, typename Draw>
BounceResult send_bounced(int y_start, int y_end, int rows_per, uint8_t *const bufs[2], int &next, Copy copy,
                          Draw draw)
{
    BounceResult result;
    if (rows_per <= 0) {
        result.error = -1;
        return result;
    }
    for (int y = y_start; y < y_end;) {
        int n = std::min(rows_per, y_end - y);
        uint8_t *buf = bufs[next];
        copy(buf, y, n);
        int err = draw(buf, y, n);
        result.calls++;
        if (err != 0) {
            result.error = err;
            return result;
        }
        next ^= 1;
        result.rows_sent += n;
        y += n;
    }
    return result;
}

} // namespace lcd_flush
