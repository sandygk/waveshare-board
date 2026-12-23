#pragma once

#include <cstdint>
#include "panel_paint.hpp"

// The painter the board runs (control_panel_compose): the same pixels as paint() in panel_paint.hpp, which stays the
// reference, in about a tenth of the time. paint() works out every pixel of the sheet from its shapes each frame
// (three pill coverages a track pixel, two square roots a corner pixel), about 0.26 ms a row on the board, so the
// sheet's 232 rows took about 60 ms a frame while the bus needs 11 ms to send them. Here the shapes that never change
// are read from tables made once at boot (PaintTables, 34 KB of PSRAM), the runs of one color are filled as runs, and
// the rows are written in the panel's byte order as they are drawn. Host tested against paint() for every sheet state
// (test/host/test_control_panel.cpp, test_paint_fast).
namespace control_panel {

constexpr int TRACK_CAP = TRACK_H / 2;  // a track's round end, px

// The tables rely on the sheet's layout: nothing is drawn in the rounded corners' columns, the sliders and the status
// row end above the corners' rows and the grabber is inside them, the tracks' ends are whole half circles.
static_assert(STATUS_Y + STATUS_H <= SHEET_H - SHEET_RADIUS, "the status row ends above the corner rows");
static_assert(VOLUME_Y + TRACK_H <= SHEET_H - SHEET_RADIUS, "the volume track ends above the corner rows");
static_assert(BRIGHTNESS_Y + TRACK_H <= SHEET_H - SHEET_RADIUS, "the brightness track ends above the corner rows");
static_assert((GRABBER_Y >= SHEET_H - SHEET_RADIUS) && (GRABBER_Y + GRABBER_H < SHEET_H),
              "the grabber is in the corner rows, above the bottom border");
static_assert((GRABBER_X >= SHEET_RADIUS) && (GRABBER_X + GRABBER_W <= SCREEN - SHEET_RADIUS),
              "the grabber is clear of the corners' columns");
static_assert((TRACK_H % 2 == 0) && (TRACK_W >= TRACK_H) && (TRACK_X >= 1) && (TRACK_X + TRACK_W <= SCREEN - 1),
              "the tracks are pills inside the side borders");

// What paint() works out from the shapes, made once (make_tables).
struct PaintTables {
    uint16_t track_mid[TRACK_H];              // a track's coverage between its ends, by row of the track
    uint16_t cap_left[TRACK_H][TRACK_CAP];    // its left end: the coverage of its first TRACK_CAP columns
    uint16_t cap_right[TRACK_H][TRACK_CAP];   // its right end
    // The pixels of the ends as most frames have them (panel order): bare (no fill there) and under the fill, and the
    // fill's own round end over the track's middle (the same wherever the fill ends).
    uint16_t left_bare[TRACK_H][TRACK_CAP];
    uint16_t left_full[TRACK_H][TRACK_CAP];
    uint16_t right_bare[TRACK_H][TRACK_CAP];
    uint16_t right_full[TRACK_H][TRACK_CAP];
    uint16_t fill_end[TRACK_H][TRACK_CAP];
    uint16_t corner_cover[SHEET_RADIUS][2 * SHEET_RADIUS];  // the sheet's coverage in the corner rows: the left
                                                            // corner's columns, then the right's
    uint16_t corner_color[SHEET_RADIUS][2 * SHEET_RADIUS];  // the sheet's color there, the border mixed in (native)
    uint16_t grabber[GRABBER_H][GRABBER_W];   // the grabber's pixels (panel order)
};

// The tables from the same functions paint() calls, so they hold the same numbers. Both sliders' tracks share them:
// a pixel's place in the shape (its distance from the track's middle row and ends) is the same in either.
inline void make_tables(PaintTables *t)
{
    float rad = TRACK_H / 2.0f;
    float cy = (float)VOLUME_Y + TRACK_H / 2.0f;
    for (int row = 0; row < TRACK_H; row++) {
        float py = (float)(VOLUME_Y + row) + 0.5f;
        t->track_mid[row] = (uint16_t)pill_cover(TRACK_X + TRACK_W / 2, py, TRACK_X, TRACK_X + TRACK_W, cy, rad);
        for (int i = 0; i < TRACK_CAP; i++) {
            t->cap_left[row][i] = (uint16_t)pill_cover(TRACK_X + i, py, TRACK_X, TRACK_X + TRACK_W, cy, rad);
            t->cap_right[row][i] = (uint16_t)pill_cover(TRACK_X + TRACK_W - TRACK_CAP + i, py, TRACK_X,
                                                        TRACK_X + TRACK_W, cy, rad);
        }
        int mid = t->track_mid[row];
        for (int i = 0; i < TRACK_CAP; i++) {
            int l = t->cap_left[row][i];
            int r = t->cap_right[row][i];
            uint16_t lb = mix(COLOR_SURFACE, COLOR_BORDER, l);
            uint16_t rb = mix(COLOR_SURFACE, COLOR_BORDER, r);
            t->left_bare[row][i] = swap16(lb);
            t->left_full[row][i] = swap16(mix(lb, COLOR_FILL, l));
            t->right_bare[row][i] = swap16(rb);
            t->right_full[row][i] = swap16(mix(rb, COLOR_FILL, r));
            t->fill_end[row][i] = swap16(mix(mix(COLOR_SURFACE, COLOR_BORDER, mid), COLOR_FILL, (r < mid) ? r : mid));
        }
    }
    for (int rr = 0; rr < SHEET_RADIUS; rr++) {
        int r = SHEET_H - SHEET_RADIUS + rr;
        for (int k = 0; k < 2 * SHEET_RADIUS; k++) {
            int x = (k < SHEET_RADIUS) ? k : SCREEN - 2 * SHEET_RADIUS + k;
            int sheet = 256;
            int border = 0;
            detail::corner_cover(x, r, &sheet, &border);
            uint16_t c = COLOR_SURFACE;
            if ((border > 0) && (sheet > 0)) {
                c = mix(c, COLOR_BORDER, (border * 256) / sheet);
            }
            t->corner_cover[rr][k] = (uint16_t)sheet;
            t->corner_color[rr][k] = c;
        }
    }
    for (int gr = 0; gr < GRABBER_H; gr++) {
        float py = (float)(GRABBER_Y + gr) + 0.5f;
        for (int gx = 0; gx < GRABBER_W; gx++) {
            int a = pill_cover(GRABBER_X + gx, py, GRABBER_X, GRABBER_X + GRABBER_W, GRABBER_Y + GRABBER_H / 2.0f,
                               GRABBER_H / 2.0f);
            t->grabber[gr][gx] = swap16(mix(COLOR_SURFACE, COLOR_GRABBER, a));
        }
    }
}

namespace fast {

constexpr uint16_t be(uint16_t v)
{
    return (uint16_t)((v >> 8) | (v << 8));
}
constexpr uint16_t SURFACE_BE = be(COLOR_SURFACE);
constexpr uint16_t BORDER_BE = be(COLOR_BORDER);

// n pixels from p set to v, two a word where p allows (the board's CPU stores a word as fast as a pixel).
typedef uint32_t __attribute__((__may_alias__)) word_alias;
inline void fill_px(uint16_t *p, int n, uint16_t v)
{
    if (n <= 0) {
        return;
    }
    if (((uintptr_t)p & 2u) != 0) {
        *p++ = v;
        n--;
    }
    uint32_t v2 = (uint32_t)v | ((uint32_t)v << 16);
    word_alias *q = (word_alias *)p;
    int pairs = n >> 1;
    for (int i = 0; i < pairs; i++) {
        q[i] = v2;
    }
    if ((n & 1) != 0) {
        p[n - 1] = v;
    }
}

// TRACK_CAP columns from x0 of the strip row set to a table's row, cut to the columns drawn.
inline void copy_run(uint16_t *dst, int sx, int c0, int c1, int x0, const uint16_t *src)
{
    int i0 = (c0 > x0) ? c0 - x0 : 0;
    int i1 = (c1 < x0 + TRACK_CAP) ? c1 - x0 : TRACK_CAP;
    for (int i = i0; i < i1; i++) {
        dst[x0 + i - sx] = src[i];
    }
}

// Columns [x0, x1) of the strip row (dst[0] is column sx), cut to the columns drawn [c0, c1), set to v.
inline void fill_run(uint16_t *dst, int sx, int c0, int c1, int x0, int x1, uint16_t v)
{
    x0 = (x0 > c0) ? x0 : c0;
    x1 = (x1 < c1) ? x1 : c1;
    fill_px(dst + (x0 - sx), x1 - x0, v);
}

// One big endian pixel blended toward a native color.
inline void blend(uint16_t *p, uint16_t color, int a)
{
    *p = swap16(mix(swap16(*p), color, a));
}

// A track's coverage at column x (pill_cover over [TRACK_X, TRACK_X + TRACK_W)), t its row in the track.
inline int track_pill(const PaintTables &tb, int t, int x)
{
    if ((x < TRACK_X) || (x >= TRACK_X + TRACK_W)) {
        return 0;
    }
    if (x < TRACK_X + TRACK_CAP) {
        return tb.cap_left[t][x - TRACK_X];
    }
    if (x >= TRACK_X + TRACK_W - TRACK_CAP) {
        return tb.cap_right[t][x - (TRACK_X + TRACK_W - TRACK_CAP)];
    }
    return tb.track_mid[t];
}

// The fill's pill [a, end) (at least TRACK_H long, so its ends are the track's), before the track cuts it.
inline int fill_pill(const PaintTables &tb, int t, int x, int a, int end)
{
    if ((x < a) || (x >= end)) {
        return 0;
    }
    if (x < a + TRACK_CAP) {
        return tb.cap_left[t][x - a];
    }
    if (x >= end - TRACK_CAP) {
        return tb.cap_right[t][x - (end - TRACK_CAP)];
    }
    return tb.track_mid[t];
}

// fill_cover() from the tables.
struct Fill {
    int w = 0;
    int a = 0;
    int end = 0;
};
inline Fill fill_of(int fill_w)
{
    Fill f;
    f.w = fill_w;
    f.end = TRACK_X + fill_w;
    f.a = f.end - ((fill_w < TRACK_H) ? TRACK_H : fill_w);
    return f;
}
inline int fill_at(const PaintTables &tb, int t, int x, const Fill &f)
{
    if (f.w <= 0) {
        return 0;
    }
    int fc = fill_pill(tb, t, x, f.a, f.end);
    int tc = track_pill(tb, t, x);
    return (fc < tc) ? fc : tc;
}

// paint_label in the panel's byte order.
inline int label(uint16_t *dst, int sx, int c0, int c1, int r, int pen, int baseline, const char *text,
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
            const uint8_t *src = g->a8 + grow * g->w;
            int col0 = (gx < c0) ? c0 - gx : 0;
            int col1 = (gx + g->w > c1) ? c1 - gx : g->w;
            for (int col = col0; col < col1; col++) {
                int a = src[col];
                if (a != 0) {
                    blend(&dst[gx + col - sx], COLOR_TEXT, a + (a >> 7));
                }
            }
        }
        pen += advance(font, p[0], p[1]);
    }
    return pen;
}

