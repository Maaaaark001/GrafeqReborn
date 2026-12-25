# Changelog

## 1.0.0 — 2026-12-26

First public release.

### Features

- Rigorous interval/ball-arithmetic relation grapher for Windows (Win32,
  no GUI toolkit), with a native window, progressive quadtree rendering,
  polar `r`/`theta` scope, PNG export with measured coverage, printing and
  a headless CLI (`gqcli`).
- Native `.gqjson` documents; classic `.gqs` / `.gqf` import and export
  (File > Open, File > Import/Export GrafEq, `--open`, `--save-gqs`).
- C ABI (`core/gq_c.h`) with a versioned `GqStats` structure.

### Fixes since the first internal build

- Soundness: factorial uses `arb_gamma` on non-integer arguments; odd
  rational powers use the odd-root branch; `Eq` only proves equality for
  exact balls; AA export counts only proven sub-samples.
- Robustness: shared parser/evaluator recursion budget; out-of-range
  literals rejected; preview leaves no longer mark decided-false pixels
  uncertain.
- Interaction: one joinable render worker with coalesced progress frames;
  exports and printing run on cancellable workers; polar zoom scales about
  the pole instead of the mid radius; per-monitor DPI handling.
- Packaging: non-ASCII paths; UTF-8 CLI; reproducible FLINT provisioning;
  CTest suite (10 entries); the release uses the embedded-DLL build so the
  LGPL-3.0 libraries stay replaceable (see `docs/LICENSING.md`).
