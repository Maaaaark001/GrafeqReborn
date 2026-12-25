# Third-party runtime (local-only)

The project builds against MSYS2 UCRT64 FLINT/Arb and OpenBLAS.  Their binary
tree is intentionally **not committed** to Git (it is about 100 MB and is
reproducible from packages); it stays at:

```text
third_party/flint-ucrt64/
  include/flint, include/openblas
  lib/libflint.dll.a, libopenblas.dll.a
  bin/libflint-24.dll, ...
```

## Restoring the dependency

```bash
tools/bootstrap_flint.sh
```

The script runs `pacman -S --needed mingw-w64-ucrt-x86_64-flint
mingw-w64-ucrt-x86_64-openblas` (MSYS2 at `/c/msys64` by default; override
with `MSYS2_ROOT`), copies the headers, import libraries, DLLs and package
licenses into `third_party/`, verifies every copied file against
`third_party/flint.lock`, and prints the versions it installed.  If MSYS2 has
moved on and a hash differs, the script stops with the expected and actual
digests; set `GQ_ALLOW_UNPINNED=1` only after checking that the new build is
compatible.  The versions this project was tested against are also recorded in
`THIRD_PARTY_NOTICES.md` (FLINT 3.6.0, OpenBLAS 0.3.34).

CMake fails at configure time with a clear message if the headers are missing
or if `GQ_FLINT_STATIC=ON` but the static archive is absent.  To build against
a FLINT install somewhere else, pass `-DFLINT_LOCAL=<prefix>`.

## Optional fully-static FLINT

`third_party/flint-static/lib/libflint.a` (plus static GMP/MPFR/zlib from the
same MSYS2 tree) produces the small self-contained executables and is selected
with `-DGQ_FLINT_STATIC=ON`; the default is the embedded-DLL layout used by the
release.  The archive is not committed and is built from the FLINT 3.6.0 source
with:

```text
./configure --disable-shared --enable-static \
            CFLAGS="-O2 -ffunction-sections -fdata-sections" \
            --with-gmp=<ucrt64> --with-mpfr=<ucrt64>
make
```

The static link uses `-Wl,--gc-sections -s`, so only the FLINT functions the
program reaches are kept.  Without the archive, configure with
`-DGQ_FLINT_STATIC=OFF` to get the embedded-DLL build (the DLLs are deflated
into a resource and unpacked into a per-user cache at startup).

## License texts

`third_party/flint-licenses/` holds the full texts of the runtime libraries
(FLINT 3.6.0, GMP 6.3.0, MPFR 4.2.2, zlib, winpthreads, the GCC runtime
exception) and the OpenBLAS license (build-time only).  The published release
uses the embedded-DLL build so the LGPL-3.0 libraries stay separate,
replaceable DLLs; see `docs/LICENSING.md` and `THIRD_PARTY_NOTICES.md`.
