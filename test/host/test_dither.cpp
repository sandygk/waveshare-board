#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include "dither565.hpp"

using namespace esp_brookesia::apps::video;

static int s_failures = 0;

#define CHECK(cond, ...) do { if (!(cond)) { s_failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

struct Codes {
    int r, g, b;
};

// Back from the in memory RGB565_BE word to the three codes.
static Codes codes(uint16_t mem)
{
    uint16_t v = (uint16_t)((mem >> 8) | (mem << 8));
    return {v >> 11, (v >> 5) & 63, v & 31};
}

// The plain conversion the decoder did before: drop the low bits.
static Codes truncated(int r, int g, int b)
{
    return {r >> 3, g >> 2, b >> 3};
}

static std::vector<uint16_t> dither_flat(int r, int g, int b, int w, int h)
{
    std::vector<uint8_t> src((size_t)w * h * 3);
    for (size_t i = 0; i < (size_t)w * h; i++) {
        src[3 * i] = (uint8_t)r;
        src[3 * i + 1] = (uint8_t)g;
        src[3 * i + 2] = (uint8_t)b;
    }
    std::vector<uint16_t> dst((size_t)w * h);
    dither_rows_rgb888_to_565be(src.data(), dst.data(), w, h, 0);
    return dst;
}

static void test_black_white_and_byte_order()
{
    auto black = dither_flat(0, 0, 0, 8, 8);
    auto white = dither_flat(255, 255, 255, 8, 8);
    auto red = dither_flat(255, 0, 0, 8, 8);
    for (int i = 0; i < 64; i++) {
        CHECK(black[i] == 0x0000, "black stays black at %d: %04x", i, black[i]);
        CHECK(white[i] == 0xFFFF, "white stays full white at %d: %04x", i, white[i]);
        // Pure red is 0xF800; big endian puts 0xF8 in the first byte, so the little endian word is 0x00F8.
        CHECK(red[i] == 0x00F8, "pure red in big endian byte order at %d: %04x", i, red[i]);
    }
}

// Over a 4x4 tile the mean code must match the exact level v * max / 255 to within one sixteenth of a
// step, for every input value. The old truncation is off by up to almost a whole step.
static void test_tile_mean_matches_level()
{
    double worst = 0.0;
    double worst_trunc = 0.0;
    for (int v = 0; v < 256; v++) {
        auto px = dither_flat(v, v, v, 4, 4);
        double sum_r = 0, sum_g = 0, sum_b = 0;
        for (uint16_t p : px) {
            Codes c = codes(p);
            sum_r += c.r;
            sum_g += c.g;
            sum_b += c.b;
        }
        double want5 = v * 31.0 / 255.0;
        double want6 = v * 63.0 / 255.0;
        worst = std::fmax(worst, std::fabs(sum_r / 16 - want5));
        worst = std::fmax(worst, std::fabs(sum_g / 16 - want6));
        worst = std::fmax(worst, std::fabs(sum_b / 16 - want5));
        Codes t = truncated(v, v, v);
        worst_trunc = std::fmax(worst_trunc, std::fabs(t.r - want5));
    }
    CHECK(worst <= 1.0 / 16 + 1e-9, "dithered tile mean is off the exact level by %.4f of a step", worst);
    CHECK(worst_trunc > 0.5, "truncation was expected to be off by more than half a step, got %.4f", worst_trunc);
}

// A flat value between two codes uses both codes; one on a code uses only that code.
static void test_pattern_uses_neighbouring_codes()
{
    auto px = dither_flat(100, 100, 100, 4, 4);
    int lo = 100 * 31 / 255;
    bool seen_lo = false;
    bool seen_hi = false;
    for (uint16_t p : px) {
        Codes c = codes(p);
        CHECK((c.r == lo) || (c.r == lo + 1), "red code %d is not %d or %d", c.r, lo, lo + 1);
        seen_lo = seen_lo || (c.r == lo);
        seen_hi = seen_hi || (c.r == lo + 1);
    }
    CHECK(seen_lo && seen_hi, "value 100 between red codes should mix both");
}

// A slow horizontal ramp: with truncation every 8 columns share one code (bands); with dither the 4 row
// average of each column follows the ramp, so neighbouring columns differ by much less than a step.
static void test_ramp_has_no_bands()
{
    const int w = 256;
    const int h = 4;
    std::vector<uint8_t> src((size_t)w * h * 3);
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            uint8_t *p = &src[((size_t)y * w + x) * 3];
            p[0] = p[1] = p[2] = (uint8_t)x;
        }
    }
    std::vector<uint16_t> dst((size_t)w * h);
    dither_rows_rgb888_to_565be(src.data(), dst.data(), w, h, 0);
    double worst = 0.0;
    for (int x0 = 0; x0 + 4 <= w; x0 += 4) {
        double sum = 0;
        for (int y = 0; y < h; y++) {
            for (int x = x0; x < x0 + 4; x++) {
                sum += codes(dst[(size_t)y * w + x]).r;
            }
        }
        double want = 0;
        for (int x = x0; x < x0 + 4; x++) {
            want += x * 31.0 / 255.0;
        }
        worst = std::fmax(worst, std::fabs(sum / 16 - want / 4));
    }
    CHECK(worst < 0.25, "4x4 block means drift from the ramp by %.3f of a step", worst);
}

// The four pixel path and the one pixel path give the same words, for random data, odd widths and
// unaligned buffers, and the pattern follows y0.
static void test_fast_and_slow_paths_agree()
{
    srand(7);
    const int w = 480;
    const int h = 16;
    std::vector<uint8_t> src((size_t)w * h * 3 + 4);
    for (auto &b : src) {
        b = (uint8_t)(rand() & 0xFF);
    }
    std::vector<uint32_t> fast_buf((size_t)w * h / 2 + 2);
    uint16_t *fast = (uint16_t *)fast_buf.data();
    dither_rows_rgb888_to_565be(src.data(), fast, w, h, 3);
    int bad = 0;
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            const uint8_t *s = &src[((size_t)y * w + x) * 3];
            uint16_t want = dither_pixel(s[0], s[1], s[2], dither_threshold(BAYER4[(y + 3) & 3][x & 3]));
            bad += (fast[(size_t)y * w + x] != want);
        }
    }
    CHECK(bad == 0, "%d fast path pixels differ from dither_pixel", bad);

    uint16_t *unaligned = fast + 1;
    dither_rows_rgb888_to_565be(src.data() + 1, unaligned, 101, 3, 0);
    bad = 0;
    for (int y = 0; y < 3; y++) {
        for (int x = 0; x < 101; x++) {
            const uint8_t *s = &src[1 + ((size_t)y * 101 + x) * 3];
            uint16_t want = dither_pixel(s[0], s[1], s[2], dither_threshold(BAYER4[y & 3][x & 3]));
            bad += (unaligned[(size_t)y * 101 + x] != want);
        }
    }
    CHECK(bad == 0, "%d slow path pixels differ from dither_pixel", bad);
}

int main()
{
    test_black_white_and_byte_order();
    test_tile_mean_matches_level();
    test_pattern_uses_neighbouring_codes();
    test_ramp_has_no_bands();
    test_fast_and_slow_paths_agree();
    if (s_failures != 0) {
        printf("%d dither check(s) failed\n", s_failures);
        return 1;
    }
    printf("all dither checks passed\n");
    return 0;
}
