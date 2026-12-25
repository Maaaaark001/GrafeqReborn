#!/usr/bin/env python3
"""Small parser regression suite for style forms not present in the corpus."""
from __future__ import annotations

import os
import subprocess
import sys

try:
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
except Exception:
    pass

EXE = sys.argv[1] if len(sys.argv) > 1 else os.path.join(
    os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
    "release", "gqcli.exe")

CASES = [
    "x in (0,1)",
    "x in [0,1]",
    "x in {0,1}",
    "x in {1,[2,3]}",
    "x notin {0,1}",
    "x not in [0,1]",
    "sin(5'33'')>0",
    "sin(30deg)>0.4",
    "y=sinh(x)/cosh(x)+tanh(x)",
    "y=csch(x)+sech(x)+coth(x)",
    "y=arcsinh(x)+arccosh(x)+arctanh(x)",
    "y=arccsch(x)+arcsech(x)+arccoth(x)",
    "y=log(x)+ln(x)+log10(x)+lg(x)",
    "y=sign(x)+sgn(x)+signum(x)",
    "true",
    "false",
    "y=gcd(x,1)",
    "y=sin(x)",
    "X=mod(x,0.8)+0.1 and y=X",
    "E=cos(x) and y=E",
    "mod(5,-3)=2",
    "y=gamma(x)",
]

failed = 0
for expr in CASES:
    proc = subprocess.run([EXE, "parse", expr], capture_output=True, text=True)
    ok = proc.returncode == 0 and proc.stdout.startswith("ok ")
    print(("ok  " if ok else "FAIL") + "  " + expr)
    if not ok:
        failed += 1
        if proc.stderr.strip():
            print("     " + proc.stderr.strip())
print(f"{len(CASES) - failed}/{len(CASES)} syntax cases passed")

# Depth limits must not be bypassed by flat associative chains: a long
# x*x*x*... product is as deep as nested parentheses (1.0.1 fix).
REJECT_CASES = [
    "x*" * 400 + "x",
    "x+" * 400 + "x",
]
for expr in REJECT_CASES:
    proc = subprocess.run([EXE, "parse", expr], capture_output=True, text=True)
    ok = proc.returncode != 0
    print(("ok  " if ok else "FAIL") + "  reject " + expr[:16] + "...")
    if not ok:
        failed += 1

# Semantics checks: a negative base has no real power except at isolated
# rational exponents, so these relations must be *decided* (no uncertain
# pixels left) instead of staying uncertain over the whole negative half.
# A thin uncertain band along y = +-|b|^x is expected for
# own "Negative Base Exponential" example.
# A negative base raised to a non-integer power is two-valued (b^r = +-|b|^r),
# so the equation draws both mirror curves and nothing else; an integer
# exponent stays an ordinary single-valued power.
RENDER_CASES = [
    ("y=(-1.5)^x", (-10, 10, -10, 10), "band"),
    ("y=(-1.5)^x", (1, 2, 5, 6), "false"),
    ("y=(-2)^x", (-1.9, -1.1, -0.5, 0.5), "band"),
    ("y=(-1.5)^3", (-3, 3, -10, 0), "band"),
    ("y=x^x", (-10, 10, -10, 10), "band"),
]
import re
import tempfile
render_failed = 0
for expr, box, want in RENDER_CASES:
    with tempfile.TemporaryDirectory() as td:
        out = os.path.join(td, "r.png")
        proc = subprocess.run([EXE, "render", expr, out] +
                              [str(v) for v in box] + ["32", "32", "6000"],
                              capture_output=True, text=True)
    m = re.search(r"true=(\d+) uncertain=(\d+) complete=(\d)", proc.stdout)
    got = tuple(int(g) for g in m.groups()) if m else (None, None, None)
    if want == "band":
        ok = got[0] is not None and got[0] > 0 and got[1] == 0 and got[2] == 1
    elif want == "false":
        ok = got[0] == 0 and got[1] == 0
    else:
        ok = False
    print(("ok  " if ok else "FAIL") + f"  render {expr} -> true/uncertain/complete {got}")
    if not ok:
        render_failed += 1
print(f"{len(RENDER_CASES) - render_failed}/{len(RENDER_CASES)} power-domain cases passed")
raise SystemExit(1 if failed or render_failed else 0)
