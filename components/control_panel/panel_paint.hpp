#pragma once

#include <cmath>
#include <cstdint>
#include <cstring>
#include "panel_gesture.hpp"

// Draws the control panel (Sandy's pick: option 1, the drop sheet, without the mute button; the Bench page
// control-panel/draw.js, function sheet) into rows on their way to the panel. One painter for every screen: the
// LVGL flush, the video player's display strip, a still frame and the Cameras view all go through the display's
// draw call (main/lcd_flush.cpp), which runs it over the rows it sends, so the sheet looks the same over an app LVGL
// draws and over a video. Pixels are big endian RGB565 (the panel's byte order). Host tested
// (test/host/test_control_panel.cpp).
//
// The sheet: 232 px from the top, the Settings app's surface color, rounded bottom corners (32 px) with a 1 px
// border; a volume row and a brightness row (400 x 60 px pills: the track, the white fill from the left to the share
// its label shows, the icon on the left, the percentage on the right), a grabber at the bottom. The whole app below
// it shows darker the further the sheet is down, at half its brightness once it is fully open (keep_for_edge,
// panel_levels.hpp). While the sheet slides it comes down from above the screen. Over the sliders, a status row with
// the time and the battery as the launcher's status bar shows them (STATUS_Y below).
namespace control_panel {

// Native RGB565 of the page's colors (settings_ui.hpp's surface, border, text and secondary text).
constexpr uint16_t rgb565(uint32_t rgb)
{
    return (uint16_t)((((rgb >> 19) & 0x1F) << 11) | (((rgb >> 10) & 0x3F) << 5) | ((rgb >> 3) & 0x1F));
}
constexpr uint16_t COLOR_SURFACE = rgb565(0x242426);
constexpr uint16_t COLOR_BORDER = rgb565(0x3A3A3C);
constexpr uint16_t COLOR_FILL = rgb565(0xFFFFFF);
constexpr uint16_t COLOR_TEXT = rgb565(0xFFFFFF);
constexpr uint16_t COLOR_TEXT2 = rgb565(0xA7A7AD);
constexpr uint16_t COLOR_GRABBER = rgb565(0x6E6E73);

constexpr int SHEET_RADIUS = 32;
constexpr int ICON_DX = 32;          // the icon's middle from the track's left end
constexpr int LABEL_RIGHT = 22;      // the percentage's right end from the track's right end
constexpr int GRABBER_X = 216;
constexpr int GRABBER_Y = 210;
constexpr int GRABBER_W = 48;
constexpr int GRABBER_H = 6;

// Icons are drawn once into ICON x ICON coverage masks (0..255), their middle at (ICON / 2, ICON / 2).
constexpr int ICON = 32;

// The status row (Sandy, 2026-12-05: "show the time and battery on the drop sheet at the top of it"): the launcher's
// status bar again, laid out as Brookesia lays it out (main/main.cpp's stylesheet): a STATUS_H row, the clock 32 px
// in from the left ("11:14 PM"), the battery icon 32 px in from the right, its percentage STATUS_PAD px left of it,
// both in the status bar's font (Brookesia's Maison Neue Book 20) in white, the text and the icon centered on the row. No Wi-Fi icon. The row sits STATUS_Y px
// lower than the launcher's bar, whose clock starts within a pixel of the glass's rounded corner, so its corners stay
// clear; the sliders stay where they were.
constexpr int STATUS_Y = 8;
constexpr int STATUS_H = 40;
constexpr int STATUS_SIDE = 32;
constexpr int STATUS_PAD = 4;
// The status bar's battery images (36 px, levels 1 to 4 and the charge icon) drawn at 27 px, as the launcher does.
constexpr int BATTERY_IMAGE = 36;
constexpr int BATTERY_ICON = 27;
constexpr int BATTERY_IMAGES = 5;
// The characters the status row uses, in the order of TextFont's glyphs and kerning.
constexpr char TEXT_CHARS[] = "0123456789%:APM ";
constexpr int TEXT_NCHARS = sizeof(TEXT_CHARS) - 1;
static_assert(STATUS_Y + STATUS_H <= VOLUME_Y - SLIDER_HIT_PAD, "the status row ends above the volume slider's touch area");

// What the sheet shows now. Copied for each draw call, so it must stay small.
struct PaintState {
    int edge = 0;              // the sheet's rows on screen (its bottom edge), 0..SHEET_H
    int keep = 32;             // how much of the whole app below it shows, 32 (all) to 16 (half): keep_for_edge
    int volume = 0;            // 0..100
    int brightness_fill = 0;   // how far along its track the brightness is, 0..1000 (brightness * 10)
    int brightness = 100;      // the brightness shown, in percent
    // The status row.
    int clock = 0;             // the time, in minutes since midnight (0..1439)
    int battery = 100;         // the battery's percentage
    bool charging = false;     // the charge icon instead of a level (on USB power, as the status bar)
    bool battery_label = true; // false without a battery: the icon only

