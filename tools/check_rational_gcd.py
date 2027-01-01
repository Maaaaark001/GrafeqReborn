#!/usr/bin/env python3
"""Headless regression test for exact rational gcd/lcm arguments.

The grapher generalizes gcd/lcm to reals: for a = p/q and b = r/s in lowest terms
the largest rational d with a/d and b/d integral is gcd(p*s, r*q)/(q*s), so
both arguments being exact rationals must classify as a point interval rather
than the conservative [0, min(|a|,|b|)] over-approximation.  The probe uses
`gqcli progress`, which reports how much of the canvas was decided.
"""
from __future__ import annotations

import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXE = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "build", "gqcli.exe")


def classify(relation: str, view=None) -> dict:
    cmd = [EXE, "progress", relation]
    if view is not None:
        cmd += [str(v) for v in view] + ["100"]
    out = subprocess.run(cmd, capture_output=True,
                         text=True, timeout=120).stdout
    lines = [l for l in out.splitlines() if l.startswith("pass=")]
    line = lines[-1] if lines else out.splitlines()[0]
    return {k: float(v) for k, v in re.findall(r"(\w+)=([0-9.]+)", line)}


def main() -> int:
    checks = []
    # True statements must be fully decided and fully covered.
    for relation in (
        "gcd(1.5,2.25)=0.75",
        "gcd(0,2.5)=2.5",
        "gcd(12,18)=6",
        "gcd(-6,4)=2",
        "lcm(1.5,2.25)=4.5",
        "lcm(4,6)=12",
    ):
        r = classify(relation)
        ok = r.get("complete") == 1 and r.get("coverage") == 100 and \
            r.get("true") > 0 and r.get("uncertain") == 0
        checks.append((f"{relation} is decided true", ok))
    # A false statement must be decided false, with no uncertain pixels.
    for relation in (
        "gcd(1.5,2.25)=0.7",
        "lcm(1.5,2.25)=3",
        "gcd(12,18)=4",
    ):
        r = classify(relation)
        ok = r.get("complete") == 1 and r.get("coverage") == 100 and \
            r.get("true") == 0 and r.get("uncertain") == 0
        checks.append((f"{relation} is decided false", ok))

    # Measure-zero rational gcd solutions: the real gcd of rationals is d/q,
    # so y = gcd(x, 1) is true only at x = p/q, y = 1/q.  The renderer has to
    # find those rational witnesses explicitly; dyadic point samples alone
    # render nothing here (the old result was true=0, complete=1).
    witness_cases = (
        ("y=gcd(x,1)", (0, 3, 0, 1.6, 120, 80), 200,
         "rational witnesses on y=gcd(x,1)"),
        ("y=gcd(x,2)", (0, 3, 0, 1.6, 120, 80), 200,
         "rational witnesses on y=gcd(x,2)"),
        ("x=gcd(y,1)", (0, 3, 0, 1.6, 120, 80), 100,
         "rational witnesses on x=gcd(y,1)"),
        ("gcd(x-y,4)=4", (-2, 2, -2, 2, 80, 80), 40,
         "rational line gcd(x-y,4)=4"),
        ("2/pi*Arctan(y)/abs(x)*root(9,sin(2/3*sqrt(x^2+y^2)))"
         "<3*gcd(x-y+32,4)-2", (-10, 10, -10, 10, 80, 80), 3000,
         "Strokes-like gcd stripes"),
    )
    for relation, view, min_true, name in witness_cases:
        r = classify(relation, view)
        ok = r.get("complete") == 1 and r.get("coverage") == 100 and \
            r.get("true", 0) >= min_true and r.get("uncertain") == 0
        checks.append((f"{name} (true>={min_true})", ok))
    # Above y=1 no rational gcd(x,1) result can occur: the witness search must
    # not paint anything there.
    r = classify("y=gcd(x,1)", (0, 3, 2, 3, 80, 80))
    checks.append(("y=gcd(x,1) is empty above y=1",
                   r.get("complete") == 1 and r.get("coverage") == 100 and
                   r.get("true") == 0 and r.get("uncertain") == 0))

    failed = 0
    for name, ok in checks:
        print(("ok    " if ok else "FAIL  ") + name)
        if not ok:
            failed += 1
    print(f"{len(checks) - failed}/{len(checks)} rational gcd/lcm checks passed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
