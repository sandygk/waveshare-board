"""Writes the Settings app's 24 px lock icon (secured Wi-Fi networks) as an LVGL ARGB8888 C file.

    python3 tools/make_lock_icon.py components/brookesia_app_settings/assets/settings_icon_lock.c
"""
import sys

W = H = 24
NAME = "settings_icon_lock"
COLOR = (0xA7, 0xA7, 0xAD)  # settings_ui COLOR_SECONDARY_TEXT
SS = 8  # samples per pixel side


def inside(x, y):
    # Keyhole: a dot and a slot cut out of the body.
    if (x - 12) ** 2 + (y - 15) ** 2 <= 1.7 ** 2 or (11.2 <= x <= 12.8 and 15 <= y <= 18.2):
        return False
    # Body: a rounded rectangle.
    r = 2.5
    if 4 <= x <= 20 and 10.5 <= y <= 21.5:
        cx = min(max(x, 4 + r), 20 - r)
        cy = min(max(y, 10.5 + r), 21.5 - r)
        if (x - cx) ** 2 + (y - cy) ** 2 <= r * r:
            return True
    # Shackle: the top half of a ring, and its two legs down into the body.
    d2 = (x - 12) ** 2 + (y - 9) ** 2
    if y <= 9 and 3.4 ** 2 <= d2 <= 5.8 ** 2:
        return True
    if 9 <= y <= 11 and (6.2 <= x <= 8.6 or 15.4 <= x <= 17.8):
        return True
    return False


out = []
for py in range(H):
    for px in range(W):
        hits = 0
        for sy in range(SS):
            for sx in range(SS):
                if inside(px + (sx + 0.5) / SS, py + (sy + 0.5) / SS):
                    hits += 1
        a = round(255 * hits / (SS * SS))
        r, g, b = COLOR if a else (0, 0, 0)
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

// Made by tools/make_lock_icon.py.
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
print("%s: %dx%d" % (NAME, W, H))
