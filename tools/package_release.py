"""Assemble the Windows release archive.

Contents: the two executables from release/, the project license and
notices, the README/CHANGELOG, docs/ (including images), examples/ and
LICENSES/ (the third-party license texts).
"""
import os
import re
import sys
import zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

FILES = ["LICENSE", "THIRD_PARTY_NOTICES.md", "README.md", "CHANGELOG.md"]
DIRS = [("docs", "docs"), ("examples", "examples"),
        ("third_party/flint-licenses", "LICENSES")]
EXES = ["GrafeqReborn.exe", "gqcli.exe"]


def version():
    text = open(os.path.join(ROOT, "CMakeLists.txt"), encoding="utf-8").read()
    m = re.search(r"project\(GrafeqReborn VERSION ([0-9.]+)", text)
    return m.group(1) if m else "0.0.0"


def main():
    ver = version()
    out = os.path.join(ROOT, "build", "GrafeqReborn-%s-win64.zip" % ver)
    if len(sys.argv) > 1:
        out = sys.argv[1]
    entries = []
    for exe in EXES:
        path = os.path.join(ROOT, "release", exe)
        if not os.path.exists(path):
            sys.exit("missing %s; run: ninja -C build-dll dist" % path)
        entries.append((path, exe))
    for name in FILES:
        entries.append((os.path.join(ROOT, name), name))
    for src, dst in DIRS:
        base = os.path.join(ROOT, src)
        for dirpath, dirnames, filenames in os.walk(base):
            dirnames.sort()
            for fn in sorted(filenames):
                full = os.path.join(dirpath, fn)
                rel = os.path.relpath(full, base).replace(os.sep, "/")
                entries.append((full, dst + "/" + rel))
    os.makedirs(os.path.dirname(out), exist_ok=True)
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for path, arc in entries:
            z.write(path, arc)
    print("wrote %s (%d bytes, %d entries)" % (out, os.path.getsize(out), len(entries)))


if __name__ == "__main__":
    main()
