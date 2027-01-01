# Changelog

## 1.0.8 — 2027-01-01

### Fixed (evaluation)

- **Dense step enumerations evaluate more boxes without crossing
  discontinuities.**  `evalBool` now has a bounded case split for
  integer-valued step subexpressions (`floor/ceil/round/...`, `sign`, integer
  `mod`, `gcd/lcm`): it enumerates the node's possible integer values and
  proves a comparison false (or true) only when every branch agrees.  Boxes
  whose x/y range ends exactly on an integer no longer pick up a spurious
  whole sawtooth period from outward-rounded `arb_floor` (`mod(x,1)` and
  `floor(x)` over a variable are computed from the exact box endpoints), and
  `floor(mod(a,k))` with a constant integer `k` is bounded to `0..k-1` instead
  of `-1..k`.  Parameter-definition equations (`j=...`, `d=...`) are dropped
  from conjunctions before substitution even when the right-hand side has a
  partial domain, and the final tree is re-shared after set expansion and
  negative-base power splitting (EX30 had 54 copies of three distinct `floor`
  nodes; now 3 objects in 62 unique nodes).  `binary squares` (EX24) at
  224x224 was a 10 s timeout with 83 true and 49533 uncertain; it now finishes
  in 9.5 s with 1492 true and 17539 uncertain (stop `sub-pixel limit`), and
  at 448x448 in 24.6 s with 4030 true and 34344 uncertain instead of timing
  out.  `bilevel ngograms` (EX30) still times out at 112x112/15 s, though its
  pixel-grid evaluator now settles 8995 boxes false and 3549 unknown in
  0.9 s; the remaining cost is leaf refinement.  The 84-example table was not
  regenerated.

- **Measure-zero rational gcd solutions are found exactly.**  `y = gcd(x,1)`
  is true only at `x = p/q`, `y = 1/q`, and `gcd(x-y+32,4)` is large only on
  the lines `x-y+32 = p/q`; dyadic point samples cannot hit them whenever `q`
  has an odd factor.  A new `evalRelationAtExactPoint` evaluates the relation
  at an exact fmpq point (rational arithmetic and gcd/lcm stay in fmpq;
  transcendental parts still use Arb at those coordinates), and the renderer's
  leaf witness search enumerates small-denominator rational values of each
  affine gcd argument, samples its level-set line (plus the gcd-value
  coordinate for `y=gcd(x,k)`/`x=gcd(y,k)`), and marks a pixel only when the
  relation is proven True at that point.  Relations using gcd bypass the
  parametric sweep, whose finite x samples would miss the rational points.
  `y=gcd(x,1)` at 448x448 now renders true=3656, uncertain=0, complete=1
  (the pre-fix 120x80 probe had true=0); the Strokes-like
  `gcd(x-y+32,4)` relation at 448x448 renders true=53345, uncertain=0,
  complete=1 in about 3.2 s.  Only proven rational pixels are painted; GrafEq's
  thicker strokes include undecided pixels.  `tools/check_rational_gcd.py`
  grew from 9 to 15 checks and `ctest` (24 tests, including soundness) passes.

- **Unparenthesised trig application matches GrafEq 2.13.** The installed
  `grafeq.exe` structural window for `Hair.gqs` shows
  `sin((x*sin y)*sin(x*y)) = cos(sin((sin x*cos y)*(sin y*cos x)))`: a trig
  application keeps a juxtaposed factor inside its argument even after a
  parenthesised first term, and `sinx*cosy` is `(sin x)*cos y` (an explicit
  `*` followed by another trig name ends the argument).  The parser now
  reproduces that shape; previously `Hair.gqs` parsed as
  `sin(x*sin y)*sin(x*y) = cos(sin(sin(x*cos y))*sin(y*cos x))`.
  A new `parse_binding` ctest locks the golden ASTs in.

## 1.0.7 — 2026-12-28

### Added

