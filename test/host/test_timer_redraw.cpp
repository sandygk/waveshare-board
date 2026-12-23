// The Timer's per second redraw: the faster ring and digits drawing gives exactly the pixels the first
// version drew (checksums taken from that version, commit 3824c80), the row by row column blur matches
// the column walk, and the redraw plan picks the right pictures.
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <zlib.h>
#include "lvgl.h"
#include "pin_icon.hpp"
#include "timer_draw.hpp"
#include "timer_layout.hpp"
#ifndef OLD_DRAWING
#include "timer_redraw.hpp"
#endif

using namespace esp_brookesia::apps::timer;

extern "C" const lv_font_t timer_font_digits_144;

static int s_failures = 0;

#define CHECK(cond, ...) do { if (!(cond)) { s_failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

struct Pic {
    std::vector<uint16_t> color;
    std::vector<uint8_t> alpha;
    std::vector<uint16_t> span;
    Canvas cv;

    Pic(int x, int y, int w, int h, int alpha_max) : color((size_t)w * h, 0xAAAA), alpha((size_t)w * h, 0x55), span((size_t)h * 2, 7)
    {
        cv.x = x;
        cv.y = y;
        cv.w = w;
        cv.h = h;
        cv.color = color.data();
        cv.alpha = alpha.data();
        cv.span = span.data();
        cv.alpha_max = alpha_max;
    }
};

static uint64_t fnv(uint64_t h, const void *data, size_t n)
{
    const uint8_t *p = (const uint8_t *)data;
    for (size_t i = 0; i < n; i++) {
        h = (h ^ p[i]) * 1099511628211ull;
    }
    return h;
}

static uint64_t hash_pic(uint64_t h, const Pic &p)
{
    h = fnv(h, p.color.data(), p.color.size() * sizeof(uint16_t));
    h = fnv(h, p.alpha.data(), p.alpha.size());
    return fnv(h, p.span.data(), p.span.size() * sizeof(uint16_t));
}

static bool font_lookup(void *ctx, char c, GlyphBitmap *out)
{
    (void)ctx;
    if ((c < '0') || (c > ':')) {
        return false;
    }
    const lv_font_fmt_txt_dsc_t *fd = (const lv_font_fmt_txt_dsc_t *)timer_font_digits_144.dsc;
    const lv_font_fmt_txt_glyph_dsc_t &gd = fd->glyph_dsc[c - '0' + 1];
    out->adv_16 = (int)gd.adv_w;
    out->box_w = gd.box_w;
    out->box_h = gd.box_h;
    out->ofs_x = gd.ofs_x;
    out->ofs_y = gd.ofs_y;
    out->bits = fd->glyph_bitmap + gd.bitmap_index;
    return true;
}

static uint64_t ring_hash(const RingStyle &st)
{
    uint64_t h = 1469598103934665603ull;
    std::vector<float> fractions = {0.0f, 0.0001f, 0.0005f, 0.25f, 0.4999f, 0.5f, 0.9994f, 0.9995f, 1.0f};
    for (int k = 1; k < 97; k++) {
        fractions.push_back(k / 97.0f);
    }
    for (float f : fractions) {
        for (int i = 0; i < RING_STRIPS; i++) {
            Rect r = ring_strip(i);
            Pic p(r.x, r.y, r.w, r.h, 32);
            draw_ring(p.cv, RingGeometry{}, st, f);
            h = hash_pic(h, p);
        }
    }
    return h;
}

static uint64_t digits_hash(int alpha_max)
{
    const char *texts[] = {"0:00", "0:01", "0:59", "1:00", "4:07", "9:59", "10:00", "12:34", "59:59", "88:88", "99:59"};
    uint64_t h = 1469598103934665603ull;
    std::vector<uint16_t> tmp(DIGITS_W);
    for (const char *t : texts) {
        Pic p(DIGITS_X, DIGITS_Y, DIGITS_W, DIGITS_H, alpha_max);
        if (alpha_max == 255) {
            p.cv.span = nullptr;
            std::fill(p.span.begin(), p.span.end(), 0);
        }
        draw_text_with_shadow(p.cv, t, font_lookup, nullptr, DIGITS_BASELINE, TextShadow{}, tmp.data());
        h = hash_pic(h, p);
    }
    return h;
}

struct Golden {
    const char *what;
    uint64_t got;
    uint64_t want;
};

