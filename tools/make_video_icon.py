import sys

W = H = 112
NAME = "esp_brookesia_app_icon_launcher_video_112_112"
RADIUS = 26
BG = (0x1A, 0x1D, 0x24)
ACCENT = (0x2F, 0x6B, 0xFF)
WHITE = (0xFF, 0xFF, 0xFF)
TRIANGLE = ((44.0, 32.0), (44.0, 80.0), (82.0, 56.0))
SAMPLES = 4


def inside_rounded(x, y):
    cx = min(max(x + 0.5, RADIUS), W - RADIUS)
    cy = min(max(y + 0.5, RADIUS), H - RADIUS)
    dx = x + 0.5 - cx
    dy = y + 0.5 - cy
    d2 = dx * dx + dy * dy
    if d2 <= (RADIUS - 1) ** 2:
        return 255
    if d2 >= RADIUS ** 2:
        return 0
    return int(255 * (RADIUS - d2 ** 0.5))


def in_circle(px, py):
    return (px - 56.0) ** 2 + (py - 56.0) ** 2 <= 38.0 ** 2


def in_triangle(px, py):
    (x1, y1), (x2, y2), (x3, y3) = TRIANGLE
    d1 = (px - x2) * (y1 - y2) - (x1 - x2) * (py - y2)
    d2 = (px - x3) * (y2 - y3) - (x2 - x3) * (py - y3)
    d3 = (px - x1) * (y3 - y1) - (x3 - x1) * (py - y1)
    neg = d1 < 0 or d2 < 0 or d3 < 0
    pos = d1 > 0 or d2 > 0 or d3 > 0
    return not (neg and pos)


def coverage(x, y, test):
    hits = 0
    for sy in range(SAMPLES):
        for sx in range(SAMPLES):
            if test(x + (sx + 0.5) / SAMPLES, y + (sy + 0.5) / SAMPLES):
                hits += 1
    return hits / float(SAMPLES * SAMPLES)


def mix(a, b, t):
    return tuple(int(round(a[i] + (b[i] - a[i]) * t)) for i in range(3))


def pixel(x, y):
    a = inside_rounded(x, y)
    if a == 0:
        return (0, 0, 0, 0)
    color = mix(BG, ACCENT, coverage(x, y, in_circle))
    color = mix(color, WHITE, coverage(x, y, in_triangle))
    return (color[0], color[1], color[2], a)


out = []
for y in range(H):
    for x in range(W):
        r, g, b, a = pixel(x, y)
        out.extend((b, g, r, a))

lines = []
for i in range(0, len(out), 32):
    lines.append("    " + ", ".join("0x%02x" % v for v in out[i:i + 32]) + ",")

src = """#ifdef __has_include
#if __has_include("lvgl.h")
#ifndef LV_LVGL_H_INCLUDE_SIMPLE
#define LV_LVGL_H_INCLUDE_SIMPLE
#endif
#endif
#endif

#if defined(LV_LVGL_H_INCLUDE_SIMPLE)
#include "lvgl.h"
#else
#include "lvgl/lvgl.h"
#endif

#ifndef LV_ATTRIBUTE_MEM_ALIGN
#define LV_ATTRIBUTE_MEM_ALIGN
#endif

const LV_ATTRIBUTE_MEM_ALIGN LV_ATTRIBUTE_LARGE_CONST uint8_t %(name)s_map[] = {
%(data)s
};

const lv_image_dsc_t %(name)s = {
    .header.cf = LV_COLOR_FORMAT_ARGB8888,
    .header.magic = LV_IMAGE_HEADER_MAGIC,
    .header.w = %(w)d,
    .header.h = %(h)d,
    .data_size = %(n)d * 4,
    .data = %(name)s_map,
};
""" % {"name": NAME, "data": "\n".join(lines), "w": W, "h": H, "n": W * H}

with open(sys.argv[1], "w") as f:
    f.write(src)