- **Per-relation style**: line width, dash and opacity are stored in
  `.gqjson` and applied by the GUI, preview and export.  A **Style…** command
  edits the selected relation; saving to `.gqs` warns that the classic format
  ignores these fields.
- **Previous-frame reuse**: a progressive render whose view lies inside the
  last frame seeds its frontier with the proven leaves of that frame, so deep
  zoom re-evaluates only what changed.  Complete exports and antialiased
  renders ignore the seed and stay pixel-identical.
- **Frontier work queue**: non-curve renders split work dynamically across
  cores, so odd and small image sizes scale too; the pixel verdicts are
  identical to a single-threaded render.
- **Export**: transparent-background PNG (RGBA), "Copy image" to the
  clipboard, and headless batch export over a list of viewports
  (`--export-batch`, `--export-dir`).
- **Cursor readout** now names the verdict (true, false, uncertain) of every
  relation under the pointer, with `~` marking a layer that is not final.
- **High-contrast theme** support: the palette follows the system colours and
  repaints on theme changes.
- `.gqs` keeps polar ranges, display toggles, GPU preview, binding mode and
  out-of-range views through an ignorable extension record; saving warns
  before state is lost.

### Fixed

- **Opaque export keeps antialiasing and opacity**: the coverage-weighted
  average is blended onto the background instead of stamping the full stroke
  colour at alpha 255, and the GDI background pass (grid, axes, ticks) is
  made opaque, so an opaque PNG is RGB with no transparent pixels.
- **Preview with "uncertain" off** hides a pixel by the renderer's verdict,
  not by its paint weight, so a relation with opacity below 100% no longer
  disappears.
- **Status readout** takes the verdict from the renderer's mask (new
  `gq_render_progressive_state_seeded` C API), so a proven equality-curve
  edge with partial coverage is reported as true, not uncertain.
- **Leaf cache** is dropped when a document is opened or the binding mode is
  toggled, so leaves of the old reading are never reused.
- **Copy image** renders on a worker thread and touches the clipboard on the
  UI thread, so a slow view no longer freezes the window.
- **P2-1**: `native/main.cpp` is split into `app_state`, `render_jobs`,
  `documents`, `dialogs` and `main_window` translation units.

- The canvas hides the previous frame while a new view renders, so stale
  pixels are never drawn under new axes.
- Document saves (`.gqjson`, `.gqs`, export reports) are atomic.
- `mini_json` rejects deep nesting, combines UTF-16 surrogate pairs and
  refuses embedded NULs.
- Reading a file that cannot be opened reports the reason instead of looking
  like an empty document; `.gqs`/JSON reads are capped at 64 MiB.
- `.gqs` export no longer rewrites ` and ` inside literal text and accepts
  wide view ranges instead of failing.

### Fixed (evaluation)

- Real-gcd evaluation: a degenerate (point) argument interval no longer takes
  the zero-upper-bound shortcut, so `gcd(0.5, 1) = 0.5` renders true again;
  `A = |A|` and `-A = |A|` are rewritten to `A >= 0` / `A < 0`, removing the
  timeouts on `A = |A|` views; fresh evaluation cache generations no longer
  collide with cached shared subtrees, and the Arb evaluator gains a rigorous
  first-order mean-value (AD) form used when plain interval evaluation is
  undecided.
- Square (`sinq`/`cosq`) and diamond (`sind`/`cosd`) trigonometric functions
  follow GrafEq's measured definitions: a period-8 trapezoid and a period-4
  triangle wave, with strict handling at the +/-1 `asin` endpoints; the GPU
  preview shader matches.
- The complete-render curve tracer hands any undecided pixel (or a timed-out
  trace) to the general leaf prover, so `y = x^(1/3)` and similar views give
  the same result regardless of machine speed.

## 1.0.6 — 2026-12-27

### Added

- Explicit planar parametric curves: a relation such as
  `x = sin(3t) && y = sin(4t)` is now swept over one common period and drawn
  as a geometric curve.  Previously the unbound parameter made every pixel
  interval-uncertain and exhausted the pixel budget.  Relations without a
  derivable common period keep the conservative two-variable semantics.

