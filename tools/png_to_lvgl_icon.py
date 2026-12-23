"""Converts a PNG into an LVGL ARGB8888 image C file, the format the launcher icons use.

    rsvg-convert -w 112 -h 112 ../../aerials/icons/icon.svg -o /tmp/icon.png
    python3 tools/png_to_lvgl_icon.py /tmp/icon.png esp_brookesia_app_icon_launcher_aerials_112_112 OUT.c
"""
import struct
import sys
import zlib


def read_png_rgba(path):
    """8 bit RGBA or RGB PNGs (what rsvg-convert writes), for a Python without Pillow."""
    data = open(path, "rb").read()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("not a PNG")
    pos = 8
    idat = b""
    w = h = ctype = 0
    while pos < len(data):
        n, kind = struct.unpack(">I4s", data[pos:pos + 8])
        body = data[pos + 8:pos + 8 + n]
        pos += 12 + n
        if kind == b"IHDR":
            w, h, depth, ctype, _, _, interlace = struct.unpack(">IIBBBBB", body)
            if depth != 8 or ctype not in (2, 6) or interlace:
                raise ValueError("only 8 bit RGB or RGBA, not interlaced")
        elif kind == b"IDAT":
            idat += body
        elif kind == b"IEND":
            break
    bpp = 4 if ctype == 6 else 3
    raw = zlib.decompress(idat)
    stride = w * bpp
    prev = bytearray(stride)
    pixels = []
    for y in range(h):
        f = raw[y * (stride + 1)]
        line = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for i in range(stride):
            a = line[i - bpp] if i >= bpp else 0
            b = prev[i]
            c = prev[i - bpp] if i >= bpp else 0
            if f == 1:
                line[i] = (line[i] + a) & 255
            elif f == 2:
                line[i] = (line[i] + b) & 255
            elif f == 3:
                line[i] = (line[i] + ((a + b) >> 1)) & 255
            elif f == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pred = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                line[i] = (line[i] + pred) & 255
        for x in range(w):
            px = line[x * bpp:(x + 1) * bpp]
            pixels.append(tuple(px) if bpp == 4 else (px[0], px[1], px[2], 255))
        prev = line
    return w, h, pixels


src, name, out_path = sys.argv[1], sys.argv[2], sys.argv[3]
try:
    from PIL import Image
    img = Image.open(src).convert("RGBA")
    w, h = img.size
    pixels = list(img.getdata() if not hasattr(img, "get_flattened_data") else img.get_flattened_data())
except ImportError:
    w, h, pixels = read_png_rgba(src)
out = []
for r, g, b, a in pixels:
    out.extend((b, g, r, a))

lines = []
for i in range(0, len(out), 32):
    lines.append("    " + ", ".join("0x%02x" % v for v in out[i:i + 32]) + ",")

src_text = """#ifdef __has_include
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
""" % {"name": name, "data": "\n".join(lines), "w": w, "h": h, "n": w * h}

with open(out_path, "w") as f:
    f.write(src_text)
print("%s: %dx%d" % (name, w, h))
