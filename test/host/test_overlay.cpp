#include <cstdio>
#include <cstring>
#include <vector>
#include "overlay_blend.hpp"

using namespace esp_brookesia::apps::video;

static int s_failures = 0;

#define CHECK(cond, ...) do { if (!(cond)) { s_failures++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void test_mix_endpoints_and_no_overflow()
{
    int bad = 0;
    const uint16_t samples[] = {0x0000, 0xFFFF, 0xF800, 0x07E0, 0x001F, 0x1234, 0xABCD, 0x8410};
    for (uint16_t v : samples) {
        for (uint16_t c : samples) {
            if (mix565(v, c, 0) != v || mix565(v, c, 32) != c) {
                bad++;
            }
            for (int a = 0; a <= 32; a++) {
                uint16_t m = mix565(v, c, a);
                int channels[3][3] = {{v >> 11, c >> 11, m >> 11}, {(v >> 5) & 63, (c >> 5) & 63, (m >> 5) & 63},
                    {v & 31, c & 31, m & 31}};
                for (auto &ch : channels) {
                    int lo = ch[0] < ch[1] ? ch[0] : ch[1];
                    int hi = ch[0] < ch[1] ? ch[1] : ch[0];
                    if (ch[2] < lo || ch[2] > hi) {
                        bad++;
                    }
                }
            }
        }
    }
    CHECK(bad == 0, "%d mixes outside their inputs", bad);
    CHECK(mix565(0x0000, 0xFFFF, 16) == 0x7BEF, "half white over black: 0x%04X", mix565(0x0000, 0xFFFF, 16));
    printf("ok   mix: alpha 0 keeps the video, 32 gives the color, every channel stays between the two\n");
}

static void test_darken_is_big_endian()
{
    uint16_t px[3] = {swap16(0xFFFF), swap16(0xF800), swap16(0x1234)};
    darken_be(px, 3, 32);
    CHECK(px[0] == swap16(0xFFFF), "keep 32 must not change pixels");
    darken_be(px, 3, 16);
    CHECK(swap16(px[0]) == 0x7BEF, "white at half: 0x%04X", swap16(px[0]));
    CHECK(swap16(px[1]) == 0x7800, "red at half: 0x%04X", swap16(px[1]));
    darken_be(px, 3, 0);
    CHECK(px[0] == 0 && px[1] == 0 && px[2] == 0, "keep 0 gives black");
    printf("ok   darken works on big endian pixels\n");
}

static void test_convert_and_blend_with_clipping()
{
    const int w = 6;
    const int h = 3;
    std::vector<uint8_t> argb(w * h * 4, 0);
    // Row 1, columns 2 and 3: opaque white; column 4: half transparent red.
    auto set = [&](int x, int y, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
        uint8_t *p = &argb[(y * w + x) * 4];
        p[0] = b;
        p[1] = g;
        p[2] = r;
        p[3] = a;
    };
    set(2, 1, 255, 255, 255, 255);
    set(3, 1, 255, 255, 255, 255);
    set(4, 1, 255, 0, 0, 128);
    std::vector<uint16_t> color(w * h);
    std::vector<uint8_t> alpha(w * h);
    std::vector<uint16_t> span(2 * h);
    OverlayImage img;
    img.x = 10;
    img.y = 20;
    img.w = w;
    img.h = h;
    img.color = color.data();
    img.alpha = alpha.data();
    img.span = span.data();
    overlay_from_argb8888(argb.data(), w * 4, &img);
    CHECK(span[0] == 0 && span[1] == 0, "empty row 0 has an empty span");
    CHECK(span[2] == 2 && span[3] == 5, "row 1 span %u..%u, want 2..5", span[2], span[3]);
    CHECK(alpha[1 * w + 4] == 16, "half alpha is 16, got %u", alpha[1 * w + 4]);

    // A strip of screen rows 19..22, columns 0..13 (cuts the image's last column off).
    const int sw = 14;
    const int sy = 19;
    const int rows = 4;
    std::vector<uint16_t> strip(sw * rows, swap16(0x0000));
    blend_be(strip.data(), 0, sy, sw, rows, img, 32);
    auto at = [&](int x, int y) {
        return swap16(strip[(y - sy) * sw + x]);
    };
    CHECK(at(12, 21) == 0xFFFF && at(13, 21) == 0xFFFF, "white pixels land at x 12, 13 of row 21");
    CHECK(at(11, 21) == 0x0000, "left of the span stays black");
    CHECK(at(12, 20) == 0x0000 && at(12, 22) == 0x0000, "other rows stay black");

    std::vector<uint16_t> wide(20 * rows, swap16(0x0000));
    blend_be(wide.data(), 0, sy, 20, rows, img, 32);
    CHECK(swap16(wide[(21 - sy) * 20 + 14]) == 0x7800, "half red over black: 0x%04X", swap16(wide[(21 - sy) * 20 + 14]));

    std::vector<uint16_t> faded(sw * rows, swap16(0x0000));
    blend_be(faded.data(), 0, sy, sw, rows, img, 16);
    CHECK(swap16(faded[(21 - sy) * sw + 12]) == 0x7BEF, "fade 16 gives half white: 0x%04X", swap16(faded[(21 - sy) * sw + 12]));
    std::vector<uint16_t> none(sw * rows, swap16(0x1111));
    blend_be(none.data(), 0, sy, sw, rows, img, 0);
    CHECK(none[(21 - sy) * sw + 12] == swap16(0x1111), "fade 0 draws nothing");

    std::vector<uint16_t> below(sw * 2, swap16(0x2222));
    blend_be(below.data(), 0, 30, sw, 2, img, 32);
    CHECK(below[0] == swap16(0x2222), "a strip below the image is untouched");
    printf("ok   overlay: ARGB8888 to RGB565 and alpha, spans, clipping to the strip, fades\n");
}

