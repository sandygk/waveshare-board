#pragma once

#include <cmath>
#include <cstdint>
#include <cstdio>
#include "orbit_logic.hpp"

// Where Orbit Duet's pieces sit on the 480 x 480 screen, and which small areas must be drawn again between two
// frames. The ring is centered with its outer edge at 215 px, so one world unit of the original is 215 / 10.18
// px (about 21.1): the inner edge at 133 px, the balls 9.5 px in radius riding at 205 and 142 px, the notches
// 12.5 x 22 px. Only what moved is redrawn (the balls, the notches that slide or turn, the burst's drops, the score
// when it changes); everything is redrawn when the colors change or the screen changes. The camera shake moves the
// whole picture at once: the app shifts a full frame it keeps (plan_shake_step).
// Host tested (test/host/test_orbit.cpp).
namespace orbit {

constexpr int SCREEN = 480;
constexpr float CX = SCREEN_CENTER;
constexpr float CY = SCREEN_CENTER;
constexpr float PX = PX_PER_UNIT;  // px per world unit
constexpr int RING_OUTER_PX = 215;
constexpr int RING_WIDTH_PX = 82;           // the inner edge at 133 px (6.29 units)
constexpr int MARGIN = 2;                   // for the anti aliased edges

// The score: the original's Score font at its size on screen (3 canvas units on a 1.092 canvas, 69 px).
constexpr int SCORE_PX = 69;
constexpr int SCORE_CY = 239;  // the text sits 0.066 units above the center

struct Area {
    int16_t x1 = 0, y1 = 0, x2 = -1, y2 = -1;

