# GrafeqReborn — Engineering Roadmap

Review of the C++20 Win32/GDI + MSYS2 UCRT64 codebase (about 15k lines of first-party C/C++).
Priorities are ordered by *risk to the product's core promise* (a pixel painted `true` is
always proven) and then by cost/benefit. Every item names a file:line.

## Status after the 2026-12-26 fix round

The items below were fixed and are covered by `ctest` (three native tests plus
eleven end-to-end checks, see README):

- **P0-1** AA export no longer paints undecided sub-samples; `pixels_true`
  counts only proven coverage, and the applied AA level is reported.
- **P0-2** PNG and raw output work with non-ASCII paths; `gqcli` takes UTF-16
  arguments through `wmain`, and every file open goes through `gq_fopen_utf8`.
- **P0-3** tiles share one absolute deadline (up to 64 tiles, not 4), so the
  wall clock matches the advertised budget and seams disappear.
- **P0-4** renders run on one serial, joinable worker with generation-stamped
  cancellation; interactive renders use a real 4 s budget.
- **P0-5** standard binding is the default and the mode is snapshotted per
  parse; a document carries its own `bindingNormal`.
- **P0-6** the witness point, not the box centre, picks the pixel.
- **P0-7** export builds its DIB with `CreateDIBSection(nullptr, ...)`, with no
  screen DC.
- **P0-8** the C ABI is versioned: `GQ_ABI_VERSION`, `gq_abi_version()` and a
  `struct_size` prefix on `GqStats`.
- **P1-1** compositing is single-pass (no five full-frame scratch buffers).
- **P1-2 (mitigated)** most boxes are decided by a double-precision interval
  pre-pass (`core/eval_fast.cpp`) before any Arb temporary is allocated, and
  the mean-value form refines the ones the plain enclosure cannot settle.
  `GQ_NO_FAST_EVAL=1` restores the old path for comparison and
  `tests/test_fastdiff.cpp` checks the two never disagree.  Allocator traffic
  now matters only for the boxes that escalate to Arb.
- **P1-3** large renders split into up to 64 tiles.
- **P1-4** a reduced AA level is reported as "requested Nx; memory budget".
- **P1-5** PNG rows use adaptive filtering and carry a 96 DPI `pHYs` chunk.
- **P2-3** no mutable global is shared with a detached thread any more.
- **P2-6** the suite is wired into CTest; the tests need only the Python
  standard library.
- **P2-8** the classic `.gqs` reader/writer is restored
  (`native/gqs_import.cpp`, `native/gqs_export.cpp`), reachable through
  Open, File > Import/Export GrafEq, and the headless `--save-gqs` flag;
  `check_gqs` round-trips a view and imports every installed classic graph.
- **P2-7** `tools/bootstrap_flint.sh` restores the pinned FLINT/OpenBLAS tree,
  and CMake fails at configure time with an actionable message when it is
  missing or `GQ_FLINT_STATIC` has no archive.
- **P3-1** the status strip shows pointer coordinates.
- **P3-7 / M2** `WM_DPICHANGED` re-creates the fonts and re-lays out the
  controls for the new monitor scale.
- **P3-6** `gqcli` is scriptable: `--bind normal|compat` selects the
  binding per run, `--json` prints one machine-readable stats object
  (or `{"ok":false,"error":...}`) and the subcommands are documented
  in the README; `tools/check_binding.py` covers all of it.
- Printing renders on a cancellable worker thread and uses the printable
  area's aspect ratio instead of a fixed 4:3.
- **P2-4 (partly)** failures now carry a machine-readable `GqError` from the
  C ABI (`gq_last_error()` / `gq_strerror()`), the PNG writer reports *why*
  an export failed (`gq_write_png_ex()` / `gq_png_result_name()`), and a
  headless open prints the reason to stderr instead of a bare exit code;
  the GUI and CLI export paths carry the same code: `--export-report`
  writes `error <reason>: <detail>` on failure, the GUI export/print
  dialogs append `[<reason>]`, and `tools/check_export_errors.py` (CTest
  `check_export_errors`) verifies the failure contract.  PNG exports are
  published atomically (temporary file plus rename).
- **P2-5** the JSON document is read through a versioned loader: unknown
  versions are rejected with a message instead of silently reinterpreted,
  and `tools/check_json.py` (CTest `check_json`) round-trips a document.
 - **P3-4** every exported PNG carries provenance in `tEXt` chunks written
   before `IDAT`: `Software`, `Source`, `Range`, `Size` and a `Comment` with
   depth/aa/completeness/stop reason/pixel counts/evals/ms.  Both the CLI
   renderers and the GUI headless export write them, and
   `tools/check_png_meta.py` (CTest `check_png_meta`) verifies the chunk
   order, every CRC and the tag values.

Status after the 2026-12-27 fix round (all CTest 21/21 green):

- **P1-3** the frontier is now a work queue (arbitrary thread counts, no
  2/4/8 tile alignment), and `test_parallel` checks that the parallel
  verdicts equal the serial ones for odd image sizes.
- **P2-5 / P3-4 / P3-6** unchanged and green.
- **P3-7** palette follows the Windows high-contrast theme and repaints on
  `WM_SETTINGCHANGE` / `WM_THEMECHANGED` / `WM_SYSCOLORCHANGE`.
- **P3-1** the status strip shows pointer coordinates plus each relation's
  verdict at that pixel (`true` / `false` / uncertain, `~` while the layer
  is not final).
- **P3-3 (partly)** export dialog gained a transparent-background (RGBA)
  checkbox, the CLI gained `--export-transparent`, and the File menu gained
  Copy image (Ctrl+Shift+C, 32-bit DIB to the clipboard).
- **.gqs** export/import now round-trips polar scope and display toggles
  through an ignorable extension record, clamps out-of-range bounds instead
  of refusing the save, tokenises `joinConjuncts`, and warns before saving
  when state is dropped.  JSON/`.gqs` reads are capped at 64 MiB and
  `readFileUtf8` reports the real I/O error instead of an empty file.
