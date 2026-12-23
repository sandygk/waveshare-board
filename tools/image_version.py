"""Prints the version an ESP-IDF app image carries (git describe at build time) and its build time.

    python3 -I tools/image_version.py build/waveshare_phone.bin
    -> 2d29e53 built 21:21:05 Nov 30 2026

The version sits in the app description (esp_app_desc_t) right after the first segment header.
A "-dirty" suffix means the build had uncommitted changes. Exit 1 when the file is not an app image.
"""
import struct
import sys


def read(path):
    with open(path, "rb") as f:
        head = f.read(256)
    if len(head) < 144 or struct.unpack_from("<I", head, 32)[0] != 0xABCD5432:
        raise SystemExit("%s: no ESP-IDF app description found" % path)

    def text(offset, size):
        return head[offset:offset + size].split(b"\0")[0].decode("ascii", "replace")

    return text(48, 32), text(112, 16), text(128, 16)


if __name__ == "__main__":
    version, time_, date = read(sys.argv[1])
    print("%s built %s %s" % (version, time_, date))