// paint_status in the panel's byte order.
inline void status(uint16_t *dst, int sx, int c0, int c1, int r, const PaintState &st, const StatusLayout &l,
                   const ClockText &clock, const Art &art)
{
    if (art.status_font != nullptr) {
        const TextFont &font = *art.status_font;
        int pen = label(dst, sx, c0, c1, r, l.clock_x, l.baseline, clock.hour, font);
        pen = label(dst, sx, c0, c1, r, pen, l.baseline, clock.colon, font);
        pen = label(dst, sx, c0, c1, r, pen, l.baseline, clock.minute, font);
        label(dst, sx, c0, c1, r, pen, l.baseline, clock.period, font);
        if (st.battery_label) {
            label(dst, sx, c0, c1, r, l.label_x, l.baseline, l.label, font);
        }
    }
    const uint8_t *icon = art.battery[battery_image(st.battery, st.charging)];
    int irow = r - l.icon_y;
    if ((icon != nullptr) && (irow >= 0) && (irow < BATTERY_ICON)) {
        const uint8_t *src = icon + irow * BATTERY_ICON;
        int col0 = (l.icon_x < c0) ? c0 - l.icon_x : 0;
        int col1 = (l.icon_x + BATTERY_ICON > c1) ? c1 - l.icon_x : BATTERY_ICON;
        for (int col = col0; col < col1; col++) {
            int a = src[col];
            if (a != 0) {
                blend(&dst[l.icon_x + col - sx], COLOR_TEXT, a + (a >> 7));
            }
        }
    }
}

