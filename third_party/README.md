# Third-party runtime (local-only)

The project builds against the MSYS2 UCRT64 FLINT/Arb and OpenBLAS packages.
Their binary tree is intentionally **not committed** to Git (it is about
100 MB and is reproducible from packages); it stays at:

```text
third_party/flint-ucrt64/
  include/
  lib/
  bin/
```

`CMakeLists.txt` points at that directory, and `release/` (also gitignored)
contains the prebuilt executables plus the required runtime DLLs.

To restore the dependency on a fresh checkout:

```bash
/c/msys64/usr/bin/bash.exe -lc \
  'pacman -S --needed mingw-w64-ucrt-x86_64-flint mingw-w64-ucrt-x86_64-openblas'
```

Then copy the installed UCRT64 `flint`/`openblas` headers, import libraries,
and DLLs into `third_party/flint-ucrt64/{include,lib,bin}`.  The exact
versions and licenses are recorded in `THIRD_PARTY_NOTICES.md` and
`third_party/flint-licenses/`.
