#!/usr/bin/env python3
"""Makes the 4 in a Row launcher icon as an LVGL image C file, and its SVG.

    python3 -I tools/make_drop_four_icon.py OUT.c [SVG_OUT] [PREVIEW.png]

Drawn in the board icons' standard frame (the 1024 viewBox, squircle tile and drop shadow of
components/brookesia_app_timer/assets/timer_icon.svg, whose squircle path is read from that file), so it is the
same size as the other icons. The game's own look: a graphite slab with four columns of round holes on a dark tile,
Coral (#FF6F5E) and Ice (#56C6FF) discs in the holes with the game's rim and groove: three Coral discs in the top row
and the fourth dropping into the first column from above, two short motion lines over it.
Rasterized with rsvg-convert and converted with png_to_lvgl_icon.py, as the other icons.
"""
import os
import re
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
FRAME_SVG = os.path.join(HERE, "..", "components", "brookesia_app_timer", "assets", "timer_icon.svg")
NAME = "esp_brookesia_app_icon_launcher_drop_four_112_112"
SIZE = 112

CORAL = ("#FF6F5E", "#FFA497", "#C4473A", "#E65747")  # face, light, rim, groove (drop_paint.hpp)
ICE = ("#56C6FF", "#A6E3FF", "#2A8ACB", "#3FAEEA")

COLS = 4
ROWS = 2
CELL = 166
HOLE_R = 64
DISC_R = 57
SLAB_W = COLS * CELL + 36
SLAB_H = ROWS * CELL + 36
SLAB_X = 512 - SLAB_W / 2
SLAB_Y = 858 - SLAB_H
# (column, row from the bottom): C coral, I ice. Three Coral discs wait in the top row for the fourth.
DISCS = {(0, 0): "I", (1, 0): "C", (2, 0): "I", (3, 0): "I", (1, 1): "C", (2, 1): "C", (3, 1): "C"}
FALL_COL = 0
FALL_Y = SLAB_Y - 104


def f(v):
    return "%.1f" % v


def frame(squircle, defs, body, size=SIZE):
    return f"""<svg xmlns="http://www.w3.org/2000/svg" width="{size}" height="{size}" viewBox="0 0 1024 1024">
  <defs>
    <filter id="shadow" x="-20%" y="-20%" width="140%" height="140%">
      <feDropShadow dx="0" dy="10" stdDeviation="12" flood-color="#000" flood-opacity=".35"/>
    </filter>
    <clipPath id="squircle"><path d="{squircle}"/></clipPath>
{defs}
  </defs>
  <path d="{squircle}" fill="#07090d" filter="url(#shadow)"/>
  <g clip-path="url(#squircle)">
{body}
  </g>
</svg>
"""


def cell_x(c):
    return SLAB_X + 20 + c * CELL + CELL / 2


def cell_y(r):
    return SLAB_Y + 20 + (ROWS - 1 - r) * CELL + CELL / 2


def disc(cx, cy, colors, gid):
    face, light, rim, groove = colors
    return (f'    <circle cx="{f(cx)}" cy="{f(cy)}" r="{DISC_R}" fill="url(#{gid})"/>\n'
            f'    <circle cx="{f(cx)}" cy="{f(cy)}" r="{DISC_R - 4}" fill="none" stroke="{rim}" stroke-width="9" '
            f'stroke-opacity=".9"/>\n'
            f'    <circle cx="{f(cx)}" cy="{f(cy)}" r="{f(DISC_R * .64)}" fill="none" stroke="{groove}" '
            f'stroke-width="5"/>\n')