// paint_track in the panel's byte order, the whole row: the sheet's color, the track's and the fill's middles as runs,
// their round ends from the tables (pixel by pixel only where the fill's end overlaps the track's: below 15 % and
// above 92 %), then the icon and the percentage.
inline void track(uint16_t *dst, int sx, int c0, int c1, int r, int top, int fill_w, const uint8_t *icon,
                  int label_percent, const Art &art, const PaintTables &tb)
{
    int t = r - top;
    int mid = tb.track_mid[t];
    uint16_t bare = mix(COLOR_SURFACE, COLOR_BORDER, mid);
    uint16_t full = mix(bare, COLOR_FILL, mid);
    const int m0 = TRACK_X + TRACK_CAP;
    const int m1 = TRACK_X + TRACK_W - TRACK_CAP;
    Fill f = fill_of(fill_w);
    auto ends = [&](int x0, int x1) {
        x0 = (x0 > c0) ? x0 : c0;
        x0 = (x0 > TRACK_X) ? x0 : TRACK_X;
        x1 = (x1 < c1) ? x1 : c1;
        x1 = (x1 < TRACK_X + TRACK_W) ? x1 : TRACK_X + TRACK_W;
        for (int x = x0; x < x1; x++) {
            uint16_t c = mix(COLOR_SURFACE, COLOR_BORDER, track_pill(tb, t, x));
            dst[x - sx] = swap16(mix(c, COLOR_FILL, fill_at(tb, t, x, f)));
        }
    };
    fill_run(dst, sx, c0, c1, 0, TRACK_X, SURFACE_BE);
    fill_run(dst, sx, c0, c1, TRACK_X + TRACK_W, SCREEN, SURFACE_BE);
    // The left end: bare, under a fill at least as long as the track is high (so its end is the track's), or not.
    if (f.w <= 0) {
        copy_run(dst, sx, c0, c1, TRACK_X, tb.left_bare[t]);
    } else if (f.w >= TRACK_H) {
        copy_run(dst, sx, c0, c1, TRACK_X, tb.left_full[t]);
    } else {
        ends(TRACK_X, m0);
    }
    // The middle: the fill's middle, its round end, the bare track.
    int full_to = (f.w > 0) ? f.end - TRACK_CAP : m0;
    full_to = (full_to < m0) ? m0 : ((full_to > m1) ? m1 : full_to);
    fill_run(dst, sx, c0, c1, m0, full_to, swap16(full));
    if ((f.w >= TRACK_H) && (f.end <= m1)) {
        copy_run(dst, sx, c0, c1, f.end - TRACK_CAP, tb.fill_end[t]);
        fill_run(dst, sx, c0, c1, f.end, m1, swap16(bare));
    } else {
        fill_run(dst, sx, c0, c1, full_to, m1, swap16(bare));
        if (f.w > 0) {
            ends((f.end - TRACK_CAP > m0) ? f.end - TRACK_CAP : m0, (f.end < m1) ? f.end : m1);
        }
    }
    // The right end: bare when the fill stops before it, under the full fill, or not.
    if ((f.w <= 0) || (f.end <= m1)) {
        copy_run(dst, sx, c0, c1, m1, tb.right_bare[t]);
    } else if (f.end == TRACK_X + TRACK_W) {
        copy_run(dst, sx, c0, c1, m1, tb.right_full[t]);
    } else {
        ends(m1, TRACK_X + TRACK_W);
    }
    // The icon: dark over the white fill, white over the bare track (0 %).
    int ix0 = TRACK_X + ICON_DX - ICON / 2;
    int iy0 = top + TRACK_H / 2 - ICON / 2;
    int irow = r - iy0;
    if ((icon != nullptr) && (irow >= 0) && (irow < ICON)) {
        const uint8_t *src = icon + irow * ICON;
        int col0 = (ix0 < c0) ? c0 - ix0 : 0;
        int col1 = (ix0 + ICON > c1) ? c1 - ix0 : ICON;
        for (int col = col0; col < col1; col++) {
            int a = src[col];
            if (a == 0) {
                continue;
            }
            int x = ix0 + col;
            uint16_t ink = (fill_at(tb, t, x, f) >= 128) ? COLOR_SURFACE : COLOR_TEXT;
            blend(&dst[x - sx], ink, a + (a >> 7));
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
            const uint8_t *src = g->a8 + grow * g->w;
            int col0 = (gx < c0) ? c0 - gx : 0;
            int col1 = (gx + g->w > c1) ? c1 - gx : g->w;
            for (int col = col0; col < col1; col++) {
                int a = src[col];
                if (a == 0) {
                    continue;
                }
                int x = gx + col;
                uint16_t ink = (fill_at(tb, t, x, f) >= 128) ? COLOR_SURFACE : COLOR_TEXT2;
                blend(&dst[x - sx], ink, a + (a >> 7));
            }
        }
        pen += g->adv;
    }
}

} // namespace fast

