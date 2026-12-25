# Third-party source offer

GrafeqReborn's Windows release embeds unmodified runtime DLLs from the MSYS2
UCRT64 packages listed in `THIRD_PARTY_NOTICES.md`.  The FLINT, GMP and MPFR
libraries are licensed under LGPL-3.0-or-later.  In addition to the license
texts in `LICENSES/` and the replaceable DLL layout described in
`docs/LICENSING.md`, this document is the project's written offer for the
Corresponding Source of those libraries.

## Offer

For at least three years from the date this release was published, the
GrafeqReborn project offers to provide, on request, the complete Corresponding
Source for the LGPL-licensed components distributed with this release:

- FLINT 3.6.0 (including Arb)
- GMP 6.3.0
- MPFR 4.2.2

The offer also covers the build scripts and package metadata used to produce
the distributed DLLs.  The DLLs are the unmodified binaries built by MSYS2 from
its `mingw-w64-ucrt-x86_64-flint`, `-gmp` and `-mpfr` packages; the exact
versions and SHA-256 hashes of every distributed file are recorded in
`third_party/flint.lock`.

## How to request the source

Open an issue at https://github.com/Maaaaark001/GrafeqReborn/issues with the
subject "source offer" and name the component(s) and the release version.
Source will be provided by download link at no charge beyond the cost of the
download.  If the issue tracker is unavailable, contact the repository owner
through GitHub.

## Upstream source locations

The Corresponding Source is also available from the upstream projects and
from the MSYS2 package sources:

- FLINT: https://flintlib.org/ and https://github.com/flintlib/flint
- GMP: https://gmplib.org/
- MPFR: https://www.mpfr.org/
- MSYS2 packages: https://packages.msys2.org/package/mingw-w64-ucrt-x86_64-flint
  (and the corresponding `gmp`, `mpfr`, `zlib`, `winpthreads`, `gcc-libs`
  package pages)

## Relinking

The release keeps FLINT, GMP and MPFR as separate DLLs.  On first run they are
unpacked to `%LOCALAPPDATA%\GrafeqReborn\lib\1`; the unpacker never overwrites
an existing file, so a user can replace a DLL with a modified,
interface-compatible build.  The application can also be rebuilt from this
repository's source with `-DGQ_FLINT_STATIC=OFF` and `-DFLINT_LOCAL=<prefix>`
against any compatible FLINT build.
