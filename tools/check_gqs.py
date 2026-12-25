#!/usr/bin/env python3
"""Classic .gqs import / export checks.

Run with the GUI executable:  python tools/check_gqs.py build/GrafeqReborn.exe
"""
import os
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
EXE = sys.argv[1] if len(sys.argv) > 1 else str(ROOT / 'build' / 'GrafeqReborn.exe')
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


def view_of(path):
    p = run([str(path), '--print-view'])
    if p.returncode != 0:
        return None
    try:
        vals = [float(x) for x in p.stdout.split()]
    except ValueError:
        return None
    return vals if len(vals) == 4 else None


def main():
    with tempfile.TemporaryDirectory() as td:
        td = Path(td)
        gqs = td / 'showcase.gqs'
        p = run([str(ROOT / 'examples' / 'showcase.gqjson'), '--save-gqs', str(gqs)])
        check(p.returncode == 0 and gqs.exists() and gqs.stat().st_size > 16,
              'gqjson exported to .gqs')
        raw = gqs.read_bytes()
        check(raw.startswith(b'GrafEq') and b'View #1' in raw,
              '.gqs has a classic header and view record')

        v = view_of(gqs)
        check(v is not None and v[0] < v[1] and v[2] < v[3],
              'saved .gqs re-imports with a valid view')
        check(v is not None and abs(v[0] + 8) < 1e-6 and abs(v[1] - 8) < 1e-6 and
              abs(v[2] + 5) < 1e-6 and abs(v[3] - 5) < 1e-6,
              '.gqs round trip keeps the view bounds')

        png = td / 'out.png'
        rep = td / 'rep.txt'
        p = run([str(gqs), '--export', str(png), '--width', '240', '--height', '180',
                 '--export-aa', '1', '--export-depth', '7',
                 '--export-timeout', '10000', '--export-report', str(rep)])
        text = rep.read_text() if rep.exists() else ''
        check(p.returncode == 0 and png.exists() and png.stat().st_size > 100 and
              'stop=' in text, 'imported .gqs renders headlessly')

        # A second generation: import the saved file, save it again, and make
        # sure the relations survive without drifting.
        gqs2 = td / 'again.gqs'
        p = run([str(gqs), '--save-gqs', str(gqs2)])
        v2 = view_of(gqs2)
        check(p.returncode == 0 and v2 == v,
              'imported .gqs can be exported again with the same view')

        # Non-ASCII path: the importer and exporter go through UTF-8 paths.
        uni = td / '\u56fe\u8868.gqs'
        p = run([str(ROOT / 'examples' / 'bowties.gqjson'), '--save-gqs', str(uni)])
        vu = view_of(uni)
        check(p.returncode == 0 and vu is not None,
              'non-ASCII .gqs path round trips')

        bad = td / 'bad.gqs'
        bad.write_bytes(b'not a graph file at all')
        p = run([str(bad), '--print-view'], timeout=30)
        check(p.returncode != 0, 'a non-.gqs file is rejected')

        # The classic format stores a four-bit exponent.  A view outside its
        # range must be rejected, not silently rescaled on re-import.
        wide = td / 'wide.gqjson'
        wide.write_text(
            '{"format":"gqjson","version":1,'
            '"view":{"xmin":-1000,"xmax":1000,"ymin":-1000,"ymax":1000},'
            '"relations":[{"expression":"y=sin(x)"}]}', encoding='utf-8')
        widegqs = td / 'wide.gqs'
        p = run([str(wide), '--save-gqs', str(widegqs)])
        check(p.returncode != 0 and not widegqs.exists() and
              'cannot be represented' in p.stderr,
              'an unrepresentable .gqs view is rejected')

        # Malformed view fields and a view spanning only one ULP must be
        # rejected by the loader, not silently turned into a zero-width view.
        malformed = td / 'malformed.gqjson'
        malformed.write_text(
            '{"format":"gqjson","version":1,'
            '"view":{"xmin":"x","xmax":"y","ymin":0,"ymax":1},'
            '"relations":[{"expression":"y=sin(x)"}]}', encoding='utf-8')
        p = run([str(malformed), '--print-view'], timeout=30)
        check(p.returncode != 0, 'malformed view fields are rejected')

        tiny = td / 'tiny.gqjson'
        tiny.write_text(
            '{"format":"gqjson","version":1,'
            '"view":{"xmin":100000000,"xmax":100000000.00000002,'
            '"ymin":0,"ymax":1},'
            '"relations":[{"expression":"y=sin(x)"}]}', encoding='utf-8')
        p = run([str(tiny), '--print-view'], timeout=30)
        check(p.returncode != 0, 'an ULP-wide view is rejected')

        # A corpus of classic .gqs files, when one is present.  Set GQS_CORPUS
        # to point at a folder of .gqs files; otherwise the example folder of
        # a default installation is tried.
        corpus = Path(os.environ.get('GQS_CORPUS') or
                      r'C:/Program Files (x86)/Pedagoguery Software/GrafEq 2.13/Example Graphs')
        if corpus.is_dir():
            originals = sorted(corpus.rglob('*.gqs'))
            ok = 0
            for path in originals:
                if view_of(path) is not None:
                    ok += 1
            check(originals and ok == len(originals),
                  'all %d installed classic graphs import' % len(originals))
        else:
            print('skip  no installed classic graph corpus on this machine')

    print('%d/%d gqs checks passed' % (passed, total))
    return 0 if passed == total else 1


if __name__ == '__main__':
    sys.exit(main())
