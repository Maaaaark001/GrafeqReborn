# Licensing

## Project license

GrafeqReborn's own source (parser, evaluator, renderer, Win32 front end,
`.gqs` reader/writer, tools and tests) is MIT-licensed; see `LICENSE`.  The
`.gqs` reader is this project's own code, written for interoperability with
existing graph files.

## Third-party components

| Component | Version | License | In the release |
|---|---|---|---|
| FLINT (with Arb) | 3.6.0 | LGPL-3.0-or-later | separate DLL |
| GMP | 6.3.0 | LGPL-3.0-or-later or GPL-2.0-or-later | separate DLL |
| MPFR | 4.2.2 | LGPL-3.0-or-later | separate DLL |
| zlib | 1.3.2 | zlib License | separate DLL |
| winpthreads | 14.0.0 | MIT | separate DLL |
| GCC runtime | 16.2.0 | GPL-3.0-or-later with the GCC Runtime Library Exception | statically linked |
| OpenBLAS | 0.3.34 | BSD-3-Clause | not redistributed |

The full texts are in `third_party/flint-licenses/` in this repository and in
`LICENSES/` in the release archive.  The archive also contains `LICENSE`,
`THIRD_PARTY_NOTICES.md` and `SOURCE-OFFER.md` (the written offer for the
LGPL Corresponding Source).

### Compatibility

- MIT application code can be combined with LGPL-3.0-or-later libraries;
  the MIT terms cover this project's files and the LGPL terms cover the
  library DLLs.  There is no license conflict.
- zlib, winpthreads and the GCC runtime (with its exception) are permissive
  or explicitly allow this use.
- FLINT is used under LGPL-3.0, not GPL-3.0; no GPL-only component is linked.
- OpenBLAS is not redistributed: the two BLAS symbols FLINT imports are
  answered by the project's own stub (`tools/blas_stub.c`).
- The Windows system libraries are provided by Windows and are not
  redistributed.
- The user interface is written for this project; no third-party GUI toolkit
  is linked.

## Why the release uses the DLL build

FLINT, GMP and MPFR are LGPL-3.0-or-later.  LGPL-3.0 allows distributing a
program that links them, provided the library stays replaceable by the user
and the license and notices accompany the work.  The release is therefore
built with `GQ_FLINT_STATIC=OFF`: the LGPL libraries are separate DLLs inside
the executable's payload, unpacked on first run to
`%LOCALAPPDATA%\GrafeqReborn\lib\1`.  The unpacker never overwrites an
existing file there, so a user can drop in a modified, interface-compatible
DLL and the next start uses it (the folder is version-tagged, so a new
release unpacks into a fresh folder).

The release's written offer for the Corresponding Source of FLINT, GMP and
MPFR is in `SOURCE-OFFER.md`; it covers the unmodified MSYS2 package builds
and points at their source locations.  The optional static build
(`GQ_FLINT_STATIC=ON`) is useful for local
single-file binaries.  If you redistribute a binary produced that way,
LGPL-3.0 requires you to convey the corresponding source of FLINT, GMP and
MPFR and give users a way to relink the application against a modified
library.  The application source in this repository and the build options
`-DFLINT_LOCAL=` / `-DGQ_FLINT_STATIC_LIB=` provide the relinking path; the
library sources are available from their upstream projects at the versions
listed above.