// paint() from the tables: the same arguments and the same pixels. Without tables it is paint().
inline void paint_fast(uint16_t *px, int sx, int sy, int sw, int rows, const PaintState &st, const Art &art,
                       const PaintTables *tables)
{
    if (tables == nullptr) {
        paint(px, sx, sy, sw, rows, st, art);
        return;
    }
    if (st.idle() || (px == nullptr) || (sw <= 0) || (rows <= 0)) {
        return;
    }
    const PaintTables &tb = *tables;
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
        if (r >= SHEET_H - SHEET_RADIUS) {
            // The corner rows: the corners over the darkened app first (they read it), then the rest of the row.
            int rr = r - (SHEET_H - SHEET_RADIUS);
            for (int kc = 0; kc < 2 * SHEET_RADIUS; kc++) {
                int x = (kc < SHEET_RADIUS) ? kc : SCREEN - 2 * SHEET_RADIUS + kc;
                if ((x < c0) || (x >= c1)) {
                    continue;
                }
                uint16_t c = tb.corner_color[rr][kc];
                int cover = tb.corner_cover[rr][kc];
                if (cover < 256) {
                    uint16_t app = swap16(dst[x - sx]);
                    // Half is each field shifted down one, as darken gives it at 16.
                    app = (st.keep == 16) ? (uint16_t)((app >> 1) & 0x7BEFu) : darken(app, st.keep);
                    c = mix(app, c, cover);
                }
                dst[x - sx] = swap16(c);
            }
            fast::fill_run(dst, sx, c0, c1, SHEET_RADIUS, SCREEN - SHEET_RADIUS,
                           (r == SHEET_H - 1) ? fast::BORDER_BE : fast::SURFACE_BE);
            int gr = r - GRABBER_Y;
            if ((gr >= 0) && (gr < GRABBER_H)) {
                int g0 = (c0 > GRABBER_X) ? c0 : GRABBER_X;
                int g1 = (c1 < GRABBER_X + GRABBER_W) ? c1 : GRABBER_X + GRABBER_W;
                for (int x = g0; x < g1; x++) {
                    dst[x - sx] = tb.grabber[gr][x - GRABBER_X];
                }
            }
            continue;
        }
        if ((r >= VOLUME_Y) && (r < VOLUME_Y + TRACK_H)) {
            fast::track(dst, sx, c0, c1, r, VOLUME_Y, vol_fill, vol_icon, st.volume, art, tb);
        } else if ((r >= BRIGHTNESS_Y) && (r < BRIGHTNESS_Y + TRACK_H)) {
            fast::track(dst, sx, c0, c1, r, BRIGHTNESS_Y, bright_fill, art.sun, st.brightness, art, tb);
        } else {
            fast::fill_px(dst, sw, fast::SURFACE_BE);
            if ((r >= STATUS_Y) && (r < STATUS_Y + STATUS_H)) {
                fast::status(dst, sx, c0, c1, r, st, status, clock, art);
            }
        }
        // The side borders.
        if ((c0 <= 0) && (c1 > 0)) {
            dst[0 - sx] = fast::BORDER_BE;
        }
        if ((c0 <= SCREEN - 1) && (c1 > SCREEN - 1)) {
            dst[SCREEN - 1 - sx] = fast::BORDER_BE;
        }
    }
}