- **P0-6 / P1-1 / P2-3** etc. from the 2026-12-26 round remain fixed.

Status after the 2026-12-29 round (all CTest 23/23 green):

- **P2-1** `native/main.cpp` is split: `app_state.h/.cpp` (shared state and
  document-free helpers), `render_jobs.cpp` (render queue, worker loops,
  progressive callbacks, `handleRenderOutput`), `documents.cpp`
  (open/save, `.gqs` import/export, view and relation commands),
  `dialogs.cpp` (modal dialogs, export/copy/print) and `main_window.cpp`
  (controls, menus, window procedure); `main.cpp` keeps only DPI setup and
  the entry point with the headless CLI.
- **A-class defects** fixed: the opaque export blends measured coverage and
  relation opacity onto the background (AA is no longer lost) and forces the
  GDI background pass opaque; the preview hides undecided pixels by the
  verdict mask instead of by paint weight, so a styled relation's opacity
  no longer hides it; the status readout uses the renderer's verdict mask
  (new `gq_render_progressive_state_seeded`), so a proven curve edge with
  partial coverage is not reported as uncertain; the leaf cache is cleared
  on open/load and on a binding-mode toggle; Copy image renders on a worker
  thread and only touches the clipboard on the UI thread.

Still open (not addressed in this round): **P2-2** unifying the three render
front-ends, **P2-4** structured diagnostics in the GUI (the code name now
reaches every export/print dialog, but the reports are still sentences, not
a diagnostic record), and the **P3** product items
(per-relation styling is partly done: line width, dash and opacity; fill vs
outline separation and animation remain; batch export is done).  The numeric
gaps (gamma/root edge cases beyond the four fixed here, precision escalation
for ill-conditioned boxes) remain as described below.  `gcd` over real
intervals is now sound and sharp on the primitive rays (`core/rays.cpp`);
the rays are painted one pixel wide because that is all that can be proven,
so GrafEq's fatter ray strokes are a display difference (it paints the
unproven pixels around each ray black), not a correctness one.

---

## 中文摘要

- 最严重的缺陷在**抗锯齿导出路径**：`core/render.cpp:838-862` 把未判定子样本按 `+128/255` 计入覆盖率，4 个子样本中 2 个未判定即得 `cov = 0.5`，于是该像素被计入 `pixels_true` 并以 alpha 128 写进导出的 PNG——**没有被证明为真的像素被画成真**，正是这类工具唯一不能犯的错。
- `pixels_true` 因此被系统性高估；`complete` 标志（`render.cpp:743,866`）仍然诚实，所以问题只在"像素数据 + 统计"这一层，改起来不难（S/M）。
- PNG 导出对**非 ASCII 路径失效**：`native/main.cpp:2477` 把路径转成 UTF-8，`core/png_writer.cpp:68` 却用窄 `fopen`，CRT 按 ANSI 代码页解释，中文文件名直接写不出去（`core/cli.cpp:234` 同理）。
- 四象限分裂（`render.cpp:667-669`）让每个象限各持一份 `timeout_ms`，墙钟可达声明值的 4 倍，超时后各象限深度不同，会在画布中央留下两条"接缝"。
- 渲染线程全部 `detach()`（`main.cpp:455-475,492`），且 GUI 用 `timeout = -1`（`main.cpp:466`）——一次慢渲染会在关闭文档后继续占核，退出时可能与 `g` 全局状态竞争。
- 默认 `BindingMode::Compat` 让 `sin(x)^2` 解析为 `sin(x^2)`（`gq.hpp:72-75`、`parser.cpp:16-27`、`app_model.h:39`）；且绑定模式是**进程全局**（`gq_set_binding_mode`），两个文档无法共存。
- `markCenterPixel`（`render.cpp:127-139`）按**盒中心**选像素，而证明点可能落在相邻像素里，于是构造性地产生一个假阳性像素。
- 导出路径依赖 `GetDC(nullptr)` 建 DIB（`graph_canvas.cpp:882-895`），无显示上下文（RDP 断开/服务会话）时导出失败，且与 `gqcli` 的合成路径不一致。
- 已核实**成立**的不变量：三值逻辑、IVT 的连续性闸门（`render.cpp:1785` + `eval.cpp:1700-1745`）、`stop_reason` 诚实性、`complete` 标志、GPU 预览与导出完全隔离（`gpu_preview.h:10-14`，导出路径不调用它）。这部分设计是对的。
- 性能首要问题在合成层：`compositeLayers`（`graph_canvas.cpp:439-442`）每次合成分配 5 个全幅 `unsigned int` 缓冲，8192² 导出即 1.34 GB 额外内存。
- 评估器热循环里 `arb_init/arb_clear` 遍布（`eval.cpp:18-34,695-719`），共享子树缓存按**盒**失效（`eval.cpp:480`），缓存只在一个盒内有效。
- 工程面：`native/main.cpp` 2520 行、`core/parser.cpp` 2190 行、`core/eval.cpp` 1790 行；GUI 通过 C ABI 渲染（`graph_canvas.cpp:851`），每加一个 GUI 功能都要扩 ABI；`GqStats` 无大小/版本字段（`gq_c.h:8-20`）。
- 测试有 8 个 `tools/check_*.py`，覆盖解析/绑定/极坐标/有理 gcd/`.gqs` 往返/滚轮压力，但**没有一条断言渲染可靠性不变量**，也没有接进 CMake（无 `enable_testing()`）。

---

## Reproduced defects (evidence, 2026-12-25)

Every item below was reproduced against `build/gqcli.exe` built from this
tree; each is a wrong *picture*, not a theoretical concern.  Commands assume
the repository root as the working directory.

### 1. Factorial is unsound for non-integer arguments — `core/eval.cpp:431-475`

