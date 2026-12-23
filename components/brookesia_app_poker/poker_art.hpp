#pragma once

#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include "poker_view.hpp"

// The small pictures Poker draws itself, once when it opens: the four suits (the page's paths), the card back,
// the chip coin. Shapes are filled by a scanline rasterizer with 4x4 samples per pixel.
// A path's closed parts are each filled even-odd and then joined, so parts that overlap never cancel out.
namespace poker {

/* ---------- shapes from SVG path data (M, L, C, A with round arcs, Z) ---------- */

struct Pt {
    float x;
    float y;
};

constexpr int MAX_PTS = 1024;
constexpr int MAX_PARTS = 8;

struct Shape {
    Pt pts[MAX_PTS];
    int part_start[MAX_PARTS + 1] = {};
    int parts = 0;
    int n = 0;

    void begin_part()
    {
        // A new part unless the current one is still empty.
        if ((parts < MAX_PARTS) && ((parts == 0) || (part_start[parts] > part_start[parts - 1]))) {
            part_start[parts] = n;
            parts++;
            part_start[parts] = n;
        }
    }

    void add(float x, float y)
    {
        if ((n < MAX_PTS) && (parts > 0)) {
            pts[n++] = {x, y};
            part_start[parts] = n;
        }
    }
};

inline const char *skip_sep(const char *p)
{
    while ((*p == ' ') || (*p == ',') || (*p == '\n')) {
        p++;
    }
    return p;
}

inline bool read_num(const char *&p, float *out)
{
    p = skip_sep(p);
    char *end = nullptr;
    float v = strtof(p, &end);
    if (end == p) {
        return false;
    }
    *out = v;
    p = end;
    return true;
}

// Parses absolute path data. Arcs must be circular with no rotation (all the suits use).
inline bool parse_path(const char *d, Shape *s)
{
    const char *p = d;
    float cx = 0;
    float cy = 0;
    float sx = 0;
    float sy = 0;
    char cmd = 0;
    while (true) {
        p = skip_sep(p);
        if (!*p) {
            return true;
        }
        if ((*p >= 'A') && (*p <= 'Z')) {
            cmd = *p++;
        }
        float v[7];
        switch (cmd) {
        case 'M':
            if (!read_num(p, &v[0]) || !read_num(p, &v[1])) {
                return false;
            }
            s->begin_part();
            cx = sx = v[0];
            cy = sy = v[1];
            s->add(cx, cy);
            cmd = 'L';
            break;
        case 'L':
            if (!read_num(p, &v[0]) || !read_num(p, &v[1])) {
                return false;
            }
            cx = v[0];
            cy = v[1];
            s->add(cx, cy);
            break;
        case 'C': {
            for (int i = 0; i < 6; i++) {
                if (!read_num(p, &v[i])) {
                    return false;
                }
            }
            const int STEPS = 24;
            for (int i = 1; i <= STEPS; i++) {
                float t = (float)i / STEPS;
                float u = 1 - t;
                float x = u * u * u * cx + 3 * u * u * t * v[0] + 3 * u * t * t * v[2] + t * t * t * v[4];
                float y = u * u * u * cy + 3 * u * u * t * v[1] + 3 * u * t * t * v[3] + t * t * t * v[5];
                s->add(x, y);
            }
            cx = v[4];
            cy = v[5];
            break;
        }
        case 'A': {
            for (int i = 0; i < 7; i++) {
                if (!read_num(p, &v[i])) {
                    return false;
                }
            }
            float r = v[0];
            bool large = v[3] != 0;
            bool sweep = v[4] != 0;
            float x2 = v[5];
            float y2 = v[6];
            // The center from the two end points (SVG's endpoint to center conversion, circle, no rotation).
            float mx = (cx - x2) / 2;
            float my = (cy - y2) / 2;
            float d2 = mx * mx + my * my;
            if (d2 > r * r) {
                r = sqrtf(d2);
            }
            float f = sqrtf(fmaxf(0, (r * r - d2) / d2));
            if (large == sweep) {
                f = -f;
            }
            float ccx = f * my + (cx + x2) / 2;
            float ccy = -f * mx + (cy + y2) / 2;
            float a1 = atan2f(cy - ccy, cx - ccx);
            float a2 = atan2f(y2 - ccy, x2 - ccx);
            float da = a2 - a1;
            const float PI2 = 6.28318531f;
            if (sweep && (da < 0)) {
                da += PI2;
            }
            if (!sweep && (da > 0)) {
                da -= PI2;
            }
            const int STEPS = 48;
            for (int i = 1; i <= STEPS; i++) {
                float a = a1 + da * i / STEPS;
                s->add(ccx + r * cosf(a), ccy + r * sinf(a));
            }
            cx = x2;
            cy = y2;
            break;
        }
        case 'Z':
            cx = sx;
            cy = sy;
            cmd = 0;
            break;
        default:
            return false;
        }
    }
}

// Coverage (0..255) of the shape, mapped by x' = (x - ox) * k, y' = (y - oy) * k, into an A8 picture w x h.
inline void fill_shape(const Shape &s, float ox, float oy, float k, uint8_t *a8, int w, int h)
{
    const int SS = 4;
    memset(a8, 0, (size_t)w * h);
    int wide = w * SS;
    static uint8_t hit[1024];
    if (wide > (int)sizeof(hit)) {
        return;
    }
    float xs[64];
    for (int sy = 0; sy < h * SS; sy++) {
        float y = (sy + 0.5f) / SS / k + oy;
        memset(hit, 0, (size_t)wide);
        for (int part = 0; part < s.parts; part++) {
            int a = s.part_start[part];
            int b = s.part_start[part + 1];
            int nx = 0;
            for (int i = a; i < b; i++) {
                Pt p0 = s.pts[i];
                Pt p1 = s.pts[(i + 1 < b) ? i + 1 : a];
                if (((p0.y <= y) && (p1.y > y)) || ((p1.y <= y) && (p0.y > y))) {
                    float t = (y - p0.y) / (p1.y - p0.y);
                    if (nx < 64) {
                        xs[nx++] = p0.x + t * (p1.x - p0.x);
                    }
                }
            }
            for (int i = 1; i < nx; i++) {
                for (int j = i; (j > 0) && (xs[j - 1] > xs[j]); j--) {
                    float t = xs[j];
                    xs[j] = xs[j - 1];
                    xs[j - 1] = t;
                }
            }
            for (int i = 0; i + 1 < nx; i += 2) {
                int x0 = (int)ceilf((xs[i] - ox) * k * SS - 0.5f);
                int x1 = (int)floorf((xs[i + 1] - ox) * k * SS - 0.5f);
                for (int x = (x0 < 0 ? 0 : x0); (x <= x1) && (x < wide); x++) {
                    hit[x] = 1;
                }
            }
        }
        uint8_t *row = a8 + (sy / SS) * w;
        for (int x = 0; x < wide; x++) {
            if (hit[x]) {
                int v = row[x / SS] + 16;  // 16 samples per pixel, 255 / 16 rounded up
                row[x / SS] = (uint8_t)((v > 255) ? 255 : v);
            }
        }
    }
}

/* ---------- the suits ---------- */

struct SuitPath {
    const char *d;
    float box[4];  // x, y, w, h: the path's bounding box, as the page's viewBox
};

// The page's SUIT_PATHS (the launcher icon's shapes), spades, hearts, diamonds, clubs. The club gets one more
// part, a filled polygon over the gap where its three lobes and the stem meet (the page's club has a small
// hole there); the polygon stays inside the lobes, so the outline does not change.
constexpr const char *CLUB_FILL = "M512 360L402 540L490 600L534 600L622 540Z";
inline const SuitPath &suit_path(int s)
{
    static const SuitPath P[4] = {
        {"M512 250C430 340 300 420 300 530C300 610 360 662 430 662C464 662 488 648 500 630C496 690 470 730 428 760"
         "L596 760C554 730 528 690 524 630C536 648 560 662 594 662C664 662 724 610 724 530C724 420 594 340 512 250Z",
         {300, 250, 424, 510}},
        {"M512 760C430 680 300 590 300 470C300 400 352 350 418 350C462 350 494 374 512 406C530 374 562 350 606 350"
         "C672 350 724 400 724 470C724 590 594 680 512 760Z",
         {300, 350, 424, 410}},
        {"M512 250L690 505L512 760L334 505Z", {334, 250, 356, 510}},
        {"M402 360A110 110 0 1 0 622 360A110 110 0 1 0 402 360ZM292 540A110 110 0 1 0 512 540A110 110 0 1 0 292 540Z"
         "M512 540A110 110 0 1 0 732 540A110 110 0 1 0 512 540ZM490 560C490 650 470 712 428 760L596 760C554 712 534 650"
         " 534 560Z",
         {292, 250, 440, 510}},
    };
    return P[s & 3];
}

// The suit's picture width for a height (the page: width = height * box w / box h, rounded up to a pixel).
inline int suit_width(int s, int height)
{
    const SuitPath &sp = suit_path(s);
    return (int)ceilf(height * sp.box[2] / sp.box[3]);
}

// Draws suit s, height px tall, into a8 (suit_width x height). with_club_fill false draws the page's club as it
// is (for the test that shows its hole).
inline bool draw_suit(int s, int height, uint8_t *a8, bool with_club_fill = true)
{
    static Shape shape;
    shape = Shape();
    const SuitPath &sp = suit_path(s);
    if (!parse_path(sp.d, &shape)) {
        return false;
    }
    if ((s == CLUBS) && with_club_fill && !parse_path(CLUB_FILL, &shape)) {
        return false;
    }
    float k = height / sp.box[3];
    fill_shape(shape, sp.box[0], sp.box[1], k, a8, suit_width(s, height), height);
    return true;
}

/* ---------- the card back, the coin and the tail (RGB565 with an alpha plane, LVGL's RGB565A8) ---------- */

inline uint16_t rgb565(uint32_t c)
{
    return (uint16_t)((((c >> 16) & 0xf8) << 8) | (((c >> 8) & 0xfc) << 3) | ((c & 0xff) >> 3));
}

inline uint32_t mix(uint32_t a, uint32_t b, float t)
{
    auto ch = [&](int sh) {
        float v = ((a >> sh) & 0xff) * (1 - t) + ((b >> sh) & 0xff) * t;
        return (uint32_t)(v + 0.5f) << sh;
    };
    return ch(16) | ch(8) | ch(0);
}

// Inside a rounded rectangle (x, y, w, h, radius r)?
inline bool in_round_rect(float px, float py, float x, float y, float w, float h, float r)
{
    if ((px < x) || (py < y) || (px >= x + w) || (py >= y + h)) {
        return false;
    }
    float cx = (px < x + r) ? x + r : (px > x + w - r) ? x + w - r : px;
    float cy = (py < y + r) ? y + r : (py > y + h - r) ? y + h - r : py;
    float dx = px - cx;
    float dy = py - cy;
    return dx * dx + dy * dy <= r * r;
}

// The card back, Sandy's own design (2026-12-03, the quieter version): a cream card, a plain red field with a 5 px
// cream rim around it, and inside the field a framed area with a thin cream outline, filled with a 22 px weave
// tile: cream diagonal bands and a cream ring with a dot where they cross (a ring at the card's center), drawn at
// 60 % over the red.
constexpr uint32_t BACK_CREAM = 0xf4eee0;
constexpr uint32_t BACK_RED = 0xb3202e;
constexpr float BACK_FIELD_X = 5;
constexpr float BACK_FIELD_Y = 5;
constexpr float BACK_FIELD_W = 54;
constexpr float BACK_FIELD_H = 80;
constexpr float BACK_FIELD_R = 4;
constexpr float BACK_FRAME_X = 10;   // the framed area with the weave
constexpr float BACK_FRAME_Y = 10;
constexpr float BACK_FRAME_W = 44;
constexpr float BACK_FRAME_H = 70;
constexpr float BACK_FRAME_LINE = 0.9f;  // its cream outline, on its edge
constexpr float BACK_TILE = 22;
constexpr float BACK_K = BACK_TILE / 12;              // the 12 px design's parts, scaled with the tile
constexpr float BACK_TILE_X = CARD_W / 2.0f - BACK_TILE / 2;  // a tile's corner, so a ring is at the card's center
constexpr float BACK_TILE_Y = CARD_H / 2.0f - BACK_TILE / 2;
constexpr float BACK_BAND = 1.6f * BACK_K;            // the cream bands' width
constexpr float BACK_RING_R = 2.4f * BACK_K;          // the ring at the crossing, its cream edge on its outline
constexpr float BACK_RING_EDGE = 0.9f * BACK_K;
constexpr float BACK_DOT_R = 0.9f * BACK_K;
constexpr float BACK_WEAVE_OPA = 0.6f;                // the bands and rings over the red

// The weave's cream at 60 % over the red.
constexpr uint32_t back_weave_cream()
{
    return ((uint32_t)(((BACK_RED >> 16) & 0xff) * (1 - BACK_WEAVE_OPA) + ((BACK_CREAM >> 16) & 0xff) * BACK_WEAVE_OPA + 0.5f)
            << 16) |
           ((uint32_t)(((BACK_RED >> 8) & 0xff) * (1 - BACK_WEAVE_OPA) + ((BACK_CREAM >> 8) & 0xff) * BACK_WEAVE_OPA + 0.5f)
            << 8) |
           (uint32_t)((BACK_RED & 0xff) * (1 - BACK_WEAVE_OPA) + (BACK_CREAM & 0xff) * BACK_WEAVE_OPA + 0.5f);
}

// The signed distance from (px, py) to a rounded rectangle's outline: negative inside.
inline float round_rect_sdist(float px, float py, float x, float y, float w, float h, float r)
{
    float qx = fabsf(px - (x + w / 2)) - (w / 2 - r);
    float qy = fabsf(py - (y + h / 2)) - (h / 2 - r);
    float ox = fmaxf(qx, 0);
    float oy = fmaxf(qy, 0);
    return sqrtf(ox * ox + oy * oy) + fminf(fmaxf(qx, qy), 0) - r;
}

// Distance from (px, py) to the outline of a rounded rectangle (inside or outside).
inline float round_rect_edge_dist(float px, float py, float x, float y, float w, float h, float r)
{
    return fabsf(round_rect_sdist(px, py, x, y, w, h, r));
}

// The tile's color at (u, v), 0 <= u, v < BACK_TILE.
inline uint32_t back_tile(float u, float v)
{
    const float s2 = 0.70710678f;
    float c = BACK_TILE / 2;
    float du = u - c;
    float dv = v - c;
    float r = sqrtf(du * du + dv * dv);
    if ((r <= BACK_DOT_R) || (fabsf(r - BACK_RING_R) <= BACK_RING_EDGE / 2)) {
        return back_weave_cream();
    }
    if (r < BACK_RING_R) {
        return BACK_RED;
    }
    // The bands, corner to corner: distances to the two diagonals.
    float d = fminf(fabsf(u - v), fabsf(u + v - BACK_TILE)) * s2;
    return (d <= BACK_BAND / 2) ? back_weave_cream() : BACK_RED;
}

// The back's color at a point of the card, or false outside it.
inline bool back_point(float px, float py, uint32_t *color)
{
    if (!in_round_rect(px, py, 0, 0, CARD_W, CARD_H, CARD_RADIUS)) {
        return false;
    }
    uint32_t c = BACK_CREAM;
    if (in_round_rect(px, py, BACK_FIELD_X, BACK_FIELD_Y, BACK_FIELD_W, BACK_FIELD_H, BACK_FIELD_R)) {
        c = BACK_RED;
        if (in_round_rect(px, py, BACK_FRAME_X, BACK_FRAME_Y, BACK_FRAME_W, BACK_FRAME_H, 0)) {
            float u = fmodf(px - BACK_TILE_X, BACK_TILE);
            float v = fmodf(py - BACK_TILE_Y, BACK_TILE);
            u += (u < 0) ? BACK_TILE : 0;
            v += (v < 0) ? BACK_TILE : 0;
            c = back_tile(u, v);
        }
        if (round_rect_edge_dist(px, py, BACK_FRAME_X, BACK_FRAME_Y, BACK_FRAME_W, BACK_FRAME_H, 0) <= BACK_FRAME_LINE / 2) {
            c = BACK_CREAM;
        }
    }
    *color = c;
    return true;
}

// A pixel's color from a point function (false outside the shape), 4x4 samples, except that a pixel whose four
// corners and center all give the same answer takes it whole (16 times less work where nothing changes).
template <typename F>
inline int sample_pixel(F point, float x, float y, float *r, float *g, float *b)
{
    const int SS = 4;
    uint32_t c0 = 0;
    bool in0 = point(x + 0.5f, y + 0.5f, &c0);
    bool same = true;
    const float CORNERS[4][2] = {{0.02f, 0.02f}, {0.98f, 0.02f}, {0.02f, 0.98f}, {0.98f, 0.98f}};
    for (const auto &q : CORNERS) {
        uint32_t c = 0;
        bool in = point(x + q[0], y + q[1], &c);
        same = same && (in == in0) && (!in || (c == c0));
    }
    if (same) {
        *r = (float)((c0 >> 16) & 0xff);
        *g = (float)((c0 >> 8) & 0xff);
        *b = (float)(c0 & 0xff);
        return in0 ? SS * SS : 0;
    }
    float sr = 0;
    float sg = 0;
    float sb = 0;
    int n = 0;
    for (int sy = 0; sy < SS; sy++) {
        for (int sx = 0; sx < SS; sx++) {
            uint32_t c;
            if (point(x + (sx + 0.5f) / SS, y + (sy + 0.5f) / SS, &c)) {
                sr += (c >> 16) & 0xff;
                sg += (c >> 8) & 0xff;
                sb += c & 0xff;
                n++;
            }
        }
    }
    *r = n ? sr / n : 0;
    *g = n ? sg / n : 0;
    *b = n ? sb / n : 0;
    return n;
}

// Draws the back into rgb (CARD_W x CARD_H RGB565) and alpha, antialiased, once when Poker opens. The tile's
// period and offset are whole pixels, so one tile is drawn and copied into the framed area; only the pixels near
// the rim, the frame and the corners are sampled on their own.
inline void draw_card_back(uint16_t *rgb, uint8_t *alpha)
{
    static_assert(BACK_TILE == 22 && BACK_TILE_X == 21 && BACK_TILE_Y == 34, "the tile copy needs whole pixels");
    const int T = (int)BACK_TILE;
    static uint16_t tile[22 * 22];
    auto tile_point = [](float u, float v, uint32_t *c) {
        u = fmodf(u, BACK_TILE);
        v = fmodf(v, BACK_TILE);
        *c = back_tile(u, v);
        return true;
    };
    for (int v = 0; v < T; v++) {
        for (int u = 0; u < T; u++) {
            float r;
            float g;
            float b;
            sample_pixel(tile_point, (float)u, (float)v, &r, &g, &b);
            tile[v * T + u] = rgb565(((uint32_t)(r + 0.5f) << 16) | ((uint32_t)(g + 0.5f) << 8) | (uint32_t)(b + 0.5f));
        }
    }
    // Inside the framed area by more than its outline: the tile alone shows there.
    const float m = BACK_FRAME_LINE / 2 + 0.05f;
    auto deep = [&](float px, float py) {
        return in_round_rect(px, py, BACK_FRAME_X + m, BACK_FRAME_Y + m, BACK_FRAME_W - 2 * m, BACK_FRAME_H - 2 * m, 0);
    };
    for (int y = 0; y < CARD_H; y++) {
        for (int x = 0; x < CARD_W; x++) {
            int i = y * CARD_W + x;
            if (deep((float)x, (float)y) && deep(x + 1.0f, (float)y) && deep((float)x, y + 1.0f) && deep(x + 1.0f, y + 1.0f)) {
                int u = ((x - (int)BACK_TILE_X) % T + T) % T;
                int v = ((y - (int)BACK_TILE_Y) % T + T) % T;
                rgb[i] = tile[v * T + u];
                alpha[i] = 255;
                continue;
            }
            float r;
            float g;
            float b;
            int n = sample_pixel(back_point, (float)x, (float)y, &r, &g, &b);
            alpha[i] = (uint8_t)(n * 255 / 16);
            rgb[i] = (n > 0) ? rgb565(((uint32_t)(r + 0.5f) << 16) | ((uint32_t)(g + 0.5f) << 8) | (uint32_t)(b + 0.5f)) : 0;
        }
    }
}

// The chip, Sandy's own casino style design (2026-12-03), COIN px across in a CHIP_PIC square with a soft shadow
// under it: in a 33 unit box centered on 0, a red disc of radius 16, eight white edge spots (6.4 x 5 rounded
// rectangles from y -16 to -11, every 45 degrees), a white dashed ring at radius 10.2 (1.1 wide, dashes 2.2, gaps
// 1.6, from 3 o'clock clockwise) and a red center disc of radius 8.6.
constexpr uint32_t CHIP_RED = 0xb3202e;

// The chip's color at (x, y) in its 33 unit box, or false outside it.
inline bool chip_point(float x, float y, uint32_t *color)
{
    float r = sqrtf(x * x + y * y);
    if (r > 16) {
        return false;
    }
    if (r <= 8.6f) {
        *color = CHIP_RED;
        return true;
    }
    if (fabsf(r - 10.2f) <= 0.55f) {
        float a = atan2f(y, x);
        if (a < 0) {
            a += 6.28318531f;
        }
        if (fmodf(a * 10.2f, 3.8f) < 2.2f) {
            *color = 0xffffff;
            return true;
        }
    }
    if (r < 11 - 0.01f) {
        *color = CHIP_RED;  // the spots start at radius 11
        return true;
    }
    static const float C[8] = {1, 0.70710678f, 0, -0.70710678f, -1, -0.70710678f, 0, 0.70710678f};
    static const float S[8] = {0, -0.70710678f, -1, -0.70710678f, 0, 0.70710678f, 1, 0.70710678f};
    for (int k = 0; k < 8; k++) {
        // the point turned back by k * 45 degrees
        float u = x * C[k] - y * S[k];
        float v = x * S[k] + y * C[k];
        if (in_round_rect(u, v, -3.2f, -16, 6.4f, 5, 0.8f)) {
            *color = 0xffffff;
            return true;
        }
    }
    *color = CHIP_RED;
    return true;
}

// Draws the chip with its shadow (the page's 0 1px 3px at 50 % black) into rgb and alpha, CHIP_PIC square.
inline void draw_chip(uint16_t *rgb, uint8_t *alpha)
{
    const int SS = 4;  // sample_pixel's 4x4
    const float k = 33.0f / COIN;  // units per pixel
    const float c = CHIP_PIC / 2.0f;
    const float R = COIN / 2.0f * 32.0f / 33.0f;  // the disc's radius in pixels
    for (int y = 0; y < CHIP_PIC; y++) {
        for (int x = 0; x < CHIP_PIC; x++) {
            float r;
            float g;
            float b;
            auto point = [&](float px, float py, uint32_t *col) { return chip_point((px - c) * k, (py - c) * k, col); };
            int n = sample_pixel(point, (float)x, (float)y, &r, &g, &b);
            r *= n;  // sums, as before
            g *= n;
            b *= n;
            float cover = n / (float)(SS * SS);
            // The shadow: a disc 1 px lower, its edge softened over 3 px, at 50 %.
            float ds = sqrtf((x + 0.5f - c) * (x + 0.5f - c) + (y + 0.5f - c - 1) * (y + 0.5f - c - 1));
            float sh = 0.5f * fminf(1, fmaxf(0, (R + 1.5f - ds) / 3));
            float a = cover + sh * (1 - cover);
            int i = y * CHIP_PIC + x;
            alpha[i] = (uint8_t)(a * 255 + 0.5f);
            if (a <= 0) {
                rgb[i] = 0;
                continue;
            }
            // The chip over black shadow: premultiplied, then divided by the total alpha.
            float cr = (n ? r / n : 0) * cover / a;
            float cg = (n ? g / n : 0) * cover / a;
            float cb = (n ? b / n : 0) * cover / a;
            rgb[i] = rgb565(((uint32_t)(cr + 0.5f) << 16) | ((uint32_t)(cg + 0.5f) << 8) | (uint32_t)(cb + 0.5f));
        }
    }
}

// One thinking dot, DOT px, as an A8 picture drawn in its color.
inline void draw_dot(uint8_t *a8)
{
    const int SS = 4;
    const float r = DOT / 2.0f;
    for (int y = 0; y < DOT; y++) {
        for (int x = 0; x < DOT; x++) {
            int n = 0;
            for (int sy = 0; sy < SS; sy++) {
                for (int sx = 0; sx < SS; sx++) {
                    float dx = x + (sx + 0.5f) / SS - r;
                    float dy = y + (sy + 0.5f) / SS - r;
                    n += (dx * dx + dy * dy <= r * r);
                }
            }
            a8[y * DOT + x] = (uint8_t)(n * 255 / (SS * SS));
        }
    }
}

// The match loss's spotlight (Sandy's "Lights down 4"): an A8 mask over the whole screen, drawn black, that dims
// the felt by dim (0 to 1) outside an ellipse of light rx by ry around (cx, cy): clear to 45 % of the way out,
// then darker in a straight line to the full dim at the ellipse's edge and beyond (the page's radial gradient).
inline void draw_spotlight(uint8_t *a8, int w, int h, float dim, float cx, float cy, float rx, float ry)
{
    const float full = 255 * dim;
    for (int y = 0; y < h; y++) {
        float v = (y + 0.5f - cy) / ry;
        for (int x = 0; x < w; x++) {
            float u = (x + 0.5f - cx) / rx;
            float d = sqrtf(u * u + v * v);
            float t = (d - 0.45f) / 0.55f;
            t = (t < 0) ? 0 : (t > 1) ? 1 : t;
            a8[y * w + x] = (uint8_t)(full * t + 0.5f);
        }
    }
}

} // namespace poker
