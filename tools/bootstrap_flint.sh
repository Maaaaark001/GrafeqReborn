#!/usr/bin/env bash
# Fetch the MSYS2 UCRT64 FLINT/Arb runtime into third_party/.
#
# The binaries are intentionally not committed (about 100 MB).  Run this once
# on a fresh checkout, then configure/build with CMake as usual:
#
#   tools/bootstrap_flint.sh
#   cmake -S . -B build -G Ninja
#   cmake --build build
#
# Environment:
#   MSYS2_ROOT         MSYS2 installation root (default /c/msys64)
#   GQ_ALLOW_UNPINNED  set to 1 to accept a dependency build whose SHA-256
#                      values differ from third_party/flint.lock
#
# The tested dependency set is recorded in third_party/flint.lock (FLINT
# 3.6.0, GMP 6.3.0, MPFR 4.2.2, zlib 1.3.2, winpthreads 14.0.0, GCC runtime
# 16.2.0).  MSYS2 is rolling-release, so after copying the headers, import
# library and runtime DLLs the script verifies their hashes and refuses to
# continue silently when the installed packages differ from the tested set.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
MSYS="${MSYS2_ROOT:-/c/msys64}"
PACMAN="$MSYS/usr/bin/pacman"
UCRT="$MSYS/ucrt64"
DEST="$ROOT/third_party/flint-ucrt64"
LOCK="$ROOT/third_party/flint.lock"

if [ ! -x "$PACMAN" ]; then
    echo "error: pacman not found at $PACMAN (set MSYS2_ROOT)" >&2
    exit 1
fi

echo "installing FLINT, OpenBLAS and the gendef/dlltool packages..."
"$PACMAN" -S --needed --noconfirm \
    mingw-w64-ucrt-x86_64-flint \
    mingw-w64-ucrt-x86_64-openblas \
    mingw-w64-ucrt-x86_64-tools \
    mingw-w64-ucrt-x86_64-binutils

for tool in gendef dlltool; do
    if [ ! -x "$UCRT/bin/$tool.exe" ]; then
        echo "error: $tool.exe not found under $UCRT/bin" >&2
        echo "       install mingw-w64-ucrt-x86_64-tools and -binutils" >&2
        exit 1
    fi
done

mkdir -p "$DEST/include/flint" "$DEST/include/openblas" "$DEST/lib" "$DEST/bin"
cp -a "$UCRT/include/flint/." "$DEST/include/flint/"
if [ -d "$UCRT/include/openblas" ]; then
    cp -a "$UCRT/include/openblas/." "$DEST/include/openblas/"
fi

# Import libraries.  The project links the delay-load / stub OpenBLAS itself,
# but libopenblas.dll.a is kept for reference builds against the real library.
cp "$UCRT/lib/libflint.dll.a" "$DEST/lib/"
if [ -f "$UCRT/lib/libopenblas.dll.a" ]; then
    cp "$UCRT/lib/libopenblas.dll.a" "$DEST/lib/"
fi

# Runtime DLLs needed by the embedded payload and the side-by-side layout.
# libmpfr-6.dll imports libgcc_s_seh-1.dll, so the GCC runtime must be in the
# payload as well even though the executables link it statically.
for dll in libflint-24.dll libgmp-10.dll libmpfr-6.dll zlib1.dll \
           libwinpthread-1.dll libgcc_s_seh-1.dll; do
    if [ ! -f "$UCRT/bin/$dll" ]; then
        echo "error: required runtime DLL $dll is missing from $UCRT/bin" >&2
        exit 1
    fi
    cp "$UCRT/bin/$dll" "$DEST/bin/"
done

# Keep the package licenses next to the binaries, as the LGPL requires.
copy_licenses() {
    local pkg="$1" dest="$2"
    local src="$UCRT/share/licenses/$pkg"
    if [ ! -d "$src" ]; then
        echo "error: license directory for $pkg is missing: $src" >&2
        exit 1
    fi
    mkdir -p "$ROOT/third_party/flint-licenses/$dest"
    cp -a "$src/." "$ROOT/third_party/flint-licenses/$dest/"
}
copy_licenses flint flint
copy_licenses openblas OpenBLAS
copy_licenses gmp gmp
copy_licenses mpfr mpfr
copy_licenses zlib zlib
copy_licenses libwinpthread libwinpthread
copy_licenses gcc-libs libgcc

echo
echo "verifying headers, import library and runtime DLLs against flint.lock..."
mismatch=0
while read -r kind path expected; do
    case "$kind" in
        ''|'#'*) continue ;;
        file) actual="$(sha256sum "$DEST/$path" | awk '{print $1}')" ;;
        tree)
            actual="$( (cd "$DEST/$path" && find . -type f -print0 |
                        LC_ALL=C sort -z | xargs -0 sha256sum) |
                      sha256sum | awk '{print $1}' )"
            ;;
        *) echo "error: unknown lock entry: $kind $path" >&2; exit 1 ;;
    esac
    if [ "$actual" != "$expected" ]; then
        echo "MISMATCH $path" >&2
        echo "  expected $expected" >&2
        echo "  actual   $actual" >&2
        mismatch=1
    fi
done < "$LOCK"

if [ "$mismatch" -ne 0 ]; then
    if [ "${GQ_ALLOW_UNPINNED:-0}" = "1" ]; then
        echo "warning: accepting an unpinned dependency build (GQ_ALLOW_UNPINNED=1)" >&2
    else
        echo "error: installed FLINT/Arb files differ from the tested set." >&2
        echo "       Install the pinned MSYS2 packages or re-run with" >&2
        echo "       GQ_ALLOW_UNPINNED=1 to build against the current packages." >&2
        exit 1
    fi
fi

echo
echo "installed:"
"$PACMAN" -Q mingw-w64-ucrt-x86_64-flint mingw-w64-ucrt-x86_64-openblas \
    mingw-w64-ucrt-x86_64-gmp mingw-w64-ucrt-x86_64-mpfr \
    mingw-w64-ucrt-x86_64-zlib mingw-w64-ucrt-x86_64-winpthreads \
    mingw-w64-ucrt-x86_64-gcc-libs || true
echo
echo "headers: $DEST/include"
echo "runtime: $DEST/bin"
echo
echo "note: the optional fully-static FLINT (third_party/flint-static/lib/libflint.a)"
echo "is built separately and is selected with -DGQ_FLINT_STATIC=ON."
echo "The default build is the embedded-DLL layout; see third_party/README.md."