### Fixed

- Documents written by early builds with `"format": "grafeq-reborn"` open
  again and are upgraded to `"gqjson"` version 1 on the next save.  The
  hardened loader had started rejecting that legacy spelling.

## 1.0.5 — 2026-12-27

Dense equality curves no longer break into dashes or moire in the preview.

### Performance

- `core/render.cpp`: progressive geometric equality curves now render in refinement stages (depths 0, 2, 4, 5, 6 and 8) and publish each finished stage.  Large frames are split into overlapping strips and traced in parallel, so every stage can use all cores while the visible strip pixels are copied back once.  The reported `y = sin(10/x)` view at 1378x1110 now produces its first frame in about 0.75 s and shows 97.0 %, 99.64 %, 99.98 % and 99.99 % resolved stages in order; previously the curve path ran the depth-8 renderer to completion without posting a single intermediate frame.
- The complete/exporter path is unchanged and still uses depth 8.  With the Complete preset the staged progressive renderer's final frame is pixel-identical to the complete renderer.

### GUI

- The sidebar view box now becomes a polar range display while Polar View is
  active: it shows the effective `rmin`/`rmax` and the theta interval in
  degrees, and *Apply view* edits that scope.  Wheel zoom, the Polar Scope
  dialog, mode switches, file loads and *Reset view* all refresh it.  After
  switching to polar mode the box no longer shows the unrelated Cartesian
  `x`/`y` viewport, so a clipped wedge or inner radius can be read directly
  from the controls instead of looking like a rendering fault.
- Polar mouse dragging is now a true pan of the finished projection.  It
  changes a separate view offset (persisted as `polarPanX`/`polarPanY`)
  instead of shifting `rmin`/`rmax` and the theta wedge.  A drag therefore
  translates the curve and grid without cutting an annular hole through the
  plot, rotating a partial sector, or clipping the outer rings.
- The built-in *Polar sector* example (and `examples/polar-sector.gqjson`)
  no longer opens an artificial inner radius: its half-plane wedge still
  clips `theta` to 0..180 degrees, but
  `rmin` is 0 so the rose's petals reach the pole as drawn.  The old 0.5
  inner radius was easy to mistake for a hole punched through the curve.

### Correctness

- `core/render.cpp`: a pixel leaf of an equality relation is no longer
  discarded because a finite 3x3 point sample found no crossing.  The leaf is
  split below display resolution for an interval exclusion proof; if that
  still cannot settle it, the pixel is reported unknown.  A curve passing
  between every sample point can no longer silently become background.
- `core/render.cpp`: equality relations are rendered as geometry: signs are
  sampled on the cell grid, ambiguous cells are refined adaptively, edge
  crossings are bisected, and the resulting marching-squares segments are
  stroked at a fixed pixel width with antialiasing.  Line weight no longer
  shrinks as the antialias factor grows, and continuity no longer depends on
  a sample landing on the curve.
- The progressive/export paths share the same denominator-clearing
  normalisation for equality curves, so the preview does not spend its budget
  on the raw pole expression.  Every curve predicate and traced segment is
  gated by the original denominator constraints carried on `Relation`;
  clearing a denominator retains its nonzero predicate, so a cancelled factor
  such as x/x can never add the x=0 line.  Identical rational factors, factors
  common to both terms of a sum or subtraction, and positive integer powers
  (for example the x hidden in `(x*y + x^2)/x`) are cancelled before tracing,
  and identical total terms across the two sides of the cleared equality are
  moved to F=0 so an identity like y = y + x becomes -x = 0.  The cleared
  relation remains exactly equivalent to the original on that domain.
- Cells whose corners agree are no longer skipped just because their
  neighbours show no crossing.  A cell in an off-axis high-frequency family
  can contain two whole branches with all four corners the same sign; the old
  neighbour prefilter left blank diagonal swathes there while still reporting
  complete.  Every cell now goes through the interval predicate, and an
  undecided one is refined or reported uncertain.
