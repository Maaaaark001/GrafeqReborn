#!/usr/bin/env python3
"""Check compat vs normal function-binding modes and factorial precedence."""
import json
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path
from pngread import rgb_rows

CLI = sys.argv[1] if len(sys.argv) > 1 else str(Path(__file__).resolve().parents[1] / "release" / "gqcli.exe")
GUI = sys.argv[2] if len(sys.argv) > 2 else str(Path(CLI).with_name("GrafeqReborn.exe"))
STATS = re.compile(r"true=(\d+) uncertain=(\d+) complete=(\d+)")


def render(expr, xmin, xmax, ymin, ymax, width=40, height=40, mode=None, out=None):
    if out is None:
        out = Path(tempfile.gettempdir()) / "gq_binding_check.png"
    env = dict(os.environ)
    env.pop("GQ_BINDING_MODE", None)
    if mode == "normal":
        env["GQ_BINDING_MODE"] = "normal"
    r = subprocess.run([CLI, "render", expr, str(out), str(xmin), str(xmax),
                        str(ymin), str(ymax), str(width), str(height), "5000"],
                       capture_output=True, text=True, env=env, timeout=30)
    m = STATS.search(r.stdout)
    if r.returncode != 0 or not m:
        raise RuntimeError(f"render failed: {expr} mode={mode}: {r.stdout} {r.stderr}")
    return int(m.group(1)), int(m.group(2)), int(m.group(3)), Path(out)


def check(cond, label):
    print(("ok    " if cond else "FAIL  ") + label)
    return 1 if cond else 0


passed = 0
# sin(x)^2: compat => sin(x^2); normal => (sin x)^2.
for mode in (None, "normal"):
    t_norm, _, _, _ = render("y=sin(x)^2", 1.9, 1.91, 0.80, 0.95, mode=mode)
    t_neg, _, _, _ = render("y=sin(x)^2", 1.9, 1.91, -0.60, -0.30, mode=mode)
    if mode is None:
        passed += check(t_norm == 0 and t_neg > 0, "compat mode sin(x)^2 = sin(x^2)")
    else:
        passed += check(t_norm > 0 and t_neg == 0, "Normal mode sin(x)^2 = (sin x)^2")

# sin^2x is (sin x)^2 in both modes.
for mode in (None, "normal"):
    t, _, _, _ = render("y=sin^2x", 1.9, 1.91, 0.80, 0.95, mode=mode)
    passed += check(t > 0, f"sin^2x squares sin ({mode or 'compat'} mode)")

# Postfix factorial binds tighter than exponentiation.
for mode in (None, "normal"):
    t1, _, c1, _ = render("y=2^3!", -1, 1, 63, 65, mode=mode)
    t2, _, c2, _ = render("y=3!^2", -1, 1, 35, 37, mode=mode)
    passed += check(t1 > 0 and t2 > 0, f"factorial precedence 2^3! and 3!^2 ({mode or 'compat'} mode)")

# Unparenthesised argument: sin2x remains sin(2x); compare rendered masks.
a = render("y=sin2x", 0, 1, 0, 1, 80, 80, out=Path(tempfile.gettempdir()) / "gq_sin2a.png")[3]
b = render("y=sin(2x)", 0, 1, 0, 1, 80, 80, out=Path(tempfile.gettempdir()) / "gq_sin2b.png")[3]
wa, ha, ra = rgb_rows(a)
wb, hb, rb = rgb_rows(b)
same = wa == wb and ha == hb and all(x == y for x, y in zip(ra, rb))
passed += check(same, "sin2x = sin(2x) in both modes")

# Structurally identical operands are proven without independent interval bounds.
for mode in (None, "normal"):
    t, u, c, _ = render("sin(x)<=sin(x)", -1, 1, -1, 1, mode=mode)
    passed += check(t == 1600 and u == 0 and c == 1, f"identical operands short-circuit ({mode or 'compat'} mode)")
    t, u, c, _ = render("x^2=x^2", -1, 1, -1, 1, mode=mode)
    passed += check(t == 1600 and u == 0 and c == 1, f"x^2=x^2 is true ({mode or 'compat'} mode)")

# An inexact constant whose exact value lands on a pixel boundary still draws
# its horizontal equality line (ln(e)=1 in a y range 0..4 with 40 rows).
t, u, c, _ = render("y=ln(e)", -1, 1, 0, 4, 30, 40)
passed += check(t > 0, "inexact constant equality on a pixel boundary draws")

# The GUI/JSON path carries the binding mode.
with tempfile.TemporaryDirectory() as td:
    for normal in (False, True):
        doc = {
            "format": "gqjson", "version": 1,
            "view": {"xmin": 1.9, "xmax": 1.91, "ymin": 0.80, "ymax": 0.95},
            "display": {"grid": False, "axes": False, "ticks": False,
                        "uncertain": True, "bindingNormal": normal,
                        "background": "#ffffff"},
            "relations": [{"expression": "y=sin(x)^2", "color": "#ff0000", "visible": True}],
        }
        jp = Path(td) / f"bind_{normal}.gqjson"
        pp = Path(td) / f"bind_{normal}.png"
        jp.write_text(json.dumps(doc), encoding="utf8")
        r = subprocess.run([GUI, "--open", str(jp), "--export", str(pp),
                            "--width", "60", "--height", "40"],
                           capture_output=True, text=True, timeout=30)
        red = 0
        if pp.exists():
            w, h, rows = rgb_rows(pp)
            for row in rows:
                for x in range(w):
                    r0, g0, b0 = row[x * 3], row[x * 3 + 1], row[x * 3 + 2]
                    if r0 > 200 and g0 < 100:
                        red += 1
        if normal:
            passed += check(r.returncode == 0 and red > 0, "gqjson bindingNormal=true uses normal binding")
        else:
            passed += check(r.returncode == 0 and red == 0, "gqjson bindingNormal=false uses compat binding")

print(f"{passed}/14 binding checks passed")
sys.exit(0 if passed == 14 else 1)
