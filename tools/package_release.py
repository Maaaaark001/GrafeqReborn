"""Assemble the Windows release archive.

Contents: the two executables from release/, their runtime DLLs for the
side-by-side layout, BUILD-INFO.txt, the project license and notices, the
README/CHANGELOG, docs/ (including images), examples/, LICENSES/ (the
third-party license texts) and SOURCE-OFFER.md.

The archive is deterministic: entries are sorted and carry a fixed timestamp.
The runtime DLL closure is checked before anything is written.
"""
import hashlib
import os
import re
import sys
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / 'tools'))
import check_runtime

FILES = ['LICENSE', 'THIRD_PARTY_NOTICES.md', 'README.md', 'CHANGELOG.md',
         'SOURCE-OFFER.md', 'third_party/flint.lock']
DIRS = [('docs', 'docs'), ('examples', 'examples'),
        ('third_party/flint-licenses', 'LICENSES')]
EXES = ['GrafeqReborn.exe', 'gqcli.exe']
FIXED_DATE = (2020, 1, 1, 0, 0, 0)


def version():
    text = open(ROOT / 'CMakeLists.txt', encoding='utf-8').read()
    m = re.search(r'project\(GrafeqReborn VERSION ([0-9.]+)', text)
    return m.group(1) if m else '0.0.0'


def read_build_info():
    info = {'layout': None, 'runtime': []}
    path = ROOT / 'release' / 'BUILD-INFO.txt'
    if path.exists():
        key = None
        for raw in path.read_text(encoding='utf-8').splitlines():
            line = raw.rstrip()
            if line.startswith('  ') and key == 'runtime-dlls':
                info['runtime'].append(line.strip())
                continue
            if ':' in line:
                k, v = line.split(':', 1)
                key = k.strip()
                info[key] = v.strip()
        info['layout'] = info.get('layout')
    return info


def resolve(path):
    p = Path(path)
    return p if p.is_absolute() else (ROOT / p)


def find_payload(info):
    if info.get('payload'):
        p = resolve(info['payload'])
        if p.exists():
            return p
    candidates = sorted(ROOT.glob('build*/payload.bin'),
                        key=lambda p: p.stat().st_mtime, reverse=True)
    return candidates[0] if candidates else None


def check_layout(info, exes, release):
    layout = info.get('layout')
    if layout is None:
        if any(release.glob('*.dll')):
            layout = 'side-by-side'
        elif find_payload(info):
            layout = 'embedded'
        else:
            layout = 'static'
    if layout == 'embedded':
        payload = find_payload(info)
        if payload is None:
            sys.exit('embedded layout but no payload.bin found')
        stub = resolve(info['stub-dir']) if info.get('stub-dir') else payload.parent / 'stub'
        search = [str(stub), str(ROOT / 'third_party' / 'flint-ucrt64' / 'bin')]
        errors = check_runtime.check_embedded([str(e) for e in exes],
                                             str(payload), search)
    elif layout == 'side-by-side':
        errors = check_runtime.check_side_by_side([str(e) for e in exes],
                                                  str(release))
    elif layout == 'static':
        errors = check_runtime.check_static([str(e) for e in exes])
    else:
        sys.exit('unknown layout in BUILD-INFO.txt: %s' % layout)
    if errors:
        for e in errors:
            print('error: ' + e, file=sys.stderr)
        sys.exit('runtime DLL closure check failed for the %s layout' % layout)
    return layout


def collect_entries(info, layout, release):
    entries = []
    for exe in EXES:
        path = release / exe
        if not path.exists():
            sys.exit('missing %s; run: ninja -C build-dll dist' % path)
        entries.append((path, exe))
    if layout == 'side-by-side':
        dlls = info.get('runtime') or sorted(p.name for p in release.glob('*.dll'))
        for dll in dlls:
            path = release / dll
            if not path.exists():
                sys.exit('missing runtime DLL %s in release/' % path)
            entries.append((path, dll))
    for name in FILES:
        entries.append((ROOT / name, name))
    for src, dst in DIRS:
        base = ROOT / src
        if not base.exists():
            sys.exit('missing directory %s' % base)
        for dirpath, dirnames, filenames in os.walk(base):
            dirnames.sort()
            for fn in sorted(filenames):
                full = Path(dirpath) / fn
                rel = full.relative_to(base).as_posix()
                entries.append((full, dst + '/' + rel))
    build_info = release / 'BUILD-INFO.txt'
    if build_info.exists():
        entries.append((build_info, 'BUILD-INFO.txt'))
    return sorted(entries, key=lambda e: e[1])


def main():
    ver = version()
    out = ROOT / 'build' / ('GrafeqReborn-%s-win64.zip' % ver)
    if len(sys.argv) > 1:
        out = Path(sys.argv[1])
    release = ROOT / 'release'
    info = read_build_info()
    exes = [release / e for e in EXES]
    layout = check_layout(info, exes, release)
    entries = collect_entries(info, layout, release)
    names = [arc for _, arc in entries]
    if len(names) != len(set(names)):
        sys.exit('duplicate archive entry names')
    out.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(out, 'w', zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for path, arc in entries:
            data = path.read_bytes()
            zi = zipfile.ZipInfo(arc, date_time=FIXED_DATE)
            zi.compress_type = zipfile.ZIP_DEFLATED
            zi.create_system = 3
            zi.external_attr = 0o100644 << 16
            z.writestr(zi, data, compress_type=zipfile.ZIP_DEFLATED,
                       compresslevel=9)
    with zipfile.ZipFile(out) as z:
        bad = z.testzip()
        if bad is not None:
            sys.exit('corrupt archive entry: %s' % bad)
        if sorted(z.namelist()) != names:
            sys.exit('archive entry list changed after writing')
    digest = hashlib.sha256(out.read_bytes()).hexdigest()
    print('wrote %s (%d bytes, %d entries, layout=%s)' %
          (out, out.stat().st_size, len(entries), layout))
    print('sha256 %s' % digest)


if __name__ == '__main__':
    main()