- A genuine branch close to a pole is not dropped merely because its pixel
  cell straddles the pole.  The curve cell keeps its cell-wide domain proof
  when that succeeds; otherwise points along the segment are checked in a box
  padded by 1/2048 of the cell (matching the twelve-step bisection).  A
  segment with one proven valid point survives, while a segment lying entirely
  on the pole has no valid probe and is dropped.  This closes the
  pole-adjacent gaps without reintroducing the spurious branch.

### Verification

- Full CTest suite: 18/18 passed.
- The reported `y=sin(x+y)/cos(x*y)` view at 1358x1100 resolves completely
  at AA=1 (470412 true pixels, 0 uncertain; about 4.9 s) where the previous
  leaf sampling and AA=3 path left visible gaps.
- `tools/check_soundness.py` now distinguishes continuous stroke coverage
  (equality curves) from quantised sub-sample coverage (filled predicates),
  checks the dense family resolves completely, and checks that both
  `y = (x*y)/x + 1`, `y = (x*y + x)/x` and `y = (x*y + x^2)/x` paint
  nothing (no spurious x=0 branch, literal, hidden in a sum, or hidden in a
  power), and `y = (x^2*y + x^2)/x` keeps its real `y = x/(1-x)` branch
  while dropping the sign-changing spurious vertical branch even on an
  unaligned pixel grid.  An off-axis window of the dense family is checked
  for skipped-cell gaps by the longest white run in every row and column
  (old: 11 px at 400x322; new: 5 px).
- `test_progressive` now also checks that the high-frequency curve
  `y = sin(10/x)` emits several progressive frames and that its
  unresolved-pixel count never increases.

## 1.0.4 — 2026-12-26

The GUI preview now finishes at 100% after the final refinement pass when a
slow view sends that pass while the preceding progress frame is still waiting
for the message loop.  The status bar no longer stays stuck at 99.x% with
"stopped: detail limit reached" until the view is nudged.

### Correctness

- `native/main.cpp`: coalescing frames in `queueFrame` keeps the pending
  progress image when the newer frame is the image-less final notification.
  Before, the final frame replaced it, so `handleRenderOutput` skipped the
  image (and count updates) and left the previous pass on screen.  Final
  counts and stop reason are still applied.

### Tests

- New `tests/test_frame_queue.cpp` (CTest `frame_queue`): a coalesced final
  frame keeps the pending image, a newer image still wins over an older one,
  and a final frame with its own image is left alone.
- Reproduced in the GUI at the 1837x1228 client size with maximized view:
  before, the status stayed at 99.380% / 14074 uncertain pixels; after, it
  reports 100.000% / 0 uncertain.

## 1.0.3 — 2026-12-26

The GUI canvas (progressive renderer) now agrees pixel for pixel with the
complete renderer that exports and `gqcli` use.  A leaf box that straddles a
pixel boundary no longer paints the box's rounded pixel range (one pixel
wider than what was proven) and no longer loses proven pixels to the
straddle-splitting path: each touched pixel is decided exactly as the
complete renderer does, so the `gcd` ray fans of Jupiter's Dawn
(`Mixed Solid and Linelike`) are drawn at every quality level.

### Correctness

- `core/render.cpp`: pixel-leaf verdicts are recorded by pixel index
  (`LeafPixel`) instead of by box; `processFrontierBox` decides every
  pixel of a straddling leaf with the same sample + ray-witness path as
  `handlePixelLeaf`, and `buildProgressiveState` applies those verdicts
  after the box fills.  `pixelSatisfies` (box-level verdict) is gone.

### Tests

- New `tests/test_progressive.cpp` (CTest `progressive`): the progressive
  and complete state arrays must be identical for Jupiter's Dawn
  (180x150), `sin(x*y)` (160x160) and a disk (120x120); before the fix
  5635 / 82 / 88 pixels differed.
- `gqcli progress` at the GUI size (668x569) now matches `gqcli render-aa`
  exactly (true=137049, uncertain=0, complete=1 on both).

