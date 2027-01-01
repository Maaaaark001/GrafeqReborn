# GrafeqReborn vs GrafEq 2.13 Example Graphs - comparison (corrected)

Compared all 84 .gqs files in C:/Program Files (x86)/Pedagoguery Software/GrafEq 2.13/Example Graphs.

## Method

- Original: each file launched in GrafEq 2.13, the Continue dialog clicked, the view window captured with PrintWindow, status strip OCRed (150 s budget).
- Reborn: build-dll/gqcli.exe render-aa <expr> --range <stored view> --size <geom> --aa 1 --depth 16 --timeout 30000.
- The original plot area is NOT always at (10,57): when the view shows axes/ticks the plot is inset inside the window (e.g. EX13 at (23,78), EX20 at (11,78), EX22 at (11,80)). The crop rect is detected per capture from the axis lines, and gray axis/ticks/labels are excluded from the original ink mask.
- .gqs ranges are decoded with the negative-exponent flag in b0 bit 0x20: when set the exponent is a 4-bit two-s complement in the low nibble of b3, otherwise b3 is the full unsigned exponent byte (this fixes JT/Happy enumerations and Binary Primes).
- Metric: k1 = fraction of original ink within 1px of Reborn ink / fraction of Reborn ink within 1px of original ink.

## Result