`factorialHull` floors and ceils the argument and returns
`[fac(p-1), fac(q-1)]`.  That hull is only sound when the argument is proven
integral.  For `1 < x < 2` it returns exactly `[1, 1]`, while
`Gamma(1.5) = 0.8862` — the returned ball *excludes* the true value, so the
result is not even an over-approximation.

```
gqcli render "y = x!" out.png -1 5 -1 8 600 600 30000
# -> a staircase band one unit tall; the Gamma curve is nowhere in it
gqcli render "x! = 1" out.png -1 5 -1 8 200 200 30000
# -> true=20000 of 40000 pixels: the whole strip 0 < x < 1.5 is painted true
```

Fix: use the hull only when the argument is a proven integer (an `Floor`,
`Round` or `Trunc` node, or `arb_get_unique_fmpz` succeeding on both ends);
otherwise call `arb_gamma`.

### 2. `Eq` proves equality from two coinciding intervals — `core/eval.cpp:1565`

`if (arb_eq(a.v, b.v)) return Tri::True;` treats *the same ball* as *the same
function*.  Two independent interval evaluations can coincide only because
both are over-approximations of different values.  The `x! = 1` case above
reaches the same conclusion through this path.

Reproduced as a false positive on a symmetric box: `x! = 1` is true on
`0 < x < 1.5`, which contains exactly one root and one curve.

Fix: only `True` when both operands are *exact* points (`arb_is_exact`) and
equal, or when both are the same rational constant; keep
`arb_ne -> False` (disjoint balls really are unequal).  `Ne -> True` needs the
same treatment.

Not affected (checked): `y = -y`, `sin(x) = -sin(x)` and `x^2 = -x^2` all
stay undecided on the symmetric default view, because their two sides are
built from different trees and do not produce one shared ball.

### 3. A negative base with a fractional exponent draws nothing — `core/eval.cpp:316-324`

`(-2)^(1/3)` is returned as `Empty`, and `Empty` becomes `Tri::False` at
`core/eval.cpp:1561`.  Odd-denominator rational exponents are real-valued, so
`y = x^(1/3)` should have a branch on the whole real line.

```
gqcli render "y = x^(1/3)" out.png -2 2 -2 2 400 400 30000
# -> true=151: only the x > 0 half is drawn, the x < 0 half is silently false
```

Fix: an exact rational exponent with an odd denominator goes through the same
odd-root branch the `Root` node already implements (`core/eval.cpp:1011-1069`);
a box that is only partly negative returns `Partial`, never `Empty`.

### 4. Nested input overflows the parser stack — `core/parser.cpp`

There is no recursion limit on the expression chain
(`parseOr -> parseAnd -> ... -> parsePrimary`).  The only bound in the file is
`kMaxSetBranches = 32` for set branches.

```
gqcli parse "((((...x...))))"     # 15000 levels -> exit 3221225725 (0xC00000FD)
gqcli parse "----...x"            # 15000 levels -> exit 3221225725
```

`0xC00000FD` is `STATUS_STACK_OVERFLOW`, which the `catch (const
std::exception &)` around the parser cannot see.  Fix: a depth counter shared
with the evaluator, one shared limit (about 200) and one message; the
evaluator's `EvalDepthGuard` (`core/eval.cpp:413-420`) currently increments a
counter that nothing ever compares against.

### 5. Number literals overflow silently — `core/parser.cpp:1035`

`strtod` is called without checking `errno` or `isfinite`, so `1e999` becomes
`+inf` and `1e-999` becomes `0`.  Both then turn every box `Partial` and the
relation renders as an empty canvas with no diagnostic.  Fix: reject
`ERANGE`/non-finite literals at parse time.

---

## Snapshot

The line counts and build numbers in this section are from the review before
the 2026-12-26 fix round; they are kept for history.  The *Status* section at
the top describes the current state and the CTest suite.

### First-party C++ (lines)

| Area | File | Lines |
|---|---|---|
| Parser / normaliser | `core/parser.cpp` | 2190 |
| Arb evaluator | `core/eval.cpp` | 1790 |
| Quadtree renderer | `core/render.cpp` | 888 |
| D3D11 preview | `core/gpu_preview.cpp` | 658 |
| C ABI | `core/gq_c.cpp` / `core/gq_c.h` | 345 / 150 |
| CLI | `core/cli.cpp` | 303 |
| PNG writer | `core/png_writer.cpp` | 74 |
| GUI shell | `native/main.cpp` | 2520 |
| Canvas / compositor / export | `native/graph_canvas.cpp` | 939 |
| Theme / widgets | `native/ui_theme.cpp` | 799 |
| JSON | `native/mini_json.h` | 271 |
| `.gqs` export / import | `native/gqs_export.cpp` / `native/gqs_import.cpp` | 273 / 217 |
| Payload unpacker | `native/payload.cpp` | 177 |
| Relation helpers | `native/relation_utils.cpp` | 127 |
| **Total** | | **12,102** |

Docs: `README.md` (bilingual), `docs/GRAMMAR.md`, `docs/ROADMAP.md` (this file);
line counts change often, so prefer searching for a symbol over these
historical line references.

### Build output

`release/GrafeqReborn.exe` and `release/gqcli.exe` are around 14 MB each in the
embedded-DLL layout.
Both are self-unpacking single-file builds: FLINT is delay-loaded through a generated
import library (`CMakeLists.txt:100-108`) and the runtime DLLs ride along as a payload
resource (`CMakeLists.txt:140-149`). A fully static FLINT variant exists
(`CMakeLists.txt:119-135`). `gqcli` links no GUI toolkit (`CMakeLists.txt:154-157`).

### What `tools/check_*.py` covers

