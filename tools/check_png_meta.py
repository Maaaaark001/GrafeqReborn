#!/usr/bin/env python3
"""Check the provenance text chunks written into every exported PNG.

A PNG is the only artifact some users keep: it travels without the .gqjson
or .gqs it came from, so it has to say what relation it shows, over which
range, at which size, and how much the renderer actually proved.  This
check parses the chunk stream of files produced by gqcli and asserts both
the structure (signature, IHDR first, IEND last, every CRC correct) and the
expected tEXt key/value pairs.
"""
import json
import re
import struct
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path

CLI = sys.argv[1] if len(sys.argv) > 1 else str(
    Path(__file__).resolve().parents[1] / "release" / "gqcli.exe")
GUI = sys.argv[2] if len(sys.argv) > 2 else str(Path(CLI).with_name("GrafeqReborn.exe"))


def chunks(path):
    data = Path(path).read_bytes()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("bad signature")
    pos = 8
    out = []
    while pos < len(data):
        length, ctype = struct.unpack(">I4s", data[pos:pos + 8])
        body = data[pos + 8:pos + 8 + length]
        crc = struct.unpack(">I", data[pos + 8 + length:pos + 12 + length])[0]
        expect = zlib.crc32(ctype + body) & 0xFFFFFFFF
        if crc != expect:
            raise ValueError(f"bad CRC on {ctype!r}")
        out.append((ctype, body))
        pos += 12 + length
        if ctype == b"IEND":
            break
    return out


def text_pairs(cs):
    pairs = {}
    for ctype, body in cs:
        if ctype != b"tEXt":
            continue
        key, _, value = body.partition(b"\0")
        pairs[key.decode("latin-1")] = value.decode("latin-1")
    return pairs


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


def run(args, cwd):
    return subprocess.run([CLI] + args, capture_output=True, text=True,
                          cwd=cwd, timeout=120)


with tempfile.TemporaryDirectory() as td:
    expr = "y = sin(x*y)"
    r = run(["render-aa", expr, "aa.png", "--range", "-3", "3", "-3", "3",
             "--size", "160", "120", "--timeout", "30000"], td)
    check(r.returncode == 0, "render-aa exits 0")
    cs = chunks(Path(td) / "aa.png")
    names = [c[0] for c in cs]
    check(names[0] == b"IHDR", "IHDR comes first")
    check(names[-1] == b"IEND", "IEND comes last")
    check(names.count(b"tEXt") >= 5, "five provenance chunks")
    check(all(n in (b"IHDR", b"pHYs", b"tEXt", b"IDAT", b"IEND") for n in names),
          "no unexpected chunk types")
    # Provenance has to precede the image data: a reader that stops at the
    # first IDAT still sees the text.
    check(names.index(b"tEXt") < names.index(b"IDAT"), "tEXt precedes IDAT")
    t = text_pairs(cs)
    check(t.get("Software") == "GrafeqReborn", "Software tag")
    check(t.get("Source") == expr, "Source repeats the relation")
    check(t.get("Range") == "[-3, 3] x [-3, 3]", "Range matches the view")
    check(t.get("Size") == "160x120", "Size matches the image")
    comment = t.get("Comment", "")
    check("depth=" in comment and "aa=2" in comment and "evals=" in comment,
          "Comment records depth/aa/evals")
    check("stop=" in comment and "ms=" in comment, "Comment records stop and time")
    check("complete=1" in comment and "timed_out=0" in comment,
          "Comment records completeness and the timeout flag")

    # The exact renderer writes the same tags.
    r = run(["render", expr, "exact.png", "-1", "1", "-1", "1", "40", "40",
             "30000"], td)
    check(r.returncode == 0, "render exits 0")
    t2 = text_pairs(chunks(Path(td) / "exact.png"))
    check(t2.get("Source") == expr and t2.get("Range") == "[-1, 1] x [-1, 1]",
          "render writes the same provenance")

    # A failing render must not leave a half-written file behind.
    bad = Path(td) / "bad.png"
    r = run(["render", "y = = x", str(bad), "0", "1", "0", "1", "20", "20",
             "1000"], td)
    check(r.returncode != 0 and not bad.exists(),
          "a rejected expression writes no PNG")

    # The GUI's headless export must write the same provenance, and the
    # summary it reports must agree with what the image says about itself.
    doc = {
        "format": "gqjson", "version": 1,
        "view": {"xmin": -2, "xmax": 2, "ymin": -2, "ymax": 2},
        "display": {"grid": False, "axes": False, "ticks": False,
                    "uncertain": True, "bindingNormal": True,
                    "background": "#ffffff"},
        "relations": [{"expression": "y=sin(x)", "color": "#ff0000",
                       "visible": True},
                      {"expression": "x^2+y^2=1", "color": "#0000ff",
                       "visible": True}],
    }
    jp = Path(td) / "d.gqjson"
    pp = Path(td) / "gui.png"
    jp.write_text(json.dumps(doc), encoding="utf8")
    r = subprocess.run([GUI, "--open", str(jp), "--export", str(pp),
                        "--width", "80", "--height", "60"],
                       capture_output=True, text=True, cwd=td, timeout=60)
    check(r.returncode == 0 and pp.exists(), "GUI headless export exits 0")
    gcs = chunks(pp)
    gnames = [c[0] for c in gcs]
    check(gnames[0] == b"IHDR" and gnames[-1] == b"IEND",
          "GUI PNG structure is intact")
    gt = text_pairs(gcs)
    check(gt.get("Software") == "GrafeqReborn", "GUI writes Software")
    check("y=sin(x)" in gt.get("Source", "") and
          "x^2+y^2=1" in gt.get("Source", ""),
          "GUI Source lists every visible relation")
    check(gt.get("Range") == "[-2, 2] x [-2, 2]", "GUI Range matches the view")
    check(gt.get("Size") == "80x64", "GUI Size matches the image")
    gcomment = gt.get("Comment", "")
    check("complete=1" in gcomment and "timed_out=0" in gcomment and
          "stop=frontier exhausted" in gcomment,
          "GUI Comment records completeness, timeout and stop reason")
    m = re.search(r"true=(\d+) partial=(\d+) uncertain=(\d+)", gcomment)
    check(m is not None, "GUI Comment carries the pixel counts")
    if m:
        # Exact numbers depend on the curve, but a finished export proves
        # something and leaves nothing undecided.
        check(int(m.group(1)) > 0 and m.group(3) == "0",
              "GUI pixel counts are plausible and complete")

print(f"{passed} passed, {failed} failed")
sys.exit(0 if failed == 0 else 1)
