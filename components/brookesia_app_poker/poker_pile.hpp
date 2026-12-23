#pragma once

#include <cmath>
#include <cstdint>
#include "poker_view.hpp"

// The stacks as piles of chips (Sandy, 2026-12-03; section 17 of the animations page): each player's count has a
// pile of the coin picture above it instead of the one coin, one chip for every PILE_UNIT (1000 / PILE_MAX,
// rounded up), so any amount above 0 shows at least one chip and none shows none. The chips are PILE_DY apart;
// chip 0 sits where the coin was and the pile grows upward. A bet takes the top chip to the pot (the pile
// shrinks as it leaves); a win lands chips one by one on top of the winner's pile.
//
// The match end's crown (16.21 for a win, 8.7 for a loss): Sandy's crown 1, "Jeweled arches with an orb"
// (assets/poker_crown_60.c, 60 px wide, made from the page's crown1.svg with rsvg-convert), drops onto the top
// chip of the winner's pile and bounces once, then a glint crosses its points.
namespace poker {

constexpr int PILE_MAX = 10;
constexpr int PILE_TOTAL = 1000;  // all the chips in a match
constexpr int PILE_UNIT = (PILE_TOTAL + PILE_MAX - 1) / PILE_MAX;
constexpr int PILE_DY = 5;

// Chips in the pile for a count.
inline int pile_chips(int amount)
{
    if (amount <= 0) {
        return 0;
    }
    int n = (amount + PILE_UNIT - 1) / PILE_UNIT;
    return (n > PILE_MAX) ? PILE_MAX : n;
}

// The top of the coin (its visible edge) of chip k of player who's pile (0 you, 1 the opponent).
inline int pile_chip_top(int who, int k)
{
    int row = (who == 0) ? ME_CHIPS_Y : OPP_CHIPS_Y;
    return row + (CHIPS_H - COIN) / 2 - k * PILE_DY;
}

/* ---------- the crown ---------- */

constexpr int CROWN_W = 60;
constexpr int CROWN_H = 66;
constexpr int CROWN_BASE_X = 30;  // the base ellipse's center in the picture (the page's 72, 132 of 144 x 156)
constexpr int CROWN_BASE_Y = 55;
constexpr int CROWN_INK_Y = 10;   // the first row with ink (the asset's alpha box is 5, 10 to 55, 61)
constexpr int CROWN_X = CHIPS_X + COIN / 2;  // the base sits on the middle of the top chip

constexpr float CROWN_DROP = 205;           // px it falls
constexpr uint32_t CROWN_DROP_MS = 600;     // the fall and the bounce
constexpr uint32_t CROWN_FALL_MS = CROWN_DROP_MS * 6 / 10;  // the page: 60 % falling, the rest bouncing
constexpr float CROWN_BOUNCE = 7;           // px up on the bounce (one bounce)
constexpr float CROWN_TILT = 6;             // degrees on the bounce
constexpr uint32_t CROWN_SETTLE_MS = 140;   // at rest after the bounce, before the next part starts
constexpr uint32_t CROWN_AFTER_CHIP_MS = 500;  // after the last chip lands
constexpr uint32_t CROWN_IN_MS = CROWN_DROP_MS + CROWN_SETTLE_MS;
constexpr uint32_t GLINT_DELAY_MS = 0;      // after the crown is in
constexpr uint32_t GLINT_MS = 480;
constexpr int GLINT_PIC = 16;               // the glint's picture (a 12 px star with a soft glow)

// The crown's base center when the pile has n chips: on the middle of the top chip.
inline void crown_base(int who, int n, int *x, int *y)
{
    int top = pile_chip_top(who, (n > 0) ? n - 1 : 0);
    *x = CROWN_X;
    *y = top + COIN / 2;
}

// The crown t ms into its entrance: how far above its place (px) and its tilt (degrees, clockwise). Level while it
// falls (accelerating), up CROWN_BOUNCE px and tilted on the bounce, level and still once it is in.
inline void crown_motion(uint32_t t, float *up, float *tilt)
{
    *up = 0;
    *tilt = 0;
    if (t < CROWN_FALL_MS) {
        float q = (float)t / CROWN_FALL_MS;
        *up = CROWN_DROP * (1 - q * q);
        return;
    }
    if (t < CROWN_DROP_MS) {
        float q = (float)(t - CROWN_FALL_MS) / (CROWN_DROP_MS - CROWN_FALL_MS);
        float s = sinf(3.14159265f * q);
        *up = CROWN_BOUNCE * s;
        *tilt = CROWN_TILT * s;
    }
}

// The glint t ms in (0 to GLINT_MS): its center in the crown's picture, its size (of the 12 px star), its turn
// (degrees) and its opacity (0 to 1). It crosses the left, middle and right points, growing and fading in and out.
inline void glint_motion(uint32_t t, float *x, float *y, float *scale, float *turn, float *opa)
{
    float p = (t >= GLINT_MS) ? 1.0f : (float)t / GLINT_MS;
    const float bw = CROWN_W;
    const float pts[3][2] = {{bw * 0.22f, bw * 0.42f}, {bw * 0.5f, bw * 0.22f}, {bw * 0.78f, bw * 0.42f}};
    float u = p * 2;
    int i = (u >= 1) ? 1 : 0;
    float f = u - i;
    *x = pts[i][0] + (pts[i + 1][0] - pts[i][0]) * f;
    *y = pts[i][1] + (pts[i + 1][1] - pts[i][1]) * f;
    float s = sinf(3.14159265f * p);
    *scale = 0.3f + 0.9f * s;
    *turn = p * 90;
    *opa = s;
}

// The glint's picture, GLINT_PIC square A8 (drawn white): the page's four point star (points 6 px out, waist
// 1.1 px) with a 2 px soft glow around it.
inline bool glint_star(float x, float y)
{
    // the star is the union of two thin diamonds
    float ax = fabsf(x);
    float ay = fabsf(y);
    auto in_diamond = [](float u, float v) {  // u along a point, v across
        if (u > 6) {
            return false;
        }
        float half = (u <= 1.1f) ? 1.1f : 1.1f * (6 - u) / 4.9f;
        return v <= half;
    };
    return in_diamond(ax, ay) || in_diamond(ay, ax) || ((ax <= 1.1f) && (ay <= 1.1f));
}

inline void draw_glint(uint8_t *a8)
{
    const float c = GLINT_PIC / 2.0f;
    const int SS = 4;
    float cover[GLINT_PIC * GLINT_PIC];
    for (int y = 0; y < GLINT_PIC; y++) {
        for (int x = 0; x < GLINT_PIC; x++) {
            int n = 0;
            for (int sy = 0; sy < SS; sy++) {
                for (int sx = 0; sx < SS; sx++) {
                    n += glint_star(x + (sx + 0.5f) / SS - c, y + (sy + 0.5f) / SS - c);
                }
            }
            cover[y * GLINT_PIC + x] = n / (float)(SS * SS);
        }
    }
    // the glow: the star's cover spread 2 px (a small box blur), at 90 %, under the star itself
    for (int y = 0; y < GLINT_PIC; y++) {
        for (int x = 0; x < GLINT_PIC; x++) {
            float g = 0;
            int m = 0;
            for (int dy = -2; dy <= 2; dy++) {
                for (int dx = -2; dx <= 2; dx++) {
                    int xx = x + dx;
                    int yy = y + dy;
                    if ((xx >= 0) && (yy >= 0) && (xx < GLINT_PIC) && (yy < GLINT_PIC)) {
                        g += cover[yy * GLINT_PIC + xx];
                    }
                    m++;
                }
            }
            float glow = 0.9f * fminf(1.0f, 2.5f * g / m);
            float a = cover[y * GLINT_PIC + x];
            a = a + glow * (1 - a);
            a8[y * GLINT_PIC + x] = (uint8_t)lroundf(255 * fminf(1.0f, a));
        }
    }
}

/* ---------- the match win's halo ---------- */

// A soft warm halo behind the banner's pill (the page's bannerGlow at Halo strength 150 %): 360 x 120 at (60, 136),
// a radial fade from 55 % at its middle to 25 % at 45 % out and nothing from 75 % out, fading in over HALO_IN_MS.
constexpr int HALO_X = 60;
constexpr int HALO_Y = 136;
constexpr int HALO_W = 360;
constexpr int HALO_H = 120;
constexpr uint32_t HALO_COLOR = 0xffc23c;  // the page's warm gold (255, 214, 110 to 255, 190, 60), a little more saturated
constexpr uint32_t HALO_IN_MS = 420;

inline float halo_alpha(float x, float y)
{
    float u = (x - HALO_W / 2.0f) / (HALO_W / 2.0f);
    float v = (y - HALO_H / 2.0f) / (HALO_H / 2.0f);
    float r = sqrtf(u * u + v * v);
    if (r < 0.45f) {
        return 0.55f + (0.25f - 0.55f) * (r / 0.45f);
    }
    if (r < 0.75f) {
        return 0.25f * (1 - (r - 0.45f) / 0.30f);
    }
    return 0;
}

inline void draw_halo(uint8_t *a8)
{
    for (int y = 0; y < HALO_H; y++) {
        for (int x = 0; x < HALO_W; x++) {
            a8[y * HALO_W + x] = (uint8_t)lroundf(255 * halo_alpha(x + 0.5f, y + 0.5f));
        }
    }
}

} // namespace poker
