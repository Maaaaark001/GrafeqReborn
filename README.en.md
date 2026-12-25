# GrafeqReborn

**A native Windows grapher for implicit relations that proves what it draws.**

Equations, inequalities, conjunctions and set expressions in `x` and `y` are
evaluated with rigorous interval arithmetic and classified pixel by pixel as
*true*, *false* or *not yet decided* — never by sampling a grid of points and
hoping for the best.  Everything the program paints is backed by an
arithmetic proof that the box it covers belongs to the solution set.

![The GrafeqReborn window showing four overlapping relations](docs/img/gui.png)

## What it does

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
- **Export and print.**  PNG export with `1x`–`4x` supersampling whose alpha is
  the measured covered fraction of each pixel, A4/Letter page setup, and a
  headless export mode for build scripts.
- **Fast preview.**  A Direct3D 11 preview path keeps the interactive canvas
  responsive; the exact engine takes over for the final passes and for export.

## Screenshots

Progressive refinement of `y = sin(1/x)` and `y = sin(x*y) < 0.4` in flight:
the dashed strokes are the boxes the interval test has not decided yet.

![Progressive refinement, still running](docs/img/progressive.png)

| | |
|---|---|
| ![Overlapping relations](docs/img/bowties.png) | ![Polar scope](docs/img/polar-rose.png) |
| Four relations with blended overdraw | `r = 2 sin(3 theta)` in the polar scope |

![Circle, sine and sector](docs/img/demo.png)

## Building

Requirements:

- Windows 10 or 11 (x64).
- An MSYS2 **UCRT64** toolchain: `gcc`/`g++` 13 or newer, `cmake` 3.20+, `ninja`,
  `gendef` and `dlltool`.
- Python 3 at configure time (it packs the runtime payload and the delay-load
  import library; nothing at run time needs it).
- FLINT/Arb.  A ready UCRT64 build is vendored under `third_party/flint-ucrt64`;
  to use your own, point `CMAKE_PREFIX_PATH` at it.

```bash
cmake -S . -B build -G Ninja
cmake --build build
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
| `GQ_FLINT_STATIC` | `ON` | Link the static FLINT from `third_party/flint-static/lib/libflint.a` when it exists: one self-contained executable, about 12 MB. |
| `GQ_SINGLE_FILE` | `ON` | Otherwise embed the runtime DLLs as a resource and unpack them to `%LOCALAPPDATA%\GrafeqReborn\lib` on first run.  With `OFF` the DLLs are copied next to the executables instead. |

## Using the window

- **Relations** — the list holds one relation per row with its colour; *Add*,
  *Remove*, *Visible*, and the *Expression* box with *Apply* edit the selected
  row.  A relation may contain several tab-separated constraints and
  relation-local parameter definitions.
- **View range** — type a box or drag on the canvas; the wheel zooms about the
  pointer, and *Reset view* returns to the example's own box.
- **Display** — grid, axes, ticks, uncertain-pixel outlines, colour blending,
  function binding (see `docs/GRAMMAR.md`), GPU preview and background colour.
- **Quality** — the resolved-area target for the live render.
- **File menu** — open/save `.gqjson`, import and export `.gqs`, export PNG,
  print, and the bundled examples.
- **Shortcuts** — `Ctrl+N/O/S/E/P` for new/open/save/export/print, `+`/`-` to
  zoom.

## Command line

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
| `--export-report PATH` | write the one-line result summary to a file |
| `--print-view` | print the document's view box and exit |

The report line is the contract the tests check, for example:

```
png 1400x1000 aa=2 depth=12 true=981648 partial=4285 uncertain=0 stop=frontier exhausted evals=551140 480 ms
```

`stop=` says *why* the render stopped: `frontier exhausted` (everything decided),
`depth cap`, `sub-pixel limit`, `timeout`, or `cancelled`.

`gqcli.exe` is the smaller front end:

```bash
gqcli parse   "y = sin(x)*cos(y) < 1/2"        # ok type=implicit
gqcli render  "x^2+y^2<4" out.png -2 2 -2 2 300 300 5000
gqcli render-aa "sin(1/x)=0" out.png --range -1 1 -1 1 --size 800 800 --aa 2
gqcli progress "y=sin(x*y)" -3 3 -2 2 640 480 99.9
gqcli gpu-preview "y=sin(x)" preview.png -6 6 -3 3 640 360
gqcli gpu-info
```

## File formats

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

## Architecture

| Path | Role |
|---|---|
| `core/parser.cpp` | lexer and parser for the relation grammar (`docs/GRAMMAR.md`) |
| `core/eval.cpp` | interval/ball evaluator: arithmetic, elementary functions, three-valued comparison |
| `core/render.cpp` | adaptive quadtree renderer, progressive passes, stop reasons, statistics |
| `core/gpu_preview.cpp` | Direct3D 11 preview path with a CPU fallback |
| `core/png_writer.cpp` | dependency-free PNG writer |
| `core/gq_c.h` | flat C API (`gq_render_ex`, `gq_render_progressive`, …) used by both front ends |
| `native/main.cpp` | Win32 window, menus, dialogs, export and headless mode |
| `native/graph_canvas.cpp` | canvas painting, layer compositing, polar scope, DPI handling |
| `native/ui_theme.cpp` | themed owner-drawn controls |
| `native/relation_utils.cpp` | expression normalisation shared by GUI and importer |
| `tools/` | build helpers (`make_payload.py`, `make_icon.py`, `gen_delaylib.py`) and the regression scripts |

## Tests

```bash
python tools/check_syntax.py        build/gqcli.exe
python tools/check_binding.py       build/gqcli.exe build/GrafeqReborn.exe
python tools/check_multiinv.py      build/gqcli.exe
python tools/check_inverse_diamond.py build/gqcli.exe
python tools/check_rational_gcd.py  build/gqcli.exe
python tools/check_polar.py         build/GrafeqReborn.exe
python tools/check_wheel_stress.py  build/GrafeqReborn.exe
```

Each script prints `ok`/`FAIL` per case and a final `n/m … checks passed`.
`tools/harness/` holds the interactive helpers: screenshots of a running
window, a render benchmark, an ASCII layout dump and icon probes.

## Known limitations and roadmap

`docs/ROADMAP.md` lists the open engineering work in severity order — render
budgets, threading, export soundness, build reproducibility and the numeric
gaps.  `docs/GRAMMAR.md` documents the expression grammar, including the
compatibility binding rules for classic `.gqs` notation.

## License

MIT — see `LICENSE` and `THIRD_PARTY_NOTICES.md`.
