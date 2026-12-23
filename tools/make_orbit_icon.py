#!/usr/bin/env python3
"""Makes the Orbit Duet launcher icon as an LVGL image C file, and its SVG.

    python3 -I tools/make_orbit_icon.py OUT.c [SVG_OUT] [PREVIEW.png]

Drawn in the board icons' standard frame (the 1024 viewBox, squircle tile and drop shadow of
components/brookesia_app_timer/assets/timer_icon.svg, whose squircle path is read from that file), so it is the
same size as the other icons. Sandy's final pick (2026-12-04): the White And Black swatch of the stage picker on
the 824 unit tile with the ring sheen: a ring (radius 0.34 of the tile, 0.13 wide) with a top to bottom gradient
(#2B2D33 to #050506) on a white tile that fades top to bottom, and the two balls cut out of the ring at 9 and 3
o'clock to match the game's start (radius 0.06, centered 0.2 of the ring width out from its middle). The balls are
cut out of the ring first, and the cut ring then casts one soft centered shadow, so the balls are the tile
showing through and the two are mirror images.
Rasterized with rsvg-convert and converted with png_to_lvgl_icon.py, as the other icons.
"""
import math
import os
import re
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
FRAME_SVG = os.path.join(HERE, "..", "components", "brookesia_app_timer", "assets", "timer_icon.svg")
NAME = "esp_brookesia_app_icon_launcher_orbit_112_112"
SIZE = 112
C = 512.0
TILE = 824.0


def P(deg, r):
    """Angle 0 at the top, clockwise on screen."""
    a = math.radians(deg)
    return C + r * math.sin(a), C - r * math.cos(a)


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


def soft_shadow(fid, dy=14, std=16, op=.45, color="#000"):
    return (f'    <filter id="{fid}" x="-30%" y="-30%" width="160%" height="160%">'
            f'<feDropShadow dx="0" dy="{dy}" stdDeviation="{std}" flood-color="{color}" flood-opacity="{op}"/></filter>')


def glow(fid, std):
    return (f'    <filter id="{fid}" x="-100%" y="-100%" width="300%" height="300%">'
            f'<feGaussianBlur stdDeviation="{std}"/></filter>')