| # | file | orig finished | orig s | Reborn ms | complete | uncertain | k1 orig<-reb | k1 reb<-orig | verdict |
|---|------|---------------|--------|-----------|----------|-----------|--------------|--------------|---------|
| 0 | Digital Bacteria.gqs | False | 151.3 | 36 | True | 0 | 0.866 | 1.000 | mismatch |
| 1 | Forest's Edge.gqs | True | 4.3 | 6 | True | 0 | 0.992 | 1.000 | match |
| 2 | Fourscribed Moons.gqs | True | 3.8 | 145 | True | 0 | 0.993 | 1.000 | match |
| 3 | Margarita.gqs | True | 6.3 | 947 | True | 0 | 0.984 | 0.995 | match |
| 4 | Pads.gqs | True | 5.1 | 76 | True | 0 | 0.999 | 0.993 | match |
| 5 | Sunlight Revealed.gqs | False | 151.0 | 68 | True | 0 | 0.915 | 1.000 | match |
| 6 | Irrationally Contin.gqs | False | 150.7 | 17 | True | 0 | 0.000 | 0.000 | mismatch |
| 7 | Parabolic Waves.gqs | True | 2.7 | 886 | True | 0 | 0.973 | 0.989 | match |
| 8 | Prime Bars.gqs | True | 2.3 | 163 | True | 0 | 0.980 | 0.996 | match |
| 9 | Pythagorean Pairs.gqs | False | 150.3 | 967 | True | 0 | 0.811 | 1.000 | mismatch |
| 10 | Pythagorean Triples.gqs | False | 150.5 | 13 | True | 0 | 0.997 | 1.000 | match |
| 11 | Rational Beams.gqs | False | 150.0 | 716 | True | 0 | 0.218 | 0.255 | mismatch |
| 12 | Infinite Frequency.gqs | False | 150.1 | 7592 | True | 0 | 0.966 | 0.998 | match |
| 13 | Negative Base Exponential.gqs | True | 1.9 | 27 | True | 0 | 1.000 | 1.000 | match |
| 14 | O Spike.gqs | True | 17.2 | 7650 | True | 0 | 0.680 | 1.000 | mismatch |
| 15 | Solid Disc.gqs | True | 1.5 | 3 | True | 0 | 1.000 | 1.000 | match |
| 16 | Spike.gqs | True | 2.7 | 385 | True | 0 | 1.000 | 1.000 | match |
| 17 | Step.gqs | True | 0.9 | 1083 | True | 0 | 1.000 | 1.000 | match |
| 18 | Upper Triangle.gqs | True | 1.6 | 1 | True | 0 | 1.000 | 1.000 | match |
| 19 | Wave.gqs | True | 2.0 | 3785 | True | 0 | 1.000 | 0.956 | match |
| 20 | x^x.gqs | True | 2.1 | 54 | True | 0 | 1.000 | 1.000 | match |
| 21 | binary naturals.gqs | True | 1.9 | 4454 | False | 18022 | 0.870 | 0.251 | mismatch |
| 22 | binary primes.gqs | False | 151.0 | 2600 | False | 7849 | 1.000 | 0.530 | mismatch |
| 23 | binary rationals.gqs | False | 150.4 | 1675 | False | 10001 | 0.415 | 0.367 | mismatch |
| 24 | binary squares.gqs | True | 2.6 | 30001 | False | 205151 | 0.998 | 0.097 | timeout |
| 25 | decimal cubes.gqs | True | 4.6 | 6886 | False | 5690 | 1.000 | 0.257 | mismatch |
| 26 | decimal factorials.gqs | True | 4.5 | 10019 | False | 17845 | 0.772 | 0.163 | mismatch |
| 27 | decimal naturals.gqs | False | 150.3 | 2366 | False | 2945 | 1.000 | 0.569 | mismatch |
| 28 | decimal primes.gqs | True | 1.5 | 9640 | False | 4825 | 0.359 | 0.007 | mismatch |
| 29 | decimal squares.gqs | True | 4.2 | 6974 | False | 5742 | 1.000 | 0.177 | mismatch |
| 30 | bilevel ngograms.gqs | False | 150.7 | 30002 | False | 161174 | 0.989 | 0.393 | timeout |
| 31 | ngons.gqs | False | 150.3 | 8416 | False | 16648 | 1.000 | 0.319 | mismatch |
| 32 | ngrams.gqs | False | 150.9 | 20783 | False | 27415 | 1.000 | 0.381 | mismatch |
| 33 | bi-infinite binary tree.gqs | True | 5.0 | 703 | True | 0 | 0.893 | 0.915 | mismatch |
| 34 | bi-infinite trinary tree.gqs | True | 2.1 | 52 | True | 0 | 0.247 | 1.000 | mismatch |
| 35 | 1row enumeration.gqs | False | 150.3 | 21 | True | 0 | 0.997 | 1.000 | match |
| 36 | 2row enumeration.gqs | False | 150.5 | 164 | True | 0 | 0.775 | 1.000 | mismatch |
| 37 | JT enumeration.gqs | False | 150.3 | 126 | True | 0 | 0.999 | 1.000 | match |
| 38 | happy enumeration.gqs | False | 150.1 | 172 | True | 0 | 0.996 | 1.000 | match |
| 39 | recursive enumeration.gqs | False | 150.2 | 31 | True | 0 | 0.995 | 0.999 | match |
| 40 | Chrome.gqs | False | 150.7 | 1253 | True | 0 | 0.780 | 0.942 | mismatch |
| 41 | Circles of Protection.gqs | False | 150.7 | 353 | True | 0 | 0.998 | 0.995 | match |
| 42 | Hex Elements.gqs | False | 151.3 | 3176 | True | 0 | 0.974 | 0.984 | match |
| 43 | Ring Elements.gqs | False | 150.5 | 4546 | True | 0 | 0.978 | 0.988 | match |
| 44 | Rounded Elements.gqs | False | 150.1 | 1212 | True | 0 | 0.969 | 0.994 | match |
| 45 | Star Elements.gqs | False | 150.7 | 1083 | True | 0 | 0.978 | 0.993 | match |
| 46 | Inverse Triangular.gqs | True | 4.0 | 1294 | True | 0 | 0.989 | 0.995 | match |
| 47 | Octagonal Pseudo-Grid.gqs | True | 5.6 | 1406 | True | 0 | 0.987 | 0.994 | match |
| 48 | Modulated.gqs | False | 150.2 | 1442 | False | 523 | 0.962 | 0.994 | match |
| 49 | Triangular.gqs | False | 150.6 | 1018 | False | 2942 | 0.976 | 0.993 | match |
| 50 | Diamond Elements.gqs | False | 150.5 | 1583 | True | 0 | 0.986 | 0.993 | match |
| 51 | Octagonal Elements.gqs | True | 2.3 | 1124 | True | 0 | 0.976 | 0.987 | match |
| 52 | Rounded Elements.gqs | True | 2.6 | 820 | True | 0 | 0.987 | 0.994 | match |
| 53 | Strokes.gqs | False | 150.6 | 1395 | True | 0 | 0.033 | 0.981 | mismatch |
| 54 | Disc 9.gqs | False | 150.6 | 28120 | False | 35622 | 1.000 | 0.980 | match |
| 55 | Plaid Meltdown.gqs | False | 150.8 | 2747 | True | 0 | 0.974 | 0.993 | match |
| 56 | Simply Spherical.gqs | False | 150.8 | 678 | True | 0 | 0.965 | 1.000 | match |
| 57 | Tube.gqs | False | 150.8 | 1170 | True | 0 | 0.919 | 1.000 | match |
| 58 | Eyes.gqs | False | 150.2 | 1593 | True | 0 | 0.233 | 0.338 | mismatch |
| 59 | Frontispiece #2.gqs | False | 150.9 | 1467 | True | 0 | 0.986 | 0.997 | match |
| 60 | Frontispiece.gqs | False | 151.1 | 1539 | True | 0 | 0.989 | 0.996 | match |
| 61 | Hair.gqs | False | 151.3 | 575 | True | 0 | 0.020 | 0.641 | mismatch |
| 62 | Highwire.gqs | True | 16.8 | 864 | True | 0 | 0.982 | 0.993 | match |
| 63 | Lumpy.gqs | False | 150.6 | 8042 | True | 0 | 0.961 | 0.990 | match |
| 64 | Trapezoidal Fortress.gqs | False | 150.1 | 1058 | True | 0 | 0.981 | 0.993 | match |
| 65 | Jupiter's Dawn.gqs | False | 150.0 | 1410 | True | 0 | 0.996 | 0.991 | match |
| 66 | Comparison of 10.gqs | False | 150.4 | 2372 | True | 0 | 0.975 | 0.994 | match |
| 67 | Product of 8.gqs | True | 5.2 | 136 | True | 0 | 0.983 | 0.994 | match |
| 68 | Sum of 10.gqs | False | 150.6 | 909 | True | 0 | 0.984 | 0.995 | match |
| 69 | Arachnid.gqs | False | 150.2 | 69 | True | 0 | 0.993 | 0.998 | match |
| 70 | Bowties.gqs | True | 1.9 | 20 | True | 0 | 0.996 | 1.000 | match |
| 71 | Masked.gqs | True | 2.6 | 154 | True | 0 | 0.247 | 0.521 | mismatch |
| 72 | Picnic Tablecloth.gqs | False | 150.1 | 194 | True | 0 | 0.922 | 0.857 | mismatch |
| 73 | Rounded Threesome.gqs | False | 150.2 | 2891 | True | 0 | 0.739 | 0.747 | mismatch |
| 74 | Sharp Threesome.gqs | True | 3.3 | 471 | True | 0 | 0.766 | 0.747 | mismatch |
| 75 | The Big Swim.gqs | False | 150.3 | 169 | True | 0 | 0.966 | 0.995 | match |
| 76 | The Disco Hall.gqs | True | 2.3 | 88 | True | 0 | 0.984 | 1.000 | match |
| 77 | Arrows.gqs | False | 150.6 | 352 | True | 0 | 0.974 | 1.000 | match |
| 78 | Celt.gqs | True | 2.4 | 221 | True | 0 | 0.979 | 1.000 | match |
| 79 | Gavels.gqs | True | 1.6 | 508 | True | 0 | 0.988 | 0.995 | match |
| 80 | Neon Mushrooms.gqs | False | 150.2 | 25 | True | 0 | 0.991 | 1.000 | match |
| 81 | Peanut Cloth.gqs | True | 4.0 | 209 | True | 0 | 0.947 | 1.000 | match |
| 82 | Slate.gqs | False | 150.2 | 145 | True | 0 | 0.994 | 0.994 | match |
| 83 | Tacks.gqs | False | 150.3 | 413 | True | 0 | 0.979 | 1.000 | match |