static void test_same_pixels()
{
    RingStyle running = ring_style_normal();
    running.start_tick = true;
    Golden cases[] = {
        {"ring, set and paused", ring_hash(ring_style_normal()), 0xbe23dadc79b34d97ull},
        {"ring, running with the 12 o'clock mark", ring_hash(running), 0xdcd575922c11ec0full},
        {"ring, ringing with the glow", ring_hash(ring_style_ringing()), 0x35e69036ad3493beull},
        {"digits over the video (alpha 0..32, spans)", digits_hash(32), 0xe060c5250a5a99c9ull},
        {"digits on black (LVGL, alpha 0..255)", digits_hash(255), 0x88b822385011a6b4ull},
    };
#ifdef OLD_DRAWING
    for (const Golden &g : cases) {
        printf("%s: 0x%016llxull\n", g.what, (unsigned long long)g.got);
    }
#else
    for (const Golden &g : cases) {
        CHECK(g.got == g.want, "%s: checksum 0x%016llx, the first version drew 0x%016llx", g.what,
              (unsigned long long)g.got, (unsigned long long)g.want);
    }
    printf("ok   the faster ring and digits drawing gives the same pixels as the first version\n");
#endif
}

#ifndef OLD_DRAWING

static void test_column_blur_matches()
{
    srand(7);
    const int sizes[][2] = {{1, 1}, {5, 3}, {17, 40}, {33, 20}, {398, 133}, {16, 7}};
    for (auto &sz : sizes) {
        int w = sz[0];
        int h = sz[1];
        for (int r = 0; r <= 8; r++) {
            std::vector<uint16_t> a((size_t)w * h);
            for (auto &v : a) {
                v = (uint16_t)((rand() % 3 == 0) ? 0 : rand() % 256);
            }
            std::vector<uint16_t> b = a;
            std::vector<uint16_t> tmp((size_t)std::max(w, h));
            for (int x = 0; x < w; x++) {
                box_blur_line(a.data() + x, h, w, r, tmp.data());
            }
            box_blur_columns(b.data(), w, 0, w, 0, h, r);
            CHECK(a == b, "%dx%d radius %d: the row by row blur differs from the column walk", w, h, r);
        }
    }
    // A sub box: only those columns and rows change.
    std::vector<uint16_t> a(40 * 30, 0);
    for (int y = 10; y < 20; y++) {
        for (int x = 12; x < 25; x++) {
            a[(size_t)y * 40 + x] = 200;
        }
    }
    std::vector<uint16_t> b = a;
    std::vector<uint16_t> tmp(40);
    for (int x = 0; x < 40; x++) {
        box_blur_line(a.data() + x, 30, 40, 3, tmp.data());
    }
    box_blur_columns(b.data(), 40, 9, 28, 7, 23, 3);
    CHECK(a == b, "a box with room for the spread blurs like the whole plane");
    printf("ok   the row by row column blur matches the column walk, also on a box\n");
}

static void test_next_change()
{
    CHECK(ms_to_next_second(5000) == 1000, "5.000 s shows 5 until 4.000, got %lld", (long long)ms_to_next_second(5000));
    CHECK(ms_to_next_second(4001) == 1, "4.001 s shows 5 until 4.000, got %lld", (long long)ms_to_next_second(4001));
    CHECK(ms_to_next_second(3500) == 500, "3.500 s shows 4 until 3.000, got %lld", (long long)ms_to_next_second(3500));
    CHECK(ms_to_next_second(1) == 1, "the last ms, got %lld", (long long)ms_to_next_second(1));
    CHECK(ms_to_next_second(0) < 0, "0:00 never changes again, got %lld", (long long)ms_to_next_second(0));
    for (int64_t left = 1; left < 5000; left += 37) {
        int64_t d = ms_to_next_second(left);
        CHECK((display_seconds(left - d) == display_seconds(left) - 1) && (display_seconds(left - d + 1) == display_seconds(left)),
              "%lld ms left: the shown second changes after exactly %lld ms", (long long)left, (long long)d);
    }
    printf("ok   the time to the next shown second\n");
}