## 1.0.2 — 2026-12-26

Fixes the Jupiter's Dawn (GrafEq `Mixed Solid and Linelike`) relation: real
`gcd` over intervals, integer-valued order statistics, and the measure-zero
rays; makes box classification 5x faster with a double-precision pre-pass;
adds structured error reporting, JSON CLI output, PNG provenance and a
scriptable release pipeline.

### Correctness

- `gcd(x, y)` now matches GrafEq on the measure-zero rays it defines.  For
  real arguments the greatest common divisor is only above 1 on the
  primitive rays `t*(m, n)`, `t > 1`, `gcd(m, n) = 1`; every other point has
  `gcd < 1`, so an enclosure over a box that holds no primitive ray is
  `[0, 1]` and `gcd(...) > 1` is false there.  `core/rays.cpp` decides that
  question from an angular window over the primitive directions (plus an
  origin check), and `core/eval.cpp` uses it to keep such boxes from
  escalating.  A pixel leaf whose box a ray does pass through is now
  marked as graph, which is what makes `gcd`'s integer-direction rays
  appear at all (GrafEq manual §12.2, refinement rule 3).
- Integer-valued order arguments (`min_floor`, `max_floor`, `min_ceil`,
  `max_ceil`, `min_round`, ...) no longer collapse to `partial` just because
  the enclosure spans several integers: the admissible orders are
  enumerated and the result is the hull of the order statistics over them.
  `max_floor(2+sinsqrt(x^2+y^2))(...)` over the default view previously
  produced no graph at all.
- `gcd(0, b) = |b|` is evaluated exactly instead of via the mixed
  integer/non-integer path, and `gcd` of mixed arguments uses the bound of
  the real side.
- `tests/test_rays.cpp` (CTest `rays`) diffs the angular-window decision
  against a brute-force scan of every primitive direction;
  `tests/test_fastdiff.cpp` checks that the fast pre-pass agrees with Arb
  on random boxes.
- Jupiter's Dawn (`Example Graphs/Single Relation/Mixed Solid and Linelike`)
  now renders the ray structure: against a 668x569 GrafEq reference the
  pixel IoU of the black set goes from 0.60 to 0.81, and the remaining
  difference is ray thickness (GrafEq paints the uncertain pixels around
  each ray black too, ours stays at the one-pixel proof).

### Performance

- Box classification and point signs now go through a double-precision
  interval pre-pass (`core/eval_fast.cpp`) that runs before any Arb
  temporary is allocated: outward-rounded plain interval arithmetic plus a
  mean-value refinement for the boxes the plain enclosure cannot settle.
  Whatever it cannot prove falls through to Arb, so every `true`/`false`
  pixel is still proven.  On `tools/harness/bench.py` (`gqcli`) the total
  render time drops from 225.6 ms to 43.7 ms (circle 35.2 → 7.9,
  exp 14.0 → 2.0, sincos 86.9 → 14.4, implicit 89.5 → 19.4 ms).
  Boxes that the pre-pass cannot decide but that provably contain both a
  satisfying and a failing point (opposite-sign witnesses at the corners,
  with continuity for the equalities) now return `Unknown` directly instead
  of asking Arb, which could only reach the same answer; Arb fallbacks drop
  from 3405 to 0 (circle), 1269 to 0 (exp), 3225 to 180 (sincos) and
  4511 to 1477 (implicit).
  The mean-value refinement reuses the plain enclosures it just computed
  instead of evaluating both children again, and it is skipped for boxes
  whose widths are too large for the mean-value form to refine.
  Point signs are memoised per box and the 3x3 inverse-function grid stops
  once both signs are witnessed, which halves the point-sign cost on
  `implicit`-style relations.
- `GQ_EVAL_STATS=1` reports the fast/arb/escalate split and the cycle
  breakdown; `GQ_NO_FAST_EVAL=1` turns the pre-pass off for A/B runs.

### CLI

