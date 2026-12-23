#pragma once

#include <cstdint>
#include <cstring>

namespace esp_brookesia::apps::video {

// RGB888 to RGB565 big endian (the panel's byte order) with a 4x4 ordered (Bayer) dither, so smooth skies
// and gradients show a fine even pattern instead of bands.
//
// Each channel is mapped to its 5 or 6 bit level, v * max / 255, and a position dependent threshold t in
// [0, 1) is added before rounding down. Over a 4x4 tile the 16 thresholds average out, so the mean code
// equals the exact level: a gradient keeps its in between shades instead of stepping every 8 (red and
// blue) or 4 (green) input values. The math is fixed point with 16 fractional bits:
//     code = (v * M + T[k]) >> 16, M = round(max * 65536 / 255), T[k] = (2k + 1) * 65536 / 32
// The sum stays below (max + 1) << 16 for v = 255 and every threshold, so it needs no clamp.

constexpr int DITHER_N = 4;
constexpr uint32_t DITHER_M5 = 7967;   // 31 * 65536 / 255 = 7967.4
constexpr uint32_t DITHER_M6 = 16191;  // 63 * 65536 / 255 = 16190.9

constexpr uint8_t BAYER4[DITHER_N][DITHER_N] = {
    {0, 8, 2, 10},
    {12, 4, 14, 6},
    {3, 11, 1, 9},
    {15, 7, 13, 5},
};

constexpr uint32_t dither_threshold(int k)
{
    return (uint32_t)(2 * k + 1) * 65536u / 32u;
}

// One pixel, returned as it sits in memory for RGB565_BE (the high byte first).
inline uint16_t dither_pixel(uint32_t r, uint32_t g, uint32_t b, uint32_t t)
{
    uint32_t r5 = (r * DITHER_M5 + t) >> 16;
    uint32_t g6 = (g * DITHER_M6 + t) >> 16;
    uint32_t b5 = (b * DITHER_M5 + t) >> 16;
    uint32_t v = (r5 << 11) | (g6 << 5) | b5;
    return (uint16_t)((v >> 8) | ((v & 0xFF) << 8));
}

// Converts rows of w pixels. src is packed RGB888 (R, G, B in memory order) with a stride of w * 3 bytes,
// dst is RGB565_BE with a stride of w pixels. y0 is the frame row of the first row, for the pattern.
// Four pixels at a time when src and dst are 4 byte aligned and w is a multiple of 4 (the 480 px video),
// else one at a time; both give the same result.
inline void dither_rows_rgb888_to_565be(const uint8_t *src, uint16_t *dst, int w, int rows, int y0)
{
    bool fast = ((w % 4) == 0) && ((((uintptr_t)src) & 3) == 0) && ((((uintptr_t)dst) & 3) == 0);
    for (int row = 0; row < rows; row++) {
        const uint8_t *bayer = BAYER4[(y0 + row) & (DITHER_N - 1)];
        const uint32_t t0 = dither_threshold(bayer[0]);
        const uint32_t t1 = dither_threshold(bayer[1]);
        const uint32_t t2 = dither_threshold(bayer[2]);
        const uint32_t t3 = dither_threshold(bayer[3]);
        const uint8_t *s = src + (size_t)row * w * 3;
        uint16_t *d = dst + (size_t)row * w;
        if (fast) {
            const uint32_t *s32 = (const uint32_t *)s;
            uint32_t *d32 = (uint32_t *)d;
            for (int x = 0; x < w; x += 4) {
                // 12 bytes: R0 G0 B0 R1 | G1 B1 R2 G2 | B2 R3 G3 B3, read little endian.
                uint32_t a = s32[0];
                uint32_t b = s32[1];
                uint32_t c = s32[2];
                s32 += 3;
                uint32_t p0 = dither_pixel(a & 0xFF, (a >> 8) & 0xFF, (a >> 16) & 0xFF, t0);
                uint32_t p1 = dither_pixel(a >> 24, b & 0xFF, (b >> 8) & 0xFF, t1);
                uint32_t p2 = dither_pixel((b >> 16) & 0xFF, b >> 24, c & 0xFF, t2);
                uint32_t p3 = dither_pixel((c >> 8) & 0xFF, (c >> 16) & 0xFF, c >> 24, t3);
                d32[0] = p0 | (p1 << 16);
                d32[1] = p2 | (p3 << 16);
                d32 += 2;
            }
        } else {
            const uint32_t t[DITHER_N] = {t0, t1, t2, t3};
            for (int x = 0; x < w; x++) {
                d[x] = dither_pixel(s[3 * x], s[3 * x + 1], s[3 * x + 2], t[x & (DITHER_N - 1)]);
            }
        }
    }
}

} // namespace esp_brookesia::apps::video
