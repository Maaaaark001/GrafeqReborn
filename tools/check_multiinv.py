#!/usr/bin/env python3
"""Regression checks for multivalued-inverse rewriting.

Covers the three rewrites added to core/parser.cpp:
  1. nested composition  f(arcF(t)) -> If(domain guard, t, 0/0)
  2. inequalities        arcF(t) <op> S  restricted to the principal branch
  3. multi-inverses inside And/Or subtrees

Usage: python tools/check_multiinv.py [path-to-gqcli.exe]
"""
from __future__ import annotations

import os
import re
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXE = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, "release", "gqcli.exe")


def render(expr: str, box: tuple[float, float, float, float],
           size: int = 40, timeout: int = 3000) -> tuple[int, int, int, bool]:
    """Render expr over box; return (true, uncertain, total, complete)."""
    x0, x1, y0, y1 = box
    with tempfile.TemporaryDirectory() as td:
        out = os.path.join(td, "t.png")
        p = subprocess.run([EXE, "render", expr, out,
                            str(x0), str(x1), str(y0), str(y1),
                            str(size), str(size), str(timeout)],
                           capture_output=True, text=True)
    m = re.search(r"true=(\d+) uncertain=(\d+) complete=(\d)", p.stdout)
    if not m:
        raise RuntimeError(p.stdout + p.stderr)
    total = size * size
    return int(m.group(1)), int(m.group(2)), total, m.group(3) == "1"


def all_true(expr: str, box=(0.45, 0.55, 0.45, 0.55), size: int = 12) -> bool:
    t, u, total, _ = render(expr, box, size)
    return t == total and u == 0


def all_false(expr: str, box=(0.45, 0.55, 0.45, 0.55), size: int = 12) -> bool:
    t, u, _, _ = render(expr, box, size)
    return t == 0 and u == 0


def settled(expr: str, box=(-2, 2, -2, 2), size: int = 40,
            timeout: int = 3000) -> bool:
    """The relation resolves at least some true pixels and is not all uncertain."""
    t, u, total, _ = render(expr, box, size, timeout)
    return t > 0 and t + u <= total