static void test_plan()
{
    Scene a;
    a.seconds = 300;
    a.look = 2;
    a.fraction = 0.5f;
    a.buttons = 1;
    a.shown = 1;
    Scene b = a;
    RingGeometry g;
    RingStyle st = ring_style_normal();
    CHECK(plan_redraw(a, b, true, g, st).mask == ((1u << RING_STRIPS) - 1) + PLAN_DIGITS + PLAN_BUTTONS + PLAN_PIN +
          PLAN_HEART, "forced: everything (no pill before the first mode change)");
    CHECK(PLAN_PILL == (PLAN_HEART << 1), "no badge picture between the heart's and the pill's bits");
    Scene c = b;
    c.pill = 1;
    CHECK((plan_redraw(a, c, true, g, st).mask & PLAN_PILL) != 0, "forced with a pill shown: the pill too");
    CHECK(plan_redraw(a, b, true, g, st).set_shown, "forced: the buttons' visibility too");
    CHECK(plan_redraw(a, b, false, g, st).mask == 0 && !plan_redraw(a, b, false, g, st).set_shown,
          "nothing changed: nothing");
    b.seconds = 299;
    b.fraction = 0.5f + 1.0f / 600.0f;
    RedrawPlan p = plan_redraw(a, b, false, g, st);
    CHECK(p.mask == (PLAN_DIGITS | 0x4u), "a second at half way: the digits and the bottom strip, got 0x%x", p.mask);
    b = a;
    b.buttons = 0;
    CHECK(plan_redraw(a, b, false, g, st).mask == PLAN_BUTTONS, "pause to play: only the buttons are drawn");
    b = a;
    b.shown = 0;
    p = plan_redraw(a, b, false, g, st);
    CHECK(p.mask == 0 && p.set_shown, "hiding the buttons draws nothing, got 0x%x", p.mask);
    p = plan_redraw(b, a, false, g, st);
    CHECK(p.mask == 0 && p.set_shown, "showing them (a touch) draws nothing either, got 0x%x", p.mask);
    b = a;
    b.look = 1;
    CHECK(plan_redraw(a, b, false, g, st).mask == (1u << RING_STRIPS) - 1, "a new ring look: every strip");
    printf("ok   the redraw plan picks the digits, the strips at the moving end and the buttons' icon; showing "
           "the buttons draws nothing\n");
}

// A PNG of rows x w RGB pixels, for looking at a drawing.
static bool write_png(const std::string &path, int w, int h, const std::vector<uint8_t> &rgb)
{
    std::vector<uint8_t> raw;
    raw.reserve((size_t)h * (w * 3 + 1));
    for (int y = 0; y < h; y++) {
        raw.push_back(0);
        raw.insert(raw.end(), rgb.begin() + (size_t)y * w * 3, rgb.begin() + (size_t)(y + 1) * w * 3);
    }
    uLongf zlen = compressBound(raw.size());
    std::vector<uint8_t> z(zlen);
    if (compress2(z.data(), &zlen, raw.data(), raw.size(), 9) != Z_OK) {
        return false;
    }
    z.resize(zlen);
    FILE *f = fopen(path.c_str(), "wb");
    if (f == nullptr) {
        return false;
    }
    auto be32 = [](std::vector<uint8_t> &v, uint32_t x) {
        v.push_back(x >> 24);
        v.push_back(x >> 16);
        v.push_back(x >> 8);
        v.push_back(x);
    };
    auto chunk = [&](const char *type, const std::vector<uint8_t> &data) {
        std::vector<uint8_t> c;
        be32(c, (uint32_t)data.size());
        c.insert(c.end(), type, type + 4);
        c.insert(c.end(), data.begin(), data.end());
        be32(c, (uint32_t)crc32(0, c.data() + 4, (uInt)(c.size() - 4)));
        fwrite(c.data(), 1, c.size(), f);
    };
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    fwrite(sig, 1, 8, f);
    std::vector<uint8_t> ihdr;
    be32(ihdr, (uint32_t)w);
    be32(ihdr, (uint32_t)h);
    ihdr.insert(ihdr.end(), {8, 2, 0, 0, 0});
    chunk("IHDR", ihdr);
    chunk("IDAT", z);
    chunk("IEND", {});
    return fclose(f) == 0;
}

static int pic_a(const Pic &p, int x, int y)
{
    return p.alpha[(size_t)y * p.cv.w + x];
}

static int pic_gray(const Pic &p, int x, int y)  // 0..255 from the green channel
{
    return ((p.color[(size_t)y * p.cv.w + x] >> 5) & 0x3F) * 255 / 63;
}

// The panel's visible edge in the top left corner (from test_timer.cpp): for rows 0, 4, 8, ... the first
// visible x.
static const float VISIBLE_X[] = {95.4f, 53.5f, 42.4f, 34.8f, 28.8f, 23.9f, 19.8f, 16.5f, 13.6f, 11.1f, 9.1f, 7.3f,
                                  5.8f, 4.5f, 3.4f, 2.5f, 1.8f, 1.2f, 0.8f, 0.5f, 0.2f, 0.1f, 0.0f, 0.0f};
