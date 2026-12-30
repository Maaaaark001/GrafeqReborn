# GrafeqReborn

*Prove what you draw · 只画能证明的像素*

[English](#english) · [中文](#中文)

---

## English

**A native Windows grapher for implicit relations that proves what it draws.**

Equations, inequalities, conjunctions and set expressions in `x` and `y` are
evaluated with rigorous interval arithmetic and classified pixel by pixel as
*true*, *false* or *not yet decided* — never by sampling a grid of points and
hoping for the best.  Everything the program paints is backed by an
arithmetic proof that the box it covers belongs to the solution set.

![The GrafeqReborn window showing four overlapping relations](docs/img/gui.png)

### What it does

- **Rigorous evaluation.**  Expressions are evaluated with arbitrary-precision
  ball arithmetic (FLINT/Arb, 80-bit working precision by default), so a box is
  only ever painted once the interval test has *proved* the verdict.
- **Successive refinement.**  The canvas is covered by a quadtree that is
  refined until every box is either decided or sub-pixel; the frontier of
  undecided boxes is what the status bar counts as *uncertain pixels*.
- **Progressive rendering.**  The window always paints a complete coarse
  mosaic first and then refines the whole canvas in breadth-first passes, so a
  hard relation never leaves an empty screen.  The quality selector stops at
  90 %, 99.9 %, 99.999 % or 100 % resolved area.
- **Three-valued logic throughout.**  Domain restrictions, division by zero,
  poles, `floor` jumps and branch cuts widen to *undecided* instead of being
  guessed; the display can outline those pixels so the guesswork is visible.
- **Polar view.**  A real `r`/`theta` scope with inner/outer radius, partial
  sectors, wrap-around, its own zoom and pan, and auto-detection for `r=…`
  relations.
- **Parametric curves.**  A conjunction that isolates both coordinates in a
   single free parameter, such as `x = sin(3t) && y = sin(4t)`, is drawn as a
   parametric curve by sweeping one common period derived from the
   expression.  If no common period can be derived the relation falls back to
   the ordinary conservative two-variable semantics.
- **Classic graph files.**  `.gqs` / `.gqf` files open directly
  (File > Open) and can be re-exported (File > Export GrafEq); the reader and
  writer live in `native/gqs_import.cpp` and `native/gqs_export.cpp`.
- **Export and print.**  PNG export with `1x`–`4x` supersampling whose alpha is
  the measured covered fraction of each pixel, A4/Letter page setup, and a
  headless export mode for build scripts.
- **Fast preview.**  A Direct3D 11 preview path keeps the interactive canvas
  responsive.  It runs on its own worker thread, in parallel with the exact
  renderer, so it never delays the rigorous passes; it is point-sampled, not a
  proof: while it is on screen the status line says *approximate preview* and
  the percentage beside it is still the rigorous interval figure; the first
  rigorous frame replaces the preview, and the image then refines pass by pass
  with that figure.  Export always uses the exact engine.  Open
  `examples/gpu-preview.gqjson` to see it: five oscillatory relations where the
  preview is on screen half a second after opening (rigorous 19 %) and the
  exact image reaches 100 % a few seconds later.  The exact engine itself is
  fast: a double-precision
  interval pre-pass with a mean-value refinement decides most boxes before
  Arb and refutes straddling boxes with opposite-sign witnesses, constant folding drops tautological parameter definitions, and the
  progressive frontier is split across cores.  The 1.4 M-pixel "Sum of 10"
  example resolves 100 % in about one second.

### Screenshots

Progressive refinement of `y = sin(1/x)` and `y = sin(x*y) < 0.4` in flight:
the dashed strokes are the boxes the interval test has not decided yet.

![Progressive refinement, still running](docs/img/progressive.png)

`examples/gpu-preview.gqjson`: the GPU preview is on screen while the rigorous
render is still at 19 %, then the exact image reaches 100 %.

| GPU preview (approximate) | Exact result |
|---|---|
| ![GPU preview](docs/img/gpu-preview.png) | ![Rigorous result](docs/img/gpu-preview-rigorous.png) |

| | |
|---|---|
| ![Overlapping relations](docs/img/bowties.png) | ![Polar scope](docs/img/polar-rose.png) |
| Four relations with blended overdraw | `r = 2 sin(3 theta)` in the polar scope |

![Circle, sine and sector](docs/img/demo.png)

### Building

Requirements:

- Windows 10 or 11 (x64).
- An MSYS2 **UCRT64** toolchain: `gcc`/`g++` 13 or newer, `cmake` 3.20+, `ninja`,
  `gendef` and `dlltool`.
- Python 3 at configure time (it packs the runtime payload and the delay-load
  import library; nothing at run time needs it).
- FLINT/Arb.  The binary tree under `third_party/flint-ucrt64` is not committed;
  fetch it once with `tools/bootstrap_flint.sh` (MSYS2 `pacman`; the tested
  versions and file hashes are pinned in `third_party/flint.lock`), or pass
  `-DFLINT_LOCAL=<prefix>`.

```bash
tools/bootstrap_flint.sh
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
```

This produces two executables in `build/`:

| Target | What it is |
|---|---|
| `GrafeqReborn.exe` | the window, the export dialog and the headless exporter |
| `gqcli.exe` | the command-line front end used by the test scripts |

`ninja -C build dist` copies both into `release/`.

Build options:

| Option | Default | Effect |
|---|---|---|
| `GQ_FLINT_STATIC` | `OFF` | Link the static FLINT from `third_party/flint-static/lib/libflint.a`: one self-contained executable, about 12 MB.  Configure fails with a clear message if the archive is missing.  The default (`OFF`) is the embedded-DLL build, because FLINT, GMP and MPFR are LGPL-3.0-or-later and a separate DLL keeps them replaceable (see `docs/LICENSING.md`); it is also what `tools/bootstrap_flint.sh` provisions and what the published release uses. |
| `GQ_SINGLE_FILE` | `ON` | With `GQ_FLINT_STATIC=OFF`, embed the runtime DLLs as a resource and unpack them to `%LOCALAPPDATA%\GrafeqReborn\lib` on first run.  With `OFF` the DLLs are copied next to the executables instead. |
| `BUILD_TESTING` | `ON` | Register the regression tests with CTest (see below). |

### Using the window

- **Relations** — the list holds one relation per row with its colour; *Add*,
  *Remove*, *Visible*, and the *Expression* box with *Apply* edit the selected
  row.  A relation may contain several tab-separated constraints and
  relation-local parameter definitions.
  **Relations > Style...** sets the selected relation's stroke width (1–8 px),
  dash and opacity; the style is stored in `.gqjson` and applies to the preview
  and the export.
- **View range** — type a box or drag on the canvas; the wheel zooms about the
  pointer, and *Reset view* returns to the example's own box.  In Polar View
  the same panel becomes *Polar range (r, θ°)* and shows the effective
  `r` and `theta` scope; *Apply view* edits it, and `rmax = 0` still means
  automatic.
- **Display** — grid, axes, ticks, uncertain-pixel outlines, colour blending,
  function binding (see `docs/GRAMMAR.md`), GPU preview and background colour.
- **Quality** — the resolved-area target for the live render.  *Draft* and
  *Normal* keep the 4 s interactive budget (the status then says `stopped:
  timeout`); *High* and *Complete* have no time budget and run until the
  target is reached or the view changes.
- **File menu** — open/save `.gqjson`, import and export `.gqs`, export PNG,
  copy the image to the clipboard, print, and the bundled examples.
- **Shortcuts** — `Ctrl+N/O/S/E/P` for new/open/save/export/print, `+`/`-` to
  zoom.

### Command line

The window is a GUI-subsystem program, so its output only appears when stdout is
redirected.  A headless export never shows a window:

```bash
./GrafeqReborn.exe examples/bowties.gqjson \
  --export bowties.png --export-range -7.5 7.5 -5.5 5.5 \
  --width 1400 --height 1000 --export-aa 2 --export-depth 12 \
  --export-report bowties.txt
```

| Flag | Meaning |
|---|---|
| `--open FILE` / bare `FILE` | document to load before rendering |
| `--export PNG` | render to a PNG and exit (this is what makes it headless) |
| `--export-range x0 x1 y0 y1` | box to render; defaults to the document's view |
| `--width` / `--height` | output size in pixels, 64–8192 (default 1600×1200) |
| `--export-depth` | quadtree depth limit, 4–28 (default 16) |
| `--export-aa` | supersampling level 1–4 (default 2) |
| `--export-timeout MS` | wall-clock budget for the export (default 300000) |
| `--export-transparent` | leave the background, grid, axes and ticks transparent (RGBA PNG) |
| `--export-batch FILE` | export one PNG per line `name x0 x1 y0 y1` of FILE (see below) |
| `--export-dir DIR` | output directory for `--export-batch` (default: current directory) |
| `--export-report PATH` | write the one-line result summary to a file |
| `--save-gqs PATH` | write the loaded document as a classic `.gqs` file and exit |
| `--print-view` | print the document's view box and exit |

The report line is the contract the tests check, for example:

```
png 1400x1000 aa=2 depth=12 true=981648 partial=4285 uncertain=0 stop=frontier exhausted evals=551140 480 ms
```

`stop=` says *why* the render stopped: `frontier exhausted` (everything decided),
`depth cap`, `sub-pixel limit`, `timeout`, or `cancelled`.
A failed export writes `error <reason>: <detail>` instead of a `png ...` line
(`<reason>` is the `GqError` name from `gq_strerror()`), prints the same to
stderr, exits non-zero and leaves no PNG behind; a previous PNG at the target
path is never damaged by a failed export (the image is written to a
temporary path and renamed into place).

Batch export renders one PNG per viewport in a list (one per line,
`name x0 x1 y0 y1`; blank lines and `#` comments are skipped), writing each
to `--export-dir` (created if missing) and one report line per view; a bad
line is reported, the good views still land and the run exits non-zero:

```
full  -2 2 -2 2
zoom  -1 1 -1 1
```

```bash
GrafeqReborn.exe graph.gqjson --export-batch views.txt --export-dir frames \
    --width 800 --height 600 --export-transparent
```

`gqcli.exe` is the smaller front end:

```bash
gqcli parse   "y = sin(x)*cos(y) < 1/2"        # ok type=implicit
gqcli render  "x^2+y^2<4" out.png -2 2 -2 2 300 300 5000
gqcli render-aa "sin(1/x)=0" out.png --range -1 1 -1 1 --size 800 800 --aa 2
gqcli progress "y=sin(x*y)" -3 3 -2 2 640 480 99.9
gqcli gpu-preview "y=sin(x)" preview.png -6 6 -3 3 640 360
gqcli gpu-info
gqcli render  "x^2+y^2<4" out.png -2 2 -2 2 300 300 5000 --json
gqcli render  "y=sin(x)^2" out.png -2 2 -2 2 300 300 5000 --bind compat
```

`--json` prints one object on stdout (`ok`, `out`, `w`, `h`, `true`,
`partial`, `false`, `uncertain`, `evals`, `ms`, `stop`, `depth`, `aa`,
`binding`, `bindingNormal`, `pixels`, `bytes`, `complete`, `timedOut`), and
a failure as `{"ok":false,"error":...}`, where the message also names the
reason (`[<reason>]` for a render failure, the writer result for a PNG).
`--bind normal|compat` pins the
relation-binding mode for one run, so a script does not have to set
`GQ_BINDING_MODE`; both flags work on `render`, `render-aa` and `progress`.

### File formats

`.gqjson` is the native document format (plain JSON, UTF-8):

```json
{
    "format": "gqjson",
    "version": 1,
    "view": { "xmin": -7.5, "xmax": 7.5, "ymin": -5.5, "ymax": 5.5 },
    "display": {
        "grid": false, "axes": false, "ticks": false, "uncertain": true,
        "blendColors": true, "bindingNormal": false, "gpuPreview": true,
        "polar": false, "background": "#ffffff"
    },
    "relations": [
        { "expression": "x^2 + y^2 < 9", "color": "#fbbf24", "visible": true }
    ]
}
```

`.gqs` / `.gqf` files from the classic graph corpus can be imported and
re-exported; the TLV reader and writer live in `native/`.

### Architecture

| Path | Role |
|---|---|
| `core/parser.cpp` | lexer and parser for the relation grammar (`docs/GRAMMAR.md`) |
| `core/eval.cpp` | interval/ball evaluator: arithmetic, elementary functions, three-valued comparison |
| `core/eval_fast.cpp` | double-interval pre-pass with a mean-value refinement; falls back to Arb when it cannot prove a verdict |
| `core/render.cpp` | adaptive quadtree renderer, progressive passes, stop reasons, statistics |
| `core/gpu_preview.cpp` | Direct3D 11 preview path with a CPU fallback |
| `core/png_writer.cpp` | dependency-free PNG writer |
| `core/gq_c.h` | flat C API (`gq_render_ex`, `gq_render_progressive`, …) used by both front ends |
| `native/main.cpp` | Win32 window, menus, dialogs, export and headless mode |
| `native/graph_canvas.cpp` | canvas painting, layer compositing, polar scope, DPI handling |
| `native/ui_theme.cpp` | themed owner-drawn controls |
| `native/relation_utils.cpp` | expression normalisation shared by GUI and importer |
| `native/gqs_import.cpp`, `native/gqs_export.cpp` | classic `.gqs` TLV reader and writer |
| `native/polar_scope.cpp` | polar viewport model, zoom and pan |
| `native/payload.cpp` | unpacks the embedded runtime DLLs for the single-file build |
| `core/cli.cpp` | the `gqcli` front end |
| `tools/` | build helpers (`make_payload.py`, `make_icon.py`, `gen_delaylib.py`) and the regression scripts |

### Tests

```bash
ctest --test-dir build --output-on-failure
```

The CTest suite runs five compiled tests (`tests/test_abi.c`,
`tests/test_polar_zoom.cpp`, `tests/test_fastdiff.cpp`,
`tests/test_rays.cpp` and `tests/test_progressive.cpp`) and twelve
end-to-end checks: syntax, binding
modes, multivalued inverses, inverse domains, rational gcd/lcm, the soundness
invariants (`tools/check_soundness.py`: AA coverage never paints an unproven
pixel, a timeout is respected, non-ASCII paths work, deep nesting and
out-of-range literals are rejected, and the fast interval path agrees with the
Arb-only path pixel for pixel), the polar viewport, classic `.gqs`
import/export, the JSON round trip (`tools/check_json.py`: save, reload,
compare relations, view and display settings), PNG provenance metadata
(`tools/check_png_meta.py`), and `tools/check_runtime.py`
(the runtime DLL closure matches the build layout).
`tools/check_export_errors.py` checks the failure contract of a headless
export: the report line names the `GqError` reason, stderr repeats it, the
exit code is non-zero, and a failed export leaves no PNG behind.
The scripts need only the Python standard library.

`tests/test_fastdiff.cpp` is the differential soundness test of the
double-interval pre-pass: over about 84 000 random boxes spanning seven
expression families it checks that a verdict from the fast path never
contradicts the Arb evaluator.

Run one by hand with:

```bash
python tools/check_soundness.py build/gqcli.exe
python tools/check_binding.py  build/gqcli.exe build/GrafeqReborn.exe
python tools/check_polar.py    build/GrafeqReborn.exe
python tools/check_export_errors.py build/GrafeqReborn.exe
```

Each script prints `ok`/`FAIL` per case and a final `n/m … checks passed`.
`tools/check_wheel_stress.py` is an interactive stress helper (not part of
CTest).  `tools/harness/` holds screenshots of a running window, a render
benchmark, an ASCII layout dump and icon probes.

### Runtime diagnostics

A few environment variables turn on the renderer's optional instrumentation
(they are diagnostic only; Arb stays the final authority):

| Variable | Effect |
|---|---|
| `GQ_NO_FAST_EVAL` | `1` disables the double-interval pre-pass, so every decision goes through Arb.  `tools/check_soundness.py` renders the same view both ways and compares the pixels. |
| `GQ_EVAL_STATS` | `1` prints the evaluator counters and the cycle breakdown (`fast`, `arb`, `escalate`, `cycles …`) to stderr after a render. |
| `GQ_RENDER_STATS` | any non-empty value other than `0` prints the fast/arb/escalate counts of a progressive render. |
| `GQ_SINGLE_THREAD` | any value classifies the progressive frontier on one thread, which makes runs comparable. |

### Known limitations and roadmap

`docs/ROADMAP.md` lists the open engineering work in severity order — render
budgets, threading, export soundness, build reproducibility and the numeric
gaps.  `docs/GRAMMAR.md` documents the expression grammar, including the
compatibility binding rules for classic `.gqs` notation.

### License

MIT — see `LICENSE` and `THIRD_PARTY_NOTICES.md`.  `docs/LICENSING.md`
lists the LGPL-3.0 third-party libraries and explains why the release uses
the DLL build.

---

## 中文

**一个只用区间算术作证明的 Windows 隐式关系绘图器。**

对 `x`、`y` 的方程、不等式、合取与集合表达式，程序用严格区间（球）算术逐个像素块给出
*成立*、*不成立* 或 *尚未判定* 的结论，而不是在网格上采样点再猜答案。画面上每一块颜色，
背后都有一次「该像素块属于解集」的算术证明。

![GrafeqReborn 主窗口，四条关系叠加](docs/img/gui.png)

### 功能

- **严格求值。** 表达式以任意精度球算术（FLINT/Arb，默认 80 位工作精度）求值，
  只有区间检验证明了结论的盒子才会被涂色。
- **逐级细分。** 画布由四叉树覆盖并不断细分，直到每个盒子被判定或小于一个像素；
  状态栏里的「不确定像素」就是这些未判定盒子的边界。
- **渐进渲染。** 窗口总是先铺满一层完整的粗网格，再以广度优先逐层细化，
  再难的关系也不会出现空白画面。质量选项停在已判定面积 90%、99.9%、99.999% 或 100%。
- **三值逻辑贯穿始终。** 定义域限制、除零、极点、`floor` 跳变、分支割线一律放宽为
  「未判定」而不是猜；可以把这些像素描出来，让猜测无处藏身。
- **极坐标视图。** 真正的 `r`/`theta` 坐标系：内外半径、局部扇区、跨零回绕、
  独立的缩放与平移，`r=…` 形式的关系会自动切过去。
- **参数曲线。** 用单个自由参数分别写出 `x` 与 `y` 的合取关系，例如
   `x = sin(3t) && y = sin(4t)`，会按表达式导出的公共周期扫出一个周期并绘制；
   无法导出公共周期时，退回保守的普通二元关系语义。
- **经典图文件。** `.gqs` / `.gqf` 可以直接打开（File > Open），也可以重新导出
  （File > Export GrafEq）；读写器在 `native/gqs_import.cpp` 与
  `native/gqs_export.cpp`。
- **导出与打印。** PNG 导出支持 `1x`–`4x` 超采样，每个像素的 alpha 是实测覆盖率；
  支持 A4/Letter 页面设置，以及供构建脚本使用的无窗口导出模式。
- **快速预览。** Direct3D 11 预览路径保证交互流畅。它运行在独立的工作线程上，与精确渲染器并行，
  不会拖慢严格判定；它是点采样而不是证明：预览显示在画布上时，状态栏会标明「approximate
  preview」，旁边的百分比始终是区间引擎的严格结果；第一帧严格结果会替换预览，之后图像和百分比
  逐遍一起细化。导出始终只走精确引擎。打开 `examples/gpu-preview.gqjson` 可以看到效果：
  五条振荡关系在打开半秒后显示预览（严格结果 19%），几秒后精确图像到达 100%。
  精确引擎本身也很快：双精度区间预判配合中值形式细化，在交给 Arb 之前就判掉大部分盒子；
  常量折叠去掉恒真的参数定义；渐进前沿按核并行。140 万像素的 “Sum of 10” 示例约 1 秒
  即可判定到 100%。

### 截图

`y = sin(1/x)` 与 `y = sin(x*y) < 0.4` 的渐进细化过程：虚线笔画是区间检验还没判定的盒子。

![渐进细化进行中](docs/img/progressive.png)

`examples/gpu-preview.gqjson`：严格渲染还在 19% 时画布上已经是 GPU 预览，随后精确图像到达 100%。

| GPU 预览（近似） | 精确结果 |
|---|---|
| ![GPU 预览](docs/img/gpu-preview.png) | ![严格结果](docs/img/gpu-preview-rigorous.png) |

| | |
|---|---|
| ![关系叠加](docs/img/bowties.png) | ![极坐标](docs/img/polar-rose.png) |
| 四条关系，重叠处按透明度混色 | `r = 2 sin(3 theta)` 的极坐标显示 |

![圆、正弦与扇形](docs/img/demo.png)

### 构建

依赖：

- Windows 10 / 11（x64）。
- MSYS2 **UCRT64** 工具链：`gcc`/`g++` 13 以上、`cmake` 3.20 以上、`ninja`、
  `gendef`、`dlltool`。
- 配置阶段需要 Python 3（用于打包运行时 payload 和延迟加载导入库，运行期不需要）。
- FLINT/Arb：`third_party/flint-ucrt64` 下的二进制不入库；首次运行
  `tools/bootstrap_flint.sh` 用 MSYS2 `pacman` 拉取（测试过的版本和文件哈希
  固定在 `third_party/flint.lock`），或用 `-DFLINT_LOCAL=<prefix>` 指向已有安装。

```bash
tools/bootstrap_flint.sh
cmake -S . -B build -G Ninja
cmake --build build
ctest --test-dir build --output-on-failure
```

在 `build/` 下得到两个可执行文件：

| 目标 | 说明 |
|---|---|
| `GrafeqReborn.exe` | 主窗口、导出对话框与无窗口导出 |
| `gqcli.exe` | 命令行前端，测试脚本用的就是它 |

`ninja -C build dist` 会把两者复制到 `release/`。

构建选项：

| 选项 | 默认 | 作用 |
|---|---|---|
| `GQ_FLINT_STATIC` | `OFF` | 静态链接 `third_party/flint-static/lib/libflint.a`：单文件、约 12 MB、不落地。缺少该库时配置阶段直接报错。默认 `OFF` 为内嵌 DLL 方案（`tools/bootstrap_flint.sh` 准备的就是这套，发布版也使用它）：FLINT、GMP、MPFR 为 LGPL-3.0-or-later，独立 DLL 让用户可替换，见 `docs/LICENSING.md`。 |
| `GQ_SINGLE_FILE` | `ON` | 在 `GQ_FLINT_STATIC=OFF` 时把运行时 DLL 作为资源嵌入，首次运行时解包到 `%LOCALAPPDATA%\GrafeqReborn\lib`；设为 `OFF` 则把 DLL 复制到可执行文件旁边。 |
| `BUILD_TESTING` | `ON` | 用 CTest 注册回归测试（见下）。 |

### 窗口操作

- **关系列表** —— 每行一条关系及其颜色；*Add* / *Remove* / *Visible* 与 *Expression* +
  *Apply* 编辑选中项。一条关系里可以用制表符分隔多个约束，也可以写关系内参数定义。
  **Relations > Style...** 设置选中关系的线宽（1–8 像素）、虚线和不透明度，
  样式保存在 `.gqjson` 中，预览和导出都会应用。
- **视图范围** —— 直接输入数值或在画布上拖拽；滚轮以指针为中心缩放，
  *Reset view* 回到示例自带的视图。切到极坐标视图后，同一个面板会变为
  *Polar range (r, θ°)*，显示当前生效的 `r` 与 `theta` 范围；
  *Apply view* 编辑它，`rmax = 0` 仍表示自动。
- **显示** —— 网格、坐标轴、刻度、不确定像素描边、混色、函数结合方式
  （见 `docs/GRAMMAR.md`）、GPU 预览与背景色。
- **质量** —— 实时渲染的已判定面积目标。*Draft* 与 *Normal* 保留 4 秒交互预算
  （超时后状态栏显示 `stopped: timeout`）；*High* 与 *Complete* 不设时间上限，
  一直算到达到目标或视图被改变。
- **文件菜单** —— 打开/保存 `.gqjson`、导入导出 `.gqs`、导出 PNG、复制图像到剪贴板、打印、加载内置示例。
- **快捷键** —— `Ctrl+N/O/S/E/P` 新建/打开/保存/导出/打印，`+` / `-` 缩放。

### 命令行

主程序是 GUI 子系统程序，只有重定向 stdout 时才看得到输出。无窗口导出不会弹窗：

```bash
./GrafeqReborn.exe examples/bowties.gqjson \
  --export bowties.png --export-range -7.5 7.5 -5.5 5.5 \
  --width 1400 --height 1000 --export-aa 2 --export-depth 12 \
  --export-report bowties.txt
```

| 参数 | 含义 |
|---|---|
| `--open FILE` / 直接给 `FILE` | 渲染前载入的文档 |
| `--export PNG` | 渲染成 PNG 后退出（也是进入无窗口模式的开关） |
| `--export-range x0 x1 y0 y1` | 渲染范围，默认用文档里的视图 |
| `--width` / `--height` | 输出像素尺寸，64–8192（默认 1600×1200） |
| `--export-depth` | 四叉树深度上限，4–28（默认 16） |
| `--export-aa` | 超采样倍数 1–4（默认 2） |
| `--export-timeout MS` | 导出的墙钟预算（默认 300000） |
| `--export-transparent` | 背景、网格、坐标轴和刻度保持透明（RGBA PNG） |
| `--export-batch FILE` | 按 FILE 的每行 `name x0 x1 y0 y1` 各导出一张 PNG |
| `--export-dir DIR` | `--export-batch` 的输出目录（默认当前目录） |
| `--export-report PATH` | 把一行结果摘要写进文件 |
| `--save-gqs PATH` | 把当前文档按经典 `.gqs` 写出并退出 |
| `--print-view` | 打印文档视图并退出 |

测试脚本检查的就是这行摘要，例如：

```
png 1400x1000 aa=2 depth=12 true=981648 partial=4285 uncertain=0 stop=frontier exhausted evals=551140 480 ms
```

`stop=` 说明渲染为什么停下：`frontier exhausted`（全部判定）、`depth cap`、
`sub-pixel limit`、`timeout`、`cancelled`。
导出失败时写的是 `error <reason>: <detail>` 而不是 `png ...` 行
（`<reason>` 是 `gq_strerror()` 的 `GqError` 名称），stderr 打印同样的内容，
退出码非零且不留下半成品 PNG；目标路径上原有的 PNG 不会被失败的导出破坏。
（PNG 先写到目标旁边的临时文件，再改名就位。）

`gqcli.exe` 是精简前端：

```bash
gqcli parse   "y = sin(x)*cos(y) < 1/2"        # ok type=implicit
gqcli render  "x^2+y^2<4" out.png -2 2 -2 2 300 300 5000
gqcli render-aa "sin(1/x)=0" out.png --range -1 1 -1 1 --size 800 800 --aa 2
gqcli progress "y=sin(x*y)" -3 3 -2 2 640 480 99.9
gqcli gpu-preview "y=sin(x)" preview.png -6 6 -3 3 640 360
gqcli gpu-info
gqcli render  "x^2+y^2<4" out.png -2 2 -2 2 300 300 5000 --json
gqcli render  "y=sin(x)^2" out.png -2 2 -2 2 300 300 5000 --bind compat
```

`--json` 在 stdout 打印一个对象（`ok`、`out`、`w`、`h`、`true`、`partial`、
`false`、`uncertain`、`evals`、`ms`、`stop`、`depth`、`aa`、`binding`、
`bindingNormal`、`pixels`、`bytes`、`complete`、`timedOut`），失败时打印
`{"ok":false,"error":...}`，错误信息里同样带原因（渲染失败为
`[<reason>]`，PNG 写出失败为写出器结果名）。`--bind normal|compat` 为单次运行固定关系绑定
模式，脚本不必再设置 `GQ_BINDING_MODE`；两个开关对 `render`、`render-aa`、
`progress` 都有效。

### 文件格式

`.gqjson` 是原生文档格式（UTF-8 明文 JSON）：

```json
{
    "format": "gqjson",
    "version": 1,
    "view": { "xmin": -7.5, "xmax": 7.5, "ymin": -5.5, "ymax": 5.5 },
    "display": {
        "grid": false, "axes": false, "ticks": false, "uncertain": true,
        "blendColors": true, "bindingNormal": false, "gpuPreview": true,
        "polar": false, "background": "#ffffff"
    },
    "relations": [
        { "expression": "x^2 + y^2 < 9", "color": "#fbbf24", "visible": true }
    ]
}
```

经典图库里的 `.gqs` / `.gqf` 文件可以导入并重新导出，TLV 读写实现在 `native/`。

### 代码结构

| 路径 | 职责 |
|---|---|
| `core/parser.cpp` | 关系语法的词法与语法分析（见 `docs/GRAMMAR.md`） |
| `core/eval.cpp` | 区间/球求值：算术、初等函数、三值比较 |
| `core/eval_fast.cpp` | 双精度区间预判 + 中值形式细化；判不了就回落到 Arb |
| `core/render.cpp` | 自适应四叉树渲染、渐进分层、停止原因与统计 |
| `core/gpu_preview.cpp` | Direct3D 11 预览路径（带 CPU 回退） |
| `core/png_writer.cpp` | 无第三方依赖的 PNG 写出 |
| `core/gq_c.h` | 扁平的 C 接口（`gq_render_ex`、`gq_render_progressive` 等），两个前端共用 |
| `native/main.cpp` | Win32 窗口、菜单、对话框、导出与无窗口模式 |
| `native/graph_canvas.cpp` | 画布绘制、图层合成、极坐标视图、DPI 处理 |
| `native/ui_theme.cpp` | 自绘主题控件 |
| `native/relation_utils.cpp` | GUI 与导入器共用的表达式规范化 |
| `native/gqs_import.cpp`、`native/gqs_export.cpp` | 经典 `.gqs` 的 TLV 读写 |
| `native/polar_scope.cpp` | 极坐标视口模型、缩放与平移 |
| `native/payload.cpp` | 单文件构建时解包内嵌的运行时 DLL |
| `core/cli.cpp` | `gqcli` 命令行前端 |
| `tools/` | 构建辅助（`make_payload.py`、`make_icon.py`、`gen_delaylib.py`）与回归脚本 |

### 测试

```bash
ctest --test-dir build --output-on-failure
```

CTest 包含五个编译测试（`tests/test_abi.c`、`tests/test_polar_zoom.cpp`、`tests/test_fastdiff.cpp`、`tests/test_rays.cpp` 与 `tests/test_progressive.cpp`）
和十二个端到端检查：语法、绑定模式、多值反函数、反函数定义域、有理数 gcd/lcm、
可靠性不变量（`tools/check_soundness.py`：抗锯齿覆盖率不会画出未证明的像素、
超时生效、非 ASCII 路径可用、深层嵌套与越界字面量被拒绝，以及双精度快速路径与
纯 Arb 路径逐像素一致）、极坐标视口、经典 `.gqs` 导入导出、
JSON 往返（`tools/check_json.py`：保存、重载并比较关系、视口与显示设置）、
PNG 溯源元数据（`tools/check_png_meta.py`），以及 `tools/check_runtime.py`（运行时 DLL 闭包与构建布局一致）。脚本只用 Python 标准库。
`tools/check_export_errors.py` 检查无窗口导出的失败约定：报告行写明 `GqError` 原因，
stderr 重复同一原因，退出码非零，且失败的导出不会留下 PNG。

单独运行：

```bash
python tools/check_soundness.py build/gqcli.exe
python tools/check_binding.py  build/gqcli.exe build/GrafeqReborn.exe
python tools/check_polar.py    build/GrafeqReborn.exe
python tools/check_export_errors.py build/GrafeqReborn.exe
```

每个脚本逐例输出 `ok`/`FAIL`，最后给出 `n/m … checks passed`。
`tools/check_wheel_stress.py` 是交互式压力脚本（不在 CTest 中）。
`tools/harness/` 是窗口截图、渲染基准、ASCII 布局转储、图标探针等辅助工具。

### 运行时诊断

以下环境变量打开渲染器的可选诊断输出（只影响诊断，最终判定仍以 Arb 为准）：

| 变量 | 作用 |
|---|---|
| `GQ_NO_FAST_EVAL` | 设为 `1` 关闭双精度区间预评估，所有判定都走 Arb。`tools/check_soundness.py` 会用两条路径渲染同一视图并比较像素。 |
| `GQ_EVAL_STATS` | 设为 `1` 在渲染结束后向 stderr 输出评估器计数与周期分解（`fast`、`arb`、`escalate`、`cycles …`）。 |
| `GQ_RENDER_STATS` | 设为任意非空值（`0` 除外）输出渐进渲染的 fast/arb/escalate 计数。 |
| `GQ_SINGLE_THREAD` | 设任意值让渐进渲染的前沿单线程分类，便于对比。 |

### 已知限制与路线图

`docs/ROADMAP.md` 按严重程度列出待办工程项 —— 渲染预算、线程、导出可靠性、
构建可复现性与数值精度缺口。`docs/GRAMMAR.md` 记录表达式语法，
包括为经典 `.gqs` 记法保留的兼容结合规则。

### 许可证

MIT —— 见 `LICENSE` 与 `THIRD_PARTY_NOTICES.md`；`docs/LICENSING.md` 说明了
LGPL-3.0 第三方库以及发布版为什么采用 DLL 构建。
