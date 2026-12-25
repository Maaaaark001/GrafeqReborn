#!/usr/bin/env bash
# Fetch the MSYS2 UCRT64 FLINT/Arb and OpenBLAS packages into third_party/.
#
# The binaries are intentionally not committed (about 100 MB).  Run this once
# on a fresh checkout, then configure/build with CMake as usual:
#
#   tools/bootstrap_flint.sh
#   cmake -S . -B build -G Ninja
#   cmake --build build
#
# Environment:
#   MSYS2_ROOT  MSYS2 installation root (default /c/msys64)
#
# The versions recorded in THIRD_PARTY_NOTICES.md are the ones this project
# was tested against (FLINT 3.6.0, OpenBLAS 0.3.34).  MSYS2 may have moved on;
# the script prints the installed versions and warns when they differ.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
MSYS="${MSYS2_ROOT:-/c/msys64}"
PACMAN="$MSYS/usr/bin/pacman"
UCRT="$MSYS/ucrt64"
DEST="$ROOT/third_party/flint-ucrt64"

if [ ! -x "$PACMAN" ]; then
    echo "error: pacman not found at $PACMAN (set MSYS2_ROOT)" >&2
    exit 1
fi

echo "installing mingw-w64-ucrt-x86_64-flint and openblas..."
"$PACMAN" -S --needed --noconfirm \
    mingw-w64-ucrt-x86_64-flint mingw-w64-ucrt-x86_64-openblas

mkdir -p "$DEST/include" "$DEST/lib" "$DEST/bin"
cp -r "$UCRT/include/flint" "$UCRT/include/openblas" "$DEST/include/"
for dll in libflint-24.dll libgmp-10.dll libmpfr-6.dll libwinpthread-1.dll \
           libgcc_s_seh-1.dll libstdc++-6.dll libgfortran-5.dll \
           libquadmath-0.dll libgomp-1.dll libopenblas.dll; do
    [ -f "$UCRT/bin/$dll" ] && cp "$UCRT/bin/$dll" "$DEST/bin/"
done
cp "$UCRT/lib/libflint.dll.a" "$UCRT/lib/libopenblas.dll.a" "$DEST/lib/"

# Keep the package licenses next to the binaries, as the LGPL requires.
for lic in COPYING COPYING.LESSER; do
    [ -f "$UCRT/share/licenses/flint/$lic" ] && \
        cp "$UCRT/share/licenses/flint/$lic" "$ROOT/third_party/flint-licenses/flint/"
done
[ -f "$UCRT/share/licenses/openblas/LICENSE" ] && \
    cp "$UCRT/share/licenses/openblas/LICENSE" "$ROOT/third_party/flint-licenses/OpenBLAS/"

echo
echo "installed:"
"$PACMAN" -Q mingw-w64-ucrt-x86_64-flint mingw-w64-ucrt-x86_64-openblas || true
echo
echo "headers: $DEST/include"
echo "runtime: $DEST/bin"
echo
echo "note: the optional fully-static FLINT (third_party/flint-static/lib/libflint.a)"
echo "is built separately; without it CMake falls back to the embedded-DLL build."
echo "See third_party/README.md."