## Summary

- 56 match, 26 mismatch, 2 timeout at 30 s（上一轮为 45 / 29 / 10）。
- Original: 35 of 84 finished within 150 s; the rest were still >proven with subdivisions exhausted.
- Reborn: 82 of 84 finished without timeout.

## Corrections to the earlier report

- The earlier claim that Reborn keeps the undefined-here convention for negative-base powers was wrong. Reborn draws the x<0 branch for y=(-1.5)^x (both GUI and CLI). The earlier mismatch was a comparison-harness crop-offset bug: the original plot area is inset when axes are shown. With the correct crop EX13 matches the original at k1 = 1.0.
- The earlier "explicit-curve examples disagree strongly" and most enumeration mismatches were likewise caused by the crop offset.
- Real bug found and fixed in this round: decodeFixed12 in native/gqs_import.cpp masked the exponent to 4 bits unconditionally. The exponent is a 4-bit two-s-complement value only when b0 bit 0x20 is set; otherwise b3 is the full unsigned exponent byte. This made EX37/EX38 open with a y range of 0.003 instead of 13299370 and made EX22 slightly off.

## Remaining differences

- Dense enumerations with mod/floor/gcd improved but are not complete. EX24 `binary squares.gqs` now finishes at 448x448 in 24.6 s (true=4030, uncertain=34344, stop `sub-pixel limit`) instead of the 30 s timeout; at 224x224 it finishes in 9.5 s (true=1492, uncertain=17539) against the previous 10 s timeout/49533 uncertain. The remaining uncertain pixels are ring and discontinuity leaves. EX30 `bilevel ngograms.gqs` still times out at 112x112/15 s even after its definition tautologies and duplicate floor trees were removed; its pixel-grid evaluator settles 8995 false / 3549 unknown boxes in 0.9 s, so the remaining cost is leaf refinement.
- EX6 / EX53 rational gcd witnesses are now implemented (exact fmpq point evaluation plus small-denominator level-set witness search), so they no longer render empty. What remains is display semantics: Reborn paints only rasterized/proven rational points and one-pixel lines, while GrafEq's captures include thick strokes made of undecided pixels; the 84-example table was not regenerated in this round.
- EX11/23/26/30/40/58/71 have stored x/y aspect different from the view geom; GrafEq displays with Preserve Aspect Ratio, the comparison harness maps the stored range directly, so these are harness口径 differences.
- The original draws axes/ticks/labels inside the canvas; the Reborn CLI renders relations only.
- GrafEq draws pixels it could not decide (poles, unresolved regions) in the relation colour (for example the pole lines x=3.001 and y=3.001 in EX14), and its timed-out captures leave uncertain pixels; the comparison counts those as ink, so some "mismatch" rows are GrafEq's unproven pixels rather than missing curves in Reborn.