- `gqcli` takes `--bind normal|compat` on `render`, `render-aa` and
  `progress`, so a script can reproduce either binding without setting
  `GQ_BINDING_MODE`; the flag may appear anywhere on the command line.
- `render`, `render-aa` and `progress` take `--json`: one JSON object on stdout (`ok`,
  `out`, `w`, `h`, `true`, `partial`, `false`, `uncertain`, `evals`,
  `ms`, `stop`, `depth`, `aa`, `binding`, `bindingNormal`, `pixels`,
  `bytes`, `complete`, `timedOut`) and failures as
  `{"ok":false,"error":...}`, so callers stop scraping text.

### Tests

- New `tests/test_fastdiff.cpp`: over about 84 000 random boxes spanning
  seven expression families the fast verdict is compared with the Arb
  evaluator and must never contradict it (44 381 boxes were decided by the
  pre-pass in the current run).

### API

- The C ABI reports machine-readable failures: `GqError`,
  `gq_last_error()` and `gq_strerror()` (ABI version 3, purely additive),
  and the PNG writer gained `gq_write_png_ex()`/`gq_png_result_name()` so
  a caller can say *why* an export failed.
- The GUI has a headless `--save-json` round trip and prints the reason to
  stderr when a headless open fails, so a script can diagnose a bad
  document instead of just seeing exit code 1.
- New `tools/check_json.py` (CTest `check_json`) saves a document, reloads
  it and checks the relations, view and display settings survive.

### Error reporting