def art():
    defs = [
        '    <linearGradient id="bg" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#3a3f4d"/>'
        '<stop offset=".55" stop-color="#1a1d25"/><stop offset="1" stop-color="#090a0e"/></linearGradient>',
        '    <radialGradient id="glow" cx="512" cy="300" r="460" gradientUnits="userSpaceOnUse">'
        '<stop offset="0" stop-color="#ffb4a8" stop-opacity=".16"/><stop offset="1" stop-color="#ffb4a8" '
        'stop-opacity="0"/></radialGradient>',
        '    <linearGradient id="slab" x1="0" y1="0" x2="0" y2="1"><stop offset="0" stop-color="#3a3f4c"/>'
        '<stop offset="1" stop-color="#20232b"/></linearGradient>',
        '    <filter id="slabshadow" x="-20%" y="-20%" width="140%" height="140%"><feDropShadow dx="0" dy="16" '
        'stdDeviation="18" flood-color="#000" flood-opacity=".55"/></filter>',
        '    <filter id="discshadow" x="-30%" y="-30%" width="160%" height="160%"><feDropShadow dx="0" dy="12" '
        'stdDeviation="12" flood-color="#000" flood-opacity=".45"/></filter>',
    ]
    for gid, (face, light, rim, groove) in (("coral", CORAL), ("ice", ICE)):
        defs.append(f'    <radialGradient id="{gid}" cx=".36" cy=".3" r=".75"><stop offset="0" stop-color="{light}"/>'
                    f'<stop offset=".55" stop-color="{face}"/><stop offset="1" stop-color="{face}"/></radialGradient>')
    # The slab with its holes cut out (even odd), so the tile's dark shows through.
    holes = "".join(
        f'M{f(cell_x(c) - HOLE_R)} {f(cell_y(r))}a{HOLE_R} {HOLE_R} 0 1 0 {2 * HOLE_R} 0a{HOLE_R} {HOLE_R} 0 1 0 '
        f'{-2 * HOLE_R} 0Z' for c in range(COLS) for r in range(ROWS))
    sx, sy, sw, sh, rr = SLAB_X, SLAB_Y, SLAB_W, SLAB_H, 44
    slab = (f'M{f(sx + rr)} {f(sy)}H{f(sx + sw - rr)}A{rr} {rr} 0 0 1 {f(sx + sw)} {f(sy + rr)}V{f(sy + sh - rr)}'
            f'A{rr} {rr} 0 0 1 {f(sx + sw - rr)} {f(sy + sh)}H{f(sx + rr)}A{rr} {rr} 0 0 1 {f(sx)} {f(sy + sh - rr)}'
            f'V{f(sy + rr)}A{rr} {rr} 0 0 1 {f(sx + rr)} {f(sy)}Z')
    body = ['    <rect width="1024" height="1024" fill="url(#bg)"/>',
            '    <rect width="1024" height="1024" fill="url(#glow)"/>']
    # The holes' dark backs and the discs sit under the slab, which covers their edges.
    for c in range(COLS):
        for r in range(ROWS):
            body.append(f'    <circle cx="{f(cell_x(c))}" cy="{f(cell_y(r))}" r="{HOLE_R + 2}" fill="#050608"/>')
    for (c, r), who in DISCS.items():
        body.append(disc(cell_x(c), cell_y(r), CORAL if who == "C" else ICE, "coral" if who == "C" else "ice"))
    body.append(f'    <path d="{slab}{holes}" fill="url(#slab)" fill-rule="evenodd" filter="url(#slabshadow)"/>')
    # The rim along the slab's top edge.
    body.append(f'    <path d="M{f(sx + rr)} {f(sy + 3)}H{f(sx + sw - rr)}" stroke="#5a6070" stroke-width="5" '
                f'stroke-linecap="round" stroke-opacity=".8"/>')
    # The falling disc and its motion lines.
    fx = cell_x(FALL_COL)
    for dx, top, bottom in ((-24, FALL_Y - 170, FALL_Y - 88), (24, FALL_Y - 146, FALL_Y - 84)):
        body.append(f'    <path d="M{f(fx + dx)} {f(top)}V{f(bottom)}" stroke="#ffffff" stroke-opacity=".35" '
                    f'stroke-width="12" stroke-linecap="round"/>')
    body.append('    <g filter="url(#discshadow)">')
    body.append(disc(fx, FALL_Y, CORAL, "coral"))
    body.append('    </g>')
    return "\n".join(defs), "\n".join(body)


def main():
    out_c = sys.argv[1]
    svg_out = sys.argv[2] if len(sys.argv) > 2 else None
    preview = sys.argv[3] if len(sys.argv) > 3 else None
    squircle = re.search(r'<clipPath id="squircle"><path d="([^"]+)"', open(FRAME_SVG, encoding="utf-8").read()).group(1)
    defs, body = art()
    svg = frame(squircle, defs, body)
    if svg_out:
        with open(svg_out, "w", encoding="utf-8") as fh:
            fh.write(svg)
    with tempfile.TemporaryDirectory() as tmp:
        svg_path = os.path.join(tmp, "drop_four.svg")
        png_path = preview or os.path.join(tmp, "drop_four.png")
        with open(svg_path, "w", encoding="utf-8") as fh:
            fh.write(svg)
        subprocess.run(["rsvg-convert", "-w", str(SIZE), "-h", str(SIZE), svg_path, "-o", png_path], check=True)
        subprocess.run([sys.executable, "-I", os.path.join(HERE, "png_to_lvgl_icon.py"), png_path, NAME, out_c],
                       check=True)
    print("wrote %s" % out_c)


if __name__ == "__main__":
    main()
