#!/usr/bin/env python3
"""Classic .gqs import / export checks.

Run with the GUI executable:  python tools/check_gqs.py build/GrafeqReborn.exe
"""
import json
import math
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

        # Classic GrafEq files can store a descending y range (Binary Primes
        # has y = [79.3759, 0.0024]).  The original keeps the low end and
        # extends upward by the span, so the view becomes [lo, lo + span].
        def fixed12(val):
            neg = val < 0
            a = abs(val)
            e = int(math.floor(math.log2(a))) + 1 if a else 0
            m = int(round(a / (2.0 ** e) * 2 ** 64)) if a else 0
            out = bytearray(12)
            if neg:
                out[0] |= 0x40
            if e < 0:
                out[0] |= 0x20
            out[3] = e & 0x0f
            out[4:12] = m.to_bytes(8, 'big')
            return bytes(out)

        desc = td / 'descending.gqs'
        data = gqs.read_bytes()
        old = fixed12(-5.0) + fixed12(5.0)
        new = fixed12(5.0) + fixed12(-5.0)
        data = data.replace(old, new)
        data = data.replace(b'"ymin":-5', b'"ymin":5')
        data = data.replace(b'"ymax":5', b'"ymax":15')
        desc.write_bytes(data)
        vd = view_of(desc)
        check(vd is not None and abs(vd[2] - 5.0) < 1e-6 and
              abs(vd[3] - 15.0) < 1e-6,
              'a descending .gqs range is read as [lo, lo + span]')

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
        # range is clamped for classic readers, while the exact bounds travel
        # in the extra JSON record so this program round trips them exactly.
        wide = td / 'wide.gqjson'
        wide.write_text(
            '{"format":"gqjson","version":1,'
            '"view":{"xmin":-1000,"xmax":1000,"ymin":-1000,"ymax":1000},'
            '"relations":[{"expression":"y=sin(x)"}]}', encoding='utf-8')
        widegqs = td / 'wide.gqs'
        p = run([str(wide), '--save-gqs', str(widegqs)])
        vw = view_of(widegqs) if widegqs.exists() else None
        check(p.returncode == 0 and widegqs.exists() and
              vw is not None and abs(vw[0] + 1000) < 1e-9 and
              abs(vw[1] - 1000) < 1e-9 and abs(vw[2] + 1000) < 1e-9 and
              abs(vw[3] - 1000) < 1e-9,
              'a wide .gqs view round trips through the extra record')
        check(b'"xmin":-1000' in widegqs.read_bytes(),
              'the exact wide bounds are stored in the .gqs extra record')

        # Polar scope and the GUI-only display toggles have no classic GrafEq
        # representation; the extra record must carry them through a .gqs
        # save and reopen.
        polar = td / 'polar.gqjson'
        polar.write_text(
            '{"format":"gqjson","version":1,'
            '"view":{"xmin":-8,"xmax":8,"ymin":-5,"ymax":5},'
            '"display":{"grid":false,"polar":true,"polarRMin":1,'
            '"polarRMax":4,"polarThetaMin":-90,"polarThetaMax":270,'
            '"polarPanX":0.25,"polarPanY":-0.5,"axes":false,"ticks":true,'
            '"uncertain":false,"gpuPreview":false},'
            '"relations":[{"expression":"r=2"}]}', encoding='utf-8')
        polgqs = td / 'polar.gqs'
        p = run([str(polar), '--save-gqs', str(polgqs)])
        check(p.returncode == 0 and polgqs.exists() and
              b'"polar":true' in polgqs.read_bytes(),
              'polar document exports to .gqs with the extra state record')
        polback = td / 'polar-back.gqjson'
        p = run([str(polgqs), '--save-json', str(polback)])
        back = json.loads(polback.read_text(encoding='utf-8')) if polback.exists() else {}
        d = back.get('display', {})
        check(p.returncode == 0 and d.get('polar') is True and
              abs(d.get('polarRMin', 0) - 1) < 1e-12 and
              abs(d.get('polarRMax', 0) - 4) < 1e-12 and
              abs(d.get('polarThetaMin', 0) + 90) < 1e-12 and
              abs(d.get('polarThetaMax', 0) - 270) < 1e-12 and
              abs(d.get('polarPanX', 0) - 0.25) < 1e-12 and
              abs(d.get('polarPanY', 0) + 0.5) < 1e-12 and
              d.get('grid') is False and d.get('axes') is False and
              d.get('uncertain') is False and d.get('gpuPreview') is False,
              'polar scope and display toggles survive a .gqs round trip')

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
