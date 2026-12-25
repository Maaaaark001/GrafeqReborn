# Third-party notices

GrafeqReborn's own source is MIT-licensed (see `LICENSE`).  The published
Windows binaries carry the following third-party libraries.  All of them are
general-purpose numeric or C-runtime components; none is a graphing
application, and no third-party GUI toolkit is linked.

| Component | Version | License | Where it is in the binaries |
|---|---|---|---|
| FLINT (includes Arb) | 3.6.0 | LGPL-3.0-or-later | `libflint-24.dll` |
| GMP | 6.3.0 | LGPL-3.0-or-later or GPL-2.0-or-later | `libgmp-10.dll` |
| MPFR | 4.2.2 | LGPL-3.0-or-later | `libmpfr-6.dll` |
| zlib | 1.3.2 | zlib License | `zlib1.dll` |
| winpthreads (mingw-w64) | 14.0.0 | MIT | `libwinpthread-1.dll` |
| GCC runtime (libgcc, libstdc++) | GCC 16.2.0 | GPL-3.0-or-later with the GCC Runtime Library Exception | statically linked |
| OpenBLAS | 0.3.34 | BSD-3-Clause | not redistributed |

The release is the DLL build (`GQ_FLINT_STATIC=OFF`): the first five rows are
embedded in the executable as a compressed payload and unpacked to
`%LOCALAPPDATA%\GrafeqReborn\lib\1` on first run.  They remain separate DLLs
and are never overwritten once present, so they can be replaced with a
modified, interface-compatible build.  `docs/LICENSING.md` explains how this
meets the LGPL-3.0 obligations; a statically linked build
(`GQ_FLINT_STATIC=ON`) is available for local use, but redistributing it has
its own LGPL-3.0 requirements.

OpenBLAS is only a build-time dependency of the vendored FLINT.  The two
BLAS entry points FLINT imports (`cblas_dgemm`, `cblas_sgemm`) are provided
at run time by the project's own stub (`tools/blas_stub.c`); no OpenBLAS code
is part of any executable.  The Windows system libraries used by the program
(GDI, comctl32, comdlg32, shell32, ole32, D3D11, DXGI, D3DCompiler) are part
of Windows and are not redistributed.

License texts are in `third_party/flint-licenses/` in this repository and in
`LICENSES/` in the release archive:

- `flint/` — FLINT 3.6.0: `COPYING` (GPL-3.0) and `COPYING.LESSER` (LGPL-3.0).
- `gmp/` — GMP 6.3.0: `COPYING.LESSER` (LGPL-3.0) and the dual-license notice
  in `README.md`.
- `mpfr/` — MPFR 4.2.2: `COPYING` (GPL-3.0) and `COPYING.LESSER` (LGPL-3.0).
- `zlib/LICENSE`, `libwinpthread/COPYING`, `libgcc/` — zlib, winpthreads and
  the GCC runtime exception.
- `OpenBLAS/` — kept because the vendored FLINT package was built with it; it
  is not redistributed.

The libraries come from the MSYS2 UCRT64 packages
`mingw-w64-ucrt-x86_64-flint` 3.6.0, `gmp` 6.3.0, `mpfr` 4.2.2, `zlib` 1.3.2
and `winpthreads` 14.0.0; the GCC runtime comes from the same toolchain.
`tools/bootstrap_flint.sh` fetches the build-time binaries.

`SOURCE-OFFER.md` is the project's written offer for the Corresponding Source
of the LGPL-licensed libraries (FLINT, GMP, MPFR), valid for at least three
years from the release date.

The `.gqs` reader and writer are this project's own code, written for
interoperability with existing graph files.  No third-party application code
is included.
