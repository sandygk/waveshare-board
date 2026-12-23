#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include "display_tuning.hpp"

// One frame's sends to the panel, for the per frame timing log line (lcd_flush.cpp). Host tested
// (test/host/test_lcd_flush.cpp).
namespace lcd_flush {

// The display bus: display_tuning::QSPI_HZ on 4 data lines (40 MHz: 20 bytes of pixels a microsecond, 80 MHz: 40).
constexpr uint32_t QSPI_HZ = display_tuning::QSPI_HZ;
constexpr int QSPI_LINES = 4;
constexpr int ROW_BYTES = 480 * 2;

// The pixels' time on the bus (the address commands before each strip add some tens of microseconds more).
inline double bus_ms(size_t bytes)
{
    return (double)bytes * 8.0 * 1000.0 / ((double)QSPI_HZ * QSPI_LINES);
}

struct FrameStats {
    bool open = false;
    uint32_t start_us = 0;     // the first draw call's start
    uint32_t calls_us = 0;     // time inside the draw calls (each one waits for the bus to finish the one before)
    uint32_t paint_us = 0;     // of that, time in the control panel's painter (control_panel_compose)
    uint32_t last_done = 0;    // the color transfer that ends the frame (lcd_io_color_done_count numbering)
    int strips = 0;            // draw calls
    int rows = 0;
    size_t bytes = 0;
    bool panel = false;        // the control panel was drawn on it

    void strip(uint32_t t0, uint32_t t1, int n_rows, size_t n_bytes, uint32_t done_index, bool panel_drawn,
               uint32_t painted_us = 0)
    {
        if (!open) {
            *this = FrameStats();
            open = true;
            start_us = t0;
        }
        calls_us += t1 - t0;
        paint_us += painted_us;
        last_done = done_index;
        strips++;
        rows += n_rows;
        bytes += n_bytes;
        panel = panel || panel_drawn;
    }
};

// "Frame (what): 15 strips, 232 rows, 222720 bytes, 12.4 ms first flush start to last flush end, 11.9 ms in the
// draw calls, 3.2 ms painting the panel, 11.1 ms of pixels on the bus at 40 MHz". Without end_known the end is left
// out.
inline int format_frame(char *out, size_t n, const FrameStats &f, bool end_known, uint32_t end_us, const char *what)
{
    char end[64] = "end not seen";
    if (end_known) {
        snprintf(end, sizeof(end), "%.1f ms first flush start to last flush end",
                 (double)(uint32_t)(end_us - f.start_us) / 1000.0);
    }
    return snprintf(out, n, "Frame (%s): %d strips, %d rows, %u bytes, %s, %.1f ms in the draw calls, %.1f ms "
                    "painting the panel, %.1f ms of pixels on the bus at %u MHz", what, f.strips, f.rows,
                    (unsigned)f.bytes, end, (double)f.calls_us / 1000.0, (double)f.paint_us / 1000.0, bus_ms(f.bytes),
                    (unsigned)(QSPI_HZ / 1000000));
}

} // namespace lcd_flush