The suite now has fifteen CTest entries: three compiled tests (`test_abi`,
`test_polar_zoom`, `test_fastdiff`) and the scripts below.  `check_soundness.py` asserts the
soundness invariants, the AA coverage accounting and the timeout path;
`check_gqs.py` covers the classic `.gqs` round trip and imports every
installed classic graph when one is present.  `check_wheel_stress.py` and
`check_export_errors.py` covers the headless export failure contract
(`error <reason>: <detail>` report, stderr, non-zero exit, no partial PNG).
`check_wheel_stress.py` and
`tools/harness/` stay interactive helpers and are not part of CTest.

| Script | Scope |
|---|---|
| `check_binding.py` | compat vs normal function binding, factorial precedence |
| `check_syntax.py` | parser forms not present in the example corpus |
| `check_polar.py` | polar view r/θ wedges |
| `check_inverse_diamond.py` | inverse square/diamond domains and branches |
| `check_multiinv.py` | multivalued-inverse rewriting (nested, inequalities, And/Or subtrees) |
| `check_rational_gcd.py` | exact rational gcd/lcm arguments |
| `check_soundness.py` | AA coverage, timeout, deep nesting, out-of-range literals, preview leaves |
| `check_gqs.py` | `.gqs` write→read round trip, classic corpus import, non-ASCII paths |
| `check_wheel_stress.py` | rapid mouse-wheel zoom does not crash the GUI (interactive) |

---

## P0 correctness / robustness

### P0-1 — AA export paints unproven pixels and inflates `pixels_true` (worst-case failure)

Evidence — `core/render.cpp:838-862`:

```cpp
if (s == 1) sum += 255;
else if (s == 2) { sum += 128; undecided = true; }
...
const double cov = double(sum) / (255.0 * double(sub));
out.rgba[p * 4 + 3] = (unsigned char)(int(255.0 * cov + 0.5));
if (cov >= 0.5) ++out.pixels_true;
```

An *undecided* sub-sample (`s == 2`, meaning "the interval arithmetic could not decide")
contributes 50 % of a proven sub-sample. With `aa = 2`: one undecided quarter-sample gives
`cov = 0.125` (alpha 32, a visible tint); two undecided give `cov = 0.5`, which increments
`pixels_true` although **not one sub-sample was proven**. The result reaches the exported
PNG through `native/graph_canvas.cpp:905-914` → `gq_write_png`, and reaches the status
line and `GqStats.pixels_true` (`core/gq_c.h:9`) through the ABI. The comment at
`core/gq_c.cpp:85-88` claims this path reports "measured coverage, not the preview's flat
tint"; it is in fact the same tint policy, applied per sub-sample.

Why it matters: this is the single failure mode the product exists to prevent — an
unproven cell rendered as if it were proven, in the artefact a user publishes.

Fix: keep two accumulators. `provenSum` counts `s == 1` only and drives the alpha channel
and `pixels_true` (`provenSum == 255 * sub`); `undecidedCount` drives `pixels_uncertain`
and, if the caller asked for it, a separate one-byte overlay mask. Add
`GqStats.pixels_unproven` so the invariant `pixels_true == proven area` is observable from
the CLI and from tests. Effort **M**.

### P0-2 — PNG/raw export fails on non-ASCII paths

Evidence — `native/main.cpp:2477` converts the chosen path to UTF-8 and hands it to
`exportGraphPng`, which calls `gq_write_png(path.c_str(), …)` at
`native/graph_canvas.cpp:914`; `core/png_writer.cpp:68` then does
`std::FILE *f = std::fopen(path, "wb");`. `core/cli.cpp:234` does the same for the raw
alpha dump. Contrast `native/main.cpp:163` (`std::ifstream f(pathFromUtf8(path), …)`) and
`native/payload.cpp:69` (`CreateFileW`) — the rest of the program is correctly Unicode.

Why it matters: `-municode` GUI, UTF-8 ABI, but the PNG writer interprets the bytes in the
ANSI code page, so `C:\\用户\\图.png` fails with the generic "Could not write PNG"
(`graph_canvas.cpp:915`) and no hint of the real cause. Chinese-locale users hit this on
their first export.

Fix: add `gq_write_png_utf8(const char *utf8_path, …)` that converts with
`MultiByteToWideChar(CP_UTF8, …)` and uses `_wfopen`, mirroring `payload.cpp:45-47`; use it
from `graph_canvas.cpp:914` and `cli.cpp:234`. Return a reason, not just 0/1. Effort **S**.

### P0-3 — the four-way root split gives each quadrant the full timeout

Evidence — `core/render.cpp:667-669` builds four root children (`{xmin, xm, ymin, ym}` …)
and runs one renderer per child; the deadline is derived from `opts.timeout_ms` inside each
renderer (`core/render.cpp:71-77`: `const int ms = o.timeout_ms > 0 ? o.timeout_ms : 4000;`),
so every part gets the whole budget. Merge code at `core/render.cpp:711-716` only
propagates the worst `stop_reason`.

Why it matters: a 4 s export can take ~16 s of wall clock on a 4-core machine, and when
the deadline fires each quadrant stops at a different depth, leaving two straight seams
through the centre of the image that read as mathematical artefacts. `max_depth_reached`
reports only the global maximum, so the mismatch is invisible.

Fix: compute one absolute `Clock::time_point` deadline before the split and pass it down;
record per-part depth and expose `quadrants_incomplete` in `GqStats`. Better long term:
split the *frontier* into tiles of equal expected cost and pull from a shared work queue
(see P1-3). Effort **M**.

### P0-4 — detached render threads, unbounded render, no shutdown coordination

Evidence — `native/main.cpp:455-475`: `std::thread([job]{ … gq_render_progressive_cancel(…, -1,
job->target, …) … }).detach(); delete job;` with `timeout = -1` at `main.cpp:466`; the GPU
batch does the same at `main.cpp:492`. Cancellation is only polled from the progress
callback (`main.cpp:467-470`), i.e. between refinement passes, never inside one.

