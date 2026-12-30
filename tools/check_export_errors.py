#!/usr/bin/env python3
"""Check that a failed headless export says why, in a machine-readable way.

An export fails for reasons a caller has to tell apart without parsing
prose: an unwritable path and a degenerate view range are different
problems, and `--export-report` is the channel that carries the answer.
Every failure has to name its `GqError` reason (the same string
`gq_strerror()` returns), still print the detail, exit non-zero, and leave
no half-written PNG behind (the image is written to a temporary path and
renamed into place, so a failed write leaves no temporary file either); a
success still starts with "png ".
"""
import json
import subprocess
import sys
import tempfile
from pathlib import Path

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


DOC = {
    "format": "gqjson", "version": 1,
    "view": {"xmin": -2, "xmax": 2, "ymin": -2, "ymax": 2},
    "display": {"grid": False, "axes": False, "ticks": False,
                "uncertain": True, "bindingNormal": True,
                "background": "#ffffff"},
    "relations": [{"expression": "y=sin(x)", "color": "#ff0000",
                   "visible": True}],
}


def export(td, out, report, extra=()):
    return subprocess.run(
        [GUI, "--open", str(Path(td) / "d.gqjson"), "--export", str(out),
         "--export-report", str(report), "--width", "64", "--height", "48",
         "--export-timeout", "4000"] + list(extra),
        capture_output=True, text=True, cwd=td, timeout=120)


def report_text(path):
    try:
        return Path(path).read_text(encoding="utf8")
    except OSError:
        return ""


with tempfile.TemporaryDirectory() as td:
    doc = Path(td) / "d.gqjson"
    doc.write_text(json.dumps(DOC), encoding="utf8")

    good = Path(td) / "good.png"
    good_report = Path(td) / "good.txt"
    r = export(td, good, good_report)
    text = report_text(good_report)
    check(r.returncode == 0, "a valid export exits 0")
    check(text.startswith("png "), "a valid export reports a png summary")
    check("stop=" in text and "evals=" in text, "the summary names stop and evals")
    check(good.exists() and good.read_bytes()[:8] == b"\x89PNG\r\n\x1a\n",
          "the valid export wrote a PNG")
    check(not Path(str(good) + ".tmp").exists(),
          "a successful export leaves no temporary file")

    # An unwritable destination: the parent directory does not exist.  The
    # reason must be the file access, not a rendering failure.
    missing = Path(td) / "missing" / "x.png"
    missing_report = Path(td) / "missing.txt"
    r = export(td, missing, missing_report)
    text = report_text(missing_report)
    check(r.returncode != 0, "an unwritable path exits non-zero")
    check(text.startswith("error could not access the file:"),
          "the report names the file-access reason")
    check("Could not write PNG" in text, "the report keeps the writer detail")
    check(not missing.exists(), "the failed export wrote no PNG")
    check("could not access the file" in r.stderr,
          "stderr names the same reason")

    # A degenerate view range is an argument error, told apart from the
    # file-access one above.
    bad_range = Path(td) / "range.png"
    range_report = Path(td) / "range.txt"
    r = export(td, bad_range, range_report, ["--export-range", "0", "0", "0", "1"])
    text = report_text(range_report)
    check(r.returncode != 0, "a degenerate range exits non-zero")
    check(text.startswith("error invalid argument:"),
          "the report names the argument reason")
    check("Invalid export range" in text, "the report keeps the range detail")
    check(not bad_range.exists(), "the rejected range wrote no PNG")

    # Publishing the image is a rename: a target that cannot be replaced (a
    # directory) fails, leaves the directory alone, and leaves no temporary
    # file behind, so a later export to the same name is not blocked.
    blocked = Path(td) / "blocked.png"
    blocked.mkdir()
    blocked_report = Path(td) / "blocked.txt"
    r = export(td, blocked, blocked_report)
    text = report_text(blocked_report)
    check(r.returncode != 0, "an unreplaceable target exits non-zero")
    check(text.startswith("error could not access the file:"),
          "the unreplaceable target names the file-access reason")
    check(blocked.is_dir(), "the unreplaceable target is left alone")
    check(not Path(td, "blocked.png.tmp").exists(),
          "the failed write leaves no temporary file")

    # The earlier good PNG is untouched by the failures that followed.
    check(good.exists() and good.read_bytes()[:8] == b"\x89PNG\r\n\x1a\n",
          "a failed export leaves the previous PNG intact")

    # Batch export (P3-3): one line per viewport, `name x0 x1 y0 y1`; a bad
    # line is reported and the run exits non-zero while the good ones land.
    batch_list = Path(td) / "views.txt"
    batch_list.write_text("full -2 2 -2 2\nzoom -1 1 -1 1\n", encoding="utf8")
    batch_dir = Path(td) / "batch"
    batch_report = Path(td) / "batch.txt"
    r = subprocess.run(
        [GUI, "--open", str(Path(td) / "d.gqjson"),
         "--export-batch", str(batch_list), "--export-dir", str(batch_dir),
         "--export-report", str(batch_report), "--width", "64",
         "--height", "48", "--export-timeout", "4000"],
        capture_output=True, text=True, cwd=td, timeout=120)
    check(r.returncode == 0, "a clean batch list exits zero")
    check((batch_dir / "full.png").exists() and (batch_dir / "zoom.png").exists(),
          "batch export writes one PNG per view")
    text = report_text(batch_report)
    check(text.count("stop=") == 2, "the batch report has one line per view")
    bad_list = Path(td) / "badviews.txt"
    bad_list.write_text("good 0 1 0 1\nbad 1 0 0 1\n", encoding="utf8")
    bad_dir = Path(td) / "badbatch"
    bad_report = Path(td) / "badbatch.txt"
    r = subprocess.run(
        [GUI, "--open", str(Path(td) / "d.gqjson"),
         "--export-batch", str(bad_list), "--export-dir", str(bad_dir),
         "--export-report", str(bad_report), "--width", "64",
         "--height", "48"],
        capture_output=True, text=True, cwd=td, timeout=120)
    check(r.returncode != 0, "a bad batch line exits non-zero")
    check("bad line" in report_text(bad_report),
          "the batch report names the bad line")
    check((bad_dir / "good.png").exists(),
          "the good views of a bad batch still land")

print("%d checks passed, %d failed" % (passed, failed))
sys.exit(0 if failed == 0 else 1)