// A slot keeps its block for the next picture that fits (the clock redrawn each minute): a smaller
// picture laid out in a block made for a bigger one draws exactly like one in a block of its own size.
static void test_smaller_picture_in_a_reused_block()
{
    const int big_w = 12;
    const int big_h = 9;
    const int w = 7;
    const int h = 5;
    CHECK(overlay_block_bytes(w, h) <= overlay_block_bytes(big_w, big_h), "the smaller picture does not fit");
    CHECK(overlay_block_bytes(w, h) == (size_t)w * h * 3 + (size_t)h * 4, "block bytes %zu", overlay_block_bytes(w, h));
    std::vector<uint8_t> argb(w * h * 4);
    for (size_t i = 0; i < argb.size(); i++) {
        argb[i] = (uint8_t)(i * 37 + 11);
    }
    std::vector<uint8_t> reused(overlay_block_bytes(big_w, big_h), 0xA5);
    std::vector<uint8_t> exact(overlay_block_bytes(w, h), 0x00);
    OverlayImage first = overlay_layout(reused.data(), 1, 2, big_w, big_h);
    std::vector<uint8_t> big_argb(big_w * big_h * 4, 0xFF);
    overlay_from_argb8888(big_argb.data(), big_w * 4, &first);
    OverlayImage a = overlay_layout(reused.data(), 3, 4, w, h);
    OverlayImage b = overlay_layout(exact.data(), 3, 4, w, h);
    overlay_from_argb8888(argb.data(), w * 4, &a);
    overlay_from_argb8888(argb.data(), w * 4, &b);
    CHECK((uint8_t *)(a.alpha + w * h) <= reused.data() + reused.size(), "the layout runs past the block");
    const int sw = 16;
    const int rows = 12;
    std::vector<uint16_t> sa(sw * rows, swap16(0x1234));
    std::vector<uint16_t> sb(sw * rows, swap16(0x1234));
    blend_be(sa.data(), 0, 0, sw, rows, a, 32);
    blend_be(sb.data(), 0, 0, sw, rows, b, 32);
    CHECK(sa == sb, "the reused block draws differently");
    printf("ok   overlay: a smaller picture redrawn into a kept block draws the same\n");
}

// A group (several small pictures in one block, Aerials' analog marks) draws exactly as its pictures each
// drawn from a block of its own, and fits in overlay_group_bytes.
static void test_group_draws_like_its_pictures()
{
    struct Box {
        int x, y, w, h;
    } boxes[] = {{1, 1, 5, 4}, {9, 2, 3, 7}, {3, 8, 6, 3}};
    const int n = 3;
    std::vector<std::vector<uint8_t>> own(n);
    OverlayImage src[n];
    for (int i = 0; i < n; i++) {
        const Box &b = boxes[i];
        std::vector<uint8_t> argb((size_t)b.w * b.h * 4);
        for (size_t k = 0; k < argb.size(); k++) {
            argb[k] = (uint8_t)(k * 29 + 7 * i + 3);
        }
        own[i].assign(overlay_block_bytes(b.w, b.h), 0);
        src[i] = overlay_layout(own[i].data(), b.x, b.y, b.w, b.h);
        overlay_from_argb8888(argb.data(), b.w * 4, &src[i]);
    }
    size_t bytes = overlay_group_bytes(src, n);
    std::vector<uint64_t> block((bytes + 7) / 8 + 1, 0xA5A5A5A5A5A5A5A5ull);
    uint8_t *end_mark = (uint8_t *)block.data() + bytes;
    *end_mark = 0x5A;
    OverlayImage *group = overlay_group_copy(block.data(), src, n);
    CHECK(*end_mark == 0x5A, "the group runs past overlay_group_bytes");
    const int sw = 16;
    const int rows = 12;
    std::vector<uint16_t> a(sw * rows, swap16(0x1234));
    std::vector<uint16_t> b(sw * rows, swap16(0x1234));
    for (int i = 0; i < n; i++) {
        CHECK(group[i].x == src[i].x && group[i].y == src[i].y && group[i].w == src[i].w && group[i].h == src[i].h,
              "picture %d moved", i);
        CHECK((uint8_t *)group[i].color >= (uint8_t *)block.data() && (uint8_t *)(group[i].alpha + group[i].w * group[i].h) <= end_mark,
              "picture %d outside the block", i);
        blend_be(a.data(), 0, 0, sw, rows, group[i], 32);
        blend_be(b.data(), 0, 0, sw, rows, src[i], 32);
    }
    CHECK(a == b, "the group draws differently from its pictures");
    printf("ok   overlay: a group of small pictures in one block draws like each picture alone\n");
}

int main()
{
    test_mix_endpoints_and_no_overflow();
    test_darken_is_big_endian();
    test_convert_and_blend_with_clipping();
    test_smaller_picture_in_a_reused_block();
    test_group_draws_like_its_pictures();
    if (s_failures) {
        printf("%d overlay checks failed\n", s_failures);
        return 1;
    }
    printf("all overlay checks passed\n");
    return 0;
}