    bool empty() const
    {
        return (x2 < x1) || (y2 < y1);
    }
    bool operator==(const Area &o) const
    {
        return (x1 == o.x1) && (y1 == o.y1) && (x2 == o.x2) && (y2 == o.y2);
    }
};

inline int16_t clamp_px(int v)
{
    return (int16_t)((v < 0) ? 0 : ((v > SCREEN - 1) ? SCREEN - 1 : v));
}

inline Area make_area(float x1, float y1, float x2, float y2)
{
    Area a;
    a.x1 = clamp_px((int)std::floor(x1) - MARGIN);
    a.y1 = clamp_px((int)std::floor(y1) - MARGIN);
    a.x2 = clamp_px((int)std::ceil(x2) + MARGIN);
    a.y2 = clamp_px((int)std::ceil(y2) + MARGIN);
    return a;
}

inline Area join(const Area &a, const Area &b)
{
    if (a.empty()) {
        return b;
    }
    if (b.empty()) {
        return a;
    }
    Area r;
    r.x1 = (a.x1 < b.x1) ? a.x1 : b.x1;
    r.y1 = (a.y1 < b.y1) ? a.y1 : b.y1;
    r.x2 = (a.x2 > b.x2) ? a.x2 : b.x2;
    r.y2 = (a.y2 > b.y2) ? a.y2 : b.y2;
    return r;
}

// Screen position of a point at distance r (units) and angle deg (the original's: counterclockwise, 0 down).
inline void polar_px(float deg, float r, float *x, float *y)
{
    float a = deg * PI / 180.0f;
    *x = CX + r * std::sin(a) * PX;
    *y = CY + r * std::cos(a) * PX;
}

// The menu shows the ring and the balls at the game's size (Sandy, 2026-12-04; it was 7 % smaller so the middle
// tab cleared it): the ring's top at 12 o'clock is 25 px down, and the tabs are short enough to clear it.
constexpr int RING_TOP_PX = (int)CY - RING_OUTER_PX;  // 25

// A ball's center on screen (whole pixels, as it is drawn) and its radius in px.
inline void ball_px(const Game &g, int i, int *x, int *y, int *r)
{
    float fx, fy;
    polar_px(g.ball_deg(i), g.ball(i).lane_r(), &fx, &fy);
    *x = (int)std::lround(fx);
    *y = (int)std::lround(fy);
    *r = (int)std::lround(BALL_R * PX * g.ball(i).scale);
}

// A box along the radius at angle deg, centered dist out, half sizes hw across and hh along (units): its two end
// points (for a butt ended line of width 2 hw) and the area it covers.
struct RadialBox {
    float x1, y1, x2, y2;  // the ends of its center line, px
    float width;           // px
    Area area;
};

inline RadialBox radial_box(float deg, float dist, float hw, float hh)
{
    RadialBox b;
    polar_px(deg, dist - hh, &b.x1, &b.y1);
    polar_px(deg, dist + hh, &b.x2, &b.y2);
    b.width = 2 * hw * PX;
    float a = deg * PI / 180.0f;
    float ux = std::fabs(std::sin(a));
    float uy = std::fabs(std::cos(a));
    float ex = (ux * hh + uy * hw) * PX;
    float ey = (uy * hh + ux * hw) * PX;
    float cx, cy;
    polar_px(deg, dist, &cx, &cy);
    b.area = make_area(cx - ex, cy - ey, cx + ex, cy + ey);
    return b;
}

inline RadialBox notch_box(const Game &g, int i)
{
    return radial_box(g.notch_deg(i), g.notch(i).dist, NOTCH_W / 2, NOTCH_H / 2);
}

constexpr int MASK_SAMPLES = 16;  // samples a pixel across, for the coverage masks (the best line, the speaker)

// The best score line, option 1 "6 px" of the best line page (Sandy, 2026-12-04): across the whole track with 4 px
// of bare track at each end (from 137 to 211 px; at 3 px the edge's soft pixel and each dash's soft end left about
// 2 clean px, tighter than the gaps between dashes), 6 whole dashes 8 px long and 6 px wide with the gaps between
// them worked out to fill that (5.2 px), so the track's edges never cut a dash. In the notch color at 45 % (the
// page's softness 2), centered on the notch itself, drawn under it. The old line rode 6.48 degrees past its notch.
constexpr float LINE_EDGE_GAP_PX = 4;
constexpr int LINE_DASHES = 6;
constexpr float LINE_DASH_PX = 8;
constexpr float LINE_WIDTH_PX = 6;
constexpr float LINE_IN_PX = RING_OUTER_PX - RING_WIDTH_PX + LINE_EDGE_GAP_PX;  // 137
constexpr float LINE_OUT_PX = RING_OUTER_PX - LINE_EDGE_GAP_PX;                  // 211
constexpr float LINE_GAP_PX = (LINE_OUT_PX - LINE_IN_PX - LINE_DASHES * LINE_DASH_PX) / (LINE_DASHES - 1);
constexpr uint8_t LINE_OPA = 115;  // 45 % of 255, how soft the line is (Sandy may tune it)
static_assert(LINE_GAP_PX > 5 && LINE_GAP_PX < 6, "the gaps stay near the end gaps");

inline float line_deg(const Game &g, int i)
{
    return g.notch_deg(i);
}

// The whole dashed line at angle deg as one box: its area (the redraw box) covers every dash's mask (dash_mask
// below), with a px or more to spare all round.
inline RadialBox line_box_at(float deg)
{
    float hh = (LINE_OUT_PX - LINE_IN_PX) / 2 / PX + LINE_WIDTH_PX / 2 / PX;
    return radial_box(deg, (LINE_IN_PX + LINE_OUT_PX) / 2 / PX, LINE_WIDTH_PX / PX, hh);
}

inline RadialBox line_box(const Game &g, int i)
{
    return line_box_at(line_deg(g, i));
}

// Dash k of the line (false past the last one): its two ends in px from the center.
inline bool line_dash(int k, float *from_px, float *to_px)
{
    if ((k < 0) || (k >= LINE_DASHES)) {
        return false;
    }
    *from_px = LINE_IN_PX + k * (LINE_DASH_PX + LINE_GAP_PX);
    *to_px = (k == LINE_DASHES - 1) ? LINE_OUT_PX : *from_px + LINE_DASH_PX;
    return true;
}

// A dash as an exact rectangle turned with the line, as a coverage mask the app draws as an A8 image (as the
// speaker is): its axis runs from the ring's center (the middle of pixel 240, 240, so 240.5 in px whose pixel x
// covers x to x + 1) at angle deg, the dash from a to b px along it and LINE_WIDTH_PX across, centered on it. Each
// pixel's share of MASK_SAMPLES x MASK_SAMPLES samples inside it, 0 to 255; pixels wholly inside or outside are
// known without sampling. Nothing is rounded before the coverage, so every dash has the same tilt and width at every
// angle. LVGL's lines did not: each dash went between its own end points rounded to whole px (up to about 4 degrees
// off and 0.7 px sideways), and LVGL widened and split a skewed line's width by its slope.
constexpr int DASH_MASK_MAX = 16;  // px a side; a dash's box is 12 at most (4 |sin| + 3 |cos| <= 5, both sides)

struct DashMask {
    int x = 0;  // the mask's top left pixel on the screen
    int y = 0;
    int w = 0;
    int h = 0;
    uint8_t a[DASH_MASK_MAX * DASH_MASK_MAX] = {};  // w x h, rows w apart
    int at(int px, int py) const
    {
        return a[py * w + px];
    }
};

inline void dash_mask(float deg, float from_px, float to_px, DashMask *m)
{
    float rad = deg * PI / 180.0f;
    float ux = std::sin(rad);
    float uy = std::cos(rad);
    float nx = uy;
    float ny = -ux;
    float mid = (from_px + to_px) / 2;
    float cx = CX + 0.5f + ux * mid;
    float cy = CY + 0.5f + uy * mid;
    float hl = (to_px - from_px) / 2;
    float hw = LINE_WIDTH_PX / 2;
    float ex = std::fabs(ux) * hl + std::fabs(nx) * hw;
    float ey = std::fabs(uy) * hl + std::fabs(ny) * hw;
    m->x = (int)std::floor(cx - ex);
    m->y = (int)std::floor(cy - ey);
    m->w = (int)std::ceil(cx + ex) - m->x;
    m->h = (int)std::ceil(cy + ey) - m->y;
    m->w = (m->w > DASH_MASK_MAX) ? DASH_MASK_MAX : m->w;
    m->h = (m->h > DASH_MASK_MAX) ? DASH_MASK_MAX : m->h;
    float r = (std::fabs(ux) + std::fabs(uy)) / 2;  // half a pixel's reach along either axis
    constexpr int n = MASK_SAMPLES * MASK_SAMPLES;
    for (int py = 0; py < m->h; py++) {
        for (int px = 0; px < m->w; px++) {
            float dx = (float)(m->x + px) + 0.5f - cx;
            float dy = (float)(m->y + py) + 0.5f - cy;
            float t = std::fabs(dx * ux + dy * uy);
            float q = std::fabs(dx * nx + dy * ny);
            uint8_t v;
            if ((t <= hl - r) && (q <= hw - r)) {
                v = 255;
            } else if ((t >= hl + r) || (q >= hw + r)) {
                v = 0;
            } else {
                float tx[MASK_SAMPLES];
                float qx[MASK_SAMPLES];
                for (int sx = 0; sx < MASK_SAMPLES; sx++) {
                    float sdx = (float)(m->x + px) + ((float)sx + 0.5f) / MASK_SAMPLES - cx;
                    tx[sx] = sdx * ux;
                    qx[sx] = sdx * nx;
                }
                int in = 0;
                for (int sy = 0; sy < MASK_SAMPLES; sy++) {
                    float sdy = (float)(m->y + py) + ((float)sy + 0.5f) / MASK_SAMPLES - cy;
                    float ty = sdy * uy;
                    float qy = sdy * ny;
                    for (int sx = 0; sx < MASK_SAMPLES; sx++) {
                        in += ((std::fabs(tx[sx] + ty) <= hl) && (std::fabs(qx[sx] + qy) <= hw)) ? 1 : 0;
                    }
                }
                v = (uint8_t)((in * 255 + n / 2) / n);
            }
            m->a[py * m->w + px] = v;
        }
    }
}

// The line's dashes at angle deg (line_deg), kept until the angle changes: the app draws them from here.
struct LineMasks {
    bool valid = false;
    float deg = 0;
    DashMask dash[LINE_DASHES];
};

// True when the masks were made again (the app then lets LVGL forget the old pixels).
inline bool line_masks_for(LineMasks &l, float deg)
{
    if (l.valid && (l.deg == deg)) {
        return false;
    }
    float from, to;
    for (int k = 0; line_dash(k, &from, &to); k++) {
        dash_mask(deg, from, to, &l.dash[k]);
    }
    l.valid = true;
    l.deg = deg;
    return true;
}

// The menu's key tabs, like Poker's (components/brookesia_app_poker/poker_view.hpp) but narrow and with icons
// (Sandy, 2026-12-04): one under each key on the top edge, centered where Poker's are (126, 240 and 354 px),
// hanging from it (the rounded top corners sit above the screen), in the color set's button color with the icon in
// its background color. First: the mode (a ball and an arrow, mode_arrow_right below), Middle: a speaker (waves when the sound is on, a cross when off), Last: a play triangle. A press
// flashes its tab: brighter and 2 px longer for 140 ms. The ring is full size on the menu too (its top 25 px down),
// so the tabs are 20 px tall (22 flashed) and keep at least 3 clear px over it (Sandy, 2026-12-04).
constexpr int TAB_W = 52;
constexpr int TAB_X[3] = {126 - TAB_W / 2, 240 - TAB_W / 2, 354 - TAB_W / 2};
constexpr int TAB_H = 20;
constexpr int TAB_FLASH_H = 22;
constexpr int TAB_RADIUS = 10;
constexpr int TAB_RING_GAP = 3;  // clear px from a tab's last row, flashed too, to the ring's top
static_assert(TAB_FLASH_H + TAB_RING_GAP <= RING_TOP_PX, "the flashed middle tab keeps 3 clear px over the ring");
constexpr uint32_t TAB_FLASH_MS = 140;
constexpr float TAB_FLASH_GAIN = 1.22f;
// The icons, sized for the 20 px tab (15 px tall at most, from 17 in the 30 px tab): the speaker drawn at 1.15 times
// its 12 px (15 px with its rounding), the play triangle 15 px tall and 12 px wide (from 17 and 14).
constexpr float SPEAKER_K = 1.15f;
constexpr int PLAY_HALF_H = 7;
constexpr int PLAY_BACK = 4;   // its flat side, left of the tab's middle
constexpr int PLAY_FRONT = 7;  // its tip, right of it

// The tab's icon row (the middle of its visible part) and how far each icon reaches up and down from it.
inline int tab_icon_cy(bool flash)
{
    return (flash ? TAB_FLASH_H : TAB_H) / 2;
}

// The tab's visible box (its top on the screen's top edge).
inline Area tab_area(int i, bool flash)
{
    Area a;
    a.x1 = (int16_t)TAB_X[i];
    a.y1 = 0;
    a.x2 = (int16_t)(TAB_X[i] + TAB_W - 1);
    a.y2 = (int16_t)((flash ? TAB_FLASH_H : TAB_H) - 1);
    return a;
}

inline uint32_t brighten(uint32_t c, float k)
{
    auto ch = [&](int sh) {
        int v = (int)(((c >> sh) & 0xff) * k + 0.5f);
        return (uint32_t)((v > 255) ? 255 : v) << sh;
    };
    return ch(16) | ch(8) | ch(0);
}

// A tab's fill: the button color, brighter while it flashes.
inline uint32_t tab_rgb(const Palette &p, bool flash)
{
    uint32_t c = p.rgb(Item::BUTTON);
    return flash ? brighten(c, TAB_FLASH_GAIN) : c;
}

// True while a press at since_ms still flashes its tab at now_ms.
inline bool tab_flashing(uint32_t since_ms, uint32_t now_ms)
{
    return (uint32_t)(now_ms - since_ms) < TAB_FLASH_MS;
}

// The mode icon on First's tab (Sandy, 2026-12-04): the left ball (9 o'clock on the menu, the one the Mode key
// moves) and an arrow to where a flip takes it. Its lane comes from the game (reset_ball_states, or the lane it is
// gliding to after a Mode press): on the outer lane it flips inward, to the right; on the inner lane outward, to the
// left. The icon puts the ball on the side it sits (outer: left) and the arrow beside it, pointing that way.
constexpr int MODE_ICON_BALL = 1;
// Its sizes (Sandy may tune them): a 10 px ball, a clear 6 px gap and an arrow of a 16 px shaft (4 px thick) and
// a head 8 px long and 10 px tall, 40 px in all, centered in the 52 px tab.
constexpr int MODE_BALL_PX = 10;
constexpr int MODE_GAP_PX = 6;
constexpr int MODE_SHAFT_LEN_PX = 16;
constexpr int MODE_SHAFT_PX = 4;
constexpr int MODE_HEAD_LEN_PX = 8;
constexpr int MODE_HEAD_H_PX = 10;
constexpr int MODE_ARROW_PX = MODE_SHAFT_LEN_PX + MODE_HEAD_LEN_PX;
constexpr int MODE_ICON_W = MODE_BALL_PX + MODE_GAP_PX + MODE_ARROW_PX;

// The icon's pieces along x, centered on cx: the ball's middle, the arrow's tail and its tip.
struct ModeIconX {
    int ball_x, tail_x, tip_x;
};

inline ModeIconX mode_icon_x(int cx, bool arrow_right)
{
    int dir = arrow_right ? 1 : -1;
    int near_edge = cx - dir * (MODE_ICON_W / 2);  // the ball's outer edge
    ModeIconX m;
    m.ball_x = near_edge + dir * (MODE_BALL_PX / 2);
    m.tail_x = near_edge + dir * (MODE_BALL_PX + MODE_GAP_PX);
    m.tip_x = m.tail_x + dir * MODE_ARROW_PX;
    return m;
}

inline bool mode_ball_outer(const Game &g)
{
    BallState st = g.ball(MODE_ICON_BALL).state;
    return (st == BallState::ON_OUTER) || (st == BallState::TO_OUTER);
}

inline bool mode_arrow_right(const Game &g)
{
    return mode_ball_outer(g);
}

// How far tab i's icon reaches up and down from tab_icon_cy, in px: the mode icon's ball and arrow head, the
// speaker's cone (6 px at k 1) and the play triangle.
inline int tab_icon_half_h(int i)
{
    int mode = ((MODE_BALL_PX > MODE_HEAD_H_PX) ? MODE_BALL_PX : MODE_HEAD_H_PX) / 2;
    return (i == 0) ? mode : (i == 1) ? (int)std::lround(6 * SPEAKER_K) : PLAY_HALF_H;
}

// The speaker's looks: waves while the sound is on and the speaker with an X while it is off, the same on Middle's
// tab and on the sound indicator. The waves: two 2 px arcs with round ends, k times 4 and 7 px out from the
// speaker's center, from 310 to 50 degrees (LVGL's: 0 to the right, clockwise).
enum class SpeakerLook : uint8_t { WAVES, CROSS };
constexpr int WAVE_R[2] = {4, 7};
constexpr int WAVE_W = 2;

inline SpeakerLook tab_speaker_look(bool muted)
{
    return muted ? SpeakerLook::CROSS : SpeakerLook::WAVES;
}

// The sound indicator shows the state a Middle press just set as the Middle tab shows it: the X when the sound
// went off, the waves when it came on (Sandy, 2026-12-04; it was the plain speaker, with no waves).
inline SpeakerLook indicator_speaker_look(bool muted)
{
    return tab_speaker_look(muted);
}

// The speaker is drawn from coverage masks (A8 images in the ink) rather than LVGL shapes, so it is the same top
// and bottom. LVGL drew it uneven at the real size: the X's two skewed 2 px lines came out 3 px wide with 1 px
// above each line and 2 below, and each round end was a 2 x 2 dot up and left of its end point, so the strokes'
// bottom ends stuck out past their caps and the X was a row taller below its middle than above; and the cone was
// two triangles whose shared edge left a lighter seam across its bottom half. Pixel (0, 0) of the speaker is its
// center pixel (MUTE_ICON_CX, MUTE_ICON_CY on the indicator), and the masks are laid out in px from that pixel's
// top left corner, so the middle of the icon is y 0.5. Sizes are those the speaker had at SPEAKER_K 1.15.
//
// The body: the box (3 px wide, 5 tall) and the cone widening from the box's 5 px to 15 px over 6 px, its tip just
// left of the center column, as LVGL drew them. The X: two round 2 px strokes corner to corner of a 9 x 9 px box,
// over the columns the old X took, its middle on the center row (the old one was 8 rows, one more below).
constexpr int BODY_LEFT = -9;  // the box's left column
constexpr int BODY_W = 9;      // to the cone's tip, just left of the center column
constexpr int BODY_TOP = -7;
constexpr int BODY_H = 15;
constexpr float BODY_BOX_RIGHT = -6;  // the box ends and the cone starts
constexpr float BODY_BOX_HALF_H = 2.5f;
constexpr float BODY_CONE_HALF_H = 7.5f;
constexpr int CROSS_PX = 9;
constexpr int CROSS_LEFT = 1;  // the X's left column, right of the speaker's center
constexpr int CROSS_TOP = -(CROSS_PX / 2);  // its top row, from the speaker's center row
constexpr float CROSS_STROKE = 2.0f;
constexpr float CROSS_END = 1.2f;  // each stroke's end points, 1.2 px in from the box's corners

template <int W, int H>
struct IconMask {
    static constexpr int w = W;
    static constexpr int h = H;
    uint8_t a[W * H] = {};
    int at(int x, int y) const
    {
        return a[y * W + x];
    }
};

// A mask whose pixel (0, 0) is the speaker's pixel (left, top): each pixel's share of samples inside(x, y), in the
// speaker's px, 0 to 255.
template <int W, int H, typename Inside>
inline IconMask<W, H> make_mask(int left, int top, Inside inside)
{
    IconMask<W, H> m;
    for (int py = 0; py < H; py++) {
        for (int px = 0; px < W; px++) {
            int in = 0;
            for (int sy = 0; sy < MASK_SAMPLES; sy++) {
                for (int sx = 0; sx < MASK_SAMPLES; sx++) {
                    float x = (float)(left + px) + ((float)sx + 0.5f) / MASK_SAMPLES;
                    float y = (float)(top + py) + ((float)sy + 0.5f) / MASK_SAMPLES;
                    in += inside(x, y) ? 1 : 0;
                }
            }
            constexpr int n = MASK_SAMPLES * MASK_SAMPLES;
            m.a[py * W + px] = (uint8_t)((in * 255 + n / 2) / n);
        }
    }
    return m;
}

// How far (x, y) is from the segment (x1, y1) to (x2, y2).
inline float segment_dist(float x, float y, float x1, float y1, float x2, float y2)
{
    float dx = x2 - x1;
    float dy = y2 - y1;
    float t = ((x - x1) * dx + (y - y1) * dy) / (dx * dx + dy * dy);
    t = (t < 0) ? 0 : ((t > 1) ? 1 : t);
    float ex = x - (x1 + t * dx);
    float ey = y - (y1 + t * dy);
    return std::sqrt(ex * ex + ey * ey);
}

using BodyMask = IconMask<BODY_W, BODY_H>;
using CrossMask = IconMask<CROSS_PX, CROSS_PX>;

inline bool in_speaker_body(float x, float y)
{
    float dy = std::fabs(y - 0.5f);
    float left = (float)BODY_LEFT;
    float tip = (float)(BODY_LEFT + BODY_W);
    if ((x < left) || (x > tip)) {
        return false;
    }
    if (x <= BODY_BOX_RIGHT) {
        return dy <= BODY_BOX_HALF_H;
    }
    float t = (x - BODY_BOX_RIGHT) / (tip - BODY_BOX_RIGHT);
    return dy <= BODY_BOX_HALF_H + t * (BODY_CONE_HALF_H - BODY_BOX_HALF_H);
}

inline bool in_speaker_cross(float x, float y)
{
    const float x1 = (float)CROSS_LEFT + CROSS_END;
    const float x2 = (float)(CROSS_LEFT + CROSS_PX) - CROSS_END;
    const float y1 = (float)CROSS_TOP + CROSS_END;
    const float y2 = (float)(CROSS_TOP + CROSS_PX) - CROSS_END;
    const float r = CROSS_STROKE / 2;
    return (segment_dist(x, y, x1, y1, x2, y2) <= r) || (segment_dist(x, y, x1, y2, x2, y1) <= r);
}

inline const BodyMask &body_mask()
{
    static const BodyMask m = make_mask<BODY_W, BODY_H>(BODY_LEFT, BODY_TOP, in_speaker_body);
    return m;
}

inline const CrossMask &cross_mask()
{
    static const CrossMask m = make_mask<CROSS_PX, CROSS_PX>(CROSS_LEFT, CROSS_TOP, in_speaker_cross);
    return m;
}

// The sound indicator during play (Sandy, 2026-12-04, in place of the steady mute indicator): each Middle press in
// a run shows the state it set, top center under the Middle key where the menu's Middle tab has its speaker, in the
// text color at 70 %, for 2.5 s; then it fades out over 0.4 s and is gone. Nothing shows on the menu (its Middle
// tab shows the state), and going to the menu ends it.
constexpr int MUTE_ICON_CX = TAB_X[1] + TAB_W / 2 + 1;  // 241, as the tab draws its speaker
constexpr int MUTE_ICON_CY = TAB_H / 2;                 // 10
constexpr uint8_t MUTE_ICON_OPA = 179;                  // 70 %
constexpr uint32_t SOUND_ICON_HOLD_MS = 2500;
constexpr uint32_t SOUND_ICON_FADE_MS = 400;

struct SoundIcon {
    bool on = false;
    bool muted = false;   // the state the press set
    uint32_t since = 0;   // ms, the press
};

inline SoundIcon sound_icon_pressed(bool muted, uint32_t now_ms)
{
    SoundIcon i;
    i.on = true;
    i.muted = muted;
    i.since = now_ms;
    return i;
}

// Its opacity now: MUTE_ICON_OPA for the hold, then down in a straight line to 0 at the end of the fade.
inline uint8_t sound_icon_opa(const SoundIcon &i, Screen screen, uint32_t now_ms)
{
    if (!i.on || (screen != Screen::GAME)) {
        return 0;
    }
    uint32_t t = now_ms - i.since;
    if (t < SOUND_ICON_HOLD_MS) {
        return MUTE_ICON_OPA;
    }
    t -= SOUND_ICON_HOLD_MS;
    if (t >= SOUND_ICON_FADE_MS) {
        return 0;
    }
    return (uint8_t)((MUTE_ICON_OPA * (SOUND_ICON_FADE_MS - t) + SOUND_ICON_FADE_MS / 2) / SOUND_ICON_FADE_MS);
}

// Forgets the indicator once it has faded or the run has ended, so a new run never brings back an old one.
inline void sound_icon_follow(SoundIcon &i, Screen screen, uint32_t now_ms)
{
    if (i.on && (sound_icon_opa(i, screen, now_ms) == 0)) {
        i = SoundIcon();
    }
}

// The speaker reaches 9 px left of its center (the box) and 9 right (the X's last column, or the outer wave's 8 px
// and its soft edge), and 7 px up and down (the cone), with a px to spare each way.
inline Area sound_icon_area()
{
    return make_area((float)(MUTE_ICON_CX - 10), (float)(MUTE_ICON_CY - 8), (float)(MUTE_ICON_CX + 11),
                     (float)(MUTE_ICON_CY + 8));
}

// What each key does (Sandy, 2026-12-04). On the menu: First switches the mode, Middle the sound, Last starts.
// In a game: First ends the run and opens the menu (it is the pause screen; Start begins a new run), Middle
// switches the sound (the sound indicator shows the new state for a moment), Last flips.
enum class KeyAction : uint8_t { NONE, FLIP, MENU, SOUND, MODE, START };

inline KeyAction key_action(Screen screen, int key)
{
    static constexpr KeyAction GAME_KEYS[3] = {KeyAction::MENU, KeyAction::SOUND, KeyAction::FLIP};
    static constexpr KeyAction MENU_KEYS[3] = {KeyAction::MODE, KeyAction::SOUND, KeyAction::START};
    if ((key < 0) || (key > 2)) {
        return KeyAction::NONE;
    }
    return (screen == Screen::GAME) ? GAME_KEYS[key] : MENU_KEYS[key];
}

// The text: every number in the original's Score font (its digits are as tall as the font's size), every label
// (LAST, BEST) in its Now Medium; tools/make_orbit_assets.py makes them into media/orbit-duet.
constexpr int SCORE_SMALL_PX = 16;  // the corner lists' rows
constexpr int SCORE_MID_PX = 21;    // the best: the BEST list's first row and the corner during play
constexpr int LABEL_SMALL_CAP = 9;  // Now Medium at 12 px: the corner lists' LAST and BEST
constexpr int LABEL_MENU_CAP = 11;  // Now Medium at 14 px: BEST over the menu's number
// Where draw_text_at puts Now Medium 14's capitals: its 18 px line centered on cy (top at cy - 9), the base line 5
// px up from the line's bottom, so the 11 px capitals take rows cy - 7 to cy + 3.
constexpr int LABEL_MENU_CAP_BOTTOM = 3;

// The labels' words (Sandy, 2026-12-04): the corner list of the top 3 is named BEST, as the menu's number is (it
// was TOP).
constexpr const char *LAST_LIST_LABEL = "LAST";
constexpr const char *TOP_LIST_LABEL = "BEST";
constexpr const char *MENU_BEST_LABEL = "BEST";

// The labels sit close over (or under) their numbers so they read as one (Sandy, 2026-12-04): the gaps from a
// label's capitals to its number, in px.
constexpr int LIST_LABEL_GAP = 6;
constexpr int MENU_BEST_LABEL_GAP = 10;  // bare rows between the menu's BEST and its number

// The corner lists (option 6.2 of the tweaks mockup): LAST top left, TOP top right, a label at 38 px and three
// rows 2 px apart under it; TOP's first row, the best, is larger. Moved 6 px up and 8 px out with the rows 1 px
// closer (option 1 "Up and out" of the Orbit Duet feedback page, Sandy, 2026-12-04): at 44 px and 3 px apart the
// third rows ran into the track from 3 digit scores on (LAST by 4 px, TOP by 7 at 999); now every row's ink at
// 999 stays about 4 px clear of the track (TOP's third row, the closest, 3.8 px) and 7 px or more of the glass.
constexpr int LIST_LABEL_CY = 38;
constexpr int LIST_ROW_GAP = 2;

inline int list_row_cy(int row, bool top_list)
{
    int y = LIST_LABEL_CY + (LABEL_SMALL_CAP + 1) / 2 + LIST_LABEL_GAP;
    for (int i = 0; i <= row; i++) {
        int h = (top_list && (i == 0)) ? SCORE_MID_PX : SCORE_SMALL_PX;
        if (i == row) {
            return y + h / 2;
        }
        y += h + LIST_ROW_GAP;
    }
    return y;
}

inline int digits(int v)
{
    int n = 1;
    while (v >= 10) {
        v /= 10;
        n++;
    }
    return n;
}

// The menu's best, option 1 of the best line page (Sandy's design, 2026-12-04): "BEST" in Now Medium 14 at 55 % over
// the number, label first as in the corner lists, with 10 bare rows from its capitals to the digits. The number is
// centered on y 250 (its digits from 216), the label on y 202 (its capitals 195 to 205). It was the number on 230
// with "BEST" under it in Now Bold 16.
constexpr int MENU_BEST_CY = 250;
constexpr int MENU_BEST_PX = 69;  // the score's own size

inline int menu_best_top()
{
    return MENU_BEST_CY - MENU_BEST_PX / 2;
}

inline int menu_best_label_cy()
{
    return menu_best_top() - 1 - MENU_BEST_LABEL_GAP - LABEL_MENU_CAP_BOTTOM;
}

// During play the same corner lists as the menu: LAST top left, TOP top right (its first row follows the run up
// live). Their x edges, as the menu draws them, and the box each redraws (wide enough for a 4 digit score).
constexpr int LIST_LEFT = 22;    // LAST's left edge
constexpr int LIST_RIGHT = 458;  // TOP's right edge
constexpr int LIST_BOX_W = 90;

// The box a list row's number takes as it is drawn (draw_text_at): the Score font's digits are as wide as its size,
// so n digits are n times that wide, from LIST_LEFT (LAST) or ending at LIST_RIGHT (TOP), its line centered on the
// row. The ink sits inside it (the digits' corners are round, so the ink keeps a little more room than the box).
inline int list_row_px(int row, bool top_list)
{
    return (top_list && (row == 0)) ? SCORE_MID_PX : SCORE_SMALL_PX;
}

inline Area list_row_box(int row, bool top_list, int value)
{
    int h = list_row_px(row, top_list);
    int w = digits(value) * h;
    int cy = list_row_cy(row, top_list);
    Area a;
    a.x1 = (int16_t)(top_list ? LIST_RIGHT - w + 1 : LIST_LEFT);
    a.x2 = (int16_t)(a.x1 + w - 1);
    a.y1 = (int16_t)(cy - h / 2);
    a.y2 = (int16_t)(a.y1 + h - 1);
    return a;
}

inline Area list_area(bool top_list)
{
    float x1 = top_list ? (float)(LIST_RIGHT - LIST_BOX_W) : (float)LIST_LEFT;
    return make_area(x1, (float)(LIST_LABEL_CY - 8), x1 + LIST_BOX_W,
                     (float)(list_row_cy(2, true) + SCORE_SMALL_PX / 2 + 1));
}

// The pixels a box lands on: its ends rounded as the app draws them (lv_draw_line takes whole pixels). A box can
// move to other pixels without its area changing, so the redraw plan compares these too.
struct Drawn {
    int16_t x1 = 0, y1 = 0, x2 = 0, y2 = 0;
    bool on = false;

