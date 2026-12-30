#!/usr/bin/env python3
"""`.gqjson` schema checks: the version gate and the round trip.

Run with the GUI executable:  python tools/check_json.py build/GrafeqReborn.exe

The document format carries a version so a file written by a newer build is
refused with a message instead of being read under the current field names.
These checks pin that contract and the headless `--save-json` round trip.
"""
import json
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
    return subprocess.run([EXE] + args, capture_output=True, text=True,
                          encoding='utf-8', errors='replace', timeout=timeout)


def view_of(path):
    p = run([str(path), '--print-view'], timeout=60)
    if p.returncode != 0:
        return None
    try:
        vals = [float(x) for x in p.stdout.split()]
    except ValueError:
        return None
    return vals if len(vals) == 4 else None


def doc(**fields):
    """A minimal valid document, with `fields` overriding the defaults."""
    base = {
        'format': 'gqjson',
        'version': 1,
        'view': {'xmin': -8, 'xmax': 8, 'ymin': -5, 'ymax': 5},
        'relations': [{'expression': 'y = sin(x)'}],
    }
    base.update(fields)
    return json.dumps(base)


def write(td, name, text):
    path = td / name
    path.write_text(text, encoding='utf-8')
    return path


def main():
    with tempfile.TemporaryDirectory() as td:
        td = Path(td)

        # The shipped example must round trip: same view, same relations,
        # and a file that still carries the current schema version.
        example = ROOT / 'examples' / 'showcase.gqjson'
        out = td / 'roundtrip.gqjson'
        p = run([str(example), '--save-json', str(out)])
        check(p.returncode == 0 and out.exists(), 'example round trips through --save-json')
        saved = json.loads(out.read_text(encoding='utf-8')) if out.exists() else {}
        check(saved.get('format') == 'gqjson' and saved.get('version') == 1,
              'saved document keeps format gqjson and version 1')
        check(not list(td.glob('roundtrip.gqjson.tmp.*')),
              'atomic save leaves no temporary file behind')

        # Per-relation styling (P3-2) travels in the document and an older
        # document without the keys keeps the defaults.
        styled = write(td, 'styled.gqjson', doc(relations=[{
            'expression': 'y = sin(x)', 'color': '#e9484d', 'visible': True,
            'lineWidth': 3, 'dashed': True, 'opacity': 60}]))
        styled_out = td / 'styled-out.gqjson'
        p = run([str(styled), '--save-json', str(styled_out)])
        s = json.loads(styled_out.read_text(encoding='utf-8')) if styled_out.exists() else {}
        rel = (s.get('relations') or [{}])[0]
        check(p.returncode == 0 and rel.get('lineWidth') == 3 and
              rel.get('dashed') is True and rel.get('opacity') == 60,
              'relation style round trips (lineWidth, dashed, opacity)')
        plain = write(td, 'plain.gqjson', doc())
        plain_out = td / 'plain-out.gqjson'
        p = run([str(plain), '--save-json', str(plain_out)])
        s = json.loads(plain_out.read_text(encoding='utf-8')) if plain_out.exists() else {}
        rel = (s.get('relations') or [{}])[0]
        check(p.returncode == 0 and rel.get('lineWidth') == 1 and
              rel.get('dashed') is False and rel.get('opacity') == 100,
              'a document without style keys keeps the classic look')
        check(view_of(out) == view_of(example) and view_of(example) is not None,
              'round trip keeps the view bounds')
        original = json.loads(example.read_text(encoding='utf-8'))
        got = [r.get('expression') for r in saved.get('relations', [])]
        want = [r.get('expression') for r in original.get('relations', [])]
        check(got == want and len(got) > 0, 'round trip keeps every relation, in order')
        # The example predates the field; the loader's default is standard
        # binding, so that is what the round trip must produce.
        check(saved.get('display', {}).get('bindingNormal') ==
              original.get('display', {}).get('bindingNormal', True),
              'round trip keeps the binding mode')

        # A second generation must be byte-identical: the writer is stable.
        again = td / 'again.gqjson'
        p = run([str(out), '--save-json', str(again)])
        check(p.returncode == 0 and
              again.read_text(encoding='utf-8') == out.read_text(encoding='utf-8'),
              'a second save is byte-identical to the first')

        # An explicit compatibility binding must survive the trip.
        compat = write(td, 'compat.gqjson',
                       doc(display={'bindingNormal': False}))
        compatOut = td / 'compat-out.gqjson'
        p = run([str(compat), '--save-json', str(compatOut)])
        kept = json.loads(compatOut.read_text(encoding='utf-8')) \
            if compatOut.exists() else {}
        check(p.returncode == 0 and
              kept.get('display', {}).get('bindingNormal') is False,
              'bindingNormal=false survives the round trip')

        # Version gate: a newer schema is refused with the number in the
        # message, so a user can tell what happened.
        newer = write(td, 'newer.gqjson', doc(version=2))
        p = run([str(newer), '--print-view'], timeout=60)
        check(p.returncode != 0 and 'Unsupported document version 2' in p.stderr,
              'a newer schema version is refused, with the version in the message')

        zero = write(td, 'zero.gqjson', doc(version=0))
        p = run([str(zero), '--print-view'], timeout=60)
        check(p.returncode != 0 and 'Unsupported document version 0' in p.stderr,
              'version 0 is refused')

        frac = write(td, 'frac.gqjson', doc(version=1.5))
        p = run([str(frac), '--print-view'], timeout=60)
        check(p.returncode != 0 and 'Invalid document version' in p.stderr,
              'a non-integer version is refused')

        word = write(td, 'word.gqjson', doc(version='one'))
        p = run([str(word), '--print-view'], timeout=60)
        check(p.returncode != 0 and 'Invalid document version' in p.stderr,
              'a non-numeric version is refused')

        # A file from another tool must not be read as a GrafEq document.
        other = write(td, 'other.gqjson', doc(format='graf3d'))
        p = run([str(other), '--print-view'], timeout=60)
        check(p.returncode != 0 and 'Not a GrafEq Reborn document' in p.stderr,
              'a foreign format field is refused')

        # Early builds wrote `format: "grafeq-reborn"`; those documents
        # must keep opening and are upgraded by the next save.
        legacy = write(td, 'legacy.gqjson', doc(format='grafeq-reborn'))
        legacyOut = td / 'legacy-out.gqjson'
        p = run([str(legacy), '--save-json', str(legacyOut)], timeout=60)
        legacySaved = json.loads(legacyOut.read_text(encoding='utf-8')) \
            if legacyOut.exists() else {}
        legacyOriginal = json.loads(legacy.read_text(encoding='utf-8'))
        check(p.returncode == 0 and view_of(legacyOut) is not None and
              legacySaved.get('format') == 'gqjson' and
              legacySaved.get('version') == 1 and
              [r.get('expression') for r in legacySaved.get('relations', [])] ==
              [r.get('expression') for r in legacyOriginal['relations']],
              'a legacy grafeq-reborn document loads and saves as gqjson v1')

        # Older files without a version field still load: the field has been
        # written since the first release, and a hand-written document that
        # omits it means version 1.
        nover = json.loads(doc())
        nover.pop('version')
        unversioned = write(td, 'unversioned.gqjson', json.dumps(nover))
        p = run([str(unversioned), '--print-view'], timeout=60)
        check(p.returncode == 0 and view_of(unversioned) is not None,
              'a document without a version field still loads as version 1')

        # The error is reported on stderr, not swallowed into a hidden window.
        p = run([str(newer), '--save-json', str(td / 'never.gqjson')])
        check(p.returncode != 0 and 'could not open' in p.stderr,
              'a headless load failure names the file on stderr')

    print('%d/%d checks passed' % (passed, total))
    return 0 if passed == total else 1


if __name__ == '__main__':
    sys.exit(main())