def main() -> int:
    checks: list[tuple[str, bool]] = []

    def add(name: str, ok: bool) -> None:
        checks.append((name, ok))

    # --- 1. nested composition: f(arcF(t)) -> t on the guard domain --------
    # sin(arcsin(x)) = y is y = x restricted to |x| <= 1: the same pixels as
    # y = x inside the strip, nothing outside it.
    same_inside = render("sin(arcsin(x))=y", (0.4, 0.6, 0.4, 0.6), 40)
    ref_inside = render("y=x", (0.4, 0.6, 0.4, 0.6), 40)
    add("sin(arcsin(x))=y equals y=x on |x|<=1",
        same_inside[0] == ref_inside[0] and same_inside[0] > 0)
    add("sin(arcsin(x))=y is empty for |x|>1",
        all_false("sin(arcsin(x))=y", (1.4, 1.6, 1.4, 1.6)))
    add("sin(arcsin(x))=y is empty off the line",
        all_false("sin(arcsin(x))=y", (0.4, 0.6, 0.7, 0.9)))

    # cos(arccos(x)) = y is y = x on |x| <= 1
    same_cos = render("cos(arccos(x))=y", (0.4, 0.6, 0.4, 0.6), 40)
    add("cos(arccos(x))=y equals y=x on |x|<=1",
        same_cos[0] == ref_inside[0] and same_cos[0] > 0)
    add("cos(arccos(x))=y is empty for |x|>1",
        all_false("cos(arccos(x))=y", (1.4, 1.6, 1.4, 1.6)))

    # tan(arctan(x)) = x everywhere: the forward tangent has no domain guard.
    tan_full = render("tan(arctan(x))=y", (0.4, 0.6, 0.4, 0.6), 40)
    tan_out = render("tan(arctan(x))=y", (1.4, 1.6, 1.4, 1.6), 40)
    tan_ref = render("y=x", (1.4, 1.6, 1.4, 1.6), 40)
    add("tan(arctan(x))=y equals y=x",
        tan_full[0] == ref_inside[0] and tan_out[0] == tan_ref[0] and tan_out[0] > 0)

    # hyperbolic / reciprocal guards
    add("cosh(arccosh(x))=y is empty for x<1",
        all_false("cosh(arccosh(x))=y", (0.4, 0.6, 0.4, 0.6)))
    add("csc(arccsc(x))=y is empty for |x|<1",
        all_false("csc(arccsc(x))=y", (0.4, 0.6, 0.4, 0.6)))

    # --- 2. inequalities restricted to the principal branch ----------------
    add("y>arcsin(x) renders above the curve",
        all_true("y>arcsin(x)", (0.45, 0.55, 0.9, 1.1)))
    add("y>arcsin(x) is false below the curve",
        all_false("y>arcsin(x)", (0.45, 0.55, 0.1, 0.3)))
    add("y>arcsin(x) is false where x is out of domain",
        all_false("y>arcsin(x)", (1.9, 2.1, -0.1, 0.1)))
    add("y<arccos(x) renders below the curve",
        all_true("y<arccos(x)", (0.45, 0.55, 0.4, 0.6)))
    add("y<arccos(x) is false above the curve",
        all_false("y<arccos(x)", (0.45, 0.55, 1.9, 2.1)))
    # Outside the principal range the comparison is a constant.
    add("y>arctan(x) is true above the principal range",
        all_true("y>arctan(x)", (-0.1, 0.1, 1.9, 2.1)))
    add("y<arctan(x) is true below the principal range",
        all_true("y<arctan(x)", (-0.1, 0.1, -2.1, -1.9)))
    add("y>arccos(x) is true above the principal range",
        all_true("y>arccos(x)", (-0.1, 0.1, 4.9, 5.1)))
    # Affine outer operations and a negative multiplier (which flips <op>).
    add("y>2*arcsin(x)+1 handles an affine right-hand side",
        all_true("y>2*arcsin(x)+1", (0.45, 0.55, 2.4, 2.6)))
    add("y>-arcsin(x) handles a negative multiplier",
        all_true("y>-arcsin(x)", (0.45, 0.55, -0.3, -0.1)))
    add("y=arcsinh(x) resolves",
        settled("y=arcsinh(x)", (0.9, 1.1, 0.8, 1.0)))
    add("y>arcsinh(x) resolves",
        settled("y>arcsinh(x)", (-1, 1, -1, 1)))

    # --- 3. multi-inverses inside And/Or subtrees --------------------------
    add("And subtree: y>arcsin(x) and y<1 keeps the true part",
        all_true("(y>arcsin(x)) and (y<1)", (0.45, 0.55, 0.85, 0.95)))
    add("And subtree: y>arcsin(x) and y<1 excludes y>1",
        all_false("(y>arcsin(x)) and (y<1)", (0.45, 0.55, 1.15, 1.25)))
    add("Or subtree: y<arccos(x) or y>2 keeps the second disjunct",
        all_true("(y<arccos(x)) or (y>2)", (0.45, 0.55, 2.4, 2.6)))
    add("Or subtree: y<arccos(x) or y>2 excludes the gap",
        all_false("(y<arccos(x)) or (y>2)", (0.45, 0.55, 1.5, 1.7)))
    add("nested identity inside And: sin(arcsin(x))=y and x>0",
        settled("(sin(arcsin(x))=y) and (x>0)", (0.2, 1.0, 0.2, 1.0)))

    # --- lowercase arc... is the MULTI-valued inverse, uppercase Arc... is
    # the principal one.  So arcsin(sin(x)) is the multivalued relation
    # sin(y)=sin(x): both (2,2) and the sawtooth point (2, pi-2) are on it.
    # The sawtooth-only behaviour belongs to the principal Arcsin.
    multi_line = render("y=arcsin(sin(x))", (1.99, 2.01, 1.99, 2.01), 20)[0]
    multi_saw = render("y=arcsin(sin(x))", (1.99, 2.01, 1.135, 1.148), 20)[0]
    add("y=arcsin(sin(x)) (multi) contains y=x", multi_line > 0)
    add("y=arcsin(sin(x)) (multi) contains the sawtooth branch", multi_saw > 0)
    prin_line = render("y=Arcsin(sin(x))", (1.99, 2.01, 1.99, 2.01), 20)[0]
    prin_saw = render("y=Arcsin(sin(x))", (1.99, 2.01, 1.135, 1.148), 20)[0]
    add("y=Arcsin(sin(x)) (principal) is the sawtooth, not the identity",
        prin_line == 0 and prin_saw > 0)

    # Two multi-inverses cannot be isolated; it must still parse and render.
    add("y=arcsin(x)+arcsin(y) parses and renders without crashing",
        render("y=arcsin(x)+arcsin(y)", (-2, 2, -2, 2), 20)[2] == 400)

    # --- 4. arcF(u) = arcF(v): same forward function on both sides -------
    # Both sides are multi-inverses of the SAME F, so the relation holds
    # exactly where u == v and both arguments lie in the range of F.
    # The rewrite must reproduce the reference relation below pixel for
    # pixel: same true cells, nothing left uncertain.
    def same(expr_a: str, expr_b: str, box=( -2, 2, -2, 2), size: int = 40) -> bool:
        ra = render(expr_a, box, size)
        rb = render(expr_b, box, size)
        return ra[0] == rb[0] and ra[1] == 0 and ra[3]

    add("arcsin(x)=arcsin(y) is y=x on the unit square",
        same("arcsin(x)=arcsin(y)",
             "x=y and abs(x)<=1 and abs(y)<=1"))
    add("arccos(x)=arccos(y) is y=x on the unit square",
        same("arccos(x)=arccos(y)",
             "x=y and abs(x)<=1 and abs(y)<=1"))
    add("arcsin(x)!=arcsin(y) is x!=y on the unit square",
        same("arcsin(x)!=arcsin(y)",
             "x!=y and abs(x)<=1 and abs(y)<=1"))
    add("arctan(x)=arctan(y) is y=x everywhere",
        same("arctan(x)=arctan(y)", "x=y"))
    add("arctan(x)!=arctan(y) is x!=y everywhere",
        same("arctan(x)!=arctan(y)", "x!=y"))
    add("arcsec(x)=arcsec(y) is y=x outside the open unit interval",
        same("arcsec(x)=arcsec(y)",
             "x=y and abs(x)>=1 and abs(y)>=1"))
    add("tanh(x)=tanh(y) is y=x everywhere",
        same("tanh(x)=tanh(y)", "x=y"))

    # A point where one argument is out of range satisfies nothing, so the
    # guarded form must report false (not uncertain) there.
    add("arcsin(x)=arcsin(y) is false outside the unit square",
        all_false("arcsin(x)=arcsin(y)", (1.2, 1.4, -0.5, 0.5), 12))
    add("arcsin(x)=arcsin(y) is false off the diagonal inside it",
        all_false("arcsin(x)=arcsin(y)", (0.2, 0.4, 0.6, 0.8), 12))
    add("arcsin(x)=arcsin(y) is true on the diagonal",
        settled("arcsin(x)=arcsin(y)", (0.49, 0.51, 0.49, 0.51), 12))

    # Different forward functions on the two sides are not a case of this
    # rewrite; it must still render (conservatively) without crashing.
    mixed = render("arcsin(x)=arctan(y)", (-2, 2, -2, 2), 20)
    add("arcsin(x)=arctan(y) (mixed) still renders", mixed[2] == 400)

    failed = 0
    for name, ok in checks:
        print(("ok  " if ok else "FAIL") + "  " + name)
        failed += 0 if ok else 1
    print(f"{len(checks) - failed}/{len(checks)} multi-inverse checks passed")
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