    bool operator==(const PaintState &o) const
    {
        return (edge == o.edge) && (keep == o.keep) && (volume == o.volume) &&
               (brightness_fill == o.brightness_fill) && (brightness == o.brightness) && same_status(o);
    }
    bool same_status(const PaintState &o) const
    {
        return (clock == o.clock) && (battery == o.battery) && (charging == o.charging) &&
               (battery_label == o.battery_label);
    }
    bool operator!=(const PaintState &o) const
    {
        return !(*this == o);
    }
    // True when nothing is drawn at all.
    bool idle() const
    {
        return (edge <= 0) && (keep >= 32);
    }
    // The rows from the top that look different from the app alone: the sheet's, and every row below it while the
    // app is darkened.
    int extent() const
    {
        int e = (edge < 0) ? 0 : ((edge > SHEET_H) ? SHEET_H : edge);
        return (keep < 32) ? SCREEN : e;
    }
};

// One glyph of the percentage's font as an 8 bit coverage map (LVGL's lv_font_get_glyph_bitmap, A8).
struct Glyph {
    int w = 0;
    int h = 0;
    int ofs_x = 0;
    int ofs_y = 0;   // the box's bottom above the baseline
    int adv = 0;     // px to the next glyph
    const uint8_t *a8 = nullptr;   // w * h, row after row
};

// The status row's font (the status bar's): a glyph for each of TEXT_CHARS, the font's line (an LVGL label's box) and
// its kerning.
struct TextFont {
    Glyph glyphs[TEXT_NCHARS];
    int8_t kern[TEXT_NCHARS][TEXT_NCHARS] = {};  // px added to a glyph's advance when the other follows in one label
    int line_h = 23;     // lv_font_t line_height
    int base_line = 4;   // lv_font_t base_line: the baseline above the line's bottom
};

// The masks and glyphs the painter uses, made once at boot.
struct Art {
    const uint8_t *speaker = nullptr;       // with the waves (above 0 %)
    const uint8_t *speaker_zero = nullptr;  // with the cross (0 %)
    const uint8_t *sun = nullptr;
    Glyph digits[10];
    Glyph percent;
    int cap_h = 14;  // the digits' height, for centering the text on the row
    const TextFont *status_font = nullptr;        // the status row's text (in PSRAM on the board); none: no text
    const uint8_t *battery[BATTERY_IMAGES] = {};  // its battery icons, BATTERY_ICON x BATTERY_ICON coverage masks
};

// ---------- pixel math ----------

inline uint16_t swap16(uint16_t v)
{
    return (uint16_t)((v >> 8) | (v << 8));
}

// a in 0..256: 0 leaves dst, 256 gives color.
inline uint16_t mix(uint16_t dst, uint16_t color, int a)
{
    if (a <= 0) {
        return dst;
    }
    if (a >= 256) {
        return color;
    }
    uint32_t d = ((uint32_t)dst | ((uint32_t)dst << 16)) & 0x07E0F81Fu;
    uint32_t c = ((uint32_t)color | ((uint32_t)color << 16)) & 0x07E0F81Fu;
    // Fields have 5 free bits above them: scale by a / 32 in two parts keeps them apart.
    int a32 = (a + 4) >> 3;
    uint32_t m = (d * (uint32_t)(32 - a32) + c * (uint32_t)a32) >> 5;
    m &= 0x07E0F81Fu;
    return (uint16_t)(m | (m >> 16));
}

// keep / 32 of the pixel's brightness.
inline uint16_t darken(uint16_t px, int keep)
{
    if (keep >= 32) {
        return px;
    }
    uint32_t v = (((uint32_t)px | ((uint32_t)px << 16)) & 0x07E0F81Fu) * (uint32_t)keep;
    v = (v >> 5) & 0x07E0F81Fu;
    return (uint16_t)(v | (v >> 16));
}

// A 32 bit word that may alias the 16 bit pixels it is read from (two at a time).
typedef uint32_t __attribute__((__may_alias__)) pixel_pair;

// n big endian pixels from src into dst (which may be src) at keep / 32 of their brightness, the same pixels as
// darken() on each, two pixels a 32 bit word. The math stays in the panel's byte order, where a pixel's 16 bits read as
// GGGBBBBB RRRRRGGG (the green's low 3 bits on top, its high 3 at the bottom): each field of both pixels is taken out
// into a 16 bit lane of its own, scaled with one multiply for both (31 * 31 and 63 * 31 fit a lane) and put back. The
// words are read and written as words (an odd first pixel alone when the rows are not 4 byte aligned), not through
// memcpy, which the board's compiler made a library call for each word. The sheet's whole slide darkens every row
// under it with this, at every level on the way (keep_for_edge), reading the rows straight from the screen copy.
inline void darken_row_from(uint16_t *dst, const uint16_t *src, int n, int keep)
{
    if (n <= 0) {
        return;
    }
    if (keep >= 32) {
        if (dst != src) {
            memcpy(dst, src, (size_t)n * sizeof(uint16_t));
        }
        return;
    }
    if (keep < 0) {
        keep = 0;
    }
    if ((((uintptr_t)dst ^ (uintptr_t)src) & 2u) != 0) {
        for (int i = 0; i < n; i++) {
            dst[i] = swap16(darken(swap16(src[i]), keep));
        }
        return;
    }
    if (((uintptr_t)dst & 2u) != 0) {
        *dst++ = swap16(darken(swap16(*src++), keep));
        n--;
    }
    pixel_pair *q = (pixel_pair *)dst;
    const pixel_pair *p = (const pixel_pair *)src;
    uint32_t k = (uint32_t)keep;
    int pairs = n >> 1;
    for (int i = 0; i < pairs; i++) {
        uint32_t w = p[i];
        uint32_t b = ((w >> 8) & 0x001F001Fu) * k;
        uint32_t r = ((w >> 3) & 0x001F001Fu) * k;
        uint32_t g = (((w & 0x00070007u) << 3) | ((w >> 13) & 0x00070007u)) * k;
        q[i] = ((b << 3) & 0x1F001F00u) | ((r >> 2) & 0x00F800F8u) | ((g >> 8) & 0x00070007u) |
               ((g << 8) & 0xE000E000u);
    }
    if ((n & 1) != 0) {
        dst[n - 1] = swap16(darken(swap16(src[n - 1]), keep));
    }
}

// A row of n big endian pixels darkened in place (darken_row_from).
inline void darken_row(uint16_t *px, int n, int keep)
{
    if (keep < 32) {
        darken_row_from(px, px, n, keep);
    }
}

inline float clamp01(float v)
{
    return (v < 0.0f) ? 0.0f : ((v > 1.0f) ? 1.0f : v);
}

// Coverage (0..256) of the pixel whose middle is (px, py) by a disc.
inline int disc_cover(float px, float py, float cx, float cy, float r)
{
    float d = std::sqrt((px - cx) * (px - cx) + (py - cy) * (py - cy));
    return (int)(clamp01(r - d + 0.5f) * 256.0f + 0.5f);
}

// Coverage (0..256) of the pixel in column x by a horizontal pill [x0, x1) whose round ends have radius r and
// middle row cy (py: the pixel's middle row).
inline int pill_cover(int x, float py, int x0, int x1, float cy, float r)
{
    float px = (float)x + 0.5f;
    if ((px < (float)x0) || (px > (float)x1) || (x1 <= x0)) {
        return 0;
    }
    float lc = (float)x0 + r;
    float rc = (float)x1 - r;
    if ((px >= lc) && (px <= rc)) {
        float dy = std::fabs(py - cy);
        return (int)(clamp01(r - dy + 0.5f) * 256.0f + 0.5f);
    }
    return disc_cover(px, py, (px < lc) ? lc : rc, cy, r);
}

// ---------- icons (the page's 24 px designs, stroked 2.2 px with round caps) ----------

namespace icon_shapes {

inline float seg_dist(float px, float py, float ax, float ay, float bx, float by)
{
    float vx = bx - ax;
    float vy = by - ay;
    float wx = px - ax;
    float wy = py - ay;
    float l2 = vx * vx + vy * vy;
    float t = (l2 > 0.0f) ? clamp01((wx * vx + wy * vy) / l2) : 0.0f;
    float dx = wx - t * vx;
    float dy = wy - t * vy;
    return std::sqrt(dx * dx + dy * dy);
}

// Distance to an arc of radius r round (cx, cy) from angle a0 to a1 (radians, a0 < a1, y down).
inline float arc_dist(float px, float py, float cx, float cy, float r, float a0, float a1)
{
    float a = std::atan2(py - cy, px - cx);
    if ((a >= a0) && (a <= a1)) {
        float d = std::sqrt((px - cx) * (px - cx) + (py - cy) * (py - cy));
        return std::fabs(d - r);
    }
    float e0x = cx + r * std::cos(a0), e0y = cy + r * std::sin(a0);
    float e1x = cx + r * std::cos(a1), e1y = cy + r * std::sin(a1);
    float d0 = std::sqrt((px - e0x) * (px - e0x) + (py - e0y) * (py - e0y));
    float d1 = std::sqrt((px - e1x) * (px - e1x) + (py - e1y) * (py - e1y));
    return (d0 < d1) ? d0 : d1;
}

inline bool in_polygon(float px, float py, const float *xy, int n)
{
    bool in = false;
    for (int i = 0, j = n - 1; i < n; j = i++) {
        float xi = xy[2 * i], yi = xy[2 * i + 1];
        float xj = xy[2 * j], yj = xy[2 * j + 1];
        if (((yi > py) != (yj > py)) && (px < (xj - xi) * (py - yi) / (yj - yi) + xi)) {
            in = !in;
        }
    }
    return in;
}

constexpr float STROKE = 2.2f;

// In the 24 px design's units, the middle at (0, 0).
inline bool speaker_hit(float x, float y, bool zero)
{
    static const float body[] = {-9.0f, -3.5f, -5.0f, -3.5f, 0.0f, -8.0f, 0.0f, 8.0f, -5.0f, 3.5f, -9.0f, 3.5f};
    if (in_polygon(x, y, body, 6)) {
        return true;
    }
    float hw = STROKE / 2.0f;
    if (zero) {
        return seg_dist(x, y, -10.0f, -9.0f, 10.0f, 9.0f) <= hw;
    }
    return (arc_dist(x, y, 1.0f, 0.0f, 5.0f, -0.9f, 0.9f) <= hw) || (arc_dist(x, y, 1.0f, 0.0f, 9.0f, -0.9f, 0.9f) <= hw);
}

inline bool sun_hit(float x, float y)
{
    if (x * x + y * y <= 4.5f * 4.5f) {
        return true;
    }
    float hw = STROKE / 2.0f;
    for (int i = 0; i < 8; i++) {
        float a = (float)i * 3.14159265f / 4.0f;
        float c = std::cos(a), s = std::sin(a);
        if (seg_dist(x, y, c * 7.5f, s * 7.5f, c * 10.0f, s * 10.0f) <= hw) {
            return true;
        }
    }
    return false;
}

} // namespace icon_shapes

// Draws an icon into an ICON x ICON coverage mask, the design scaled by k, 4 x 4 samples a pixel.
enum class IconKind { SPEAKER, SPEAKER_ZERO, SUN };
inline void raster_icon(IconKind kind, float k, uint8_t *out)
{
    constexpr int SS = 4;
    for (int row = 0; row < ICON; row++) {
        for (int col = 0; col < ICON; col++) {
            int hits = 0;
            for (int sy = 0; sy < SS; sy++) {
                for (int sx = 0; sx < SS; sx++) {
                    float x = ((float)col + ((float)sx + 0.5f) / SS - ICON / 2.0f) / k;
                    float y = ((float)row + ((float)sy + 0.5f) / SS - ICON / 2.0f) / k;
                    bool hit = (kind == IconKind::SUN) ? icon_shapes::sun_hit(x, y)
                               : icon_shapes::speaker_hit(x, y, kind == IconKind::SPEAKER_ZERO);
                    hits += hit ? 1 : 0;
                }
            }
            out[row * ICON + col] = (uint8_t)((hits * 255 + (SS * SS) / 2) / (SS * SS));
        }
    }
}
constexpr float SPEAKER_K = 1.25f;
constexpr float SUN_K = 1.2f;

// ---------- the sheet ----------

// How far the white fill reaches along a track (px from its left end): exactly the share its label shows (an 80 %
// label is a bar 80 % full; the coordinator's rule, 2026-12-04), 0 for a silent volume.
inline int fill_width(int fill_1000)
{
    int f = (fill_1000 < 0) ? 0 : ((fill_1000 > 1000) ? 1000 : fill_1000);
    return (TRACK_W * f + 500) / 1000;
}

// Coverage (0..256) of the fill at column x: a full height pill whose round right end is at the fill's end, cut to
// the track's shape, so a short fill is a sliver in the track's left end and never reaches past its own share.
inline int fill_cover(int x, float py, int fill_w, float cy, float rad)
{
    if (fill_w <= 0) {
        return 0;
    }
    int end = TRACK_X + fill_w;
    int len = (fill_w < TRACK_H) ? TRACK_H : fill_w;
    int f = pill_cover(x, py, end - len, end, cy, rad);
    int t = pill_cover(x, py, TRACK_X, TRACK_X + TRACK_W, cy, rad);
    return (f < t) ? f : t;
}

// The text of a percentage ("64%") into out (at least 5 bytes).
inline void percent_text(int percent, char *out)
{
    int p = (percent < 0) ? 0 : ((percent > 100) ? 100 : percent);
    int n = 0;
    if (p >= 100) {
        out[n++] = '1';
        out[n++] = '0';
        out[n++] = '0';
    } else if (p >= 10) {
        out[n++] = (char)('0' + p / 10);
        out[n++] = (char)('0' + p % 10);
    } else {
        out[n++] = (char)('0' + p);
    }
    out[n++] = '%';
    out[n] = '\0';
}

inline const Glyph *glyph_for(const Art &art, char c)
{
    if ((c >= '0') && (c <= '9')) {
        return &art.digits[c - '0'];
    }
    return (c == '%') ? &art.percent : nullptr;
}

inline int text_width(const Art &art, const char *text)
{
    int w = 0;
    for (const char *p = text; *p != '\0'; p++) {
        const Glyph *g = glyph_for(art, *p);
        w += (g != nullptr) ? g->adv : 0;
    }
    return w;
}

// ---------- the status row ----------

inline int text_index(char c)
{
    for (int i = 0; i < TEXT_NCHARS; i++) {
        if (TEXT_CHARS[i] == c) {
            return i;
        }
    }
    return -1;
}

// The px one glyph moves the pen in an LVGL label: its advance, kerned against the next character of the same label
// ('\0' at the label's end).
inline int advance(const TextFont &font, char c, char next)
{
    int a = text_index(c);
    if (a < 0) {
        return 0;
    }
    int b = text_index(next);
    return font.glyphs[a].adv + ((b >= 0) ? font.kern[a][b] : 0);
}

// The width of one LVGL label's text (the sum of its kerned advances).
inline int label_width(const TextFont &font, const char *text)
{
    int w = 0;
    for (const char *p = text; *p != '\0'; p++) {
        w += advance(font, p[0], p[1]);
    }
    return w;
}

// The launcher's clock: four labels, hour, ":", minute, period, 12 hour without a leading zero ("11", ":", "14",
// " PM", main.cpp's set_clock_12h). minutes: since midnight.
struct ClockText {
    char hour[3] = {};
    char colon[2] = {':', '\0'};
    char minute[3] = {};
    char period[4] = {};
};
inline ClockText clock_text(int minutes)
{
    int m = ((minutes % 1440) + 1440) % 1440;
    int hour = m / 60;
    int h12 = (hour % 12 == 0) ? 12 : hour % 12;
    ClockText t;
    int n = 0;
    if (h12 >= 10) {
        t.hour[n++] = '1';
    }
    t.hour[n++] = (char)('0' + h12 % 10);
    t.hour[n] = '\0';
    t.minute[0] = (char)('0' + (m % 60) / 10);
    t.minute[1] = (char)('0' + (m % 60) % 10);
    t.minute[2] = '\0';
    const char *period = (hour >= 12) ? " PM" : " AM";
    memcpy(t.period, period, 4);
    return t;
}

// The whole clock as one string ("11:14 PM"), at least 9 bytes.
inline void clock_string(int minutes, char *out)
{
    ClockText t = clock_text(minutes);
    out[0] = '\0';
    strcat(out, t.hour);
    strcat(out, t.colon);
    strcat(out, t.minute);
    strcat(out, t.period);
}

// Which of the status bar's battery images shows (Brookesia's setBatteryPercent): the charge icon on USB power, else
// the level, a quarter each (1 to 25 % the first).
inline int battery_image(int percent, bool charging)
{
    if (charging) {
        return 4;
    }
    int i = (percent - 1) / 25;
    return (i < 0) ? 0 : ((i > 3) ? 3 : i);
}

// One status bar image (ARGB8888, white, src x src px, stride bytes a row) scaled to a dst x dst coverage mask from
// its alpha: each output pixel's middle mapped onto the image (pixel i's sample at i) and read between the four
// nearest pixels, which matches the launcher's scaled icon (its USB screenshot) within RGB565's rounding.
inline void scale_alpha(const uint8_t *argb, int src, int stride, int dst, uint8_t *out)
{
    auto alpha = [&](int x, int y) -> float {
        return ((x < 0) || (y < 0) || (x >= src) || (y >= src)) ? 0.0f : (float)argb[(size_t)y * stride + (size_t)x * 4 + 3];
    };
    float k = (float)src / (float)dst;
    for (int oy = 0; oy < dst; oy++) {
        float fy = ((float)oy + 0.5f) * k;
        int y0 = (int)fy;
        float ty = fy - (float)y0;
        for (int ox = 0; ox < dst; ox++) {
            float fx = ((float)ox + 0.5f) * k;
            int x0 = (int)fx;
            float tx = fx - (float)x0;
            float top = alpha(x0, y0) * (1.0f - tx) + alpha(x0 + 1, y0) * tx;
            float bottom = alpha(x0, y0 + 1) * (1.0f - tx) + alpha(x0 + 1, y0 + 1) * tx;
            int v = (int)(top * (1.0f - ty) + bottom * ty + 0.5f);
            out[oy * dst + ox] = (uint8_t)((v > 255) ? 255 : v);
        }
    }
}

// Where the status row's parts go, in the sheet's own rows (the screen's rows when it is open).
struct StatusLayout {
    int clock_x = 0;     // the hour's pen
    int baseline = 0;    // the text's baseline
    int label_x = 0;     // the percentage's pen
    int icon_x = 0;      // the battery icon's left column
    int icon_y = 0;      // its top row
    char label[6] = {};  // "77%"
};
inline StatusLayout status_layout(const PaintState &st, const Art &art)
{
    static const TextFont NO_FONT{};
    const TextFont &font = (art.status_font != nullptr) ? *art.status_font : NO_FONT;
    StatusLayout l;
    l.clock_x = STATUS_SIDE;
    // A one line label is line_h tall, centered on the row; its glyphs sit on the line's baseline.
    l.baseline = STATUS_Y + (STATUS_H - font.line_h) / 2 + font.line_h - font.base_line;
    l.icon_x = SCREEN - STATUS_SIDE - BATTERY_ICON;
    l.icon_y = STATUS_Y + (STATUS_H - BATTERY_ICON) / 2;
    percent_text(st.battery, l.label);
    l.label_x = l.icon_x - STATUS_PAD - label_width(font, l.label);
    return l;
}

// The rows the dim changed in from a to b, below both sheets: [*lo, *hi), empty when *hi <= *lo. The dim covers the
// whole screen under the sheet at one level, so at the same level nothing below both sheets changed, and at another
// level every row below them did.
inline void dim_change(const PaintState &a, const PaintState &b, int *lo, int *hi)
{
    int ea = (a.edge < 0) ? 0 : ((a.edge > SHEET_H) ? SHEET_H : a.edge);
    int eb = (b.edge < 0) ? 0 : ((b.edge > SHEET_H) ? SHEET_H : b.edge);
    *lo = 0;
    *hi = 0;
    if (a.keep == b.keep) {
        return;
    }
    *lo = (ea > eb) ? ea : eb;
    *hi = SCREEN;
}

// How many rows from the top of the sheet's own drawing changed from a to b (the dim left out): the sheet's rows then
// and now when it moved, a slider or the level changed (the corners show the app at the level), only down to the
// status row's bottom when only the time or the battery changed.
inline int sheet_rows(const PaintState &a, const PaintState &b)
{
    PaintState sa = a;
    if (sa == b) {
        return 0;
    }
    sa.clock = b.clock;
    sa.battery = b.battery;
    sa.charging = b.charging;
    sa.battery_label = b.battery_label;
    if (sa == b) {
        int bottom = STATUS_Y + STATUS_H + b.edge - SHEET_H;
        return (bottom < 0) ? 0 : ((bottom > b.edge) ? b.edge : bottom);
    }
    return (b.edge > a.edge) ? b.edge : a.edge;
}

// How many rows from the top must be sent again when the sheet goes from a to b: the sheet's rows that changed
// (sheet_rows) and down to the last row the dim changed in.
inline int repaint_rows(const PaintState &a, const PaintState &b)
{
    int rows = sheet_rows(a, b);
    int lo = 0;
    int hi = 0;
    dim_change(a, b, &lo, &hi);
    return ((hi > lo) && (hi > rows)) ? hi : rows;
}

// How the rows that changed from a to b reach the panel while LVGL owns it (the board's side: control_panel.cpp's
// push). The panel keeps what it was sent, so a static app under the sheet is not sent again:
// - direct_rows: rows [0, direct_rows) are all sheet, with no app pixel in them; the painter draws every pixel of
//   them and they go to the panel with no app pixels read at all.
// - app_y0..app_y1: rows that need the app's pixels, the painter over them: the sheet's bottom SHEET_RADIUS rows (the
//   app shows past its round corners), when it moved up the rows it uncovered, and when the level changed every row
//   below the sheet (dim_change). The board takes them from its copy of the screen as LVGL last sent it
//   (main/lcd_flush.cpp), or has LVGL draw the rows the copy does not hold.
// - dim_y0..dim_y1: the rows the dim changed in, when they lie apart from the first band (kept for a state whose
//   level changed with no move: the band then starts below the sheet).
// A frame at the same level sends nothing below the sheet; a frame at a new level sends every row under it. Without
// with_dim only the sheet's part (its rows, its corners, the rows it uncovered): panel_plan.hpp sends the rest, a
// tick's worth at a time.
// Every boundary is an even row (the CO5300 takes areas of whole row pairs, as the BSP's LVGL rounder sends them).
struct SendPlan {
    int direct_rows = 0;
    int app_y0 = 0;
    int app_y1 = 0;
    int dim_y0 = 0;
    int dim_y1 = 0;