- A failed render or export now says *why* in a machine-readable way:
  `renderGraphBgra()`/`exportGraphPng()` fill a `RenderError` (`code` is a
  `GqError`, `message` the renderer's sentence), so the CLI
  `--export-report` writes `error <reason>: <detail>` (`<reason>` is the
  `gq_strerror()` name), stderr prints the same, the GUI export/print
  dialogs append `[<reason>]` and a failed progressive render appends the
  code to its message.  The PNG writer's failure is named through
  `gq_png_result_name()`, and `gq_strerror()` has text for `GQ_ERR_IO`.
  The PNG writer also publishes atomically: it writes a temporary file next
  to the target and renames it into place (`MoveFileExW` on Windows), so a
  failed or interrupted write never leaves a truncated PNG and never
  destroys the previous image at that path.
  `tools/check_export_errors.py` (CTest `check_export_errors`) covers a
  valid export, an unwritable destination, a degenerate range, and that a
  failed export leaves no half-written PNG, no temporary file and no
  damaged previous file.
  `gqcli` names the reason too: render failures append `[<reason>]` to the
  message and PNG write failures name the writer result
  (`could not write PNG: <gq_png_result_name>`), in text and `--json`.

### Features

- Every exported PNG (CLI `render`/`render-aa` and GUI headless export)
  carries provenance as `tEXt` chunks written before `IDAT`: `Software`,
  `Source` (the relation expressions), `Range`, `Size` and a `Comment` with
  `depth`, `aa`, `complete`, `timed_out`, `stop`, the true/partial/uncertain
  pixel counts, `evals` and `ms`.  An image that travels without its
  document can still be checked and reproduced.
- New `tools/check_png_meta.py` (CTest `check_png_meta`) parses the chunk
  stream, verifies every CRC and the chunk order, and asserts the tags for
  both renderers and the GUI export.

### Fixed

- The progressive renderer's statistics counters were plain `long long`s
  incremented from several classification threads at once; they are now
  atomic, and the cycle counter is only read when `GQ_EVAL_STATS` is set.

## 1.0.1 — 2026-12-26

### Correctness

- Constant folding now uses exact rational arithmetic and only replaces a
  subtree when the result is exactly representable as a double.  A decimal
  literal such as `0.3333333333` is no longer promoted to `1/3`, so a
  negative base does not silently take the odd-root branch; written rational
  exponents such as `1/3` and `2/6` keep it.  Transcendental constants are
  left to the interval engine instead of being rounded to a double.
- Integer-exponent guards compare the FLINT numerator with `fmpz_cmpabs`
  instead of narrowing it to `long`; huge exponents no longer turn into a
  long computation or signed-overflow undefined behaviour.
- Associative chains (`x*x*...`, `x+x+...`) are height-checked like nested
  syntax, so the parser's depth limit cannot be bypassed by a long flat
  expression.
- Exact rational classification is size-bounded, so nested constant powers
  cannot make parsing allocate unbounded integers.
- Progressive-render stats respect the caller's `struct_size` on every
  callback and final write (the ABI's append-only promise).
- The worker shutdown flags are atomic; the UI thread and the render threads
  no longer race on a plain `bool` during shutdown.
- Grid and tick painting iterates with a bounded, progress-checked loop, and
  views narrower than 16 ULPs of their coordinates are rejected on load, on
  Apply and on zoom.  A view such as `1e8 .. 1e8+1.5e-8` no longer freezes the
  UI.
- Loading a `.gqjson` validates the view and display fields, rejects invalid
  bounds without changing the current document, and only switches the
  process-wide binding mode after validation.  `.gqjson` saves use 17
  significant digits, so zoomed views round-trip exactly.
- Classic `.gqs` export refuses view ranges the four-bit exponent cannot
  represent instead of clamping them (1000 used to reload as 125).
- Payload extraction uses a per-process temporary name and treats a lost
  rename race as success; two instances can start together safely.

### UI

- New, Open, Import GrafEq and loading a built-in example ask before
  discarding unsaved changes.  Loading an example resets the document path
  and binding mode instead of inheriting them from the previously open file.
- Mouse pan and wheel zoom mark the document modified, like the keyboard and
  view-field paths.
- Pan/zoom reuses the RGBA layer buffers and no longer clears the canvas
  before each new frame, removing the worst of the gesture flicker.
- Enter in the expression field applies it, Delete in the relation list
  removes the selected relation, and Ctrl+Shift+S opens Save As.
- The status line says *not fully proven* while pixels remain, counts
  uncertain *layer-pixels* (the sum over relations), and uses plain-language
  stop reasons (time limit, detail limit, pixel limit).
- The polar hover readout now reports the polar coordinates of the plotted
  Cartesian point instead of a linear interpolation of the configured
  theta/r limits.
- File dialogs accept long paths (32K-character buffer).
- The GPU preview shader cache is capped and releases old shaders.

### Build, packaging and licensing

- `GQ_FLINT_STATIC` now defaults to `OFF` (the embedded-DLL layout that
  `tools/bootstrap_flint.sh` provisions and the release uses); the static
  layout remains available explicitly.  `MSYS_UCRT` is a cache path that
  follows `MSYS2_ROOT`.
- Bootstrap verifies the tested FLINT/GMP/MPFR/zlib/winpthreads/GCC-runtime
  files against `third_party/flint.lock`, copies every runtime DLL including
  `zlib1.dll` and `libgcc_s_seh-1.dll`, and refreshes all license texts.
- Packaging checks the runtime DLL closure for the active layout, includes
  side-by-side DLLs and `BUILD-INFO.txt`, and writes deterministic zip entries.
- CTest has eleven entries; the new `check_runtime` test verifies the DLL
  closure of the current layout.  `-DGQ_SINGLE_FILE=ON` now fails at configure
  time if `gendef`/`dlltool` are missing.
- Added `SOURCE-OFFER.md` for the LGPL Corresponding Source, fixed the
  `LICENSES/` paths in the shipped notices and added `.gitattributes`.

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
- The GPU preview runs on its own worker thread, in parallel with the
  rigorous renderer, instead of being queued before it.  Enabling the
  preview no longer delays the first exact pass; the first rigorous frame
  still replaces the preview as before.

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
- `examples/gpu-preview.gqjson`: five oscillatory relations that make the
  preview visible (preview on screen at 0.5 s while the rigorous figure is
  19 %, exact image at 100 % a few seconds later), with before/after
  screenshots in the README.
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