    bool operator==(const Drawn &o) const
    {
        return (on == o.on) && (!on || ((x1 == o.x1) && (y1 == o.y1) && (x2 == o.x2) && (y2 == o.y2)));
    }
};

// scale 1 for a box drawn with its ends rounded to whole pixels (a notch); a larger scale for one drawn in pieces
// that each round on their own (the dashed line), so a smaller move counts.
inline Drawn drawn(const RadialBox &b, float scale = 1)
{
    Drawn d;
    d.on = true;
    d.x1 = (int16_t)std::lround(b.x1 * scale);
    d.y1 = (int16_t)std::lround(b.y1 * scale);
    d.x2 = (int16_t)std::lround(b.x2 * scale);
    d.y2 = (int16_t)std::lround(b.y2 * scale);
    return d;
}

// A burst drop as drawn: a disc as wide as its diameter in whole px (3.6 px: 7 px across), its box's top left
// corner and size.
inline void drop_box(const Drop &d, int *x1, int *y1, int *size)
{
    int n = (int)std::lround(2 * d.rad);
    n = (n < 1) ? 1 : n;
    *x1 = (int)std::lround(d.x - n / 2.0f);
    *y1 = (int)std::lround(d.y - n / 2.0f);
    *size = n;
}

// Its opacity as drawn (1 - 0.3 u on the way back).
inline uint8_t drop_opa(const Burst &b, int k)
{
    float a = b.opacity(k);
    int v = (int)std::lround(255 * a);
    return (uint8_t)((v < 0) ? 0 : ((v > 255) ? 255 : v));
}

// The score text's area: the font's digits are all SCORE_PX wide and tall.
inline Area score_area(int score)
{
    float w = (float)(digits(score) * SCORE_PX);
    return make_area(CX - w / 2, SCORE_CY - SCORE_PX / 2.0f, CX + w / 2, SCORE_CY + SCORE_PX / 2.0f);
}

inline Area circle_area(int x, int y, int r)
{
    return make_area((float)(x - r), (float)(y - r), (float)(x + r), (float)(y + r));
}

// What one frame shows, as far as redrawing goes.
struct Snapshot {
    uint32_t palette = 0;
    Screen screen = Screen::MENU;
    Mode mode = Mode::SYMMETRIC;
    int score = 0;
    int top[3] = {0, 0, 0};  // the mode's top 3, live (the right corner during play)
    int last[3] = {0, 0, 0};  // its last 3 (the left corner)
    uint8_t sound_icon_opa = 0;  // the sound indicator's opacity (0: not shown)
    SpeakerLook sound_icon_look = SpeakerLook::CROSS;
    Area ball[2];
    Area notch[MAX_NOTCHES];         // the notch, joined with its best line when it has one
    Drawn notch_px[MAX_NOTCHES];
    Drawn line_px[MAX_NOTCHES];
    Area drop[2][death::DROPS];
    uint8_t drop_opa[2][death::DROPS] = {};
};

inline Snapshot snapshot(const Game &g, const SoundIcon &icon = SoundIcon(), uint32_t now_ms = 0)
{
    Snapshot s;
    s.palette = g.palette_serial();
    s.screen = g.screen();
    s.sound_icon_opa = sound_icon_opa(icon, g.screen(), now_ms);
    s.sound_icon_look = indicator_speaker_look(icon.muted);
    s.mode = g.mode();
    s.score = g.score();
    for (int i = 0; i < 3; i++) {
        s.top[i] = g.scores().top[i];
        s.last[i] = g.scores().last[i];
    }
    for (int i = 0; i < 2; i++) {
        int x, y, r;
        ball_px(g, i, &x, &y, &r);
        if (r > 0) {
            s.ball[i] = circle_area(x, y, r);
        }
        const Burst &b = g.burst(i);
        for (int k = 0; k < death::DROPS; k++) {
            if (!b.shown(k)) {
                continue;
            }
            int n;
            drop_box(b.drop(k), &x, &y, &n);
            s.drop[i][k] = make_area((float)x, (float)y, (float)(x + n - 1), (float)(y + n - 1));
            s.drop_opa[i][k] = drop_opa(b, k);
        }
    }
    for (int i = 0; i < MAX_NOTCHES; i++) {
        if (!g.notch(i).on) {
            continue;
        }
        RadialBox nb = notch_box(g, i);
        Area a = nb.area;
        s.notch_px[i] = drawn(nb);
        if (g.notch(i).line) {
            RadialBox lb = line_box(g, i);
            a = join(a, lb.area);
            s.line_px[i] = drawn(lb, 16);
        }
        s.notch[i] = a;
    }
    return s;
}

// The balls, the notches, the drops, and the score, the two lists and the sound indicator.
constexpr int MAX_AREAS = 2 + MAX_NOTCHES + 2 * death::DROPS + 5;
// LVGL keeps 32 areas a frame and redraws the whole screen past that; a plan is merged down to this many.
constexpr int MAX_DRAWN_AREAS = 24;

inline long area_px(const Area &a)
{
    return a.empty() ? 0 : (long)(a.x2 - a.x1 + 1) * (a.y2 - a.y1 + 1);
}

struct Redraw {
    bool full = false;
    int count = 0;
    Area areas[MAX_AREAS];