// paint_fast over rows whose app pixels are read from src (sw px a row, the screen copy in PSRAM) and written into px:
// the same pixels as copying src into px and painting it, with the rows under the sheet darkened on their way (one
// pass over them, not a copy and then a second pass).
inline void paint_fast_from(uint16_t *px, const uint16_t *src, int sx, int sy, int sw, int rows, const PaintState &st,
                            const Art &art, const PaintTables *tables)
{
    if ((px == nullptr) || (src == nullptr) || (sw <= 0) || (rows <= 0)) {
        return;
    }
    if (st.idle()) {
        memcpy(px, src, (size_t)sw * rows * sizeof(uint16_t));
        return;
    }
    int edge = (st.edge < 0) ? 0 : ((st.edge > SHEET_H) ? SHEET_H : st.edge);
    int sheet = edge - sy;
    sheet = (sheet < 0) ? 0 : ((sheet > rows) ? rows : sheet);
    if (sheet > 0) {
        // The sheet's rows here read the app only round its corners: the copy first, the sheet over it.
        memcpy(px, src, (size_t)sw * sheet * sizeof(uint16_t));
        paint_fast(px, sx, sy, sw, sheet, st, art, tables);
    }
    for (int k = sheet; k < rows; k++) {
        darken_row_from(px + (size_t)k * sw, src + (size_t)k * sw, sw, st.keep);
    }
}

} // namespace control_panel
