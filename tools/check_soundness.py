#!/usr/bin/env python3
"""Soundness and contract checks that the renderer must never regress.

Run with the gqcli executable:  python tools/check_soundness.py build/gqcli.exe
"""
import os
import re
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
EXE = sys.argv[1] if len(sys.argv) > 1 else str(ROOT / 'build' / 'gqcli.exe')
passed = 0
total = 0


def check(cond, name):
    global passed, total
    total += 1
    if cond:
        passed += 1
        print('ok    ' + name)
    else:
        print('FAIL  ' + name)


def run(args, timeout=120):
    return subprocess.run([EXE] + args, capture_output=True, text=True, timeout=timeout)


def render_aa(relation, rng, size, out_dir, extra=None):
    alpha = Path(out_dir) / ('a_%d.raw' % total)
    png = Path(out_dir) / ('p_%d.png' % total)
    args = ['render-aa', relation, str(png), '--range'] + [str(v) for v in rng] + \
           ['--size', str(size), str(size), '--timeout', '8000', '--depth', '12',
            '--aa', '2', '--alpha-raw', str(alpha)]
    if extra:
        args += extra
    r = run(args)
    data = alpha.read_bytes() if alpha.exists() else b''
    return r, data


def main():
    with tempfile.TemporaryDirectory() as td:
        # 1. Equality curves are stroked from extracted geometry, so their
        #    alpha is a continuous coverage value.  Filled predicates still
        #    count proven sub-samples: with aa=2 each alpha is k/4 of 255,
        #    never the old undecided +128 trick.
        r, data = render_aa('x^2+y^2=25', (-6, 6, -6, 6), 80, td)
        vals = set(data)
        check(r.returncode == 0 and len(data) == 80 * 80,
              'curve aa alpha raw written')
        check(vals <= set(range(256)) and any(0 < v < 255 for v in vals),
              'curve aa produces continuous intermediate coverage')

        r, data = render_aa('x^2+y^2<25', (-6, 6, -6, 6), 80, td)
        allowed = {0, 64, 128, 191, 255}
        vals = set(data)
        check(r.returncode == 0 and len(data) == 80 * 80,
              'filled aa alpha raw written')
        check(vals <= allowed,
              'filled aa alpha is a multiple of 1/4 (%s)' % sorted(vals))
        check(any(v not in (0, 255) for v in vals),
              'filled aa produces intermediate coverage')

        # 1b. A dense family of implicit branches must render completely.
        #     The old point-sampled leaf dropped segments near the poles even
        #     at high supersampling; the geometric curve renderer closes them.
        r, data = render_aa('y=sin(x+y)/cos(x*y)', (-20, 20, -20, 20), 320, td)
        check(r.returncode == 0 and len(data) == 320 * 320 and
              any(b > 0 for b in data),
              'dense implicit curve family renders')
        check('complete=1' in r.stdout and 'uncertain=0' in r.stdout,
              'dense implicit curve family resolves completely')

        # 1b2. An off-axis window of the same dense family: the old
        #      neighbour prefilter skipped whole cells whose four corner signs
        #      agreed, leaving blank diagonal swathes even though the render
        #      reported complete.  At 320x320 the correct spacing between
        #      adjacent branches is at most 5 px; a skipped region shows up as
        #      a much longer white run in a row or column.
        r, data = render_aa('y=sin(x+y)/cos(x*y)',
                            (26.721718, 33.275318, 27.554147, 32.797027),
                            320, td)
        white = [v >= 250 for v in data]
        def longest_white_run(values):
            longest = current = 0
            for v in values:
                current = current + 1 if v else 0
                if current > longest:
                    longest = current
            return longest
        gap = max(max(longest_white_run(white[r * 320:(r + 1) * 320])
                          for r in range(320)),
                  max(longest_white_run(white[c::320]) for c in range(320)))
        check(r.returncode == 0 and len(data) == 320 * 320 and gap <= 6,
              'off-axis dense family has no skipped-cell gaps')
        check('complete=1' in r.stdout and 'uncertain=0' in r.stdout,
              'off-axis dense family is resolved completely')

        # 1c. Clearing denominators is only valid on their nonzero domain.
        #     (x*y)/x cancels to y, so y = (x*y)/x + 1 is unsatisfiable; the
        #     unguarded cleared form would paint its spurious x=0 line.
        r, data = render_aa('y = (x*y)/x + 1', (-1, 1, -1, 1), 80, td)
        check(r.returncode == 0 and all(b == 0 for b in data),
              'cancelled denominator factor leaves no spurious branch')
        check('complete=1' in r.stdout and 'uncertain=0' in r.stdout,
              'unsatisfiable cleared relation is still complete')

        # A denominator factor hidden in a sum must be factored out and
        # cancelled too.  y = (x*y + x)/x is y = y + 1, unsatisfiable; the
        # spurious x=0 line must not even survive as false ink.
        r, data = render_aa('y = (x*y + x)/x', (-1, 1, -1, 1), 80, td)
        check(r.returncode == 0 and all(b == 0 for b in data),
              'sum-hidden denominator factor leaves no spurious branch')
        check('complete=1' in r.stdout and 'uncertain=0' in r.stdout,
              'sum-hidden cancelled relation is still complete')

        # A factor hidden inside a power is not symbolically cancelled.  For
        # x!=0 this relation is y = y + x, hence unsatisfiable; the spurious
        # x=0 branch has even multiplicity, so the domain proof, not the sign
        # test, is what must discard it.
        r, data = render_aa('y = (x*y + x^2)/x', (-1, 1, -1, 1), 80, td)
        check(r.returncode == 0 and all(b == 0 for b in data),
              'power-hidden denominator branch leaves no spurious ink')
        check('complete=1' in r.stdout and 'uncertain=0' in r.stdout,
              'power-hidden context is still complete')

        # This cleared form also has a sign-changing spurious x=0 branch,
        # while y = x/(1-x) is a real branch on x!=0.  An unaligned range
        # used to let the bisected vertical branch pass the nonzero test as
        # a solid line.  The genuine curve must survive and no column may
        # carry the vertical stroke.
        r, data = render_aa('y = (x^2*y + x^2)/x',
                            (-1.03, 0.97, -1.01, 0.99), 80, td)
        tall = max(sum(1 for v in data[c::80] if v > 64) for c in range(80))
        check(r.returncode == 0 and 'true=0' not in r.stdout and tall < 20,
              'sign-changing pole branch is dropped, real branch kept')
        check('uncertain=0' in r.stdout and 'complete=1' in r.stdout,
              'unaligned pole check proves the domain everywhere it draws')

        # 2. A relation false everywhere must paint nothing at all.
        r, data = render_aa('x^2+y^2 = -1', (-3, 3, -3, 3), 48, td)
        check(r.returncode == 0 and all(b == 0 for b in data),
              'unsatisfiable relation paints nothing')

        # 3. A relation true everywhere must fill the frame.
        r, data = render_aa('x^2+y^2 < 100', (-3, 3, -3, 3), 48, td)
        check(r.returncode == 0 and all(b == 255 for b in data),
              'satisfiable relation fills the frame')

        # 4. x! = 1 is false on 1 < x < 2 (Gamma(1.5) = 0.886): the old
        #    factorial hull reported it as proven true.
        r, data = render_aa('x! = 1', (1.2, 1.4, -1, 1), 40, td)
        check(r.returncode == 0 and all(b == 0 for b in data),
              'x! = 1 has no proven true pixels in 1 < x < 2')

        # 5. Odd roots exist on the negative half-line.
        r, data = render_aa('y = x^(1/3)', (-2, -1, -2, 0), 48, td)
        check(r.returncode == 0 and any(b > 0 for b in data),
              'odd root draws on negative x')

        # 5b. A decimal approximation of 1/3 must not be promoted to the
        #     rational 1/3, while an equal rational keeps the odd-root branch.
        r, data = render_aa('y = x^0.3333333333', (-2, -1, -2, 0), 48, td)
        check(r.returncode == 0 and all(b == 0 for b in data),
              'decimal exponent is not promoted to a rational odd root')
        r, data = render_aa('y = x^(2/6)', (-2, -1, -2, 0), 48, td)
        check(r.returncode == 0 and any(b > 0 for b in data),
              'equal rational exponent keeps the odd root')

        # 5c. Constant folding must not replace a transcendental constant by
        #     its nearest double: sin(2*pi) is 0, not a tiny negative number.
        r, data = render_aa('sin(2*pi) < 0', (-1, 1, -1, 1), 32, td)
        check(r.returncode == 0 and all(b == 0 for b in data),
              'sin(2*pi) is not folded to a negative double')

        # 6. The timeout is a wall-clock budget, not a per-part allowance.
        t0 = time.monotonic()
        r = run(['render-aa', 'y=sin(1/x)', str(Path(td) / 'slow.png'),
                 '--range', '-1', '1', '-1', '1', '--size', '400', '400',
                 '--timeout', '150', '--depth', '16', '--aa', '1'])
        elapsed = time.monotonic() - t0
        check(r.returncode == 0 and elapsed < 1.5,
              'timeout respected (%.2fs for a 0.15s budget)' % elapsed)

        # 7. Non-ASCII export paths work (the old narrow fopen broke them).
        p = Path(td) / '图形-测试.png'
        r = run(['render-aa', 'y=x', str(p), '--range', '-1', '1', '-1', '1',
                 '--size', '32', '32', '--timeout', '2000', '--depth', '8', '--aa', '1'])
        check(r.returncode == 0 and p.exists() and p.stat().st_size > 0,
              'non-ASCII export path works')

        # 8. Pathological nesting fails with a message, not a stack overflow.
        deep = '(' * 5000 + 'x' + ')' * 5000
        r = run(['parse', deep])
        check(r.returncode == 1 and 'nesting too deep' in (r.stderr + r.stdout),
              'deep nesting rejected cleanly')

        # 8b. A flat associative chain builds a left-deep tree without
        #     recursive descent; the height check must still reject it.
        chain = '*'.join(['x'] * 1000) + ' = 1'
        r = run(['parse', chain])
        check(r.returncode == 1 and 'nesting too deep' in (r.stderr + r.stdout),
              'flat associative chain rejected cleanly')

        # 8c. A huge exponent must not be narrowed to 32 bits and handed to
        #     the exact power code (it used to spin for minutes).
        try:
            r = run(['parse', 'x^(2^4294967296) = 1'], timeout=10)
            ok = r.returncode == 0
        except subprocess.TimeoutExpired:
            ok = False
        check(ok, 'huge integer exponent parses promptly')

        # 9. Out-of-range literals are errors, not infinities or zeros.
        r = run(['parse', 'y=1e999'])
        check(r.returncode == 1 and 'out of range' in (r.stderr + r.stdout),
              '1e999 rejected')
        r = run(['parse', 'y=1e-999'])
        check(r.returncode == 1, '1e-999 rejected')

        # 10. Preview refinement must not report pixels as uncertain when the
        #     leaf samples are already decisively false.  y = sin(x*y) has a
        #     dependent interval (y and sin(x*y) share y) near the cusp at
        #     x = 1; the old progressive leaf treated every non-true leaf as
        #     uncertain and left a permanent pink wedge there.
        r = run(['progress', 'y = sin(x*y)', '-0.53196633', '2.8234769',
                 '-1.3878545', '1.2965', '300', '200', '100'])
        last = [ln for ln in r.stdout.splitlines() if ln.startswith('pass=')]
        check(r.returncode == 0 and bool(last) and
              'uncertain=0' in last[-1] and 'complete=1' in last[-1],
              'preview leaf does not mark decided-false pixels uncertain')

        # 11. The double-interval fast path must agree with the Arb-only
        #     evaluator: the fast pre-pass may only return a verdict the
        #     rigorous evaluator would also accept.  GQ_NO_FAST_EVAL=1 turns
        #     it off for the comparison; the report line (minus its timing)
        #     must be identical.
        def report(rel, extra_env):
            env = dict(os.environ)
            env.update(extra_env)
            out_png = str(Path(td) / 'fast_cmp.png')
            alpha = Path(td) / 'fast_cmp.raw'
            p = subprocess.run([EXE, 'render-aa', rel, out_png,
                                '--range', '-2', '2', '-2', '2',
                                '--size', '160', '160', '--timeout', '8000',
                                '--depth', '10', '--aa', '1',
                                '--alpha-raw', str(alpha)],
                               capture_output=True, text=True, env=env, timeout=120)
            line = [ln for ln in p.stdout.splitlines()
                    if ln.startswith('ok ') or ln.startswith('error')]
            text = line[-1] if line else p.stderr.strip()
            text = re.sub(r' ms=.*', '', text)
            text = re.sub(r' evals=\d+', '', text)
            data = alpha.read_bytes() if alpha.exists() else b''
            return text, data

        relations = ['y=sin(x*y)', 'y=sin(1/x)', 'x^2+y^2<9', 'y=cos(x)^2',
                     'sin(x)*sin(y)>=cos(x)+cos(y)', 'y=x^(1/3)', 'y=floor(x)',
                     'abs(x)+abs(y)<4', 'y=tan(x)', 'y=exp(-x^2)*sin(3x)']
        same = 0
        for rel in relations:
            a = report(rel, {})
            b = report(rel, {'GQ_NO_FAST_EVAL': '1'})
            if a == b and len(a[1]) > 0:
                same += 1
        check(same == len(relations),
              'fast interval path agrees with Arb on %d relations' % same)

        # 12. A conjunction whose equality conjunct has discontinuous
        #     arguments (mod/floor) must not report the curve as proven false
        #     when the leaf samples miss: the pixel stays uncertain, or the
        #     branch is proven.  It used to come back complete=true, true=0.
        p = run(['render',
                 '(1+99floor(mod(floor(y)2^|x|,2)))(mod(x,1)-1/2)^2'
                 '+(mod(y,1)-1/2)^2=0.15 && floor(-lgy)<x<0<2<y',
                 str(Path(td) / 'mod_conj.png'),
                 '-7', '0', '80', '82', '128', '128', '6000'])
        m = re.search(r'true=(\d+) uncertain=(\d+) complete=(\d)', p.stdout)
        check(p.returncode == 0 and bool(m) and
              (int(m.group(3)) == 0 or int(m.group(1)) > 0),
              'discontinuous equality conjunction is not reported as proven false')

    print('%d/%d soundness checks passed' % (passed, total))
    return 0 if passed == total else 1


if __name__ == '__main__':
    sys.exit(main())