## 2027-01-01 本轮修复

- **EX24/EX30 密集 step 枚举的结构性改进。** `evalBool` 增加有界的整数 step
  分支：对 `floor/sign/整数 mod/gcd/lcm` 枚举可能的整数值，全部分支一致才判
  False/True。变量上的 `floor` 与 `mod(x,k)` 改用精确盒端点计算，消除了
  `arb_floor` 向外取整造成的虚假锯齿周期；`floor(mod(a,k))` 限定为
  `0..k-1`。参数定义等式在代换前从合取式中删除（即使右端是部分定义域），
  并在集合展开/负底幂拆分后重新共享子树（EX30 的 3 类 floor 由 54 个对象
  降为 3 个，整树 657→62 个唯一节点）。结果：EX24 在 448×448 由 30 s 超时
  变为 24.6 s 完成（true=4030、uncertain=34344，`sub-pixel limit`），
  224×224 由 10 s 超时（83 true/49533 uncertain）变为 9.5 s
  （1492 true/17539 uncertain）。EX30 在 112×112/15 s 仍超时，但像素网格
  求值 0.9 s 内已给出 8995 false / 3549 unknown / 0 true，剩余时间花在叶
  结点细分与取样上。本轮未重跑 84 例对照表。
- **EX6 / EX53 的测度零 gcd 有理见证点已实现。** 新增
  `evalRelationAtExactPoint`：在精确 fmpq 点上求值，有理算术与 gcd/lcm 不再
  退化成 Arb 的区间壳（超越函数仍在同一精确坐标上用 Arb 求值）。渲染器的叶结点
  见证搜索按小分母枚举仿射 gcd 实参的有理值，在对应水平集直线上取样
  （`y=gcd(x,k)` / `x=gcd(y,k)` 还会直接尝试 gcd 结果坐标），只有在该点精确判为
  True 时才涂黑；含 gcd 的关系跳过参数化扫描，因为其有限 x 采样会漏掉有理点。
  实测：`y=gcd(x,1)` 448×448 为 true=3656、uncertain=0、complete=1
  （修复前 120×80 探针 true=0）；Strokes 型 `gcd(x-y+32,4)` 关系 448×448
  为 true=53345、uncertain=0、complete=1、约 3.2 s。原版 84885 ink 中含
  未判定像素，本实现只画已证明的有理点/一像素线。`tools/check_rational_gcd.py`
  从 9 项扩到 15 项，ctest 24/24（含 soundness）通过；本轮未重跑 84 例对照表。
