#pragma once

#include <cstdint>
#include "dither565.hpp"

// The launcher's status bar (the clock, Wi-Fi and battery at the top; Sandy, 2026-12-06): no grey strip, white text
// and icons over the wallpaper, with a shade from semi transparent black at the top edge fading to clear. Brookesia's
// bar draws nothing of its own (main.cpp sets its background fully transparent), and the shade is not an LVGL object:
// it is darkened into the wallpaper's pixels once, right after the wallpaper is decoded (launcher_folders.cpp). So a
// change of the time or an icon redraws only that label's or icon's box inside the bar's rows, from the already shaded
// wallpaper, with no gradient or full screen blending at draw time. No app shows Brookesia's status bar, so this is
// the launcher's look only. Pure code, host tested in test/host/test_launcher.cpp (with the contrast under the text).
namespace status_look {

constexpr int BAR_ROWS = 40;     // Brookesia's status bar: the clock, Wi-Fi and battery sit in rows 0 .. 39
constexpr int SHADE_ROWS = 72;   // the shade covers rows 0 .. 71 and is clear from row 72 down
constexpr int TOP_ALPHA = 150;   // black's alpha at the top edge, of 255 (59 %)

// Black's alpha on row y, of 255: TOP_ALPHA on row 0, then a square ease down to 0 at SHADE_ROWS, so the shade has
// no edge where it ends.
constexpr int shade_alpha(int y)
{
    if ((y < 0) || (y >= SHADE_ROWS)) {
        return 0;
    }
    int left = SHADE_ROWS - y;
    return (TOP_ALPHA * left * left + (SHADE_ROWS * SHADE_ROWS) / 2) / (SHADE_ROWS * SHADE_ROWS);
}

// Darkens the top SHADE_ROWS rows of a w x h RGB565 picture in LVGL's byte order (the native 16 bit value, red in the
// top bits) by shade_alpha, in place. Each channel is scaled by (255 - alpha) / 255 with the 4 x 4 ordered dither of
// dither565.hpp, so the fade keeps its in between shades instead of stepping in bands. Rows under the shade are never
// touched. About 35 000 pixels for the 480 px wallpaper, once per decode.
inline void shade_565(uint16_t *px, int w, int h)
{
    namespace video = esp_brookesia::apps::video;
    int rows = (h < SHADE_ROWS) ? h : SHADE_ROWS;
    for (int y = 0; y < rows; y++) {
        int alpha = shade_alpha(y);
        if (alpha == 0) {
            continue;
        }
        uint32_t keep = ((uint32_t)(255 - alpha) * 65536u + 127u) / 255u;
        const uint8_t *bayer = video::BAYER4[y & (video::DITHER_N - 1)];
        uint32_t t[video::DITHER_N];
        for (int k = 0; k < video::DITHER_N; k++) {
            t[k] = video::dither_threshold(bayer[k]);
        }
        uint16_t *row = px + (size_t)y * w;
        for (int x = 0; x < w; x++) {
            uint32_t v = row[x];
            uint32_t tk = t[x & (video::DITHER_N - 1)];
            uint32_t r = (((v >> 11) & 0x1F) * keep + tk) >> 16;
            uint32_t g = (((v >> 5) & 0x3F) * keep + tk) >> 16;
            uint32_t b = ((v & 0x1F) * keep + tk) >> 16;
            row[x] = (uint16_t)((r << 11) | (g << 5) | b);
        }
    }
}

// Brookesia's setClock sets the period label again on every call, so calling it each second redrew the clock's
// period every second with nothing changed. The clock is set only when the hour or the minute changes.
class ClockGate {
public:
    bool changed(int hour, int minute)
    {
        if ((hour == _hour) && (minute == _minute)) {
            return false;
        }
        _hour = hour;
        _minute = minute;
        return true;
    }

private:
    int _hour = -1;
    int _minute = -1;
};

} // namespace status_look