    // The rows that need the app's pixels.
    int app_rows() const
    {
        return ((app_y1 > app_y0) ? app_y1 - app_y0 : 0) + ((dim_y1 > dim_y0) ? dim_y1 - dim_y0 : 0);
    }
    int rows() const
    {
        return ((direct_rows > 0) ? direct_rows : 0) + app_rows();
    }
    bool none() const
    {
        return rows() <= 0;
    }
};
inline SendPlan send_plan(const PaintState &a, const PaintState &b, bool with_dim = true)
{
    SendPlan p;
    if (a == b) {
        return p;
    }
    int rows = sheet_rows(a, b);
    int corner_top = b.edge - SHEET_RADIUS;
    corner_top = (corner_top < 0) ? 0 : (corner_top & ~1);
    if ((a.edge == b.edge) && (a.keep == b.keep)) {
        // A slider or the status row: nothing changes in the bottom rows (the grabber, the corners, the border).
        rows = (rows < corner_top) ? rows : corner_top;
    }
    if (rows > 0) {
        // corner_top is even, so rounding a shorter run up to a row pair stays inside it.
        p.direct_rows = (rows < corner_top) ? ((rows + 1) & ~1) : corner_top;
        if (rows > p.direct_rows) {
            p.app_y0 = p.direct_rows;
            p.app_y1 = (rows + 1) & ~1;
        }
    }
    if (!with_dim) {
        return p;
    }
    int lo = 0;
    int hi = 0;
    dim_change(a, b, &lo, &hi);
    lo &= ~1;
    hi = (hi + 1) & ~1;
    hi = (hi > SCREEN) ? SCREEN : hi;
    if (hi <= lo) {
        return p;
    }
    if (p.app_y1 <= p.app_y0) {
        // No band yet: the dim's rows start where the sheet's own rows end (lo is below both sheets).
        p.app_y0 = (lo > p.direct_rows) ? lo : p.direct_rows;
        p.app_y1 = hi;
    } else if (lo <= p.app_y1) {
        p.app_y1 = (hi > p.app_y1) ? hi : p.app_y1;
    } else {
        p.dim_y0 = lo;
        p.dim_y1 = hi;
    }
    return p;
}

namespace detail {

// One label's glyphs in white over the row r of the strip row dst (dst[0] is column sx), from pen; returns the pen
// after it.
inline int paint_label(uint16_t *dst, int sx, int c0, int c1, int r, int pen, int baseline, const char *text,
                       const TextFont &font)
{
    for (const char *p = text; *p != '\0'; p++) {
        int i = text_index(*p);
        if (i < 0) {
            continue;
        }
        const Glyph *g = &font.glyphs[i];
        int gx = pen + g->ofs_x;
        int gy = baseline - g->ofs_y - g->h;
        int grow = r - gy;
        if ((g->a8 != nullptr) && (grow >= 0) && (grow < g->h)) {
            for (int col = 0; col < g->w; col++) {
                int x = gx + col;
                if ((x < c0) || (x >= c1)) {
                    continue;
                }
                int a = g->a8[grow * g->w + col];
                if (a != 0) {
                    dst[x - sx] = mix(dst[x - sx], COLOR_TEXT, a + (a >> 7));
                }
            }
        }
        pen += advance(font, p[0], p[1]);
    }
    return pen;
}

// The status row's pixels for sheet row r: the clock, the percentage and the battery icon.
inline void paint_status(uint16_t *dst, int sx, int c0, int c1, int r, const PaintState &st, const StatusLayout &l,
                         const ClockText &clock, const Art &art)
{
    if (art.status_font != nullptr) {
        const TextFont &font = *art.status_font;
        int pen = paint_label(dst, sx, c0, c1, r, l.clock_x, l.baseline, clock.hour, font);
        pen = paint_label(dst, sx, c0, c1, r, pen, l.baseline, clock.colon, font);
        pen = paint_label(dst, sx, c0, c1, r, pen, l.baseline, clock.minute, font);
        paint_label(dst, sx, c0, c1, r, pen, l.baseline, clock.period, font);
        if (st.battery_label) {
            paint_label(dst, sx, c0, c1, r, l.label_x, l.baseline, l.label, font);
        }
    }
    const uint8_t *icon = art.battery[battery_image(st.battery, st.charging)];
    int irow = r - l.icon_y;
    if ((icon != nullptr) && (irow >= 0) && (irow < BATTERY_ICON)) {
        for (int col = 0; col < BATTERY_ICON; col++) {
            int x = l.icon_x + col;
            if ((x < c0) || (x >= c1)) {
                continue;
            }
            int a = icon[irow * BATTERY_ICON + col];
            if (a != 0) {
                dst[x - sx] = mix(dst[x - sx], COLOR_TEXT, a + (a >> 7));
            }
        }
    }
}

// One slider row's pixels for screen row y (sheet row r), columns [c0, c1) of the strip row dst (dst[0] is column
// sx). Base: the sheet color; then the track, the fill, the icon and the percentage.
inline void paint_track(uint16_t *dst, int sx, int c0, int c1, int r, int top, int fill_w, const uint8_t *icon,
                        int label_percent, const Art &art)
{
    float py = (float)r + 0.5f;
    float cy = (float)top + TRACK_H / 2.0f;
    float rad = TRACK_H / 2.0f;
    int x0 = (c0 > TRACK_X) ? c0 : TRACK_X;
    int x1 = (c1 < TRACK_X + TRACK_W) ? c1 : TRACK_X + TRACK_W;
    for (int x = x0; x < x1; x++) {
        int ct = pill_cover(x, py, TRACK_X, TRACK_X + TRACK_W, cy, rad);
        if (ct <= 0) {
            continue;
        }
        uint16_t c = mix(COLOR_SURFACE, COLOR_BORDER, ct);
        c = mix(c, COLOR_FILL, fill_cover(x, py, fill_w, cy, rad));
        dst[x - sx] = c;
    }
    // The icon: dark over the white fill, white over the bare track (0 %).
    int ix0 = TRACK_X + ICON_DX - ICON / 2;
    int iy0 = top + TRACK_H / 2 - ICON / 2;
    int irow = r - iy0;
    if ((icon != nullptr) && (irow >= 0) && (irow < ICON)) {
        for (int col = 0; col < ICON; col++) {
            int x = ix0 + col;
            if ((x < c0) || (x >= c1)) {
                continue;
            }
            int a = icon[irow * ICON + col];
            if (a == 0) {
                continue;
            }
            bool on_fill = fill_cover(x, py, fill_w, cy, rad) >= 128;
            uint16_t ink = on_fill ? COLOR_SURFACE : COLOR_TEXT;
            dst[x - sx] = mix(dst[x - sx], ink, a + (a >> 7));
        }
    }
    // The percentage, right aligned, its digits centered on the row: grey over the track, dark over the fill.
    char text[6];
    percent_text(label_percent, text);
    int pen = TRACK_X + TRACK_W - LABEL_RIGHT - text_width(art, text);
    int baseline = top + TRACK_H / 2 + art.cap_h / 2;
    for (const char *p = text; *p != '\0'; p++) {
        const Glyph *g = glyph_for(art, *p);
        if (g == nullptr) {
            continue;
        }
        int gx = pen + g->ofs_x;
        int gy = baseline - g->ofs_y - g->h;
        int grow = r - gy;
        if ((g->a8 != nullptr) && (grow >= 0) && (grow < g->h)) {
            for (int col = 0; col < g->w; col++) {
                int x = gx + col;
                if ((x < c0) || (x >= c1)) {
                    continue;
                }
                int a = g->a8[grow * g->w + col];
                if (a == 0) {
                    continue;
                }
                bool on_fill = fill_cover(x, py, fill_w, cy, rad) >= 128;
                dst[x - sx] = mix(dst[x - sx], on_fill ? COLOR_SURFACE : COLOR_TEXT2, a + (a >> 7));
            }
        }
        pen += g->adv;
    }
}

// The rounded bottom corners and the border: the coverage (0..256) of the sheet and of its border at a pixel.
inline void corner_cover(int x, int r, int *sheet, int *border)
{
    float px = (float)x + 0.5f;
    float py = (float)r + 0.5f;
    float cy = (float)(SHEET_H - SHEET_RADIUS);
    float rad = (float)SHEET_RADIUS;
    bool left = x < SHEET_RADIUS;
    bool right = x >= SCREEN - SHEET_RADIUS;
    if ((r >= SHEET_H - SHEET_RADIUS) && (left || right)) {
        float cx = left ? rad : (float)(SCREEN - SHEET_RADIUS);
        int outer = disc_cover(px, py, cx, cy, rad);
        int inner = disc_cover(px, py, cx, cy, rad - 1.0f);
        *sheet = outer;
        *border = outer - inner;
        return;
    }
    *sheet = 256;
    *border = ((x == 0) || (x == SCREEN - 1) || (r == SHEET_H - 1)) ? 256 : 0;
}

} // namespace detail

// Draws the panel over rows [sy, sy + rows) and columns [sx, sx + sw) of the screen held in px (big endian RGB565,
// sw px a row): the sheet over the rows it covers, the app at st.keep / 32 brightness below it and round its
// corners. Nothing when st is idle.
inline void paint(uint16_t *px, int sx, int sy, int sw, int rows, const PaintState &st, const Art &art)
{
    if (st.idle() || (px == nullptr) || (sw <= 0) || (rows <= 0)) {
        return;
    }
    int edge = (st.edge < 0) ? 0 : ((st.edge > SHEET_H) ? SHEET_H : st.edge);
    int offset = edge - SHEET_H;  // the sheet row r is screen row r + offset
    int c0 = sx;
    int c1 = sx + sw;
    int vol_fill = fill_width(st.volume * 10);
    int bright_fill = fill_width(st.brightness_fill);
    const uint8_t *vol_icon = (st.volume > 0) ? art.speaker : art.speaker_zero;
    StatusLayout status = status_layout(st, art);
    ClockText clock = clock_text(st.clock);
    for (int k = 0; k < rows; k++) {
        int y = sy + k;
        uint16_t *dst = px + (size_t)k * sw;
        if (y >= edge) {
            darken_row(dst, sw, st.keep);
            continue;
        }
        int r = y - offset;
        // The app's pixels where a corner or the border may let it show, kept before the row is drawn over.
        bool corner_row = (r >= SHEET_H - SHEET_RADIUS);
        uint16_t app_left[SHEET_RADIUS];
        uint16_t app_right[SHEET_RADIUS];
        if (corner_row) {
            for (int x = 0; x < SHEET_RADIUS; x++) {
                int il = x - sx;
                int ir = SCREEN - SHEET_RADIUS + x - sx;
                app_left[x] = ((il >= 0) && (il < sw)) ? darken(swap16(dst[il]), st.keep) : 0;
                app_right[x] = ((ir >= 0) && (ir < sw)) ? darken(swap16(dst[ir]), st.keep) : 0;
            }
        }
        // dst holds native pixels while the row is drawn, swapped to the panel's order at the end.
        for (int i = 0; i < sw; i++) {
            dst[i] = COLOR_SURFACE;
        }
        if ((r >= STATUS_Y) && (r < STATUS_Y + STATUS_H)) {
            detail::paint_status(dst, sx, c0, c1, r, st, status, clock, art);
        } else if ((r >= VOLUME_Y) && (r < VOLUME_Y + TRACK_H)) {
            detail::paint_track(dst, sx, c0, c1, r, VOLUME_Y, vol_fill, vol_icon, st.volume, art);
        } else if ((r >= BRIGHTNESS_Y) && (r < BRIGHTNESS_Y + TRACK_H)) {
            detail::paint_track(dst, sx, c0, c1, r, BRIGHTNESS_Y, bright_fill, art.sun, st.brightness, art);
        } else if ((r >= GRABBER_Y) && (r < GRABBER_Y + GRABBER_H)) {
            float py = (float)r + 0.5f;
            int g0 = (c0 > GRABBER_X) ? c0 : GRABBER_X;
            int g1 = (c1 < GRABBER_X + GRABBER_W) ? c1 : GRABBER_X + GRABBER_W;
            for (int x = g0; x < g1; x++) {
                int a = pill_cover(x, py, GRABBER_X, GRABBER_X + GRABBER_W, GRABBER_Y + GRABBER_H / 2.0f,
                                   GRABBER_H / 2.0f);
                dst[x - sx] = mix(COLOR_SURFACE, COLOR_GRABBER, a);
            }
        }
        // The border (left, right and bottom edges and round the corners) and the corners, where the darkened app
        // shows past the sheet's round edge.
        auto edge_px = [&](int x) {
            if ((x < c0) || (x >= c1)) {
                return;
            }
            int sheet = 256;
            int border = 0;
            detail::corner_cover(x, r, &sheet, &border);
            uint16_t c = dst[x - sx];
            if ((border > 0) && (sheet > 0)) {
                c = mix(c, COLOR_BORDER, (border * 256) / sheet);
            }
            if (sheet < 256) {
                uint16_t app = (x < SHEET_RADIUS) ? app_left[x] : app_right[x - (SCREEN - SHEET_RADIUS)];
                c = mix(app, c, sheet);
            }
            dst[x - sx] = c;
        };
        if (corner_row) {
            for (int x = 0; x < SHEET_RADIUS; x++) {
                edge_px(x);
                edge_px(SCREEN - SHEET_RADIUS + x);
            }
        } else {
            edge_px(0);
            edge_px(SCREEN - 1);
        }
        if (r == SHEET_H - 1) {
            int b0 = (c0 > SHEET_RADIUS) ? c0 : SHEET_RADIUS;
            int b1 = (c1 < SCREEN - SHEET_RADIUS) ? c1 : SCREEN - SHEET_RADIUS;
            for (int x = b0; x < b1; x++) {
                dst[x - sx] = COLOR_BORDER;
            }
        }
        for (int i = 0; i < sw; i++) {
            dst[i] = swap16(dst[i]);
        }
    }
}

} // namespace control_panel