- **EX61 Hair：解析已与原版 2.13 对齐。** 用 GrafEq 2.13 的 structural window
  实测原版把 `sin(x*siny)(sinx*y)=cossin(sinx*cosy)(siny*cosx)` 解析为
  `sin((x*sin y)*sin(x*y)) = cos(sin((sin x*cos y)*(sin y*cos x)))`
  （括号后的并列因子仍留在函数实参内；显式 `*` 后跟另一个三角函数名则结束实参，
  例如 `sinx*cosy=(sin x)*cos y`、`sin(x)*y=(sin x)*y`）。`core/parser.cpp`
  已按此规则修正，`tests/test_parse_binding.cpp` 固化了这些 AST。
  原报告所说的"原版墨点在新解析下为假"来自旧解析，需要重新对照像素。

## 2026-12-31 本轮修复（已提交）

1. `core/eval.cpp` compareRealGcd：退化（点）区间不再走 0 上界捷径，`gcd(0.5,1)` 恢复为真（4 万像素一致）。
2. `core/parser.cpp` rewriteMultis：`A=|A|` / `-A=|A|` 重写为 `A>=0` / `A<0` 等，EX15/EX18 超时消除。
3. `core/eval.cpp` evalArithFresh：缓存代号碰撞修复（fresh 代号跳过陈旧槽位），EX19 Wave 在 x=0 的伪分支消除。
4. `core/eval.cpp`：Arb 一阶均值形式（AD），sin(x)/x 型依赖关系在极点附近可判定；EX19 0 uncertain。
5. `core/eval.cpp` 方/菱三角函数语义按 GrafEq 实测重写：`sinq/cosq` 周期 8 梯形波，`sind/cosd` 周期 4 三角波（`(2/π)asin(sin(πt/2))` 等），并在 ±1 端点做严格 asin 处理；`gpu_preview.cpp` 同步。EX42/43/50/51 从 mismatch 变为 match（k1≥0.975）。
6. `core/render.cpp`：完整渲染的曲线路径在 `nu > 0` 时回退到通用渲染器（而不是只在超时或 1/8 阈值时），`y=x^(1/3)` 结果不再依赖机器速度，soundness fast-vs-Arb 稳定通过。
7. 回归：ctest 23/23；soundness 34/34；84 例对照 56 match / 26 mismatch / 2 timeout。

## 2026-12-31 调查记录（未提交代码，仅记录待办）

本轮只做了调查与验证，**没有修改源码**（git 工作区改动与上一轮结束时一致），因此没有重新构建/测试。
上一轮已验证状态：ctest 23/23 通过；84 例对照 45 一致 / 29 不一致 / 10 超时。

### 已定位但未修复的问题

1. **gcd 在退化区间上误判（正确性 bug）**
   `gcd(0.5,1)=0.5` 渲染为 false（true=0, complete=true），但 `gcd(0.5,1)-0.5=0` 渲染为 true。
   原因：`core/eval.cpp` 的 `compareRealGcd` 对退化区间（aLo==aHi）仍走 `maxPossibleRealGcd`，
   而 `maxPossibleRealGcd` 在 width<=0 时返回 0，导致 `exists=false`。应让退化区间回落到通用求值路径。
   影响：EX6 `y=gcd(x,1)` 点采样全部判 false，整幅图渲染为空（0 ink, complete=true），与 2.13 不符。

2. **gcd 关系的测度零解缺少见证点搜索**
   点采样在二进有理数上得到的 gcd 是 2^-m，无法命中 `y=gcd(x,1)` 的 1/q 解、`gcd(x-y+32,4)` 的
   小分母直线解（EX53 Strokes 仅 1106 ink，原版 84885）。需要按小分母枚举有理见证点。