Why it matters: every edit spawns a detached thread that itself spawns up to four workers.
A relation whose single pass is slow keeps a core busy after the document is gone; after
`WM_DESTROY` the callback still posts to `job->hwnd`; and process exit can tear down
thread-local Arb state while a worker is inside FLINT. Symptoms are intermittent crashes
on quit and CPU burn proportional to how often the user edited.

Fix: own the worker as a `std::jthread` (or a small `RenderJob` handle kept in the app
state), set the cancel flag from the UI thread, and join with a bounded wait during
`WM_CLOSE`. Guard `postRenderFinal` with `IsWindow(hwnd)`. Effort **M**.

### P0-5 — `Compat` binding is the default, and the mode is process-global

Evidence — `core/gq.hpp:72-75` (enum + comment), `core/parser.cpp:16-27`, default
`bindingNormal = false` at `native/app_model.h:39`, pushed to the engine at
`native/main.cpp:674` via `gq_set_binding_mode(g.doc.bindingNormal ? 1 : 0)`; the two
readings are documented in `docs/GRAMMAR.md`. Under compat, `sin(x)^2` means
`sin(x^2)`.

Why it matters: two documents look identical on screen yet mean different things, and a
file saved here renders differently anywhere else. Worse, `gq_set_binding_mode` is a
mutable process global inside the ABI (`core/gq_c.cpp`), so any consumer rendering two
documents concurrently gets whichever mode was set last — the GUI already papers over this
by resetting the mode to 0 at three call sites (`main.cpp:1122,1663,2577`).

Fix: (a) default to normal binding and treat compat as an explicit per-document option;
(b) echo the normalised reading back in the UI ("read as: sin(x²)") next to the editor;
(c) move the mode into `RenderOptions` and drop the global. (a) is **S**, (c) is **M**.

### P0-6 — `markCenterPixel` can colour a pixel that contains no solution

Evidence — `core/render.cpp:127-139` marks the pixel containing the *box centre*, while the
witness point that justified the verdict may sit anywhere in the box; the leaf path at
`core/render.cpp:326-343` (`markCenterPixel` at `:326`, `fillRect(b, 2)` at `:343`) relies on it. A leaf box straddles a pixel
boundary whenever the subdivision does not land on pixel edges.

Why it matters: one pixel, but a false positive by construction — the verdict says "this
box contains a solution" and the pixel painted is a different box.

Fix: compute the pixel from the proven witness point rather than the box centre, or refuse
to paint when the witness falls outside the box's own pixel footprint. Effort **S**.

### P0-7 — the export path needs a screen DC

Evidence — `native/graph_canvas.cpp:882-895`: `HDC screen = GetDC(nullptr); Dib d; if
(!createDib(screen, width, height, d))`. The same function serves `exportGraphPng`
(`graph_canvas.cpp:899-919`) and the preview.

Why it matters: headless or RDP-disconnected sessions can fail to create the DIB, so an
export dies for a reason unrelated to the mathematics; and the compositing used for export
is only exercised through GDI, while `gqcli` has its own path (`core/cli.cpp`), so the two
front ends can drift apart without any test noticing.

Fix: allocate a 32-bit DIB section from a memory DC, or composite into a plain
`std::vector<unsigned char>` and use GDI only for on-screen blitting. Effort **M**.

### P0-8 — the C ABI has no version, no size field, no encoding contract

Evidence — `core/gq_c.h:8-20` (`GqStats` passed by pointer with no `struct_size`), `gq_c.h:144`
(`gq_version()` only), all `char *` parameters undocumented as UTF-8, and no statement of
thread-safety despite `gq_set_binding_mode`.

Why it matters: the GUI itself is a client of this ABI (`graph_canvas.cpp:851`, `main.cpp:463`),
so the ABI is load-bearing. Adding one field to `GqStats` silently overwrites the caller's
stack; a third party linking against it has no way to detect the mismatch.

Fix: `int struct_size;` as the first field of every out-struct, `int gq_abi_version(void)`, a
header comment fixing "all `char*` are UTF-8", and "each call is independent; no global
state" once P0-5(c) lands. Effort **S**.

### Soundness spot-checks that pass (no action needed)

Worth recording so the next reviewer does not re-derive them:

- Three-valued logic and domain propagation are conservative: `Eval::dom` is only widened
  (`core/eval.cpp:810-815`), `Unknown` is sticky (`eval.cpp:298-300`), and `True` is only
  produced from a signed, proven enclosure.
- The IVT gate is properly guarded: `core/render.cpp:1785` calls
  `exprContinuousOnBox(*a, box)` before any sign-change argument, and that predicate
  (`core/eval.cpp:1700-1745`) checks `Domain::Full`, `!arb_contains_zero` for divisors,
  `arb_is_positive(base)` for powers, and recurses through `If` branches.
- Stop reasons are honest: `core/render.cpp:403-405` records *why* refinement stopped, and
  `stopReasonName` (`render.cpp:755-765`) distinguishes target-reached, leaf-limit,
  depth-cap, timeout and cancel.
- `complete` is never optimistic: `render.cpp:743` and `render.cpp:866` both require zero
  uncertain pixels *and* no timeout.
- The GPU preview cannot reach rigorous output: `core/gpu_preview.h:10-14` states the
  contract, the only consumers are `core/cli.cpp:137` and `core/gq_c.cpp:327`, and neither
  `graph_canvas.cpp:851` nor `renderGraphBgra` (`graph_canvas.cpp:890-897`) calls it — the
  export rebuilds its layers from `gq_render_ex`.

---

## P1 performance

### P1-1 — `compositeLayers` allocates five full-frame buffers per composite

Evidence — `native/graph_canvas.cpp:439-442`:

```cpp
std::vector<unsigned int> cover(count, 0);
std::vector<unsigned int> sumR(count, 0);
std::vector<unsigned int> sumG(count, 0);
std::vector<unsigned int> sumB(count, 0);
```

