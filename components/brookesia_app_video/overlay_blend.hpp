#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

// Pixel math for drawing overlays (text, controls, shading) onto decoded video frames, which are big endian
// RGB565 (the panel's byte order). Alpha is 0..32. The RGB565 channels are spread apart in a 32 bit word so
// one multiply scales all three: 0x07E0F81F keeps green in the high half and red and blue in the low half,
// with 5 free bits above each field, enough for a factor of up to 32.

namespace esp_brookesia::apps::video {

constexpr int OVERLAY_ALPHA_MAX = 32;

inline uint16_t swap16(uint16_t v)
{
    return (uint16_t)((v >> 8) | (v << 8));
}

inline uint32_t spread565(uint16_t c)
{
    return ((uint32_t)c | ((uint32_t)c << 16)) & 0x07E0F81Fu;
}

inline uint16_t pack565(uint32_t x)
{
    x &= 0x07E0F81Fu;
    return (uint16_t)(x | (x >> 16));
}

inline uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b)
{
    return (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

// Mixes color over video: out = video * (32 - a) / 32 + color * a / 32. Both sides share the factor 32,
// so no field overflows. Values are native order RGB565.
inline uint16_t mix565(uint16_t video, uint16_t color, int a)
{
    uint32_t v = spread565(video) * (uint32_t)(OVERLAY_ALPHA_MAX - a) + spread565(color) * (uint32_t)a;
    return pack565(v >> 5);
}

// Scales big endian pixels by keep / 32 (32 leaves them as they are, 0 makes them black).
inline void darken_be(uint16_t *px, int n, int keep)
{
    if (keep >= OVERLAY_ALPHA_MAX) {
        return;
    }
    for (int i = 0; i < n; i++) {
        uint32_t v = spread565(swap16(px[i])) * (uint32_t)keep;
        px[i] = swap16(pack565(v >> 5));
    }
}

// An overlay picture in screen coordinates: native RGB565 color and 0..32 alpha per pixel, plus the first
// and one past the last column of each row that has any alpha, so empty parts cost nothing.
struct OverlayImage {
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
    uint16_t *color = nullptr;
    uint8_t *alpha = nullptr;
    uint16_t *span = nullptr;   // 2 per row: first, end
};

// Bytes of one picture's block: w*h colors, then 2*h span entries, then w*h alphas.
inline size_t overlay_block_bytes(int w, int h)
{
    size_t px = (size_t)w * h;
    return px * sizeof(uint16_t) + (size_t)h * 2 * sizeof(uint16_t) + px;
}

// A w x h picture at (x, y) laid out in a block of at least overlay_block_bytes(w, h) bytes.
inline OverlayImage overlay_layout(void *block, int x, int y, int w, int h)
{
    size_t px = (size_t)w * h;
    OverlayImage img;
    img.x = x;
    img.y = y;
    img.w = w;
    img.h = h;
    img.color = (uint16_t *)block;
    img.span = img.color + px;
    img.alpha = (uint8_t *)(img.span + 2 * (size_t)h);
    return img;
}

constexpr size_t overlay_align8(size_t n)
{
    return (n + 7) & ~(size_t)7;
}

// A group: several small pictures in one block, shown, hidden and faded together as one slot (the analog
// clock's marks, a few hundred pixels each, spread round the whole screen). The block holds the n headers,
// then each picture's block, 8 byte aligned.
inline size_t overlay_group_bytes(const OverlayImage *src, int n)
{
    size_t at = overlay_align8((size_t)n * sizeof(OverlayImage));
    for (int i = 0; i < n; i++) {
        at += overlay_align8(overlay_block_bytes(src[i].w, src[i].h));
    }
    return at;
}

// Lays out the group of pictures with the boxes of src (x, y, w, h) in block, which has at least
// overlay_group_bytes(src, n) bytes, and returns its headers (at the block's start, pointing into it).
inline OverlayImage *overlay_group_layout(void *block, const OverlayImage *src, int n)
{
    OverlayImage *head = (OverlayImage *)block;
    uint8_t *at = (uint8_t *)block + overlay_align8((size_t)n * sizeof(OverlayImage));
    for (int i = 0; i < n; i++) {
        head[i] = overlay_layout(at, src[i].x, src[i].y, src[i].w, src[i].h);
        at += overlay_align8(overlay_block_bytes(src[i].w, src[i].h));
    }
    return head;
}

// Copies the group's pictures (colors, spans, alphas) into block, laid out as overlay_group_layout does.
inline OverlayImage *overlay_group_copy(void *block, const OverlayImage *src, int n)
{
    OverlayImage *head = overlay_group_layout(block, src, n);
    for (int i = 0; i < n; i++) {
        size_t px = (size_t)src[i].w * src[i].h;
        memcpy(head[i].color, src[i].color, px * sizeof(uint16_t));
        memcpy(head[i].span, src[i].span, (size_t)src[i].h * 2 * sizeof(uint16_t));
        memcpy(head[i].alpha, src[i].alpha, px);
    }
    return head;
}

// Fills an OverlayImage from LVGL ARGB8888 pixels (bytes B, G, R, A with straight alpha). The buffers
// must be w*h colors, w*h alphas and 2*h span entries.
inline void overlay_from_argb8888(const uint8_t *src, int stride_bytes, OverlayImage *img)
{
    for (int row = 0; row < img->h; row++) {
        const uint8_t *s = src + (size_t)row * stride_bytes;
        int first = img->w;
        int end = 0;
        for (int col = 0; col < img->w; col++) {
            const uint8_t *p = s + 4 * col;
            int a = (p[3] * OVERLAY_ALPHA_MAX + 127) / 255;
            size_t i = (size_t)row * img->w + col;
            img->alpha[i] = (uint8_t)a;
            img->color[i] = rgb565(p[2], p[1], p[0]);
            if (a > 0) {
                if (col < first) {
                    first = col;
                }
                end = col + 1;
            }
        }
        img->span[2 * row] = (uint16_t)((first < end) ? first : 0);
        img->span[2 * row + 1] = (uint16_t)end;
    }
}

// Draws img onto a strip of big endian pixels. The strip holds screen rows [sy, sy + rows) and columns
// [sx, sx + sw), sw pixels per row. fade (0..32) scales the image's alpha for fades.
inline void blend_be(uint16_t *strip, int sx, int sy, int sw, int rows, const OverlayImage &img, int fade)
{
    if ((fade <= 0) || (img.color == nullptr)) {
        return;
    }
    int r0 = (img.y > sy) ? img.y : sy;
    int r1 = ((img.y + img.h) < (sy + rows)) ? (img.y + img.h) : (sy + rows);
    for (int y = r0; y < r1; y++) {
        int row = y - img.y;
        int c0 = img.x + img.span[2 * row];
        int c1 = img.x + img.span[2 * row + 1];
        if (c0 < sx) {
            c0 = sx;
        }
        if (c1 > sx + sw) {
            c1 = sx + sw;
        }
        uint16_t *dst = strip + (size_t)(y - sy) * sw - sx;
        const uint16_t *color = img.color + (size_t)row * img.w - img.x;
        const uint8_t *alpha = img.alpha + (size_t)row * img.w - img.x;
        for (int x = c0; x < c1; x++) {
            int a = alpha[x];
            if (a == 0) {
                continue;
            }
            if (fade < OVERLAY_ALPHA_MAX) {
                a = (a * fade) >> 5;
            }
            dst[x] = swap16(mix565(swap16(dst[x]), color[x], a));
        }
    }
}

} // namespace esp_brookesia::apps::video
