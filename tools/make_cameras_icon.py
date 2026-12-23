#!/usr/bin/env python3
"""Makes the Cameras launcher icon (Sandy's pick, 2026-12-03) as an LVGL image C file.

    python3 -I tools/make_cameras_icon.py OUT.c [PREVIEW.png]

Drawn in the board icons' standard frame (the 1024 viewBox, squircle tile and drop shadow of
components/brookesia_app_timer/assets/timer_icon.svg, whose squircle path is read from that file), so it is
the same size as the Timer, Album Clock and Settings icons. Inside the tile: a linear gradient from #0A1A4A
(top left) to #2563EB (bottom right), a centered radial glow of #7FA8FF from 22 % to 0 % opacity, and the white
CCTV camera traced for the TV app (its launcher foreground drawable, even odd fill) scaled 1.25x around the
center. Until 2026-12-03 the tile filled the whole 112 px square, which made Cameras look bigger than the
others. Rasterized with rsvg-convert and converted with png_to_lvgl_icon.py, as the other icons.
"""
import os
import re
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
FRAME_SVG = os.path.join(HERE, "..", "components", "brookesia_app_timer", "assets", "timer_icon.svg")
DRAWABLE = os.path.expanduser("~/src/apps/tv-cameras/app/src/main/res/drawable/ic_launcher_foreground.xml")
NAME = "esp_brookesia_app_icon_launcher_cameras_112_112"
SIZE = 112
TILE = 100.0             # the squircle spans 100 to 924 of the 1024 frame
TILE_SCALE = 824.0 / 108.0  # the camera's 108 viewport onto the tile


def main():
    out_c = sys.argv[1]
    preview = sys.argv[2] if len(sys.argv) > 2 else None
    frame = open(FRAME_SVG, encoding="utf-8").read()
    squircle = re.search(r'<clipPath id="squircle"><path d="([^"]+)"', frame).group(1)
    xml = open(DRAWABLE, encoding="utf-8").read()
    path = re.search(r'android:pathData="([^"]+)"', xml).group(1)
    tx = float(re.search(r'android:translateX="([^"]+)"', xml).group(1))
    ty = float(re.search(r'android:translateY="([^"]+)"', xml).group(1))
    sx = float(re.search(r'android:scaleX="([^"]+)"', xml).group(1))
    sy = float(re.search(r'android:scaleY="([^"]+)"', xml).group(1))
    svg = f"""<svg xmlns="http://www.w3.org/2000/svg" width="{SIZE}" height="{SIZE}" viewBox="0 0 1024 1024">
  <defs>
    <filter id="shadow" x="-20%" y="-20%" width="140%" height="140%">
      <feDropShadow dx="0" dy="10" stdDeviation="12" flood-color="#000" flood-opacity=".35"/>
    </filter>
    <clipPath id="squircle"><path d="{squircle}"/></clipPath>
    <linearGradient id="bg" x1="0" y1="0" x2="1" y2="1">
      <stop offset="0" stop-color="#0A1A4A"/>
      <stop offset="1" stop-color="#2563EB"/>
    </linearGradient>
    <radialGradient id="glow" gradientUnits="userSpaceOnUse" cx="512" cy="512" r="{64.8 * TILE_SCALE:.1f}">
      <stop offset="0" stop-color="#7FA8FF" stop-opacity="0.22"/>
      <stop offset="1" stop-color="#7FA8FF" stop-opacity="0"/>
    </radialGradient>
  </defs>
  <path d="{squircle}" fill="#07090d" filter="url(#shadow)"/>
  <g clip-path="url(#squircle)">
    <rect x="{TILE}" y="{TILE}" width="824" height="824" fill="url(#bg)"/>
    <rect x="{TILE}" y="{TILE}" width="824" height="824" fill="url(#glow)"/>
    <g transform="translate({TILE} {TILE}) scale({TILE_SCALE:.6f})">
      <g transform="translate(54 54) scale(1.25) translate(-54 -54)">
        <g transform="translate({tx} {ty}) scale({sx} {sy})">
          <path fill="#FFFFFF" fill-rule="evenodd" d="{path}"/>
        </g>
      </g>
    </g>
  </g>
</svg>
"""
    with tempfile.TemporaryDirectory() as tmp:
        svg_path = os.path.join(tmp, "cameras.svg")
        png_path = preview or os.path.join(tmp, "cameras.png")
        with open(svg_path, "w", encoding="utf-8") as f:
            f.write(svg)
        subprocess.run(["rsvg-convert", "-w", str(SIZE), "-h", str(SIZE), svg_path, "-o", png_path], check=True)
        subprocess.run([sys.executable, "-I", os.path.join(HERE, "png_to_lvgl_icon.py"), png_path, NAME, out_c],
                       check=True)
    print("wrote %s%s" % (out_c, (" and " + preview) if preview else ""))


if __name__ == "__main__":
    main()
