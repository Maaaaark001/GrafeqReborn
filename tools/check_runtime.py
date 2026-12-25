"""Verify that a build's runtime DLL closure is complete.

Usage:
  check_runtime.py --payload payload.bin [--search DIR ...] EXE [EXE ...]
  check_runtime.py --dir release-dir EXE [EXE ...]
  check_runtime.py --static EXE [EXE ...]

Embedded builds must list every non-system import of the executables and
of the payload DLLs in the payload manifest.  Side-by-side builds must ship
every such DLL beside the executables.  Static builds must import nothing
outside Windows.
"""
import argparse
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import pe_imports


def find_dll(name, search_dirs):
    for d in search_dirs:
        p = os.path.join(d, name)
        if os.path.isfile(p):
            return p
    return None


def check_against(path, provided, label, errors):
    for dll in pe_imports.all_imports(path):
        if pe_imports.is_system(dll):
            continue
        if dll.lower() not in provided:
            errors.append("%s imports %s, which is not provided" % (label, dll))


def check_embedded(exes, payload, search_dirs):
    errors = []
    names = {n.lower(): n for n in pe_imports.read_payload_manifest(payload)}
    for exe in exes:
        check_against(exe, names, os.path.basename(exe), errors)
    for low, name in sorted(names.items()):
        path = find_dll(name, search_dirs)
        if path is None:
            errors.append("payload entry %s was not found in %s" %
                          (name, ", ".join(search_dirs)))
            continue
        check_against(path, names, name, errors)
    return errors


def check_side_by_side(exes, directory):
    errors = []
    provided = {f.lower() for f in os.listdir(directory)
                if f.lower().endswith(".dll")}
    for exe in exes:
        check_against(exe, provided, os.path.basename(exe), errors)
    for name in sorted(provided):
        path = os.path.join(directory, name)
        check_against(path, provided, name, errors)
    return errors


def check_static(exes):
    errors = []
    for exe in exes:
        check_against(exe, set(), os.path.basename(exe), errors)
    return errors


def main():
    ap = argparse.ArgumentParser()
    mode = ap.add_mutually_exclusive_group(required=True)
    mode.add_argument("--payload")
    mode.add_argument("--dir")
    mode.add_argument("--static", action="store_true")
    ap.add_argument("--search", action="append", default=[])
    ap.add_argument("exes", nargs="+")
    args = ap.parse_args()

    if args.payload:
        dirs = args.search or [os.path.dirname(args.payload)]
        errors = check_embedded(args.exes, args.payload, dirs)
    elif args.dir:
        errors = check_side_by_side(args.exes, args.dir)
    else:
        errors = check_static(args.exes)

    for e in errors:
        print("error: " + e, file=sys.stderr)
    if errors:
        return 1
    print("runtime closure ok (%s)" %
          ("payload " + args.payload if args.payload else
           "dir " + args.dir if args.dir else "static"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