def one_white(tile, std, op, shine=True, ring_top="#16171A", ring_bottom="#000000", ball_angles=(0, 180)):
    """"One white shape" variants: the one surface build (the balls are cutouts of the ring showing the tile, no
    ball shading or shadow, no seam where a ball pokes past the ring) with the first shaded version's look: the
    ring's top to bottom dark gradient (#16171A to #000), its soft shadow on the tile, and the tile's gradient and
    drop shadow. The balls are cut out of the ring first and the cut ring then casts one centered shadow (no
    offset), so the white in and around both cutouts is the same top and bottom; the shadow's color does not
    depend on the ring's gradient. Swatch proportions as chosen().
    tile: "diagonal" (the Flashlight tile, #FFFFFF top left to #E9ECF0 bottom right), "sideways" (left to right) or
    "vertical" (top to bottom).
    ball_angles: where the two cutouts sit, in degrees clockwise from 12 o'clock.
    std, op: the ring shadow's blur and opacity.
    shine: a soft highlight on the ring's upper left (light from the top left): a broad faint sheen plus a brighter
    streak along the outer part of the band from about 8 to 11 o'clock, so it stays clear of the 12 o'clock ball.
    It is clipped to the ring band and cut by the ball holes, so it is on the ring only, never on the white. The
    original game's assets have no shine of their own (its icons, store screenshots and PSDs are all flat)."""
    s = 824.0
    r = s * .34
    w = s * .13
    br = s * .06
    d = r + w * .2
    tp = P(ball_angles[0], d)
    bp = P(ball_angles[1], d)
    x2, y2 = {"diagonal": ("1", "1"), "sideways": ("1", "0"), "vertical": ("0", "1")}[tile]
    defs = "\n".join([
        f'    <linearGradient id="bg" x1="0" y1="0" x2="{x2}" y2="{y2}"><stop offset="0" stop-color="#FFFFFF"/>'
        '<stop offset="1" stop-color="#E9ECF0"/></linearGradient>',
        '    <linearGradient id="ring" x1="0" y1="0" x2="0" y2="1">'
        f'<stop offset="0" stop-color="{ring_top}"/><stop offset="1" stop-color="{ring_bottom}"/></linearGradient>',
        '    <mask id="balls" maskUnits="userSpaceOnUse" x="0" y="0" width="1024" height="1024">'
        '<rect width="1024" height="1024" fill="#fff"/>'
        f'<circle cx="{f(tp[0])}" cy="{f(tp[1])}" r="{f(br)}" fill="#000"/>'
        f'<circle cx="{f(bp[0])}" cy="{f(bp[1])}" r="{f(br)}" fill="#000"/></mask>',
        soft_shadow("rs", 0, std, op),
    ])
    body = f"""    <rect width="1024" height="1024" fill="url(#bg)"/>
    <g filter="url(#rs)"><circle cx="512" cy="512" r="{f(r)}" fill="none" stroke="url(#ring)" stroke-width="{f(w)}" mask="url(#balls)"/></g>"""
    if shine:
        ro, ri = r + w / 2, r - w / 2
        a0, a1 = -128.0, -22.0
        sr = r + w * .2
        x0, y0 = P(a0, sr)
        x1, y1 = P(a1, sr)
        sx, sy = P(-62, r)
        defs += "\n" + "\n".join([
            f'    <clipPath id="band"><path clip-rule="evenodd" d="M{f(512 - ro)} 512a{f(ro)} {f(ro)} 0 1 0 {f(2 * ro)} 0a{f(ro)} {f(ro)} 0 1 0 {f(-2 * ro)} 0Z'
            f'M{f(512 - ri)} 512a{f(ri)} {f(ri)} 0 1 0 {f(2 * ri)} 0a{f(ri)} {f(ri)} 0 1 0 {f(-2 * ri)} 0Z"/></clipPath>',
            f'    <linearGradient id="streak" gradientUnits="userSpaceOnUse" x1="{f(x0)}" y1="{f(y0)}" x2="{f(x1)}" y2="{f(y1)}">'
            '<stop offset="0" stop-color="#fff" stop-opacity="0"/><stop offset=".45" stop-color="#fff" stop-opacity=".42"/>'
            '<stop offset="1" stop-color="#fff" stop-opacity="0"/></linearGradient>',
            f'    <radialGradient id="sheen" gradientUnits="userSpaceOnUse" cx="{f(sx)}" cy="{f(sy)}" r="260">'
            '<stop offset="0" stop-color="#fff" stop-opacity=".16"/><stop offset="1" stop-color="#fff" stop-opacity="0"/></radialGradient>',
            glow("sblur", 9),
        ])
        body += f"""
    <g clip-path="url(#band)"><g mask="url(#balls)">
      <rect width="1024" height="1024" fill="url(#sheen)"/>
      <path d="M{f(x0)} {f(y0)} A{f(sr)} {f(sr)} 0 0 1 {f(x1)} {f(y1)}" fill="none" stroke="url(#streak)" stroke-width="{f(w * .24)}" stroke-linecap="round" filter="url(#sblur)"/>
    </g></g>"""
    return defs, body


def chosen():
    """Sandy's final pick (Ring sheen option 1, 2026-12-04), with the balls at 9 and 3 o'clock to match the game,
    where they now start left and right. The White And Black swatch of the stage picker at its proportions (ring
    radius 0.34, ring width 0.13, ball radius 0.06 of the tile, ball center 0.2 of the ring width outside the ring's
    middle, so each ball bites the ring's outer edge); the ring's top to bottom gradient #2B2D33 to #050506 with one
    soft centered shadow (blur 12, opacity 0.22); the balls cut out of the ring so they are the tile, with no
    shading, shadow or edge of their own; no added shine. The tile's white gradient runs top to bottom (it ran left
    to right while the balls were at 12 and 6), so the picture is a mirror image left to right and the two
    cutouts match; the tile keeps its drop shadow."""
    return one_white("vertical", 12, .22, shine=False, ring_top="#2B2D33", ring_bottom="#050506", ball_angles=(270, 90))


def main():
    out_c = sys.argv[1]
    svg_out = sys.argv[2] if len(sys.argv) > 2 else None
    preview = sys.argv[3] if len(sys.argv) > 3 else None
    squircle = re.search(r'<clipPath id="squircle"><path d="([^"]+)"', open(FRAME_SVG, encoding="utf-8").read()).group(1)
    defs, body = chosen()
    svg = frame(squircle, defs, body)
    if svg_out:
        with open(svg_out, "w", encoding="utf-8") as fh:
            fh.write(svg)
    with tempfile.TemporaryDirectory() as tmp:
        svg_path = os.path.join(tmp, "orbit.svg")
        png_path = preview or os.path.join(tmp, "orbit.png")
        with open(svg_path, "w", encoding="utf-8") as fh:
            fh.write(svg)
        subprocess.run(["rsvg-convert", "-w", str(SIZE), "-h", str(SIZE), svg_path, "-o", png_path], check=True)
        subprocess.run([sys.executable, "-I", os.path.join(HERE, "png_to_lvgl_icon.py"), png_path, NAME, out_c],
                       check=True)
    print("wrote %s" % out_c)


if __name__ == "__main__":
    main()
