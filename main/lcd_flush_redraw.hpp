#pragma once

#include <cstdint>

// Rows that did not reach the panel and must be drawn again (lcd_flush.cpp, on the LVGL task). Host tested
// (test/host/test_lcd_flush.cpp).
//
// A send that failed (a draw call's error, or a transfer the SPI driver flagged, lcd_io_failed_count) is noted here;
// the flush's timer asks LVGL to draw that area again once REDRAW_AFTER_MS have passed since the first note, so a
// panel that keeps failing is retried a few times a second instead of in a loop that holds the LVGL task. The first
// failure is logged; later ones only count.
namespace lcd_flush {

constexpr uint32_t REDRAW_AFTER_MS = 100;

struct Area {
    int x1 = 0;
    int y1 = 0;
    int x2 = 0;  // inclusive, as lv_area_t
    int y2 = 0;
};

struct Redraw {
    bool pending = false;
    Area area;
    uint32_t since_ms = 0;
    int failures = 0;
    bool logged = false;

    // A failed area (inclusive corners); joins any area still waiting.
    void note(const Area &a, uint32_t now_ms)
    {
        failures++;
        if (!pending) {
            pending = true;
            area = a;
            since_ms = now_ms;
            return;
        }
        area.x1 = (a.x1 < area.x1) ? a.x1 : area.x1;
        area.y1 = (a.y1 < area.y1) ? a.y1 : area.y1;
        area.x2 = (a.x2 > area.x2) ? a.x2 : area.x2;
        area.y2 = (a.y2 > area.y2) ? a.y2 : area.y2;
    }

    // The area to draw again, once it has waited REDRAW_AFTER_MS.
    bool take(uint32_t now_ms, Area *out)
    {
        if (!pending || (now_ms - since_ms < REDRAW_AFTER_MS)) {
            return false;
        }
        pending = false;
        *out = area;
        return true;
    }

    // True for the first failure only (the one log line).
    bool log_first(void)
    {
        if (logged || (failures == 0)) {
            return false;
        }
        logged = true;
        return true;
    }
};

} // namespace lcd_flush