constexpr int PIN_BAND = SCREEN / 3;

// The pin band of timer_controls.png, from row y0 (unscaled) of the w wide RGB picture.
static void draw_pin_band(std::vector<uint8_t> &rgb, int w, int y0, int scale)
{
    namespace ae = esp_brookesia::apps::aerials;
    for (int part = 0; part < 3; part++) {
        bool filled = (part == 1);
        RingStyle st = (part == 1) ? ring_style_ringing() : ring_style_normal();
        Pic ring(0, 0, PIN_BAND, PIN_BAND, 255);
        ring.cv.span = nullptr;
        ring.cv.clear();
        draw_ring(ring.cv, RingGeometry{}, st, (part == 1) ? 1.0f : 0.35f);
        std::vector<int> pg(ae::PIN_PIC * ae::PIN_PIC, 0);
        std::vector<int> pa(ae::PIN_PIC * ae::PIN_PIC, 0);
        ae::draw_pin_icon(filled, [&](int c, int r, int g, int a) {
            pg[(size_t)r * ae::PIN_PIC + c] = g;
            pa[(size_t)r * ae::PIN_PIC + c] = a;
        });
        HitZone z = pin_zone();
        for (int y = 0; y < PIN_BAND; y++) {
            for (int x = 0; x < PIN_BAND; x++) {
                float r = 70, gg = 96, bl = 128;  // a mid sky
                if ((part == 2) && (x >= z.x0) && (x < z.x1) && (y >= z.y0) && (y < z.y1)) {
                    r = 40;
                    gg = 70;
                    bl = 120;
                }
                float a = pic_a(ring, x, y) / 255.0f;
                float v = (float)pic_gray(ring, x, y);
                r = r * (1 - a) + v * a;
                gg = gg * (1 - a) + v * a;
                bl = bl * (1 - a) + v * a;
                int px = x - PIN_PIC_X;
                int py = y - PIN_PIC_Y;
                if ((px >= 0) && (px < ae::PIN_PIC) && (py >= 0) && (py < ae::PIN_PIC)) {
                    float pa1 = pa[(size_t)py * ae::PIN_PIC + px] / 255.0f;
                    float pv = (float)pg[(size_t)py * ae::PIN_PIC + px];
                    r = r * (1 - pa1) + pv * pa1;
                    gg = gg * (1 - pa1) + pv * pa1;
                    bl = bl * (1 - pa1) + pv * pa1;
                }
                int i = y / 4;
                float edge = (i < (int)(sizeof(VISIBLE_X) / sizeof(VISIBLE_X[0]))) ? VISIBLE_X[i] : 0.0f;
                if (x + 0.5f < edge) {
                    r = gg = bl = 0;  // hidden by the glass's round corner
                }
                for (int sy = 0; sy < scale; sy++) {
                    for (int sx = 0; sx < scale; sx++) {
                        size_t o = (((size_t)((y0 + y) * scale + sy)) * w + ((part * PIN_BAND + x) * scale + sx)) * 3;
                        rgb[o] = (uint8_t)(r + 0.5f);
                        rgb[o + 1] = (uint8_t)(gg + 0.5f);
                        rgb[o + 2] = (uint8_t)(bl + 0.5f);
                    }
                }
            }
        }
    }
}

