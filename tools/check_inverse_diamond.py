#!/usr/bin/env python3
"""Regression checks for inverse square/diamond function domains/branches."""
from __future__ import annotations

import os
import re
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXE = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "release", "gqcli.exe")


def render(expr: str) -> tuple[int, int, int]:
    with tempfile.TemporaryDirectory() as td:
        out = os.path.join(td, "t.png")
        p = subprocess.run([EXE, "render", expr, out, "-1", "1", "-1", "1",
                            "40", "40", "2000"], capture_output=True, text=True)
    m = re.search(r"true=(\d+) uncertain=(\d+)", p.stdout)
    if not m:
        raise RuntimeError(p.stdout + p.stderr)
    return int(m.group(1)), int(m.group(2)), 1600


def main() -> int:
    checks = []
    for expr in ["Arcsind(0)=0", "Arccosd(1)=0", "Arctand(0)=0",
                 "Arcsecd(1)=0", "Arcsinq(0)=0"]:
        t, u, total = render(expr)
        checks.append((expr + " is true", t == total and u == 0))
    for expr in ["Arcsind(2)=0", "Arccosd(2)=0", "Arccscd(0.5)=0",
                 "Arcsecd(0.5)=0", "Arcsinq(2)=0", "Arccosq(2)=0"]:
        t, u, _ = render(expr)
        checks.append((expr + " is undefined", t == 0 and u == 0))
    for expr in ["Arccotd(-1)>0", "Arccotq(-1)>0", "Arcsind(0.5)>0"]:
        t, u, total = render(expr)
        checks.append((expr + " is true", t == total and u == 0))
    # Lowercase arc... is the multi-valued inverse; uppercase Arc... is the
    # single-valued principal inverse.  In a wide view the multi-valued graph
    # has more true pixels than the principal branch.
    def render_wide(expr: str) -> int:
        with tempfile.TemporaryDirectory() as td:
            out = os.path.join(td, "t.png")
            p = subprocess.run([EXE, "render", expr, out, "-4", "4", "-4", "4",
                                "160", "160", "3000"], capture_output=True, text=True)
        m = re.search(r"true=(\d+)", p.stdout)
        return int(m.group(1)) if m else -1

    for multi_expr, prin_expr in [("y=arcsind(x)", "y=Arcsind(x)"),
                                  ("y=arcsin(x)", "y=Arcsin(x)")]:
        checks.append((multi_expr + " has more branches than " + prin_expr,
                       render_wide(multi_expr) > render_wide(prin_expr)))

    failed = 0
    for name, ok in checks:
        print(("ok  " if ok else "FAIL") + "  " + name)
        failed += 0 if ok else 1
    print(f"{len(checks) - failed}/{len(checks)} inverse-diamond checks passed")
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
