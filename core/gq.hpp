#pragma once

#include <flint/arb.h>

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace gq {

constexpr slong kPrec = 80;

// Working precision of the interval evaluator, in bits.  Thread-local: a
// render worker may retry an undecided pixel box at a higher precision
// without disturbing any other thread.  The default is kPrec.
void setEvalPrecision(slong bits);
slong evalPrecision();

// Hard ceiling on expression nesting, shared by the parser and the evaluator
// so a pathological input fails with a message instead of overflowing the
// stack.  Both walks are recursive and every level costs a few stack frames.
constexpr int kMaxExpressionDepth = 200;

enum class Domain { Empty, Partial, Full };

// A ball/interval together with whether the expression is defined on the
// whole input box.  Empty means undefined everywhere; Partial means defined
// on only part of the box (so boolean comparisons return Unknown).
struct Eval {
    arb_t v;
    Domain dom = Domain::Full;

    Eval();
    ~Eval();
    Eval(const Eval &other);
    Eval(Eval &&other) noexcept;
    Eval &operator=(const Eval &other);
    Eval &operator=(Eval &&other) noexcept;
};

enum class NodeKind {
    Number, Pi, E, Var, Param, Inf,
    Set,
    Add, Sub, Mul, Div, Pow, Neg,
    Abs, Sqrt, Exp, Log, Log10,
    Log2, Root, Gcd, Lcm,
    Sin, Cos, Tan, Cot, Sec, Csc,
    SinQ, CosQ, SinD, CosD,
    Asin, Acos, Atan, Atan2,
    MultiInv,
    Sinh, Cosh, Tanh, Asinh, Acosh, Atanh,
    Floor, Ceil, Round, RoundDown, Trunc, Sign, Min, Max, MinN, MaxN, Mod, Sinc, Gamma,
    If,
    Eq, Ne, Lt, Le, Gt, Ge, And, Or, Not, True, False
};

enum class Var { X, Y, R, Theta };

struct Expr {
    NodeKind kind = NodeKind::Number;
    double number = 0.0;
    Var var = Var::X;
    std::string paramName;
    std::vector<std::shared_ptr<Expr>> args;
    // Index of this node in the evaluator's per-box cache, assigned by the
    // parser to subtrees that are reached more than once after
    // hash-consing.  -1 means "not shared, evaluate every time".
    int shareId = -1;
    // Tree height, maintained while parsing so associative chains built by
    // loops (x*x*x*...) can be bounded by the same limit as nested syntax.
    int height = 1;
};

struct Relation {
    std::shared_ptr<Expr> root;
    // Extra domain requirements introduced when the renderer clears a
    // rational equality's denominators for curve extraction.  Each entry is
    // a predicate (Ne(denominator, 0)) that must hold for the original
    // relation to be defined.  Empty for relations parsed or otherwise used
    // without that algebraic normalisation.
    std::vector<std::shared_ptr<Expr>> domainPredicates;
    // The relation's root before the renderer cleared denominators or
    // hoisted If(cond, value, 0/0) domain guards.  Where every domain
    // constraint is proven on a box the original form is evaluated instead
    // of the cleared one: near a pole the cleared residual can be too small
    // for the interval evaluator to separate from zero (sin(x) - y*x near
    // x = 0 is x*(1-y) times a tiny factor).
    std::shared_ptr<Expr> originalRoot;
};

// An explicit planar parametric curve: x = f(t) and y = g(t), written as a
// conjunction.  The free parameter is the single unbound name (`t` by
// convention); the extracted expressions use X as the placeholder for that
// parameter (so evaluating them on the box [t0,t1] gives its range).
// `period` is 0 for constant motion and otherwise a common period found
// from the trigonometric structure.  Extraction fails (returns false) when
// the relation is not of this form, or when a needed period cannot be
// established; such relations keep the ordinary two-variable semantics.
struct ParametricCurve {
    std::shared_ptr<Expr> x;
    std::shared_ptr<Expr> y;
    double period = 0.0;
};
bool extractParametricCurve(const Relation &rel, ParametricCurve &out);

struct ParseError {
    int pos = 0;
    std::string message;
};

// The compatibility function-application binding rules are not standard
// mathematics: a power written after a trigonometric call belongs to its
// argument (sin(x)^2 = sin(x^2)), whereas ordinary parsers read (sin x)^2.
enum class BindingMode { Compat, Normal };
void setBindingMode(BindingMode mode);
BindingMode getBindingMode();

/* The binding mode is snapshotted when parsing starts, so a concurrent
   setBindingMode() cannot change the reading of a half-parsed expression.
   The default is the process-wide mode from setBindingMode(). */
bool parseRelation(const std::string &source, Relation &out, ParseError &err,
                   BindingMode mode = getBindingMode());

struct Box {
    double x0 = 0.0, x1 = 0.0;
    double y0 = 0.0, y1 = 0.0;
};

// ROADMAP P1-6: a leaf of an earlier render, used to seed the next render of
// the same relation.  The boxes of one frame's leaves partition the view that
// produced them (a decided-false box may be omitted, because the default
// verdict of an unmarked pixel is false).  verdict: 0 = proven false on the
// box, 1 = proven true, 2 = still undecided and refined again.
struct PrevLeaf {
    Box box;
    unsigned char verdict = 2;
};

// Why refinement stopped.  "99.9 % resolved" on its own cannot tell a user
// whether the leftovers are undecidable or merely unaffordable, so the
// renderer records the actual cause and callers report it.
enum class StopReason {
    Unknown = 0,
    TargetReached,     // the requested coverage was reached
    FrontierExhausted, // every box was decided; nothing is left to refine
    LeafLimit,         // boxes shrank to one pixel and still straddle a boundary
    DepthCap,          // max_depth stopped refinement with undecided boxes left
    Timeout,
    Cancelled,
};
const char *stopReasonName(StopReason reason);

struct RenderOptions {
    double xmin = -10.0, xmax = 10.0, ymin = -10.0, ymax = 10.0;
    int width = 640;
    int height = 640;
    int timeout_ms = 4000;
    // Optional absolute deadline shared by every part of a split render.
    // When non-zero it takes precedence over timeout_ms so all quadrants stop
    // at the same instant and at the same depth.
    std::chrono::steady_clock::time_point deadline{};
    int max_depth = 16;
    // Compatibility colour model: a pixel that merely *contains* a solution (a
    // curve point, proven by centre sampling or the intermediate value
    // theorem) is undecided and drawn red, not black.  Off by
    // default so proven curves stay crisp black.
    bool curve_pixels_uncertain = false;
    // Supersampling factor for high-precision export.  1 = one sample per
    // output pixel.  Above 1 the relation is rendered at width*antialias and
    // box filtered back down, so an edge pixel carries a measured coverage
    // fraction instead of a binary guess.
    int antialias = 1;
    // A one-pixel box is decided from its centre (plus the IVT test), which
    // misses features thinner than the pixel.  With this on, four quarter
    // points back the centre up, so a hairline the curve merely touches is
    // drawn instead of dropped.  Measured against a 3x supersampled coverage
    // ground truth this over-inks dense patterns by ~10 % (a 1-px curve is
    // only ~1/3 covered), so it is off by default and left as an option for
    // callers that prefer unbroken curves over a thin, faithful edge.  The
    // supersampled export always turns it off: its sub-samples already cover
    // the pixel.
    bool leaf_refine = false;
    // Stroke width, in this renderer's own pixels, used by the geometric
    // equality-curve renderer.  renderRelation() scales this with the
    // supersampling factor before it calls the fine renderer, so a downsampled
    // export keeps a one-output-pixel stroke.
    double curve_stroke_width = 1.0;
    // Draw undecided pixels at their measured coverage instead of a flat tint,
    // so preview edges antialias themselves.  Off for export renders.
    bool preview_antialias = true;
    // Copy the per-pixel verdicts into RenderResult::state.  Only the
    // supersampled export needs it, and it costs width*height bytes.
    bool keep_state = false;
    // Optional cooperative cancellation hook used by progressive rendering.
    std::function<bool()> cancelled;
    // Previous-frame seeding (P1-6).  When `previous_leaves` is non-null and
    // this view is contained in `previous_view`, the previous leaves clipped
    // to this view seed the traversal: a proven leaf's verdict transfers to
    // any sub-box (a proof on a box is a proof on each of its points), and an
    // undecided leaf is refined again.  Ignored for equality-curve and
    // supersampled renders, whose verdicts live in other coordinates.
    const std::vector<PrevLeaf> *previous_leaves = nullptr;
    Box previous_view{};
    // Copy the leaves this render ended with into RenderResult::leaves.
    bool keep_leaves = false;
};

struct RenderResult {
    std::vector<unsigned char> rgba;
    int width = 0;
    int height = 0;
    int pixels_true = 0;
    int pixels_uncertain = 0;
    int pixels_complete = 0;
    int pixels_partial = 0; // antialiased edge pixels (0 < coverage < 1)
    bool complete = false;
    bool timed_out = false;
    StopReason stop_reason = StopReason::Unknown;
    int max_depth_reached = 0;
    int antialias_applied = 1; // supersampling factor that produced this image
    // Per-pixel verdicts (0 = false, 1 = true, 2 = undecided), same size as
    // width*height.  Kept so a supersampled export can box filter its
    // sub-samples instead of guessing a coverage from the alpha channel.
    std::vector<unsigned char> state;
    double time_ms = 0.0;
    unsigned long long eval_count = 0;
    std::string type;
    // Leaves of this render (verdict 0/1/2) for the next frame's seeding.
    // Filled when opts.keep_leaves is set (and antialias <= 1).
    std::vector<PrevLeaf> leaves;
};

typedef bool (*RenderProgressFn)(const RenderResult &result, void *user);

bool renderRelation(const Relation &rel, const RenderOptions &opts, RenderResult &out);

/* Progressive renderer: refines the whole image in breadth-first quadtree
   passes and invokes progress after each complete pass.  target_percent is the
   percentage of pixels that must be resolved (true or false); unresolved
   pixels remain visible as uncertain.  timeout_ms < 0 means no time limit. */
bool renderRelationProgressive(const Relation &rel, const RenderOptions &opts,
                               double target_percent,
                               RenderProgressFn progress, void *user,
                               RenderResult &out);

// ---- evaluator (also used by the renderer's point-sampling code) ----
Eval evalArith(const Expr &e, const Box &box);
enum class Tri { False, Unknown, True };
Tri evalBool(const Expr &e, const Box &box);
// Double-precision interval pre-pass used by the renderer.  It returns
// Tri::Unknown whenever it cannot prove the verdict (or meets a node it does
// not handle); a True/False from it is sound and needs no Arb confirmation.
Tri evalBoolFast(const Expr &e, const Box &box);
// Evaluate the whole relation (domain predicates included) at one exact
// rational point.  The coordinates are xn/xd and yn/yd with positive
// denominators.  Rational arithmetic and gcd/lcm stay exact instead of being
// rounded to a dyadic interval, which is what lets the renderer prove
// measure-zero gcd solutions such as y = gcd(x, 1) at x = p/q.
Tri evalRelationAtExactPoint(const Relation &rel, long long xn, long long xd,
                             long long yn, long long yd);
// Sign of `diff` at a single point (a zero-width box) from the same pre-pass.
// Returns 1 or -1 when the point provably lies on one side of the relation,
// false when the pre-pass cannot decide: the caller then falls back to Arb,
// which also recognises points that lie on the curve within rounding error.
bool evalSignFast(const Expr &diff, const Box &point, int *sign);
// True when the box provably contains both a point satisfying `e` and a point
// failing it; the only sound verdict for such a box is Unknown, so the caller
// can skip the Arb fallback.  Witnesses are points inside the closed box where
// the two sides of the comparison differ in sign; for Eq/Ne the satisfying
// point follows from the intermediate value theorem and needs continuity.
bool evalStraddlesFast(const Expr &e, const Box &box);
bool exprStructurallyEqual(const Expr &a, const Expr &b);
bool exprIsBoolean(const Expr &e);
bool exprContinuous(const Expr &e);
bool exprContinuousOnBox(const Expr &e, const Box &box);
std::string relationTypeName(const Relation &r);
double arbMidDouble(const arb_t x);
void arbBounds(const arb_t x, double *lo, double *hi);

} // namespace gq