Twenty bytes of scratch per pixel, allocated and zeroed on every repaint and every export
(`graph_canvas.cpp:891`). At 3840×2160 that is 166 MB per frame; at the 8192² ceiling
(`core/render.cpp:769`) it is **1.34 GB**, on top of four layer buffers of 268 MB each.

Fix: single pass into the destination with per-pixel accumulators in registers; drop the
`cover` array by compositing back-to-front with a per-pixel "claimed" bitmask; or keep the
scratch as `uint16_t`. Expected effect: removes the dominant allocation in the export path
and makes 8192² exports feasible on 8 GB machines. Effort **S**.

### P1-2 — per-box Arb temporaries dominate the hot loop

*Partly addressed:* the double-interval pre-pass answers most boxes without
touching Arb at all (see the status list above), so this item now applies to
the escalated boxes only.

Evidence — `core/eval.cpp:18-34` and the many `arb_init`/`arb_clear` pairs
(`eval.cpp:96-99, 245-248, 433-472, 695-719, 772-783, 839-842`). The subtree cache is keyed
by `Expr::shareId` but invalidated on every new box (`eval.cpp:480`: "A new box: every
cached value is stale"), so it only saves work *within* one evaluation.

Why it matters: the quadtree visits ~10⁵-10⁶ boxes for a dense curve; each visit allocates
and frees dozens of mantissas, so the renderer is bounded by allocator traffic rather than
by Arb arithmetic. This is the single largest remaining CPU win.

Fix: an arena of `arb_t` slots owned by the `Renderer`, reset per box (clear-once at the
end of a pass rather than per node), plus a real per-*pass* CSE cache keyed by
`(shareId, depth)` where the value is box-independent. Measure with
`GqStats.eval_count` (`gq_c.h:18`) before/after. Effort **M**.

### P1-3 — the four-way split caps scaling at four threads and duplicates root work

Evidence — `core/render.cpp:667-680` always splits into exactly four children, and
`core/render.cpp:119-121` falls back to single-thread for small images or
`hardware_concurrency() < 2`. Each part re-evaluates the root expression.

Fix: split by frontier tiles with a work queue sized to `hardware_concurrency()`, so 16-core
machines actually use 16 cores and small renders still parallelise. This also removes the
seam problem in P0-3 because tiles are independent and equally sized. Effort **M**.

### P1-4 — antialias silently degrades from 2× to 1×

Evidence — `core/render.cpp:789-796`: the budget loop decrements `aa` until it fits, and the
only signal is `out.antialias_applied`. The GUI offers a 1-4 combo box
(`native/main.cpp:1259-1260`) and reports `stats.antialias` (`main.cpp:355,388`), but a user
who asked for 2× on a big canvas gets 1× without an explicit warning.

Fix: surface "requested 2×, applied 1× (memory budget)" in the export summary dialog and in
`GqStats`. Effort **S**.

### P1-5 — PNG encoding is unoptimised and carries no DPI

Evidence — `core/png_writer.cpp:42` (`raw.push_back(0); // filter type 0`), `:49`
(`Z_BEST_SPEED`), `:56-66` (IHDR + IDAT + IEND only).

Impact: filter 0 + `Z_BEST_SPEED` typically yields files 2-3× larger than Paeth +
`Z_DEFAULT_COMPRESSION`, and without a `pHYs` chunk a 4000 px export prints at 96 DPI
(≈ 41 inches wide) in Word/InDesign.

Fix: Paeth/Sub per-row heuristic, `Z_DEFAULT_COMPRESSION`, and a `pHYs` chunk with the
export DPI. Effort **S**.

### P1-6 — every edit re-renders the whole frame from the root

Evidence — `native/main.cpp:496-507`: `scheduleRender()` bumps the generation, clears
pending layers, and re-arms a 180 ms timer; the render job then starts from a fresh root
frontier (`main.cpp:455-475`). There is no reuse of the previous layer's decided pixels.

Impact: panning/zooming a deep relation pays the full cost again each 180 ms; the
progressive renderer makes this tolerable but not cheap.

Fix (after P1-3): seed the frontier with the previous frame's decided leaves when the view
box only translates/scales — a decided leaf stays decided under a superset box for
`True`/`False` verdicts that came from an inclusion proof. Effort **L**, high payoff for
interactive use.

Status (2026-12-28): **done**.  `core/render.cpp` now seeds the frontier with the
previous frame's leaves when the new view lies inside the previous one
(`RenderOptions::previous_leaves` / `previous_view`, `RenderResult::leaves`),
clipping each leaf to the new view and widening pixel-sized pending leaves
to their output pixel; leaves that already have a `True`/`False` verdict skip
the evaluator.  The complete (target 100 %) and antialiased paths ignore the
seed, so export precision is unchanged.  The C ABI exposes it as
`gq_render_progressive_seeded`, the GUI keeps a bounded per-expression leaf
cache (published on the UI thread from final frames, 64 expressions, 64k
leaves per frame) and seeds every render whose view is contained in a cached
one; `test_seed` checks fewer evaluations, no false `True`, complete-path
equality, outside-view fallback and the C API round trip.

---

## P2 architecture / maintainability

### P2-1 — `native/main.cpp` is a 2520-line god file

Evidence: window proc, menu/toolbar construction (`main.cpp:259`), render orchestration
(`main.cpp:455-507`), document serialisation (`main.cpp:981-1059`), dialog code
(`main.cpp:1162-1325`), print/page setup, and export all live in one translation unit.

Fix: split along existing seams — `app_render_job.cpp` (the progressive/GPU job plumbing,
~300 lines), `app_document.cpp` (JSON load/save, ~200), `app_dialogs.cpp`
(`main.cpp:1120-1400`, ~600), `app_commands.cpp` (the `CMD_*` dispatcher). Keep `main.cpp`
to `WinMain`, the window class and the message loop. No behavioural change required, which
makes it safe to do incrementally. Effort **M**.

### P2-2 — three render front-ends, three option structures

Evidence: the GUI renders through the C ABI (`native/graph_canvas.cpp:851`, `main.cpp:463`),
the CLI through `gq::renderRelation` (`core/cli.cpp:137`), and export through
`renderGraphBgra` (`graph_canvas.cpp:890-897`) — each with its own way of filling
`RenderOptions` and its own compositing. The C ABI exists to serve the GUI, so every GUI
feature needs an ABI extension (P0-8 shows how fragile that is).

Fix: have the GUI link `gqcore` directly (it already does — the ABI call is a
self-imposed boundary), and keep `gq_c` as a thin, separately tested shim for external
consumers. Then add one `gq::renderToImage(Relation, RenderOptions, std::vector<uint8_t>&)`
used by CLI, export and the ABI. Effort **M**.

### P2-3 — mutable globals shared with detached threads

Evidence: `native/main.cpp:502-506` (`g.generation`, `g.liveGeneration`, `g.pendingLayers`,
`g.canvas`) written from the UI thread and read from detached workers; `gq_set_binding_mode`
as a process global (P0-5).

Fix: bundle the job state into one `struct RenderState` owned by the window, pass a
`std::shared_ptr` to each job, and use `std::atomic` for the generation counter. Effort **S**.

### P2-4 — error handling collapses every failure into one string

Fixed (C ABI and PNG export): `GqError`, `gq_last_error()` and `gq_strerror()`
are part of the C ABI (version 3), `gq_write_png_ex()` returns a code with a
message and `gq_png_result_name()` names it, and the headless GUI prints the
reason to stderr.  The GUI's own `char err[512]` buffers remain as described
below; that part is still open.

Evidence: `char err[512]` buffers throughout (`graph_canvas.cpp:848-857`), `gq_write_png`
returning 0/1 (`png_writer.cpp:68-73`), and `graph_canvas.cpp:915` mapping every PNG failure
to `"Could not write PNG"`.

Fix: a small `enum class GqError` plus `const char *gq_strerror(GqError)`; keep the message
buffer for compatibility but make the code the contract. Effort **S**.

### P2-5 — hand-rolled JSON with a version field but no migration

Fixed: `native/mini_json.h` is still hand-rolled (and fine at this size), but the
document loader in `native/main.cpp` validates the parsed version before any
field read, rejects unknown versions with a message, and `tools/check_json.py`
round-trips a saved document through `--save-json`/`--open` in CTest.

Evidence: `native/mini_json.h` (271 lines) is a bespoke parser/emitter; saved documents
carry `"version": 1` (`main.cpp:981`) but `main.cpp:1059` reads fields without consulting
it, so a future schema change silently reinterprets old files.

Fix: gate field reads on the parsed version, reject unknown major versions with a message,
and add a `check_json.py` round-trip test to the `tools/` set. Effort **S**.

### P2-6 — test coverage is behavioural but not invariant-based (fixed; see Status above)

Fixed: the scripts are registered with CTest and `check_soundness.py` asserts the
P0-1 invariant, the timeout bound and the fast-path agreement.

Fix: add (a) a `check_soundness.py` that renders a set of relations and asserts
`pixels_true == count(alpha == 255)` and that no pixel has alpha > 0 unless a proof exists;
(b) a timeout test asserting wall clock ≤ `timeout_ms × 1.5` (catches P0-3); (c) an ABI
smoke test that calls every `gq_*` entry with a too-small buffer and expects a clean
failure. Register all scripts with ctest. Effort **M**.

### P2-7 — packaging is fragile in three specific ways (fixed; see Status above)

Evidence: `CMakeLists.txt:100-108` hard-codes `libflint-24.dll` and needs `dlltool` +
Python at configure time; `CMakeLists.txt:140-149` needs a delay-load import library
generated by `tools/gen_delaylib.py`; `CMakeLists.txt:119-135` needs MSYS2 static archives
for GMP/MPFR/zlib/winpthread in a specific link order (the double `libmpfr.a`/`libgmp.a`
at `:131-132` is a symptom).

Fix: pin the FLINT version in one variable used by both the path and the delay-load
command; fail the configure step with a clear message when `dlltool`/Python are missing;
add a `dist`-time smoke test that launches `gqcli --version` from `release/` with the DLLs
removed, to prove the payload path really works. Effort **S/M**.

---

## P3 product / UX

### P3-1 — coordinate readout with a proof status (S)

The renderer already produces a per-pixel verdict mask (`core/render.cpp:700-701`,
`native/graph_canvas.cpp:464`), but the GUI never shows it. Hover should report the point,
the expression's enclosure at that point, and whether the pixel is proven-true,
proven-false or undecided. This is the feature that makes the rigour *visible* rather than
a claim in the README. Effort **S/M**.

### P3-2 — per-relation styling (M)

Today a relation has a colour and visibility only (`native/app_model.h`). Users of a
plotting tool expect line width, dash pattern, opacity, and separate fill vs outline for
inequalities. The compositor already blends by alpha (`graph_canvas.cpp:461-473`), so the
work is in the UI and the document format. Effort **M**.

Status (2026-12-28): **partly done**.  `RelationItem` / `Layer` carry `lineWidth`
(1..8 px), `dashed` and `opacity` (0..100 %); the compositor dilates the verdict
mask for a wider stroke, blanks a screen-space dash pattern and scales the alpha
for opacity, so the preview and the export both honour the style.  The values
travel in `.gqjson` (`lineWidth`, `dashed`, `opacity`; absent keys keep the
classic 1 px solid look), the Relation menu's *Style...* dialog edits the
selected relation, and `tools/check_json.py` checks the round trip.  Separate
fill vs outline for inequalities is still open.

### P3-3 — export options users will ask for (S/M)

DPI and physical size (`pHYs`), transparent background, "include undecided overlay" (only
meaningful once P0-1 splits the channels), copy-to-clipboard, and batch export over a list
of viewports (useful for animation frames). Effort **S** for the first three, **M** for the
batch.

Status (2026-12-28): **mostly done**.  `pHYs` DPI, the transparent-background
export (`--export-transparent`, RGBA PNG), the "Copy image" command and batch
export are in.  Batch export is the headless `--export-batch FILE` flag: one
line per viewport (`name x0 x1 y0 y1`), each written to `--export-dir` with a
line in the report; a bad line is reported and exits non-zero while the good
views still land (`tools/check_export_errors.py` covers it).  The optional
"include undecided overlay" toggle is still open.

### P3-4 — provenance in every exported artefact (S)

Embed a `tEXt` chunk in the PNG with the relation source, view box, `max_depth`,
`timeout_ms`, `stop_reason` and `antialias_applied`. A rigorous plot without its
provenance is only a picture; this is cheap and uniquely valuable for this tool. Effort
**S**.

### P3-5 — animation / parameter sweeping (L)

A slider over one named constant with the GPU preview as the scrub surface and the rigorous
renderer settling the final frame. Depends on P1-6 for it to feel interactive. Effort **L**.

### P3-6 — scriptable CLI (M) — done

`core/cli.cpp` takes `--bind normal|compat` on `render`, `render-aa` and `progress`, so a
script no longer has to set `GQ_BINDING_MODE`, and `--json` prints one machine-readable
`GqStats` object on stdout (`{"ok":false,"error":...}` on failure), so the check scripts
stop scraping text.  The subcommands and both flags are documented in the README, and
`tools/check_binding.py` (CTest `check_binding`, 21 checks) covers them.

### P3-7 — per-monitor DPI and high-contrast themes (S)

`native/ui_theme.cpp` is 799 lines of hand-rolled widgets; verify it scales with
`WM_DPICHANGED` and respects `SystemParametersInfo(SPI_GETHIGHCONTRAST)`. Effort **S**.

---

## Quick wins (each under a day)

1. **Proven-coverage fix** — `core/render.cpp:838-862`: alpha and `pixels_true` from
   `s == 1` only; undecided tracked separately. The most important change in the list.
2. **UTF-8 PNG path** — `_wfopen` behind `MultiByteToWideChar` in `core/png_writer.cpp:68`
   and `core/cli.cpp:234`.
3. **`GqStats.struct_size` + `gq_abi_version()`** — `core/gq_c.h:8-20,144`.
4. **One absolute deadline across the four quadrants** — `core/render.cpp:667-680`.
5. **`compositeLayers` single pass** — `native/graph_canvas.cpp:439-442`.
6. **Default binding → normal + show the normalised expression** — `native/app_model.h:39`,
   `native/main.cpp:674`.
7. **`--json` for `gqcli`** so `tools/check_*.py` parse structured stats — `core/cli.cpp`.
8. **PNG quality + DPI** — Paeth filter, `Z_DEFAULT_COMPRESSION`, `pHYs` —
   `core/png_writer.cpp:42,49`.

---

## Explicitly out of scope / not recommended

- **Making the GPU preview authoritative at any setting.** The entire value of the product
  is the proof; a float32 preview is not one, and `core/gpu_preview.h:10-14` already says so.
  Keep it strictly a preview and never let it reach `gq_write_png`.
- **Replacing Arb with plain `double` or MPFR.** Ball arithmetic is what makes the `Unknown`
  verdict possible; a rewrite would lose soundness to gain speed the quadtree does not need
  after P1-2.
- **Persistent tile caches on disk.** Large implementation surface (invalidation, versioning,
  the proof witness must be stored too), small benefit compared with P1-6's in-memory reuse.
- **SIMD/AVX alpha blending in the compositor.** After P1-1 the compositor is not the
  bottleneck; measure first.
- **Rewriting the UI on Qt or a web view.** 12 k lines of working Win32; a rewrite buys
  nothing but risk and a larger binary than the current 12 MB self-contained EXE.
- **Heuristic guessing of user intent in the parser** (e.g. auto-detecting fractions).
  Surprising rewrites make the printed equation untrustworthy; prefer explicit syntax and
  echo the normalised form (P0-5b).

---

## Roadmap (ordered)

| # | Item | Impact | Effort | Risk |
|---|---|---|---|---|
| 1 | Proven-coverage fix (P0-1) | Removes the only false-positive path in export | M | Low — localised to the AA fold |
| 2 | UTF-8 PNG path (P0-2) | Unblocks every non-ASCII user | S | Very low |
| 3 | Absolute deadline across quadrants (P0-3) | Honest timeouts, no seams | M | Low |
| 4 | Thread ownership + cancel (P0-4) | Removes crash-on-quit class | M | Medium — needs shutdown ordering |
| 5 | Default binding → normal (P0-5) | Semantic honesty | S (M for per-call mode) | Low, but user-visible |
| 6 | `GqStats` size + ABI version (P0-8) | Protects the ABI the GUI itself uses | S | Very low |
| 7 | Soundness + timeout + ABI tests in ctest (P2-6) | Prevents regressions of 1-5 | M | Low |
| 8 | `compositeLayers` single pass (P1-1) | 1.3 GB → ~0 at 8192² | S | Low |
| 9 | Arena + pass-scoped CSE for escalated boxes (P1-2) | CPU win where the pre-pass escalates | M | Medium — subtle invalidation |
| 10 | Frontier work queue (P1-3) | Scales past 4 cores | M | Medium |
| 11 | `markCenterPixel` from the witness (P0-6) | Removes a construction-time false positive | S | Low |
| 12 | Screen-DC-free export (P0-7) | Headless export, one compositing path | M | Low |
| 13 | `main.cpp` split (P2-1) | Maintainability | M | Low (mechanical) |
| 14 | Coordinate readout + provenance PNG (P3-1, P3-4) | Makes rigour visible | S/M | Low |
| 15 | Previous-frame frontier seeding (P1-6) | Interactive deep zoom | L | High — proof reuse must be argued carefully |