3. **`A=|A|` 型关系被当成等式曲线**
   EX15 `81-x^2-y^2=|81-x^2-y^2|`、EX18 `x+y=|x+y|` 实际是 `A>=0`，Reborn 走等式曲线路径
   30 s 超时且大面积 uncertain（原版 1.5 s 完成）。建议在解析/重写阶段做 `A=|A| → A>=0`。

4. **EX19 Wave `y=(sinx)/x` 的清分母伪分支**
   清分母后 `sin(x)-y*x=0` 在 x=0 多出一条整条竖线；域谓词只能把它标成 uncertain，
   与 2.13 不符。`curveSegmentOnDomain` 需要对"整段都在极点集上"的分支直接丢弃。

5. **EX20 x^x 负底分支缺失**
   `rewriteMultis` 只处理常量负底的幂；变量底 `x^x` 在 x<0 时应按两值 `±|x|^x` 处理
   （Reborn 只画 x>0，442 ink vs 原版 1909）。

6. **EX11 等"看似不同"的案例可能是对照口径问题**
   实测 EX11 原版光束拟合后是过原点的整数斜率射线，但存储视图 x 长 7.6786、y 长 7.4107，
   而窗口是 448x448 正方形：原版显然按等比例（square）缩放显示，y 范围实际约 [1.358, 9.037]。
   当前对照脚本直接用存储的 x/y 范围映射到像素，存在约 3.5% 的纵向缩放误差。
   需确认其他非等比视图（EX61 等）并修正对照脚本，不能据此改渲染器。

### 尚未开始的项目

- EX9 / EX24 / EX30 / EX33 / EX58 / EX63 / EX77 / EX83 的 30 s 超时与大量 uncertain 像素；
- EX42 / 43 / 50 / 51 中 `root(9, 负数)` 是否为原因尚未验证（Reborn 较少点，疑似负参数返回 partial）；
- EX40 Chrome、EX61 Hair、EX71 Masked、EX72 Picnic Tablecloth、EX79 Gavels 的表达式解析
  （`cossin(...)`、`sinqxsinqy`、`sinsin(...)x` 等隐式乘法）是否与 2.13 一致尚未核对；
- EX21~32 密集 mod/floor/gcd 枚举的 uncertain 收敛；
- 原有 35 个一致案例未做回归。

### 建议下一步顺序

先修 1（退化区间 gcd，安全且能修正 soundness），再修 3（`A=|A|` 重写，两个超时案例立即变快），
然后修 6（对照脚本等比缩放），再处理 4、5 和 gcd 见证搜索。

### EX11 等比例缩放结论（2026-12-31 续）

用 Hough 直线 + 原始截图与 Reborn 渲染的最大重叠拟合，确认了以下事实：

- 原始截图中 `gcd(x,y)>1` 的光束是**等比例**（像素 x/y 比例 1:1）显示的，且端点落在整数点 (m,n) 上。
  光束起点拟合：px_u = 52.000*x - 16.0，px_v = 468.0 - 52.000*y（在 448×448 裁剪坐标内）。
- 即原版显示范围约为 x∈[0.308, 8.923]、y∈[0.385, 9.000]，而 .gqs 存储的是
  x∈[1.2501, 8.9287]、y∈[1.6074, 9.0181]。
- 原版存储视图的 x/y 像素比例 1.036 并不等于窗口 1:1，原版显然启用了 Preserve Aspect Ratio
  （手册 CreateView.html："Preserve Aspect Ratio ... aspect ratio fixed at one"），显示时
  对范围做了等比例调整；对照脚本直接把存储范围线性映射到像素，因此 EX11 及另外 5 个
  存储宽高比不为 1 的例子（EX23/26/40/58/71）存在口径差异。
- 此外，光束是过原点的射线族，缩放因子在重叠拟合中不可辨识（只有汇聚点与斜率可辨识），
  所以不能靠"拟合出原版范围"去改渲染器。
- EX71 与 EX23 用坐标轴刻度验证：显示范围取较小的一维作为正方形边长，并保持
  (x 左端, y 顶端) 锚定；EX11 的光束起点进一步给出像素比例约 52 px/单位。

结论：这是**对照脚本的口径问题**，不是 Reborn 渲染器错误。已按此记录，尚未改脚本；
后续若要对齐原版，应在脚本中模拟 Preserve Aspect Ratio，而不是修改渲染器的范围处理。
