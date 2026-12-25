"""Time a fixed set of renders with a given gqcli.exe, taking the best of 3."""
import os, re, subprocess, sys, tempfile

CASES = [
    ("circle", "x^2 + y^2 = 25", "-6 6 -6 6 400 400 20000"),
    ("exp", "y = exp(x) - 0.5", "-4 4 -3 3 400 300 20000"),
    ("sincos", "y = sin(x)*cos(2x) + x/3", "-6 6 -3 3 500 400 20000"),
    ("implicit", "sin(x*y) = cos(x) + y^2", "-5 5 -5 5 300 300 20000"),
]

def run(exe, rel, args):
    out = subprocess.run([exe, "render", rel, os.path.join(tempfile.gettempdir(), "bench.png")]
                         + args.split(),
                         capture_output=True, text=True).stdout
    m = re.search(r"ms=([0-9.]+)", out)
    e = re.search(r"evals=(\d+)", out)
    return (float(m.group(1)) if m else None, int(e.group(1)) if e else None)

exe = sys.argv[1]
print("%-10s %10s %8s" % ("case", "evals", "best ms"))
total = 0.0
for name, rel, args in CASES:
    best = None
    evals = None
    for _ in range(3):
        ms, ev = run(exe, rel, args)
        if ms is not None:
            best = ms if best is None else min(best, ms)
            evals = ev
    total += best or 0
    print("%-10s %10s %8.1f" % (name, evals, best))
print("%-10s %10s %8.1f" % ("TOTAL", "", total))