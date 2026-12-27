#!/usr/bin/env python3
"""Check explicit planar parametric curves: x=f(t) conjunction y=g(t).

Run with the gqcli executable:  python tools/check_parametric.py build/gqcli.exe

The renderer must not fall back to treating the free parameter as an unknown
(-1 everywhere) and exhaust the pixel budget.  It must sweep one common period
without duplication or truncation, draw the curve within a pixel, prove the
empty background, and publish intermediate frames before the sweep finishes.
"""
import json
import math
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from pngread import read_png  # noqa: E402

CLI = sys.argv[1] if len(sys.argv) > 1 else str(
    Path(__file__).resolve().parents[1] / "release" / "gqcli.exe")

passed = 0
failed = 0


def check(cond, label):
    global passed, failed
    if cond:
        passed += 1
        print("ok    " + label)
    else:
        failed += 1
        print("FAIL  " + label)


def run(args, timeout=120):
    return subprocess.run([CLI] + args, capture_output=True, text=True,
                          timeout=timeout)


def render_json(expr, out, size=400):
    p = run(["render-aa", expr, str(out), "--range", "-2.5", "2.5",
             "-2.5", "2.5", "--size", str(size), str(size),
             "--timeout", "15000", "--depth", "16", "--aa", "1", "--json"])
    try:
        data = json.loads(p.stdout)
    except ValueError:
        data = {"ok": False, "error": p.stdout + p.stderr}
    return p, data


def ink_pixels(path):
    width, height, channels, rows = read_png(path)
    ink = set()
    for y, row in enumerate(rows):
        for x in range(width):
            off = x * channels
            r, g, b = row[off], row[off + 1], row[off + 2]
            if (r + g + b) < 600:
                ink.add((x, y))
    return width, height, ink


def check_shape(path, fx, fy, label, count=30000, size=400):
    width, height, ink = ink_pixels(path)
    check(len(ink) > 500, label + ": curve has ink")
    missing = 0
    mask = set()
    for i in range(count + 1):
        t = 2.0 * math.pi * i / count
        px = (fx(t) + 2.5) / 5.0 * width - 0.5
        py = (2.5 - fy(t)) / 5.0 * height - 0.5
        cx, cy = round(px), round(py)
        if not any((cx + dx, cy + dy) in ink
                   for dx in (-1, 0, 1) for dy in (-1, 0, 1)):
            missing += 1
        for dx in range(-2, 3):
            for dy in range(-2, 3):
                mask.add((cx + dx, cy + dy))
    far = sum(1 for p in ink if p not in mask)
    check(missing == 0, label + ": full period is drawn")
    check(far == 0, label + ": no ink away from the curve")


with tempfile.TemporaryDirectory() as td:
    td = Path(td)
    expr = "x = sin(3t) && y = sin(4t)"

    p = run(["parse", expr])
    check(p.returncode == 0 and "ok type=parametric" in p.stdout,
          "parse classifies x=f(t) && y=g(t) as parametric")
    p = run(["parse", "y = sin(x)"])
    check(p.returncode == 0 and "type=parametric" not in p.stdout,
          "an ordinary two-variable relation stays non-parametric")

    out = td / "lissajous.png"
    p, data = render_json(expr, out)
    check(p.returncode == 0 and data.get("ok"),
          "the reported parametric relation renders")
    check(data.get("complete") is True and data.get("uncertain") == 0,
          "the whole view is proven, not left uncertain")
    check(data.get("true", 0) > 500, "the curve has visible pixels")
    check_shape(out, lambda t: math.sin(3 * t), lambda t: math.sin(4 * t),
                "x=sin(3t), y=sin(4t)")

    # A phase shift and a non-trivial common period: 2*pi/3 for x and pi/2
    # for y, whose least common multiple is 2*pi.
    shifted = "x = sin(3t + 1) && y = sin(4t)"
    out = td / "shifted.png"
    p, data = render_json(shifted, out, size=320)
    check(data.get("complete") is True and data.get("uncertain") == 0,
          "a shifted common period still resolves completely")
    check_shape(out, lambda t: math.sin(3 * t + 1), lambda t: math.sin(4 * t),
                "x=sin(3t+1), y=sin(4t)", size=320)

    # Continuous preview: a long period sweep must publish frames as it goes,
    # rather than show only the final result, and must publish the finished
    # sweep as well so the GUI's last visible image is the authoritative one.
    p = run(["progress", expr, "-2.5", "2.5", "-2.5", "2.5", "320", "320",
             "99.9", "--json"])
    frames = []
    for line in p.stdout.splitlines():
        if line.startswith("{"):
            frames.append(json.loads(line))
    check(p.returncode == 0 and len(frames) >= 8,
          "parametric rendering publishes repeated preview frames")
    coverage = [f.get("coverage", 0.0) for f in frames]
    check(all(b >= a for a, b in zip(coverage, coverage[1:])),
          "preview coverage never goes backwards")
    check(any(f.get("complete") is False for f in frames),
          "an unfinished sweep is not reported as complete")
    check(all(f.get("uncertain", 0) > 0 for f in frames[:-1]),
          "pixels not reached yet stay honestly uncertain")
    check(frames[-1].get("complete") is True and
          frames[-1].get("uncertain") == 0 and
          frames[-1].get("coverage", 0.0) >= 99.9,
          "the finished sweep is published as a complete final frame")
    check("ok type=parametric" in p.stdout,
          "progressive rendering keeps the parametric type")

    # A free parameter without an established period is not guessed at; it
    # keeps the ordinary two-variable semantics and must not claim completion.
    # (Do not write x = t here: a bare parameter on one side of an equation is
    # the existing relation-local definition syntax, defining t in terms of x.)
    p = run(["render-aa", "x = t^2 && y = t^3", str(td / "open.png"),
             "--range", "-2", "2", "-2", "2", "--size", "80", "80",
             "--timeout", "1000", "--json"])
    data = json.loads(p.stdout) if p.stdout.strip().startswith("{") else {}
    check(data.get("ok") is True and data.get("complete") is False,
          "unbounded parameter curve does not pretend to be complete")

print("%d/%d parametric checks passed" % (passed, passed + failed))
raise SystemExit(0 if failed == 0 else 1)
