#!/usr/bin/env python3
"""Check that the GUI export keeps the promises an opaque image makes.

An opaque export is one flat image: antialiased edges must be blended with
the background, a relation's opacity must lighten it, and nothing (not even
the grid or axes drawn by GDI) may leave a transparent pixel behind.  A
transparent export is the opposite contract: the background stays clear and
only the relation pixels carry alpha.
"""
import json
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from pngread import read_png

GUI = sys.argv[1] if len(sys.argv) > 1 else str(
    Path(__file__).resolve().parents[1] / "release" / "GrafeqReborn.exe")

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


def doc_with(relations, display=None):
    d = {
        "format": "gqjson", "version": 1,
        "view": {"xmin": -2, "xmax": 2, "ymin": -2, "ymax": 2},
        "display": {"grid": False, "axes": False, "ticks": False,
                    "uncertain": True, "bindingNormal": True,
                    "background": "#ffffff"},
        "relations": relations,
    }
    if display:
        d["display"].update(display)
    return d


def export(td, name, doc, extra=()):
    src = Path(td) / (name + '.gqjson')
    src.write_text(json.dumps(doc), encoding="utf8")
    out = Path(td) / (name + '.png')
    r = subprocess.run(
        [GUI, '--open', str(src), '--export', str(out), '--width', '240',
         '--height', '180', '--export-timeout', '8000',
         '--export-depth', '12'] + list(extra),
        capture_output=True, text=True, cwd=td, timeout=180)
    return r, out


def pixels(path):
    w, h, ch, rows = read_png(path)
    return w, h, ch, rows


REL = [{"expression": "y=sin(x)", "color": "#ff0000", "visible": True}]

with tempfile.TemporaryDirectory() as td:
    # 1. Opaque export with AA: edges are blended, the file is RGB.
    r, out = export(td, 'aa', doc_with(REL), ('--export-aa', '2'))
    check(r.returncode == 0 and out.exists(), 'opaque AA export succeeds')
    w, h, ch, rows = pixels(out)
    check(ch == 3, 'opaque export writes an RGB PNG (all pixels opaque)')
    colors = set()
    for row in rows:
        for x in range(w):
            colors.add((row[x * 3], row[x * 3 + 1], row[x * 3 + 2]))
    check(len(colors) > 2, 'antialiased edges blend into the background')
    white = (255, 255, 255)
    check(white in colors, 'background stays white')
    # A pixel that is neither white nor pure red must exist on the curve.
    check(any(c != white and c != (255, 0, 0) for c in colors),
          'a partially covered edge pixel is blended')

    # 2. Grid, axes and ticks are drawn by GDI and must stay opaque.
    r, out = export(td, 'grid', doc_with(REL, {'grid': True, 'axes': True,
                                          'ticks': True}), ('--export-aa', '1'))
    check(r.returncode == 0 and out.exists(), 'grid export succeeds')
    w, h, ch, rows = pixels(out)
    check(ch == 3, 'grid/axes pixels stay opaque')

    # 3. Relation opacity must lighten the stroke in an opaque export.
    full = [{"expression": "y=sin(x)", "color": "#ff0000",
             "visible": True, "opacity": 100}]
    half = [{"expression": "y=sin(x)", "color": "#ff0000",
             "visible": True, "opacity": 50}]
    r, out_full = export(td, 'op100', doc_with(full), ('--export-aa', '1'))
    r2, out_half = export(td, 'op50', doc_with(half), ('--export-aa', '1'))
    check(r.returncode == 0 and r2.returncode == 0,
          'opacity exports succeed')
    wf, hf, cf, rowsf = pixels(out_full)
    wh, hh, ch2, rowsh = pixels(out_half)
    def mean_green(rows, w, ch):
        total = 0
        count = 0
        for row in rows:
            for x in range(w):
                g = row[x * ch + 1]
                if g < 250:  # ink pixels only
                    total += g
                    count += 1
        return total / count if count else 255.0
    check(mean_green(rowsf, wf, cf) < mean_green(rowsh, wh, ch2),
          '50% opacity is lighter than 100% in an opaque export')

    # 4. Transparent export keeps the background clear.
    r, out = export(td, 'trans', doc_with(REL),
                    ('--export-transparent', '--export-aa', '2'))
    check(r.returncode == 0 and out.exists(), 'transparent export succeeds')
    w, h, ch, rows = pixels(out)
    check(ch == 4, 'transparent export writes an RGBA PNG')
    alphas = set()
    for row in rows:
        for x in range(w):
            alphas.add(row[x * 4 + 3])
    check(0 in alphas and max(alphas) >= 200,
          'background is clear and ink is nearly opaque')
    check(any(0 < a < 255 for a in alphas),
          'edge pixels carry partial alpha')

print("%d/%d export alpha checks passed" % (passed, passed + failed))
sys.exit(0 if failed == 0 else 1)
