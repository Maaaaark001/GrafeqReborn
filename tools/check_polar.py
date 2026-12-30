#!/usr/bin/env python3
"""Headless regression test for true Polar View r/theta wedges."""
from __future__ import annotations

import json
import os
import subprocess
import sys
import tempfile

from pngread import rgb_rows

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXE = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "release", "GrafeqReborn.exe")
BLUE = (0, 85, 204)


def render(relation: str, rmin: float, rmax: float,
           theta_min: float, theta_max: float, color: str = "#0055cc"):
    doc = {
        "format": "gqjson",
        "version": 1,
        "view": {"xmin": -6, "xmax": 6, "ymin": -6, "ymax": 6},
        "display": {
            "grid": False, "polar": True, "polarRMin": rmin, "polarRMax": rmax,
            "polarThetaMin": theta_min, "polarThetaMax": theta_max,
            "axes": False, "ticks": False, "uncertain": True,
            "gpuPreview": False, "background": "#ffffff",
        },
        "relations": [{"expression": relation, "color": color, "visible": True}],
    }
    with tempfile.TemporaryDirectory() as td:
        src = os.path.join(td, "scope.gqjson")
        out = os.path.join(td, "scope.png")
        with open(src, "w", encoding="utf-8") as f:
            json.dump(doc, f)
        subprocess.run([EXE, "--open", src, "--export", out,
                        "--width", "240", "--height", "240"], check=True)
        return rgb_rows(out)


def is_color(img, x: int, y: int, color: tuple[int, int, int]) -> bool:
    width, height, rows = img
    if x < 0 or y < 0 or x >= width or y >= height:
        return False
    row = rows[y]
    r, g, b = row[x * 3], row[x * 3 + 1], row[x * 3 + 2]
    if (r, g, b) == color:
        return True
    # An opaque export blends partial coverage with the white background, so
    # a pixel counts as ink when it lies on that blend line and carries at
    # least a quarter of the relation colour.
    cover = max((255 - c) / max(1, 255 - tc)
                for c, tc in zip((r, g, b), color) if tc < 255)
    on_line = all(abs((255 - c) - cover * (255 - tc)) <= 10
                  for c, tc in zip((r, g, b), color))
    return on_line and cover >= 0.25


def main() -> int:
    failed = 0
    # Quarter annulus 0..90 degrees, r in [2,4].  Its Cartesian bounding box
    # [0,4]x[0,4] fills the 240x240 canvas (60 px per unit, origin at the
    # bottom-left corner).
    sector = render("r<=4", 2, 4, 0, 90)
    checks = [
        ("sector: (3,1) inside", is_color(sector, 180, 180, BLUE)),
        ("sector: (2,3) inside", is_color(sector, 120, 60, BLUE)),
        ("sector: inner hole empty", not is_color(sector, 60, 180, BLUE)),
        ("sector: outside rmax empty", not is_color(sector, 180, 60, BLUE)),
    ]

    # Wrapped sector 300..60 degrees, r in [2,4].  Bbox is x=[2,4],
    # y=[-3.464,3.464]; the canvas view is x=[-0.464,6.464], y=[-3.464,3.464].
    wrap = render("r<=4", 2, 4, 300, 60, "#cc0000")
    RED = (204, 0, 0)
    checks += [
        ("wrap: +x ray inside", is_color(wrap, 120, 120, RED)),
        ("wrap: upper outside wedge", not is_color(wrap, 33, 51, RED)),
        ("wrap: lower outside wedge", not is_color(wrap, 33, 189, RED)),
        ("wrap: inner hole empty", not is_color(wrap, 51, 120, RED)),
    ]

    # The Polar sector example is the half-plane wedge of the rose.  Its
    # scope must start at the pole (rmin = 0): an inner radius cuts the petal
    # tips off and looks like a hole in the drawing.  The half-plane bbox
    # [-3,3]x[0,3] fills the 240x240 canvas at 40 px/unit, pole at (120,180).
    half_rose = render("r = 2*sin(3*theta)", 0, 3, 0, 180, "#cc0000")
    hole = render("r = 2*sin(3*theta)", 0.5, 3, 0, 180, "#cc0000")
    def pole_ink(img):
        return sum(is_color(img, x, y, RED)
                   for y in range(168, 193)
                   for x in range(108, 133)
                   if (x - 120) ** 2 + (y - 180) ** 2 < 12 ** 2)
    checks += [
        ("half-rose reaches the pole", pole_ink(half_rose) > 0),
        ("half-rose with rmin=0.5 leaves a hole", pole_ink(hole) == 0),
    ]

    # Full-circle polar view gives a centred disc; no theta clipping, no hole.
    full = render("r<=4", 0, 4, 0, 360, "#008800")
    GREEN = (0, 136, 0)
    checks += [
        ("full: centre filled", is_color(full, 120, 120, GREEN)),
        ("full: (2,1) filled", is_color(full, 165, 90, GREEN)),
        ("full: (3,3) outside", not is_color(full, 210, 30, GREEN)),
        ("full: (-2,-1) filled", is_color(full, 75, 150, GREEN)),
    ]

    # Angular clipping inside the wedge bbox: theta 0..120 has bbox
    # x=[-2,4], y=[0,3.464] -> 240 wide gives 40 px/unit, view x=[-2,4],
    # y=[-1.268,4.732].  World (-1.43,2.05) has r~2.5 at 125 degrees.
    wedge = render("r<=4", 2, 4, 0, 120, "#0055cc")
    px = int(round((-1.43 + 2.0) * 40))
    py = int(round((4.732 - 2.05) * 40))
    checks += [
        ("wedge: theta 60 inside", is_color(wedge, int(round((1.75 + 2.0) * 40)),
                                            int(round((4.732 - 3.031) * 40)), BLUE)),
        ("wedge: theta 125 clipped", not is_color(wedge, px, py, BLUE)),
    ]

    for name, ok in checks:
        print(("ok  " if ok else "FAIL") + "  " + name)
        if not ok:
            failed += 1
    print(f"{len(checks) - failed}/{len(checks)} polar checks passed")
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
