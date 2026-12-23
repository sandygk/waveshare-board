#!/usr/bin/env python3
"""Makes Orbit Duet's assets from Sandy's original Unity project, into media/orbit-duet next to the repo.

    python3 -I tools/make_orbit_assets.py [--unity PATH] [--out DIR]

The Unity project (default /Volumes/1up-Data/Projects/Games/Unity/Orbit Duet, read only) holds Sandy's own font
and sounds. They are for his personal use only, so what this makes never goes in git: it is written to
~/src/apps/waveshare/media/orbit-duet (the folder the videos live in, never committed) and the build takes it from
there when present (components/brookesia_app_orbit/CMakeLists.txt):

  orbit_font_score_69.c  the score digits in Assets/Font/Score.ttf at 69 px, 4 bits a pixel (tools/make_font.py)
  orbit_font_score_21.c  the same at 21 px (the best in the corner and atop the BEST list) and
  orbit_font_score_16.c  at 16 px (the corner lists' rows)
  orbit_font_label_medium_12.c  LAST and BEST in the corners in Extra/Fonts/now/Now-Medium.otf at 12 px, only
                         the letters they use
  orbit_font_label_medium_14.c  the menu's BEST over its number in the same font at 14 px
  jump.oda, death.oda    Assets/Audio/jump.wav and death.wav, put in the image
  song.oda               Assets/Audio/song.mp3 (about 1.6 MB), for the SD card at /sdcard/orbit/song.oda
                         (tools/sd_upload.py put song.oda --dest orbit)

The sounds are 22050 Hz mono, IMA ADPCM (components/brookesia_app_orbit/orbit_sound.hpp has the format; the
encoder here takes the same steps as Adpcm::encode). ffmpeg decodes the originals (run this through the heavy
lock, kind render). Needs Pillow for the font (run without -I when Pillow is a user package).
"""
import argparse
import os
import struct
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULT_UNITY = "/Volumes/1up-Data/Projects/Games/Unity/Orbit Duet"
DEFAULT_OUT = os.path.join(os.path.expanduser("~"), "src/apps/waveshare/media/orbit-duet")
RATE = 22050
SCORE_SIZES = (69, 21, 16)
QUIET_SIZES = (12, 14)
LABEL_CHARS = "ABELOPST "  # TOP, LAST, BEST

STEPS = [
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97,
    107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796,
    876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871,
    5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623,
    27086, 29794, 32767,
]
INDEX = [-1, -1, -1, -1, 2, 4, 6, 8, -1, -1, -1, -1, 2, 4, 6, 8]


def decode_pcm(path):
    """The file as 16 bit mono samples at RATE, through ffmpeg."""
    out = subprocess.run(["ffmpeg", "-v", "error", "-i", path, "-ac", "1", "-ar", str(RATE), "-f", "s16le", "-"],
                         check=True, stdout=subprocess.PIPE).stdout
    return struct.unpack("<%dh" % (len(out) // 2), out[: len(out) // 2 * 2])


def encode_adpcm(samples):
    pred = 0
    index = 0
    out = bytearray((len(samples) + 1) // 2)
    for i, sample in enumerate(samples):
        step = STEPS[index]
        diff = sample - pred
        nibble = 0
        if diff < 0:
            nibble = 8
            diff = -diff
        if diff >= step:
            nibble |= 4
            diff -= step
        if diff >= (step >> 1):
            nibble |= 2
            diff -= step >> 1
        if diff >= (step >> 2):
            nibble |= 1
        # the decoder's steps, so the encoder follows what the board hears
        d = step >> 3
        if nibble & 4:
            d += step
        if nibble & 2:
            d += step >> 1
        if nibble & 1:
            d += step >> 2
        pred = pred - d if nibble & 8 else pred + d
        pred = 32767 if pred > 32767 else (-32768 if pred < -32768 else pred)
        index += INDEX[nibble]
        index = 0 if index < 0 else (88 if index > 88 else index)
        if i & 1:
            out[i >> 1] |= nibble << 4
        else:
            out[i >> 1] = nibble
    return bytes(out)


def write_clip(samples, path):
    data = b"ODA1" + struct.pack("<II", RATE, len(samples)) + encode_adpcm(samples)
    with open(path, "wb") as f:
        f.write(data)
    print("%s: %.2f s, %d bytes" % (path, len(samples) / RATE, len(data)))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--unity", default=DEFAULT_UNITY)
    ap.add_argument("--out", default=DEFAULT_OUT)
    ap.add_argument("--skip-song", action="store_true", help="only the font and the effects")
    ap.add_argument("--fonts-only", action="store_true", help="only the fonts (no ffmpeg)")
    args = ap.parse_args()
    assets = os.path.join(args.unity, "Assets")
    os.makedirs(args.out, exist_ok=True)
    font = os.path.join(assets, "Font", "Score.ttf")
    for px in SCORE_SIZES:
        name = "orbit_font_score_%d" % px
        subprocess.run([sys.executable, os.path.join(HERE, "make_font.py"), font, str(px), name,
                        os.path.join(args.out, name + ".c"), "--chars", "0123456789"], check=True)
    quiet_font = os.path.join(args.unity, "Extra", "Fonts", "now", "Now-Medium.otf")
    for px in QUIET_SIZES:
        name = "orbit_font_label_medium_%d" % px
        subprocess.run([sys.executable, os.path.join(HERE, "make_font.py"), quiet_font, str(px), name,
                        os.path.join(args.out, name + ".c"), "--chars", LABEL_CHARS], check=True)
    if args.fonts_only:
        return
    for name in ("jump", "death"):
        write_clip(decode_pcm(os.path.join(assets, "Audio", name + ".wav")), os.path.join(args.out, name + ".oda"))
    if not args.skip_song:
        write_clip(decode_pcm(os.path.join(assets, "Audio", "song.mp3")), os.path.join(args.out, "song.oda"))


if __name__ == "__main__":
    main()
