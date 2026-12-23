#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

// A copy of the screen as LVGL last sent it to the panel (lcd_flush.cpp keeps it, from boot on), so the control panel
// can send any row of the app again, at any dim level, without LVGL drawing the app again (Sandy, 2026-12-06: the whole
// screen behind the sheet darkens as it comes down, and each level change sends every row under it). Host tested
// (test/host/test_lcd_flush.cpp).
//
// The copy holds the pixels LVGL's flushes sent, before the control panel was drawn over them (panel byte order). A
// row pair is held when every pixel of it is what LVGL last sent there and nothing else (the video player, a still
// frame, Cameras) has sent to it since: a full width flush makes a pair held, a part of a row keeps a held pair held
// (its pixels are updated) and leaves a pair that is not held as it was, and any other sender's rows are no longer
// held. Row pairs, since the CO5300 takes areas of whole row pairs.
namespace lcd_flush {

class ScreenCopy {
public:
    static constexpr int W = 480;
    static constexpr int H = 480;
    static constexpr size_t BYTES = (size_t)W * H * 2;

    // px: W x H pixels (BYTES), kept; nullptr: no copy (nothing is held).
    void attach(uint16_t *px)
    {
        _px = px;
        memset(_held, 0, sizeof(_held));
    }
    bool attached() const
    {
        return _px != nullptr;
    }

    // n rows of LVGL's pixels for columns [x0, x1) from row y, w = x1 - x0 px a row in src.
    void from_lvgl(int x0, int x1, int y, int n, const void *src)
    {
        if ((_px == nullptr) || !clip(&x0, &x1, &y, &n)) {
            return;
        }
        const uint8_t *s = (const uint8_t *)src;
        size_t row = (size_t)(x1 - x0) * 2;
        if ((x0 == 0) && (x1 == W)) {
            memcpy(_px + (size_t)y * W, s, row * n);
        } else {
            for (int r = 0; r < n; r++) {
                memcpy(_px + (size_t)(y + r) * W + x0, s + (size_t)r * row, row);
            }
        }
        if ((x0 == 0) && (x1 == W)) {
            // Only the pairs the rows cover whole.
            for (int pr = (y + 1) / 2; pr < (y + n) / 2; pr++) {
                _held[pr] = 1;
            }
        }
    }

    // Rows [y0, y1) went to the panel from something other than LVGL: the copy no longer holds them.
    void from_other(int y0, int y1)
    {
        y0 = (y0 < 0) ? 0 : y0;
        y1 = (y1 > H) ? H : y1;
        for (int pr = y0 / 2; pr < (y1 + 1) / 2; pr++) {
            _held[pr] = 0;
        }
    }

    // From row y (even) up to y1: the end of the run of row pairs that are all held or all not, and which.
    int run(int y, int y1, bool *held) const
    {
        y = (y < 0) ? 0 : (y & ~1);
        y1 = (y1 > H) ? H : y1;
        bool h = (_px != nullptr) && (y < y1) && (_held[y / 2] != 0);
        int e = y;
        while (e < y1) {
            bool he = (_px != nullptr) && (_held[e / 2] != 0);
            if (he != h) {
                break;
            }
            e += 2;
        }
        *held = h;
        return (e > y1) ? y1 : e;
    }

    bool holds(int y0, int y1) const
    {
        bool h = false;
        return (y0 < y1) && (run(y0, y1, &h) >= y1) && h;
    }

    const uint16_t *row(int y) const
    {
        return (_px == nullptr) ? nullptr : _px + (size_t)y * W;
    }

private:
    bool clip(int *x0, int *x1, int *y, int *n) const
    {
        if ((*x0 < 0) || (*x1 > W) || (*x1 <= *x0) || (*n <= 0)) {
            return false;
        }
        if (*y < 0) {
            *n += *y;
            *y = 0;
        }
        if (*y + *n > H) {
            *n = H - *y;
        }
        return *n > 0;
    }

    uint16_t *_px = nullptr;
    uint8_t _held[H / 2] = {};
};

} // namespace lcd_flush
