# Changelog

## Unreleased

### Performance

- The GPU preview now runs on its own worker thread, in parallel with the
  rigorous renderer, instead of being queued before it.  Enabling the preview
  no longer delays the first exact pass; the first rigorous frame still
  replaces the preview as before.

### Features

- `examples/gpu-preview.gqjson`: five oscillatory relations that make the
  preview visible (preview on screen at 0.5 s while the rigorous figure is
  19 %, exact image at 100 % a few seconds later), with before/after
  screenshots in the README.

## 1.0.0 — 2026-12-26

First public release.

### Performance

- The exact renderer has a double-precision interval pre-pass with a
  mean-value refinement; boxes it cannot prove fall back to Arb, so the
  verdict is unchanged.  Constant folding removes the degree suffix and
  other constant subtrees, tautological parameter definitions (`A=cos(x)`
  after substitution) are dropped at parse time, and the progressive
  frontier is classified in parallel across cores.  The 1.4 M-pixel
  "Sum of 10" example resolves 100 % in about 1.2 s (the old 4 s budget
  stopped it at 41 %).

### UI

- The status bar no longer reports the GPU preview's point-sampled count
  as "resolved": while the preview is shown it says "approximate preview"
  and the percentage beside it is the rigorous one.  The preview is only
  replaced once a rigorous frame is at least as resolved, so the number
  never drops.
- " · rendering..." and " · stopped: timeout" now actually appear (the
  wide printf used `%s` where this UCRT wants `%ls`).
- Draft/Normal keep the 4 s interactive budget; High/Complete run until the
  target is reached or the view changes.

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
