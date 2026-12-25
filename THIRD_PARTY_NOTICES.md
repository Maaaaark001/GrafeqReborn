# Third-party notices

GrafeqReborn's own source is MIT-licensed (see `LICENSE`).  It links the
following general-purpose numeric and runtime components.

| Component | Version / files | License |
|---|---|---|
| FLINT (includes Arb) | 3.6.0, `third_party/flint-ucrt64/include/flint`, `libflint-24.dll`, `libflint.dll.a` | LGPL-2.1-or-later |
| OpenBLAS | 0.3.34, `libopenblas.dll`, `libopenblas.dll.a` | BSD-3-Clause |
| GMP | `libgmp-10.dll` | LGPL-3.0-or-later |
| MPFR | `libmpfr-6.dll` | LGPL-2.1-or-later |
| zlib | `zlib1.dll` | zlib License |
| GCC runtime | `libgcc_s_seh-1.dll`, `libstdc++-6.dll`, `libgfortran-5.dll`, `libquadmath-0.dll`, `libwinpthread-1.dll` | GPL with GCC runtime exception / respective licenses |
The vendored FLINT/OpenBLAS package licenses are preserved under
`third_party/flint-licenses/`.  The FLINT/Arb files came from the MSYS2
`mingw-w64-ucrt-x86_64-flint` and `mingw-w64-ucrt-x86_64-openblas` packages.
The user interface is a Win32/Direct2D front end written for this project; no
third-party GUI toolkit is linked into either executable.
