"""Decodes a felt picture (JPEG or PNG, 480x480) to raw RGB565, little endian, as the board's JPEG decoder writes it,
for the host renders of Poker's states:

    python3 tools/felt_to_rgb565.py felt.jpg felt.rgb565
    test/host/build/test_poker test/host/build felt.rgb565

Keep both files out of the repo while the felt may not go in it.
"""
import struct
import sys

from PIL import Image

src, out = sys.argv[1], sys.argv[2]
img = Image.open(src).convert("RGB")
if img.size != (480, 480):
    sys.exit("%s is %dx%d, not 480x480" % (src, img.size[0], img.size[1]))
data = bytearray()
pixels = img.get_flattened_data() if hasattr(img, "get_flattened_data") else img.getdata()
for r, g, b in pixels:
    data += struct.pack("<H", ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3))
open(out, "wb").write(data)
print("%s: 480x480 RGB565, %d bytes" % (out, len(data)))