// The controls row ‹ − play + › as the app draws it (LVGL format, alpha 0..255), with play and with pause:
// every icon is drawn at its target's center, − and + are full white, the chevrons muted, and − and + come out
// the same in both looks. With a folder given, also saves timer_controls.png there: the row over a dark
// background at 2x, with play, with pause, and with the touch targets tinted; under it the screen's top left
// corner three times (PIN_BAND px square each): the pin outlined over the ring, filled over the ringing ring,
// and its touch target tinted, with the glass's round corner in black.
static void test_controls_row(const char *out_dir)
{
    ButtonsGeom g = buttons_geom();
    Pic play(BTN_PIC_X, BTN_PIC_Y, BTN_PIC_W, BTN_PIC_H, 255);
    Pic pause(BTN_PIC_X, BTN_PIC_Y, BTN_PIC_W, BTN_PIC_H, 255);
    play.cv.span = nullptr;
    pause.cv.span = nullptr;
    ButtonsLook look;
    draw_buttons(play.cv, g, look);
    look.pause_icon = true;
    draw_buttons(pause.cv, g, look);
    int cy = BTN_PIC_H / 2;
    for (const Pic *p : {&play, &pause}) {
        const char *which = (p == &play) ? "play" : "pause";
        int prev_tip = (int)(g.cx_prev - BTN_CHEV_W / 2) + 1;
        int next_tip = (int)(g.cx_next + BTN_CHEV_W / 2) - 2;
        CHECK(pic_a(*p, prev_tip, cy) > 100 && pic_gray(*p, prev_tip, cy) < 200, "%s: ‹ drawn and muted", which);
        CHECK(pic_a(*p, next_tip, cy) > 100 && pic_gray(*p, next_tip, cy) < 200, "%s: › drawn and muted", which);
        CHECK(pic_a(*p, (int)g.cx_minus, cy) == 255 && pic_gray(*p, (int)g.cx_minus, cy) >= 250, "%s: − full white", which);
        CHECK(pic_a(*p, (int)g.cx_plus, cy - 8) == 255 && pic_gray(*p, (int)g.cx_plus, cy - 8) >= 250,
              "%s: + full white with its upright", which);
    }
    CHECK(pic_a(play, (int)g.cx_mid + 13, cy) == 255, "play: the triangle's tip");
    CHECK(pic_a(pause, (int)g.cx_mid + 6, cy) == 255 && pic_a(pause, (int)g.cx_mid - 6, cy) == 255, "pause: two bars");
    int diff = 0;
    for (int y = 0; y < BTN_PIC_H; y++) {
        for (int x = 0; x < BTN_PIC_W; x++) {
            bool near_mid = std::abs(x - (int)g.cx_mid) < 30;
            if (!near_mid && (play.alpha[(size_t)y * BTN_PIC_W + x] != pause.alpha[(size_t)y * BTN_PIC_W + x])) {
                diff++;
            }
        }
    }
    CHECK(diff == 0, "play to pause changes only the middle icon, %d other pixels differ", diff);
    printf("ok   the controls row draws ‹ − play + ›, and − and + stay the same through play and pause\n");

    if (out_dir == nullptr) {
        return;
    }
    const int scale = 2;
    const int band = BTN_PIC_H;
    const int w = SCREEN * scale;
    const int h = (3 * band + PIN_BAND) * scale;
    std::vector<uint8_t> rgb((size_t)w * h * 3);
    for (int by = 0; by < 3 * band; by++) {
        int b = by / band;
        int py = by % band;
        const Pic &p = (b == 1) ? pause : play;
        for (int bx = 0; bx < SCREEN; bx++) {
            float r = 22, gg = 26, bl = 32;  // a dark background
            if (b == 2) {
                Button hit = button_at(bx, BTN_PIC_Y + py);
                if (hit != Button::NONE) {
                    bool odd = ((int)hit % 2) == 1;
                    r = odd ? 40 : 30;
                    gg = odd ? 70 : 50;
                    bl = odd ? 120 : 90;
                }
            }
            int px = bx - BTN_PIC_X;
            if ((px >= 0) && (px < BTN_PIC_W)) {
                float a = pic_a(p, px, py) / 255.0f;
                float v = (float)pic_gray(p, px, py);
                r = r * (1 - a) + v * a;
                gg = gg * (1 - a) + v * a;
                bl = bl * (1 - a) + v * a;
            }
            for (int sy = 0; sy < scale; sy++) {
                for (int sx = 0; sx < scale; sx++) {
                    uint8_t *o = &rgb[(((size_t)(by * scale + sy)) * w + (bx * scale + sx)) * 3];
                    o[0] = (uint8_t)(r + 0.5f);
                    o[1] = (uint8_t)(gg + 0.5f);
                    o[2] = (uint8_t)(bl + 0.5f);
                }
            }
        }
    }
    draw_pin_band(rgb, w, 3 * band, scale);
    std::string path = std::string(out_dir) + "/timer_controls.png";
    CHECK(write_png(path, w, h, rgb), "wrote %s", path.c_str());
    printf("     saved %s\n", path.c_str());
}

#endif

int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    test_same_pixels();
#ifndef OLD_DRAWING
    test_column_blur_matches();
    test_next_change();
    test_plan();
    test_controls_row((argc > 1) ? argv[1] : nullptr);
#endif
    if (s_failures != 0) {
        printf("%d check(s) failed\n", s_failures);
        return 1;
    }
    return 0;
}