    // A piece that moved: where it was and where it is now (nothing when it did not move).
    void add(const Area &before, const Area &after)
    {
        if (before == after) {
            return;
        }
        add_always(before, after);
    }

    // A piece whose look changed in place (the score's digits).
    void add_always(const Area &before, const Area &after)
    {
        Area a = join(before, after);
        if (!a.empty() && (count < MAX_AREAS)) {
            areas[count++] = a;
        }
    }

    // Joins the two areas whose join adds the fewest pixels until at most max are left.
    void merge_to(int max)
    {
        while (count > max) {
            int bi = 0;
            int bj = 1;
            long best = 0;
            bool first = true;
            for (int i = 0; i < count; i++) {
                for (int j = i + 1; j < count; j++) {
                    long extra = area_px(join(areas[i], areas[j])) - area_px(areas[i]) - area_px(areas[j]);
                    if (first || (extra < best)) {
                        best = extra;
                        bi = i;
                        bj = j;
                        first = false;
                    }
                }
            }
            areas[bi] = join(areas[bi], areas[bj]);
            areas[bj] = areas[--count];
        }
    }
};

// What to draw again to go from frame a to frame b. Each piece that moved gets one area covering where it was and
// where it is (LVGL keeps up to 32 areas a frame, more than this ever asks for).
inline Redraw plan_redraw(const Snapshot &a, const Snapshot &b)
{
    if ((a.palette != b.palette) || (a.screen != b.screen) || ((b.screen == Screen::MENU) && (a.mode != b.mode))) {
        Redraw r;
        r.full = true;
        return r;
    }
    Redraw r;
    for (int i = 0; i < 2; i++) {
        r.add(a.ball[i], b.ball[i]);
    }
    // A notch whose pixels changed is redrawn even when its area did not: the notch that carries the best line
    // slides to its lane inside the line's box, and a slow turn can move a box by a pixel inside its margin.
    for (int i = 0; i < MAX_NOTCHES; i++) {
        if (!(a.notch[i] == b.notch[i]) || !(a.notch_px[i] == b.notch_px[i]) || !(a.line_px[i] == b.line_px[i])) {
            r.add_always(a.notch[i], b.notch[i]);
        }
    }
    // A drop that moved or faded: where it was and where it is.
    for (int i = 0; i < 2; i++) {
        for (int k = 0; k < death::DROPS; k++) {
            if (!(a.drop[i][k] == b.drop[i][k]) || (a.drop_opa[i][k] != b.drop_opa[i][k])) {
                r.add_always(a.drop[i][k], b.drop[i][k]);
            }
        }
    }
    if ((b.screen == Screen::GAME) && (a.score != b.score)) {
        r.add_always(score_area(a.score), score_area(b.score));
    }
    if (b.screen == Screen::GAME) {
        bool top_changed = false;
        bool last_changed = false;
        for (int i = 0; i < 3; i++) {
            top_changed = top_changed || (a.top[i] != b.top[i]);
            last_changed = last_changed || (a.last[i] != b.last[i]);
        }
        if (top_changed) {
            r.add_always(list_area(true), list_area(true));
        }
        if (last_changed) {
            r.add_always(list_area(false), list_area(false));
        }
    }
    if ((b.screen == Screen::GAME) &&
            ((a.sound_icon_opa != b.sound_icon_opa) || ((b.sound_icon_opa > 0) && (a.sound_icon_look != b.sound_icon_look)))) {
        r.add_always(sound_icon_area(), sound_icon_area());
    }
    r.merge_to(MAX_DRAWN_AREAS);
    return r;
}

// A frame of the camera shake, which the app draws from a full frame it keeps (the video player's lent frame):
// the picture as it is without the shake, kept up to date by drawing only what changed into it, then sent to the
// panel moved by the shake's offset with the strip it uncovers black. render_all: draw the whole picture again (the
// first shake frame, or the colors or the screen changed); else only the frame's redraw areas. push_all: send the
// whole screen (the offset changed, or everything was drawn again); else only the redraw areas, at the same offset
// as the frame before, so a frame whose offset stays costs no more than a normal one.
struct ShakeStep {
    bool render_all = false;
    bool push_all = false;
};

inline ShakeStep plan_shake_step(bool shown_before, bool full_change, int ox, int oy, int shown_ox, int shown_oy)
{
    ShakeStep s;
    s.render_all = !shown_before || full_change;
    s.push_all = s.render_all || (ox != shown_ox) || (oy != shown_oy);
    return s;
}

// A redraw area as the panel gets it during the shake: moved by the offset, cut to the screen, widened to even
// edges (the panel takes windows that start on an even pixel and are an even number of pixels wide and tall).
// False when nothing of it is on the screen.
inline bool shake_window(const Area &a, int ox, int oy, Area *out)
{
    int x1 = a.x1 + ox;
    int y1 = a.y1 + oy;
    int x2 = a.x2 + ox;
    int y2 = a.y2 + oy;
    x1 = (x1 < 0) ? 0 : x1;
    y1 = (y1 < 0) ? 0 : y1;
    x2 = (x2 > SCREEN - 1) ? SCREEN - 1 : x2;
    y2 = (y2 > SCREEN - 1) ? SCREEN - 1 : y2;
    if ((x2 < x1) || (y2 < y1)) {
        return false;
    }
    out->x1 = (int16_t)(x1 & ~1);
    out->y1 = (int16_t)(y1 & ~1);
    out->x2 = (int16_t)(x2 | 1);
    out->y2 = (int16_t)(y2 | 1);
    return true;
}

} // namespace orbit
