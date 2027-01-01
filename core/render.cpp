#include "gq.hpp"
#include "rays.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstdint>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <climits>
#include <condition_variable>
#include <deque>
#include <future>
#include <limits>
#include <map>
#include <mutex>
#include <numeric>
#include <thread>

#include <flint/fmpq.h>

namespace gq {

namespace {

using Clock = std::chrono::steady_clock;

// The ray witness below only makes sense for relations that call gcd(): a
// non-integral gcd is a domain error, so there is nothing to witness.
bool exprUsesGcd(const Expr *e) {
    if (!e)
        return false;
    if (e->kind == NodeKind::Gcd)
        return true;
    for (const std::shared_ptr<Expr> &a : e->args)
        if (exprUsesGcd(a.get()))
            return true;
    return false;
}

void collectGcdExprs(const Expr *e, std::vector<const Expr *> &out) {
    if (!e)
        return;
    if (e->kind == NodeKind::Gcd)
        out.push_back(e);
    for (const std::shared_ptr<Expr> &a : e->args)
        collectGcdExprs(a.get(), out);
}

// Integer literal (optionally negated), used as the constant argument of
// gcd(real, k) by the rational witness search.
bool constIntegerValue(const Expr &e, long long &value) {
    if (e.kind == NodeKind::Number) {
        if (!std::isfinite(e.number) || std::floor(e.number) != e.number ||
            e.number < -1e9 || e.number > 1e9)
            return false;
        value = static_cast<long long>(e.number);
        return true;
    }
    if (e.kind == NodeKind::Neg && e.args.size() == 1) {
        long long inner = 0;
        if (constIntegerValue(*e.args[0], inner) && inner != LLONG_MIN) {
            value = -inner;
            return true;
        }
    }
    return false;
}

void fmpqSetDouble(fmpq_t out, double d) {
    if (d == 0.0) {
        fmpq_zero(out);
        return;
    }
    int exp = 0;
    const double m = std::frexp(d, &exp);
    const long long mant = static_cast<long long>(std::ldexp(m, 53));
    fmpq_set_si(out, mant, 1);
    const int shift = exp - 53;
    if (shift >= 0)
        fmpz_mul_2exp(fmpq_numref(out), fmpq_numref(out), shift);
    else
        fmpz_mul_2exp(fmpq_denref(out), fmpq_denref(out), -shift);
    fmpq_canonicalise(out);
}

// Affine argument A*x + B*y + C with exact rational coefficients.  Only the
// arithmetic forms needed to locate the level sets of gcd's real argument are
// accepted; anything else makes the witness search skip that gcd node.
bool affineExpr(const Expr &e, fmpq_t a, fmpq_t b, fmpq_t c) {
    switch (e.kind) {
    case NodeKind::Number:
        if (!std::isfinite(e.number))
            return false;
        fmpq_zero(a);
        fmpq_zero(b);
        fmpqSetDouble(c, e.number);
        return true;
    case NodeKind::Var:
        if (e.var == Var::X) {
            fmpq_one(a);
            fmpq_zero(b);
            fmpq_zero(c);
            return true;
        }
        if (e.var == Var::Y) {
            fmpq_zero(a);
            fmpq_one(b);
            fmpq_zero(c);
            return true;
        }
        return false;
    case NodeKind::Neg:
        if (!affineExpr(*e.args[0], a, b, c))
            return false;
        fmpq_neg(a, a);
        fmpq_neg(b, b);
        fmpq_neg(c, c);
        return true;
    case NodeKind::Add:
    case NodeKind::Sub: {
        fmpq_t a2, b2, c2;
        fmpq_init(a2);
        fmpq_init(b2);
        fmpq_init(c2);
        bool ok = affineExpr(*e.args[0], a, b, c) &&
                  affineExpr(*e.args[1], a2, b2, c2);
        if (ok) {
            if (e.kind == NodeKind::Add) {
                fmpq_add(a, a, a2);
                fmpq_add(b, b, b2);
                fmpq_add(c, c, c2);
            } else {
                fmpq_sub(a, a, a2);
                fmpq_sub(b, b, b2);
                fmpq_sub(c, c, c2);
            }
        }
        fmpq_clear(a2);
        fmpq_clear(b2);
        fmpq_clear(c2);
        return ok;
    }
    case NodeKind::Mul: {
        fmpq_t a2, b2, c2;
        fmpq_init(a2);
        fmpq_init(b2);
        fmpq_init(c2);
        bool ok = affineExpr(*e.args[0], a, b, c) &&
                  affineExpr(*e.args[1], a2, b2, c2);
        if (ok) {
            const bool c1 = fmpq_is_zero(a) && fmpq_is_zero(b);
            const bool c2is = fmpq_is_zero(a2) && fmpq_is_zero(b2);
            if (c1) {
                fmpq_mul(a, a2, c);
                fmpq_mul(b, b2, c);
                fmpq_mul(c, c2, c);
            } else if (c2is) {
                fmpq_mul(a, a, c2);
                fmpq_mul(b, b, c2);
                fmpq_mul(c, c, c2);
            } else {
                ok = false;
            }
        }
        fmpq_clear(a2);
        fmpq_clear(b2);
        fmpq_clear(c2);
        return ok;
    }
    case NodeKind::Div: {
        fmpq_t a2, b2, c2;
        fmpq_init(a2);
        fmpq_init(b2);
        fmpq_init(c2);
        bool ok = affineExpr(*e.args[0], a, b, c) &&
                  affineExpr(*e.args[1], a2, b2, c2);
        if (ok && fmpq_is_zero(a2) && fmpq_is_zero(b2) && !fmpq_is_zero(c2)) {
            fmpq_div(a, a, c2);
            fmpq_div(b, b, c2);
            fmpq_div(c, c, c2);
        } else {
            ok = false;
        }
        fmpq_clear(a2);
        fmpq_clear(b2);
        fmpq_clear(c2);
        return ok;
    }
    default:
        return false;
    }
}

bool fmpqFitsSmall(fmpq_t q) {
    if (!fmpz_fits_si(fmpq_numref(q)) || !fmpz_fits_si(fmpq_denref(q)))
        return false;
    const long long n = fmpz_get_si(fmpq_numref(q));
    const long long d = fmpz_get_si(fmpq_denref(q));
    return std::llabs(n) <= 1000000 && d <= 1000000;
}

bool fmpqToLL(fmpq_t q, long long &n, long long &d) {
    if (!fmpz_fits_si(fmpq_numref(q)) || !fmpz_fits_si(fmpq_denref(q)))
        return false;
    n = static_cast<long long>(fmpz_get_si(fmpq_numref(q)));
    d = static_cast<long long>(fmpz_get_si(fmpq_denref(q)));
    return d > 0;
}

bool fmpqInBox(fmpq_t x, fmpq_t y, const Box &b) {
    fmpq_t t;
    fmpq_init(t);
    auto cmp = [&](fmpq_t q, double v) {
        fmpqSetDouble(t, v);
        return fmpq_cmp(q, t);
    };
    const bool ok = cmp(x, b.x0) >= 0 && cmp(x, b.x1) <= 0 &&
                    cmp(y, b.y0) >= 0 && cmp(y, b.y1) <= 0;
    fmpq_clear(t);
    return ok;
}

// A rational with denominator 2^20 near a fraction of [lo, hi].  Small
// denominators keep the exact fmpq coordinates convertible to the int64 API.
bool dyadicSample(double lo, double hi, double frac, long long &num,
                  long long &den) {
    constexpr long long kDen = 1LL << 20;
    if (!(lo <= hi))
        return false;
    const double loN = std::ceil(lo * double(kDen) - 1e-9);
    const double hiN = std::floor(hi * double(kDen) + 1e-9);
    if (!(loN <= hiN) || std::abs(loN) > 1e12 || std::abs(hiN) > 1e12)
        return false;
    long long n = static_cast<long long>(
        std::llround((lo + frac * (hi - lo)) * double(kDen)));
    if (n < static_cast<long long>(loN))
        n = static_cast<long long>(loN);
    if (n > static_cast<long long>(hiN))
        n = static_cast<long long>(hiN);
    num = n;
    den = kDen;
    return true;
}

// Conservative outward conversion of an Arb ball to double endpoints.  Used
// only to decide whether a parameter range can meet the viewport and to mark
// an uncertain pixel box; all membership decisions themselves remain in Arb.
double arbLowDouble(const arb_t v) {
    arf_t lo, hi;
    arf_init(lo);
    arf_init(hi);
    arb_get_interval_arf(lo, hi, v, 64);
    const double out = arf_get_d(lo, ARF_RND_DOWN);
    arf_clear(lo);
    arf_clear(hi);
    return out;
}

double arbHighDouble(const arb_t v) {
    arf_t lo, hi;
    arf_init(lo);
    arf_init(hi);
    arb_get_interval_arf(lo, hi, v, 64);
    const double out = arf_get_d(hi, ARF_RND_UP);
    arf_clear(lo);
    arf_clear(hi);
    return out;
}

#if defined(__x86_64__) || defined(__i386__)
// Cycle counter for the optional GQ_EVAL_STATS breakdown.  It is only read
// when the statistics are switched on, so a normal render pays nothing.
inline unsigned long long rdtscNow() { return __builtin_ia32_rdtsc(); }
#else
inline unsigned long long rdtscNow() { return 0; }
#endif

// Pixel verdicts are combined with true dominating uncertain and uncertain
// dominating false.  Sequential rendering writes directly; the frontier
// workers in runBoxesParallel() share the same buffer and use relaxed atomic
// RMWs so overlapping pixel ranges at sub-pixel box boundaries cannot race.
struct StateBuffer {
    std::vector<unsigned char> owned;
    std::vector<unsigned char> *shared = nullptr;

    void bind(std::vector<unsigned char> &external) {
        shared = &external;
    }
    bool isShared() const { return shared != nullptr; }
    std::vector<unsigned char> &vec() { return shared ? *shared : owned; }
    const std::vector<unsigned char> &vec() const {
        return shared ? *shared : owned;
    }
    void assign(size_t n, unsigned char value) { vec().assign(n, value); }
    void resize(size_t n) { vec().resize(n); }
    size_t size() const { return vec().size(); }
    unsigned char *data() { return vec().data(); }
    const unsigned char *data() const { return vec().data(); }
    unsigned char &operator[](size_t i) { return vec()[i]; }
    const unsigned char &operator[](size_t i) const { return vec()[i]; }
    auto begin() { return vec().begin(); }
    auto end() { return vec().end(); }
    auto begin() const { return vec().begin(); }
    auto end() const { return vec().end(); }
};

struct RenderTaskBox {
    Box box;
    int depth = 0;
};

struct ParallelBoxQueue {
    std::mutex mutex;
    std::condition_variable cv;
    std::deque<RenderTaskBox> tasks;
    int active = 0;
    bool finished = false;

    void push(const RenderTaskBox &task) {
        tasks.push_back(task);
    }
    bool pop(RenderTaskBox &out) {
        std::unique_lock<std::mutex> lock(mutex);
        cv.wait(lock, [this] { return !tasks.empty() || finished; });
        if (tasks.empty())
            return false;
        out = tasks.front();
        tasks.pop_front();
        ++active;
        return true;
    }
    void complete() {
        std::lock_guard<std::mutex> lock(mutex);
        --active;
        if (active == 0 && tasks.empty()) {
            finished = true;
            cv.notify_all();
        }
    }
};

// ROADMAP P1-6: previous-frame seeding.  The leaves of one frame partition the
// view that produced them, so clipping that partition to a contained view still
// partitions it.  A proven verdict transfers to every sub-box (a proof on a box
// is a proof on each of its points) and an undecided leaf is simply refined
// again, so a seeded render produces the same verdicts as one from scratch
// while skipping every evaluation above the old leaves.
Box clipToView(const Box &b, double x0, double x1, double y0, double y1) {
    return Box{std::max(b.x0, x0), std::min(b.x1, x1), std::max(b.y0, y0),
               std::min(b.y1, y1)};
}

struct SeedSet {
    std::vector<Box> decided; // proven true: fill without evaluating
    std::vector<Box> pending; // still undecided: refine again
};

// GQ_NO_FAST_EVAL disables every double-interval pre-pass; the regression
// tests compare the two paths pixel for pixel.
bool fastEvalDisabled() {
    static const bool v = []() {
        const char *e = std::getenv("GQ_NO_FAST_EVAL");
        return e && *e && std::string(e) != "0";
    }();
    return v;
}

// Step functions (floor, mod, sign, ...) jump on lines or grids, so the zero
// set of a relation built from them is not a set of smooth branches.  The
// curve tracer refines every cell that straddles a jump all the way to its
// depth cap and then reports grey, while the ordinary subdivision renderer
// decides those boxes directly (the interval enclosure is exact inside each
// piece).  Send such equalities to the subdivision renderer.
bool exprHasStepDiscontinuity(const Expr &e) {
    switch (e.kind) {
    case NodeKind::Floor: case NodeKind::Ceil: case NodeKind::Round:
    case NodeKind::RoundDown: case NodeKind::Trunc: case NodeKind::Sign:
    case NodeKind::Mod: case NodeKind::If: case NodeKind::Gcd:
    case NodeKind::Lcm: case NodeKind::MultiInv: case NodeKind::Set:
    case NodeKind::Param:
        return true;
    default:
        break;
    }
    for (const auto &a : e.args)
        if (a && exprHasStepDiscontinuity(*a))
            return true;
    return false;
}

struct Renderer {
    const Relation &rel;
    const RenderOptions &opt;
    int w = 0, h = 0;
    double xmin = 0.0, xmax = 0.0, ymin = 0.0, ymax = 0.0;
    double dx = 0.0, dy = 0.0;
    double topY = 0.0; // world y of the top row of this renderer's strip
    int maxDepth = 16;
    bool curveUncertain = false;
    bool leafRefine = true;
    bool keepState = false;
    bool keepLeaves = false;
    std::vector<Box> pixelLeafBoxes;
    bool usesGcd = false;
    // An And-rooted relation that contains an equality conjunct (binary
    // naturals/primes, decimal digits, ...) has a one-dimensional zero set.
    // The 2-D quadtree cannot prove branches whose arguments are
    // discontinuous (mod, floor, gcd), so a leaf that stays Unknown must be
    // reported uncertain instead of being dropped as if proven false.
    bool hasEqConjunct = false;
    // The progressive frontier is classified by several threads at once, so
    // the counters and flags below are atomic.
    std::atomic<int> maxDepthSeen{0};
    std::atomic<bool> sawDepthCap{false};
    std::atomic<bool> wasCancelled{false};
    StateBuffer state; // 0=false, 1=true, 2=uncertain
    // Equality relations are drawn as geometric curves with a fixed-width
    // stroke.  `coverage` holds the per-pixel stroke coverage (0..1); `state`
    // records whether the pixel was touched (true) or left unresolved.
    bool curveMode = false;
    // Refinement limit for the geometric curve tracer.  The complete renderer
    // uses the full depth; progressive stages raise it as the preview settles.
    int curveRefineDepth = 8;
    std::vector<float> coverage;
    std::atomic<unsigned long long> evalCount{0};
    std::atomic<bool> timedOut{false};
    bool noDeadline = false;
    Clock::time_point start;
    Clock::time_point deadline;
    std::vector<Box> resolvedTrue;
    std::vector<Box> resolvedUncertain;
    // Leaf verdicts are recorded by pixel index.  The complete renderer
    // marks the pixel that holds the witness point; a box-level verdict
    // would fill the box's *rounded* pixel range instead, which can be one
    // pixel wider than what was proven.
    struct LeafPixel {
        int x = 0;
        int y = 0;
    };
    std::vector<LeafPixel> resolvedTruePixels;
    std::vector<LeafPixel> resolvedUncertainPixels;
    std::vector<Box> frontier;
    // Cached (left - right) of the equality the IVT test looks at: one
    // expression evaluation per sample point instead of two.
    std::map<const Expr *, std::shared_ptr<Expr>> ivtDiffs;
    // Point-sign memo for the IVT grid.  Neighbouring leaf boxes share
    // corners and edge midpoints, so the same (x, y, expression) point is
    // asked for several times per render.  A hit is a proof reuse: the sign
    // of an expression at a point depends only on the point.
    struct SignSlot {
        const Expr *expr = nullptr;
        double x = 0.0, y = 0.0;
        signed char sign = 0;
        bool ok = false;
    };
    std::vector<SignSlot> signCache;

    int startDepth = 0;

    Renderer(const Relation &r, const RenderOptions &o, int depth0 = 0,
             std::vector<unsigned char> *sharedState = nullptr)
        : rel(r), opt(o) {
        w = o.width;
        xmin = o.xmin; xmax = o.xmax;
        dx = (xmax - xmin) / w;
        h = o.height;
        ymin = o.ymin; ymax = o.ymax;
        dy = (ymax - ymin) / h;
        topY = ymax;
        startDepth = depth0;
        maxDepth = o.max_depth > 0 ? o.max_depth : 16;
        curveUncertain = o.curve_pixels_uncertain;
        usesGcd = exprUsesGcd(rel.root.get());
        hasEqConjunct = rel.root && rel.root->kind == NodeKind::And &&
                        hasEqualityConjunct(*rel.root);
        curveMode = isEqualityCurveRelation();
        if (const char *env = std::getenv("GQ_COMPAT_COLORS"))
            if (*env && std::string(env) != "0")
                curveUncertain = true;
        leafRefine = o.leaf_refine;
        keepState = o.keep_state;
        keepLeaves = o.keep_leaves && o.antialias <= 1;
        if (const char *env = std::getenv("GQ_LEAF_REFINE"))
            if (*env && std::string(env) != "0")
                leafRefine = true;
        if (const char *env = std::getenv("GQ_NO_LEAF_REFINE"))
            if (*env && std::string(env) != "0")
                leafRefine = false;
        if (sharedState)
            state.bind(*sharedState);
        else
            state.assign(size_t(w) * size_t(h), 0);
        start = Clock::now();
        if (o.deadline.time_since_epoch().count() != 0) {
            noDeadline = false;
            deadline = o.deadline;
        } else if (o.timeout_ms < 0) {
            noDeadline = true;
            deadline = start;
        } else {
            const int ms = o.timeout_ms > 0 ? o.timeout_ms : 4000;
            deadline = start + std::chrono::milliseconds(ms);
        }
    }

    // P1-6: seed this render from the previous frame's leaves.  Returns false
    // when there is nothing to reuse: no leaves, a view that is not contained
    // in the previous one, an equality-curve render or a supersampled render
    // (whose verdicts are in other coordinates).
    bool buildSeeds(const Box &root, SeedSet &out) const {
        out.decided.clear();
        out.pending.clear();
        if (!opt.previous_leaves || opt.previous_leaves->empty() ||
            opt.antialias > 1 || curveMode)
            return false;
        const Box &ov = opt.previous_view;
        if (!(root.x0 >= ov.x0 && root.x1 <= ov.x1 && root.y0 >= ov.y0 &&
              root.y1 <= ov.y1))
            return false;
        for (const PrevLeaf &L : *opt.previous_leaves) {
            const Box b = clipToView(L.box, root.x0, root.x1, root.y0, root.y1);
            if (!(b.x0 < b.x1 && b.y0 < b.y1))
                continue;
            if (L.verdict == 1)
                out.decided.push_back(b);
            else if (L.verdict == 2)
                out.pending.push_back(expandToPixel(b));
            // verdict 0: a decided-false region is already false in a fresh
            // state buffer, so it needs no work.
        }
        return true;
    }

    // A pending seed that lies inside one output pixel is widened to that
    // pixel so its leaf test samples the same cell a render from scratch
    // would.  Sound: the pixel box is inside this view, and a witness point
    // anywhere in the pixel still proves the pixel contains a solution.
    Box expandToPixel(const Box &b) const {
        int px0 = 0, px1 = 0, py0 = 0, py1 = 0;
        pixelRange(b, px0, px1, py0, py1);
        if (px1 - px0 != 1 || py1 - py0 != 1)
            return b;
        return Box{xmin + px0 * dx, xmin + px1 * dx, topY - py1 * dy,
                   topY - py0 * dy};
    }

    bool expired() const {
        return !noDeadline && Clock::now() >= deadline;
    }

    void evalCheck() {
        if ((evalCount & 0x1Fu) != 0)
            return;
        if (expired())
            timedOut = true;
        else if (opt.cancelled && opt.cancelled())
            wasCancelled = true;
    }

    // GQ_RENDER_STATS / GQ_EVAL_STATS breakdown.  The progressive frontier
    // classifies boxes on several threads at once, so every counter is
    // atomic; they are only read after the workers have been joined.
    std::atomic<long long> fastCount{0}, arbCount{0}, escalateCount{0};
    std::atomic<long long> fastTrue{0}, fastFalse{0}, arbTrue{0}, arbFalse{0},
        arbUnknown{0};
    std::atomic<long long> fastSign{0}, arbSign{0};
    std::atomic<long long> fastStraddle{0};
    std::atomic<unsigned long long> cycFast{0}, cycArb{0};
    std::atomic<unsigned long long> cycPred{0}, cycArbPred{0};
    std::atomic<unsigned long long> cycStraddle{0};
    const bool stats = []() {
        const char *v = std::getenv("GQ_EVAL_STATS");
        return v && *v && std::string(v) != "0";
    }();

    Tri evalPredicate(const Box &b) {
        ++evalCount;
        evalCheck();
        // Decide the domain constraints first: outside them the relation is
        // undefined, and where they all hold the original (uncleared,
        // unguarded) form is evaluated instead of the cleared one, which is
        // tighter near a pole.
        bool domainAll = true;
        for (const auto &p : rel.domainPredicates) {
            Tri d = evalBoolFast(*p, b);
            if (d == Tri::Unknown)
                d = evalBool(*p, b);
            if (d == Tri::False)
                return Tri::False;
            if (d != Tri::True)
                domainAll = false;
        }
        const Expr &root =
            (domainAll && rel.originalRoot) ? *rel.originalRoot : *rel.root;
        const auto withDomain = [domainAll](Tri t) {
            if (t == Tri::True && !domainAll)
                return Tri::Unknown;
            return t;
        };
        // Double-precision interval pre-pass: decides the easy boxes at a
        // fraction of Arb's cost.  Anything it cannot prove falls through to
        // the rigorous evaluator, so the verdict is always sound.  The
        // GQ_NO_FAST_EVAL switch exists for the regression tests, which
        // compare the two paths pixel for pixel.
        if (!fastEvalDisabled()) {
            const unsigned long long t1 = stats ? rdtscNow() : 0;
            const Tri fast = evalBoolFast(root, b);
            if (stats) cycPred += rdtscNow() - t1;
            if (fast != Tri::Unknown) {
                ++fastCount;
                if (fast == Tri::True) ++fastTrue; else ++fastFalse;
                return withDomain(fast);
            }
            // The box provably contains both a satisfying and a failing
            // point, so no sound evaluator can decide it: skip the Arb
            // fallback, which would only spend 80-bit arithmetic to reach
            // the same Unknown.  Boxes without such witnesses still fall
            // through, so nothing that Arb could prove is lost.
            const unsigned long long t3 = stats ? rdtscNow() : 0;
            const bool straddles = evalStraddlesFast(root, b);
            if (stats) cycStraddle += rdtscNow() - t3;
            if (straddles) {
                ++fastStraddle;
                return withDomain(Tri::Unknown);
            }
        }
        ++arbCount;
        const unsigned long long t2 = stats ? rdtscNow() : 0;
        const Tri t = evalBool(root, b);
        if (stats) cycArbPred += rdtscNow() - t2;
        if (t == Tri::True) ++arbTrue; else if (t == Tri::False) ++arbFalse; else ++arbUnknown;
        return withDomain(t);
    }

    // Curve extraction compares cell verdicts across a grid.  Keep every
    // cell decision on the rigorous evaluator: the optional fast pre-pass is
    // allowed to prove some cells sooner, which would make the retained
    // uncertain fringe (and therefore the image) depend on the switch.
    Tri evalCurvePredicate(const Box &b) {
        ++evalCount;
        evalCheck();
        ++arbCount;
        const unsigned long long t0 = stats ? rdtscNow() : 0;
        // A cleared equality is only equivalent to the original relation on
        // the domain of the original denominators.  Intersect it with those
        // nonzero constraints before using it for coverage or curve tracing.
        // Where every constraint is proven on this box the original form is
        // evaluated instead: near a pole the cleared polynomial can have a
        // residual too small for the interval evaluator to separate from
        // zero (e.g. sin(x) - y*x near x = 0).
        bool domainAll = true;
        Tri t = Tri::Unknown;
        bool decided = false;
        for (const auto &p : rel.domainPredicates) {
            const Tri d = evalBool(*p, b);
            if (d == Tri::False) {
                t = Tri::False;
                decided = true;
                break;
            }
            if (d != Tri::True)
                domainAll = false;
        }
        if (!decided) {
            // The cleared form is the one the curve tracer is defined on.  It
            // is evaluated on every box (the domain predicates above guard
            // the cleared denominators) and the original form is tried as
            // well when it is defined on the whole box: for some expressions
            // the original form is the tighter one, for others (sin(x)/x near
            // the pole) the cleared form is, through the mean-value form.
            t = evalBool(*rel.root, b);
            if (!domainAll && t == Tri::True)
                t = Tri::Unknown;
            if (t == Tri::Unknown && domainAll && rel.originalRoot) {
                const Tri o = evalBool(*rel.originalRoot, b);
                if (o != Tri::Unknown)
                    t = o;
            }
        }
        if (stats) cycArbPred += rdtscNow() - t0;
        if (t == Tri::True) ++arbTrue;
        else if (t == Tri::False) ++arbFalse;
        else ++arbUnknown;
        return t;
    }

    void pixelRange(const Box &b, int &px0, int &px1, int &py0, int &py1) const {
        auto clampI = [](int v, int lo, int hi) {
            return std::max(lo, std::min(hi, v));
        };
        const int a = int(std::floor((b.x0 - xmin) / dx));
        const int c = int(std::ceil((b.x1 - xmin) / dx));
        px0 = clampI(a, 0, w - 1);
        px1 = clampI(c, 0, w);
        if (px1 <= px0) px1 = std::min(w, px0 + 1);
        const int d = int(std::floor((topY - b.y1) / dy));
        const int e = int(std::ceil((topY - b.y0) / dy));
        py0 = clampI(d, 0, h - 1);
        py1 = clampI(e, 0, h);
        if (py1 <= py0) py1 = std::min(h, py0 + 1);
    }

    void combineState(size_t index, unsigned char value) {
        if (value == 0)
            return;
        if (!state.isShared()) {
            unsigned char &s = state[index];
            if (value == 1)
                s = 1;
            else if (s != 1)
                s = 2;
            return;
        }
        std::atomic_ref<unsigned char> ref(state[index]);
        unsigned char cur = ref.load(std::memory_order_relaxed);
        for (;;) {
            const unsigned char want =
                value == 1 ? 1 : (cur == 1 ? 1 : 2);
            if (want == cur)
                return;
            if (ref.compare_exchange_weak(cur, want,
                                          std::memory_order_relaxed))
                return;
        }
    }

    void fillRect(const Box &b, unsigned char value) {
        int px0, px1, py0, py1;
        pixelRange(b, px0, px1, py0, py1);
        if (value == 0)
            return;
        for (int y = py0; y < py1; ++y)
            for (int x = px0; x < px1; ++x)
                combineState(size_t(y) * size_t(w) + size_t(x), value);
    }

    void markCenterPixel(const Box &b, unsigned char value) {
        const double cx = 0.5 * (b.x0 + b.x1);
        const double cy = 0.5 * (b.y0 + b.y1);
        int j = int(std::floor((cx - xmin) / dx));
        int i = int(std::floor((topY - cy) / dy));
        j = std::max(0, std::min(w - 1, j));
        i = std::max(0, std::min(h - 1, i));
        combineState(size_t(i) * size_t(w) + size_t(j), value);
    }

    // A quadtree box that crosses a pixel boundary reports a two-pixel
    // pixelRange even when its extent is smaller than one pixel.  Without
    // this extra leaf check such boxes never satisfy onePixel, refine all the
    // way to maxDepth and stay uncertain; horizontal/vertical lines landing
    // exactly on a pixel boundary were the visible symptom.
    bool isLeafBox(const Box &b, int px0, int px1, int py0, int py1) const {
        if (px1 - px0 <= 1 && py1 - py0 <= 1)
            return true;
        return (b.x1 - b.x0) <= dx * 1.01 && (b.y1 - b.y0) <= dy * 1.01;
    }

    // A failed point sample is not a proof that a one-pixel box contains no
    // solution.  A thin curve can pass between every point in the leaf's 3x3
    // grid, especially near a pole or inside a dense family of branches.
    // Only an interval proof that the predicate is False everywhere in the
    // box may decide an equality leaf empty.  Split the leaf a little further
    // (below display resolution) to give the interval test a chance to prove
    // emptiness; if that still does not settle it, report Unknown so callers
    // paint an uncertain pixel instead of silently dropping the curve.
    bool isEqualityCurveRelation() const {
        static const bool noCurve = []() {
            const char *e = std::getenv("GQ_NO_CURVE");
            return e && *e && std::string(e) != "0";
        }();
        if (noCurve)
            return false;
        return rel.root && rel.root->kind == NodeKind::Eq &&
               rel.root->args.size() == 2 && !usesGcd &&
               !exprHasStepDiscontinuity(*rel.root);
    }

    static bool hasEqualityConjunct(const Expr &e) {
        if (e.kind == NodeKind::Eq)
            return true;
        if (e.kind == NodeKind::And) {
            for (const auto &a : e.args)
                if (a && hasEqualityConjunct(*a))
                    return true;
        }
        return false;
    }

    enum class LeafProof { Empty, Solution, Unknown };

    // Decide a leaf of an equality conjunction by splitting it a few levels:
    // a sub-box can be proven to contain a solution by IVT or a point sample
    // even when the whole pixel straddles a domain boundary (the reference
    // form x=y && abs(x)<=1 && abs(y)<=1 leaves its edge pixels ambiguous at
    // pixel resolution).  Nothing is ever called empty without a proof.
    LeafProof proveLeafConjunct(const Box &b, int extraDepth) {
        if (timedOut || wasCancelled)
            return LeafProof::Unknown;
        const Tri t = evalPredicate(b);
        if (t == Tri::False)
            return LeafProof::Empty;
        bool undecided = false;
        double wx = 0.0, wy = 0.0;
        if (sampleLeafEscalated(b, undecided, wx, wy))
            return LeafProof::Solution;
        if (undecided)
            return LeafProof::Unknown;
        // A domain-boundary corner (abs(x)<=1 at x=1) can be the only
        // witness inside a pixel; the centre/quarter samples miss it.
        const double xs[2] = {b.x0, b.x1};
        const double ys[2] = {b.y0, b.y1};
        for (int i = 0; i < 2; ++i)
            for (int j = 0; j < 2; ++j)
                if (samplePoint(xs[j], ys[i]) == Tri::True)
                    return LeafProof::Solution;
        if (extraDepth <= 0)
            return LeafProof::Unknown;
        const double xm = 0.5 * (b.x0 + b.x1);
        const double ym = 0.5 * (b.y0 + b.y1);
        if (xm == b.x0 || xm == b.x1 || ym == b.y0 || ym == b.y1)
            return LeafProof::Unknown;
        bool unknown = false;
        const Box children[4] = {
            {b.x0, xm, b.y0, ym}, {xm, b.x1, b.y0, ym},
            {b.x0, xm, ym, b.y1}, {xm, b.x1, ym, b.y1},
        };
        for (const Box &c : children) {
            const LeafProof p = proveLeafConjunct(c, extraDepth - 1);
            if (p == LeafProof::Solution)
                return p;
            if (p == LeafProof::Unknown)
                unknown = true;
        }
        return unknown ? LeafProof::Unknown : LeafProof::Empty;
    }

    LeafProof proveLeaf(const Box &b, int extraDepth) {
        if (timedOut || wasCancelled)
            return LeafProof::Unknown;
        const Tri t = evalCurvePredicate(b);
        if (t == Tri::False)
            return LeafProof::Empty;
        if (t == Tri::True)
            return LeafProof::Solution;
        bool undecided = false;
        double wx = 0.0, wy = 0.0;
        if (sampleLeafEscalated(b, undecided, wx, wy))
            return LeafProof::Solution;
        if (undecided)
            return LeafProof::Unknown;
        // A box that crosses an undefined domain (negative-base powers with a
        // variable exponent, inverse-function guards, poles) keeps the
        // historical "no real value here" convention: the point samples
        // above are the last word.  Only on boxes where the relation is
        // continuous does a sample miss mean "not proven empty" rather than
        // "empty".
        if (!exprContinuousOnBox(*rel.root, b))
            return LeafProof::Empty;
        if (extraDepth <= 0)
            return LeafProof::Unknown;
        const double xm = 0.5 * (b.x0 + b.x1);
        const double ym = 0.5 * (b.y0 + b.y1);
        if (xm == b.x0 || xm == b.x1 || ym == b.y0 || ym == b.y1)
            return LeafProof::Unknown;
        bool unknown = false;
        const Box children[4] = {
            {b.x0, xm, b.y0, ym}, {xm, b.x1, b.y0, ym},
            {b.x0, xm, ym, b.y1}, {xm, b.x1, ym, b.y1},
        };
        for (const Box &c : children) {
            const LeafProof p = proveLeaf(c, extraDepth - 1);
            if (p == LeafProof::Solution)
                return p;
            if (p == LeafProof::Unknown)
                unknown = true;
        }
        return unknown ? LeafProof::Unknown : LeafProof::Empty;
    }

    // ---- geometric equality curves -------------------------------------
    // Equality predicates have a one-dimensional zero set.  Point-sampling
    // pixels and hoping one of the samples lands on that set is the source
    // of dashes and moire in dense regions.  Instead evaluate the sign on a
    // grid, refine every grid cell whose interval enclosure still overlaps
    // zero but whose corners agree, and connect edge crossings with marching
    // squares.  The resulting segments are stroked with a fixed-width,
    // antialiased line, so line weight does not depend on the supersampling
    // factor and continuity does not depend on a point hitting the curve.
    int curveRawSign(double x, double y, bool *ok) {
        const Expr &diff = equalityDiff(*rel.root);
        bool localOk = true;
        const int s = pointSignCached(diff, x, y, &localOk);
        if (ok)
            *ok = localOk;
        if (!localOk)
            return 2;
        return s < 0 ? -1 : (s > 0 ? 1 : 0);
    }

    bool curveContinuous(const Box &b) const {
        if (!rel.root || rel.root->kind != NodeKind::Eq ||
            rel.root->args.size() != 2)
            return false;
        return exprContinuousOnBox(*rel.root->args[0], b) &&
               exprContinuousOnBox(*rel.root->args[1], b);
    }

    void markCurveUncertainBox(const Box &b, const char *why = "?") {
        if (std::getenv("GQ_DEBUG_POLE"))
            std::fprintf(stderr,
                         "uncertain box x=[%.9g,%.9g] y=[%.9g,%.9g] why=%s\n",
                         b.x0, b.x1, b.y0, b.y1, why);
        int px0, px1, py0, py1;
        pixelRange(b, px0, px1, py0, py1);
        for (int y = py0; y < py1; ++y) {
            unsigned char *row = state.data() + size_t(y) * size_t(w);
            for (int x = px0; x < px1; ++x)
                if (row[x] != 1)
                    row[x] = 2;
        }
    }

    void fillCurveTrueBox(const Box &b) {
        int px0, px1, py0, py1;
        pixelRange(b, px0, px1, py0, py1);
        const unsigned char found = curveUncertain ? 2 : 1;
        for (int y = py0; y < py1; ++y) {
            for (int x = px0; x < px1; ++x) {
                const size_t p = size_t(y) * size_t(w) + size_t(x);
                coverage[p] = 1.0f;
                state[p] = found;
            }
        }
    }

    // A traced segment only exists on the original relation's domain.  The
    // cell-wide predicate settles the common case; where the cell straddles
    // a cleared pole, check points along the segment.  When neither the cell
    // nor any point is decided, report ambiguity so the caller can refine the
    // cell instead of rejecting a branch that merely runs close to a pole.
    bool curveSegmentOnDomain(const Box &cell,
                              double ax, double ay,
                              double bx, double by, bool &ambiguous) const {
        ambiguous = false;
        if (rel.domainPredicates.empty())
            return true;
        // Every denominator is nonzero over the whole cell: use the segment.
        bool allCellTrue = true;
        for (const auto &p : rel.domainPredicates) {
            // The double-interval pre-pass decides almost every cell and
            // point without Arb.  Anything it leaves open is retried by the
            // rigorous evaluator rather than guessed.
            Tri d = evalBoolFast(*p, cell);
            if (d == Tri::Unknown)
                d = evalBool(*p, cell);
            if (d == Tri::False)
                return false;
            if (d != Tri::True) {
                allCellTrue = false;
            }
        }
        if (allCellTrue)
            return true;
        // A genuine branch can cross a pole at a single point; rejecting the
        // whole pixel segment around that point leaves multi-pixel gaps in a
        // dense family.  Accept the segment when at least one point on it is
        // provably in every denominator's nonzero domain.  The probe box is
        // widened by the bisection error so a spurious segment lying on the
        // pole cannot be certified by a rounding offset.  A segment that lies
        // entirely on the pole has no valid probe and is dropped.
        // The crossings were placed inside this cell by a 12-step
        // bisection: their absolute error is cell / 4096, not image pixel /
        // 4096.  Scaling the probe padding by the cell keeps the interval
        // tight enough to certify branches that run very close to a pole; a
        // whole-pixel padding rejected those as "possibly zero".
        const double padx = (cell.x1 - cell.x0) / 2048.0;
        const double pady = (cell.y1 - cell.y0) / 2048.0;
        for (int k = 1; k <= 7; ++k) {
            const double t = double(k) / 8.0;
            const double x = ax + (bx - ax) * t;
            const double y = ay + (by - ay) * t;
            const Box q{x - padx, x + padx, y - pady, y + pady};
            bool valid = true;
            for (const auto &p : rel.domainPredicates) {
                Tri at = evalBoolFast(*p, q);
                if (at == Tri::Unknown)
                    at = evalBool(*p, q);
                if (at != Tri::True) {
                    valid = false;
                    break;
                }
            }
            if (valid)
                return true;
        }
        ambiguous = true;
        return false;
    }

    void addCurveSegment(double ax, double ay, double bx, double by) {
        const double u0 = (ax - xmin) / dx;
        const double v0 = (topY - ay) / dy;
        const double u1 = (bx - xmin) / dx;
        const double v1 = (topY - by) / dy;
        const double sw = std::max(0.25, opt.curve_stroke_width);
        const double radius = 0.5 * sw;
        const double reach = radius + 0.5;
        const int c0 = std::max(0, int(std::floor(std::min(u0, u1) - reach)));
        const int c1 = std::min(w, int(std::ceil(std::max(u0, u1) + reach)) + 1);
        const int r0 = std::max(0, int(std::floor(std::min(v0, v1) - reach)));
        const int r1 = std::min(h, int(std::ceil(std::max(v0, v1) + reach)) + 1);
        const double sx = u1 - u0;
        const double sy = v1 - v0;
        const double len2 = sx * sx + sy * sy;
        const unsigned char found = curveUncertain ? 2 : 1;
        for (int row = r0; row < r1; ++row) {
            const double py = double(row) + 0.5;
            for (int col = c0; col < c1; ++col) {
                const double px = double(col) + 0.5;
                double t = 0.0;
                if (len2 > 0.0)
                    t = std::clamp(((px - u0) * sx + (py - v0) * sy) / len2,
                                   0.0, 1.0);
                const double qx = u0 + t * sx;
                const double qy = v0 + t * sy;
                const double d = std::hypot(px - qx, py - qy);
                const double cov = std::clamp(radius + 0.5 - d, 0.0, 1.0);
                if (cov <= 0.0)
                    continue;
                const size_t p = size_t(row) * size_t(w) + size_t(col);
                if (cov > coverage[p])
                    coverage[p] = float(cov);
                state[p] = found;
            }
        }
    }

    // Locate a sign change on one cell edge.  The cell is already known to be
    // continuous; bisection supplies the crossing to well below one pixel
    // without trusting a linear interpolation of two sign bits.
    bool curveEdgeCrossing(double x0, double y0, int s0, double x1, double y1,
                           int s1, double &ox, double &oy) {
        if (s0 == 2 || s1 == 2)
            return false;
        const bool pos0 = s0 >= 0;
        const bool pos1 = s1 >= 0;
        if (pos0 == pos1)
            return false;
        if (s0 == 0) {
            ox = x0;
            oy = y0;
            return true;
        }
        if (s1 == 0) {
            ox = x1;
            oy = y1;
            return true;
        }
        // Twelve bisections leave a bracket about 1/4096 of the original
        // cell wide.  Pole-adjacent branches can be much closer than one
        // pixel, so five steps were not accurate enough to tell a genuine
        // branch from a spurious zero-denominator one without rejecting both.
        for (int i = 0; i < 12; ++i) {
            const double mx = 0.5 * (x0 + x1);
            const double my = 0.5 * (y0 + y1);
            bool ok = true;
            const int sm = curveRawSign(mx, my, &ok);
            if (!ok || sm == 2)
                return false;
            if (sm == 0) {
                ox = mx;
                oy = my;
                return true;
            }
            if ((sm >= 0) == pos0) {
                x0 = mx;
                y0 = my;
            } else {
                x1 = mx;
                y1 = my;
            }
        }
        ox = 0.5 * (x0 + x1);
        oy = 0.5 * (y0 + y1);
        return true;
    }

    void splitCurveCell(const Box &b, int depthLeft) {
        if (timedOut || wasCancelled)
            return;
        if (depthLeft <= 0) {
            // A cell that reached the refinement limit while a denominator
            // is still not proven nonzero is dropped rather than painted as
            // an uncertain band.  An undefined pole is not a branch and a
            // grey stripe along it would read as one; every genuine branch
            // that is resolvable away from the pole has already been refined
            // or emitted.  This also suppresses even-multiplicity spurious
            // components such as x^2 = 0 on x = 0.
            if (!rel.domainPredicates.empty()) {
                bool domainTrue = true;
                for (const auto &p : rel.domainPredicates) {
                    Tri d = evalBoolFast(*p, b);
                    if (d == Tri::Unknown)
                        d = evalBool(*p, b);
                    if (d != Tri::True) {
                        domainTrue = false;
                        break;
                    }
                }
                if (!domainTrue)
                    return;
            }
            markCurveUncertainBox(b, "depth");
            return;
        }
        const double xm = 0.5 * (b.x0 + b.x1);
        const double ym = 0.5 * (b.y0 + b.y1);
        if (xm == b.x0 || xm == b.x1 || ym == b.y0 || ym == b.y1) {
            markCurveUncertainBox(b, "unsplittable");
            return;
        }
        const Box children[4] = {
            {b.x0, xm, b.y0, ym}, {xm, b.x1, b.y0, ym},
            {b.x0, xm, ym, b.y1}, {xm, b.x1, ym, b.y1},
        };
        for (const Box &c : children)
            traceCurveCell(c, depthLeft - 1, nullptr);
    }

    void traceCurveCell(const Box &b, int depthLeft, const int *rawIn) {
        if (timedOut || wasCancelled)
            return;
        int raw[4];
        if (rawIn != nullptr) {
            std::memcpy(raw, rawIn, sizeof(raw));
        } else {
            raw[0] = curveRawSign(b.x0, b.y0, nullptr);
            raw[1] = curveRawSign(b.x1, b.y0, nullptr);
            raw[2] = curveRawSign(b.x1, b.y1, nullptr);
            raw[3] = curveRawSign(b.x0, b.y1, nullptr);
        }
        bool unknown = false;
        for (int i = 0; i < 4; ++i)
            if (raw[i] == 2)
                unknown = true;
        if (unknown) {
            // An undefined/undecidable corner does not itself mean there
            // is a curve here.  A domain-guarded expression (arcsin outside
            // [-1,1], x^x for x<0, an involution rewritten with 0/0) is
            // definitely False over its undefined corners.  Ask the interval
            // predicate first so empty domain regions do not turn into grey
            // unresolved patches.
            const Tri t = evalCurvePredicate(b);
            if (t == Tri::False)
                return;
            if (t == Tri::True) {
                fillCurveTrueBox(b);
                return;
            }
            if (!curveContinuous(b))
                return;
            splitCurveCell(b, depthLeft);
            return;
        }
        int sgn[4];
        for (int i = 0; i < 4; ++i)
            sgn[i] = raw[i] >= 0 ? 1 : -1;
        const bool same = sgn[0] == sgn[1] && sgn[1] == sgn[2] &&
                          sgn[2] == sgn[3];
        if (same) {
            const Tri t = evalCurvePredicate(b);
            if (t == Tri::False)
                return;
            if (t == Tri::True) {
                fillCurveTrueBox(b);
                return;
            }
            splitCurveCell(b, depthLeft);
            return;
        }
        if (!curveContinuous(b)) {
            splitCurveCell(b, depthLeft);
            return;
        }
        const double xs[4] = {b.x0, b.x1, b.x1, b.x0};
        const double ys[4] = {b.y0, b.y0, b.y1, b.y1};
        double px[4], py[4];
        int np = 0;
        for (int e = 0; e < 4; ++e) {
            const int f = (e + 1) & 3;
            if (sgn[e] == sgn[f])
                continue;
            double ox = 0.0, oy = 0.0;
            if (!curveEdgeCrossing(xs[e], ys[e], raw[e], xs[f], ys[f], raw[f],
                                   ox, oy)) {
                // A corner that is exactly on the curve, or a precision
                // failure, makes this cell ambiguous.  Refine rather than
                // guessing which edges belong together.
                splitCurveCell(b, depthLeft);
                return;
            }
            px[np] = ox;
            py[np] = oy;
            ++np;
        }
        if (np == 2) {
            bool ambiguous = false;
            if (curveSegmentOnDomain(b, px[0], py[0], px[1], py[1],
                                     ambiguous))
                addCurveSegment(px[0], py[0], px[1], py[1]);
            else if (ambiguous && depthLeft > 0 && !timedOut && !wasCancelled)
                splitCurveCell(b, depthLeft);
            return;
        }
        // Saddle cells (four crossings) need a topology decision; splitting
        // resolves them without guessing.  Anything else is also ambiguous.
        splitCurveCell(b, depthLeft);
    }

    void renderCurveImage() {
        coverage.assign(size_t(w) * size_t(h), 0.0f);
        std::fill(state.begin(), state.end(), 0);
        if (!isEqualityCurveRelation())
            return;
        const int gw = w + 1;
        const int gh = h + 1;
        std::vector<signed char> signs(size_t(gw) * size_t(gh), 2);
        bool aborted = false;
        for (int row = 0; row < gh; ++row) {
            const double y = (row == h) ? ymin : ymax - double(row) * dy;
            for (int col = 0; col < gw; ++col) {
                if (timedOut || wasCancelled ||
                    (opt.cancelled && opt.cancelled())) {
                    if (timedOut || wasCancelled || expired())
                        timedOut = true;
                    else
                        wasCancelled = true;
                    aborted = true;
                    break;
                }
                const double x = (col == w) ? xmax : xmin + double(col) * dx;
                bool ok = true;
                const int s = curveRawSign(x, y, &ok);
                signs[size_t(row) * size_t(gw) + size_t(col)] =
                    ok ? static_cast<signed char>(s) : 2;
            }
            if (aborted)
                break;
        }
        if (aborted) {
            for (size_t i = 0; i < state.size(); ++i)
                if (state[i] != 1)
                    state[i] = 2;
            return;
        }
        // Every cell goes to the interval predicate: a cell whose corners
        // agree can still hide an even number of branches (two branches
        // entering and leaving through the same edge, or an entire
        // high-frequency family).  Skipping cells whose neighbours showed no
        // crossing left blank diagonal swathes in off-axis dense views.
        // Deep enough that cells left ambiguous on the initial output grid
        // can be resolved instead of turning into grey bands.  Refinement is
        // lazy: only cells that stay undecided split, so ordinary regions pay
        // nothing.  The dense test view resolves fully at this depth in a few
        // seconds instead of the 20+ seconds the old AA=3 supersampling took.
        const int kRefine = curveRefineDepth;
        for (int row = 0; row < h; ++row) {
            const double y1 = ymax - double(row) * dy;
            const double y0 = (row + 1 == h) ? ymin : ymax - double(row + 1) * dy;
            for (int col = 0; col < w; ++col) {
                if (timedOut || wasCancelled) {
                    for (int r = row; r < h; ++r) {
                        const int first = (r == row) ? col : 0;
                        for (int c = first; c < w; ++c) {
                            const size_t p = size_t(r) * size_t(w) + size_t(c);
                            if (state[p] != 1)
                                state[p] = 2;
                        }
                    }
                    return;
                }
                const double x0 = (col == 0) ? xmin : xmin + double(col) * dx;
                const double x1 = (col + 1 == w) ? xmax
                                                 : xmin + double(col + 1) * dx;
                const int raw[4] = {
                    signs[size_t(row + 1) * size_t(gw) + size_t(col)],
                    signs[size_t(row + 1) * size_t(gw) + size_t(col + 1)],
                    signs[size_t(row) * size_t(gw) + size_t(col + 1)],
                    signs[size_t(row) * size_t(gw) + size_t(col)],
                };
                traceCurveCell(Box{x0, x1, y0, y1}, kRefine, raw);
            }
        }
    }

    // Render one refinement stage of the geometric curve.  Large images are
    // split into overlapping vertical strips: each strip is an independent
    // Renderer, so the curve segment work runs on all cores while the visible
    // pixels of each strip are copied back once.  The overlap guarantees that
    // a segment traced just outside a strip still strokes its border pixels.
    void renderCurveStage(int kRefine) {
        state.assign(size_t(w) * size_t(h), 0);
        coverage.assign(size_t(w) * size_t(h), 0.0f);
        if (!isEqualityCurveRelation())
            return;
        const unsigned hw = std::thread::hardware_concurrency();
        const bool useThreads = hw >= 2 &&
                                size_t(w) * size_t(h) >= 120u * 120u &&
                                !std::getenv("GQ_SINGLE_THREAD");
        int nthreads = useThreads ? int(std::min<unsigned>(hw, 8)) : 1;
        if (nthreads > 1 && w < nthreads * 16)
            nthreads = std::max(1, w / 16);
        if (nthreads <= 1) {
            curveRefineDepth = kRefine;
            renderCurveImage();
            curveRefineDepth = 8;
            return;
        }
        struct Strip {
            int x0 = 0, x1 = 0;
            bool timedOut = false, wasCancelled = false;
            long long evalCount = 0;
            std::vector<unsigned char> state;
            std::vector<float> coverage;
        };
        const double stroke = std::max(0.25, opt.curve_stroke_width);
        const double radius = 0.5 * stroke;
        // A segment inside one extra cell can still stroke a border pixel.
        const int margin = std::max(1, int(std::ceil(radius + 0.5)) + 1);
        std::vector<Strip> strips(static_cast<size_t>(nthreads));
        std::vector<std::future<void>> jobs;
        jobs.reserve(size_t(nthreads));
        for (int t = 0; t < nthreads; ++t) {
            const int s = w * t / nthreads;
            const int e = w * (t + 1) / nthreads;
            strips[size_t(t)].x0 = s;
            strips[size_t(t)].x1 = e;
            jobs.push_back(std::async(
                std::launch::async,
                [this, t, s, e, margin, kRefine, &strips]() {
                    Strip &out = strips[size_t(t)];
                    const int left = std::min(margin, s);
                    const int right = std::min(margin, w - e);
                    RenderOptions sub = opt;
                    sub.xmin = xmin + double(s - left) * dx;
                    sub.xmax = xmin + double(e + right) * dx;
                    sub.width = (e - s) + left + right;
                    sub.preview_antialias = false;
                    sub.keep_state = false;
                    if (noDeadline) {
                        sub.deadline = Clock::time_point{};
                        sub.timeout_ms = -1;
                    } else {
                        sub.deadline = deadline;
                    }
                    Renderer strip(rel, sub);
                    strip.curveRefineDepth = kRefine;
                    strip.renderCurveImage();
                    out.timedOut = strip.timedOut.load();
                    out.wasCancelled = strip.wasCancelled.load();
                    out.evalCount = strip.evalCount.load();
                    const int groupWidth = e - s;
                    out.state.resize(size_t(groupWidth) * size_t(h));
                    out.coverage.resize(size_t(groupWidth) * size_t(h));
                    for (int y = 0; y < h; ++y) {
                        const size_t src = size_t(y) * size_t(sub.width) +
                                           size_t(left);
                        const size_t dst = size_t(y) * size_t(groupWidth);
                        std::memcpy(out.state.data() + dst,
                                    strip.state.data() + src,
                                    size_t(groupWidth));
                        std::memcpy(out.coverage.data() + dst,
                                    strip.coverage.data() + src,
                                    size_t(groupWidth) * sizeof(float));
                    }
                }));
        }
        for (auto &job : jobs)
            job.get();
        for (const Strip &s : strips) {
            if (s.timedOut) timedOut = true;
            if (s.wasCancelled) wasCancelled = true;
            evalCount += static_cast<unsigned long long>(s.evalCount);
            const int groupWidth = s.x1 - s.x0;
            for (int y = 0; y < h; ++y) {
                const size_t dst = size_t(y) * size_t(w) + size_t(s.x0);
                const size_t src = size_t(y) * size_t(groupWidth);
                std::memcpy(state.data() + dst, s.state.data() + src,
                            size_t(groupWidth));
                std::memcpy(coverage.data() + dst, s.coverage.data() + src,
                            size_t(groupWidth) * sizeof(float));
            }
        }
    }

    // Progressive curve rendering.  The old path drew the complete image in
    // one call and posted nothing until it was finished, so a high-frequency
    // relation looked frozen for minutes.  Each stage now finishes at a
    // higher refinement depth and posts a real frame, so the picture visibly
    // sharpens and the GUI stays responsive.  The chosen depth is bounded by
    // quality: Normal stops after a usable proof pass, High keeps refining
    // further, and Complete is the only tier that always runs to depth 8.
    bool runCurveProgressive(RenderResult &res, double targetPercent,
                             RenderProgressFn progress, void *user) {
        const double target =
            targetPercent > 0.0 ? std::min(100.0, targetPercent) : 100.0;
        int maxK = 8, minK = 8;
        if (target < 100.0 - 1e-12) {
            if (target >= 99.999 - 1e-12) {
                maxK = 5;
                minK = 4;
            } else if (target >= 99.9 - 1e-12) {
                maxK = 4;
                minK = 2;
            } else {
                maxK = 2;
                minK = 0;
            }
        }
        static const int kStages[] = {0, 2, 4, 5, 6, 8};
        bool emitted = false;
        bool targetReached = false;
        for (int stage : kStages) {
            if (stage > maxK)
                continue;
            if (timedOut || wasCancelled)
                break;
            renderCurveStage(stage);
            populateResult(res, timedOut.load(), false);
            const int total = w * h;
            const bool curveStageTimedOut = timedOut.load();
            // The curve tracer has thrashed (dense, non-smooth solution set):
            // hand the remaining work to the general frontier renderer, which
            // decides pixels with the leaf prover instead of leaving them
            // uncertain.
            if (curveStageTimedOut ||
                (stage >= 2 && total > 0 &&
                 res.pixels_uncertain > total / 8)) {
                timedOut = false;
                curveMode = false;
                return runProgressive(res, targetPercent, progress, user);
            }
            const double coverage =
                total > 0 ? 100.0 * double(total - res.pixels_uncertain) /
                                    double(total)
                          : 100.0;
            const bool enough =
                stage >= minK && (res.pixels_uncertain == 0 || coverage >= target);
            if (progress && !progress(res, user)) {
                wasCancelled = true;
                break;
            }
            emitted = true;
            if (enough) {
                if (res.pixels_uncertain > 0)
                    targetReached = true;
                break;
            }
            if (timedOut || wasCancelled)
                break;
        }
        if (!emitted) {
            // Cancellation before the first stage still needs a frame and an
            // honest verdict.
            populateResult(res, timedOut.load(), false);
            if (progress)
                progress(res, user);
        }
        if (timedOut)
            res.stop_reason = StopReason::Timeout;
        else if (wasCancelled)
            res.stop_reason = StopReason::Cancelled;
        else if (res.pixels_uncertain == 0)
            res.stop_reason = StopReason::FrontierExhausted;
        else if (targetReached)
            res.stop_reason = StopReason::TargetReached;
        else
            res.stop_reason = StopReason::LeafLimit;
        return true;
    }

    // Sample the relation at a single point. Used for the "there exists a
    // point in this sub-region" rule.
    Tri samplePoint(double x, double y) {
        Box p;
        p.x0 = p.x1 = x;
        p.y0 = p.y1 = y;
        return evalPredicate(p);
    }

    int pointSign(const Expr &diffExpr, double x, double y, bool *ok) {
        Box p;
        p.x0 = p.x1 = x;
        p.y0 = p.y1 = y;
        // Double-interval pre-pass first: a point far from the curve is
        // decided without an Arb evaluation.  Points that straddle zero (or
        // lie on the curve within rounding error) fall through to Arb, which
        // recognises the zero-width ball as a root.
        int fast = 0;
        const unsigned long long t0 = stats ? rdtscNow() : 0;
        if (evalSignFast(diffExpr, p, &fast)) {
            if (stats) cycFast += rdtscNow() - t0;
            ++evalCount;
            ++fastSign;
            return fast;
        }
        Eval v = evalArith(diffExpr, p);
        if (stats) cycArb += rdtscNow() - t0;
        ++evalCount;
        ++arbSign;
        evalCheck();
        if (v.dom != Domain::Full) {
            if (ok) *ok = false;
            return 0;
        }
        Eval diff;
        arb_set(diff.v, v.v);
        // A tiny ball containing zero (for example y - ln(e) at y=1) is a
        // root within Arb's rounding error, not an unprovable point.  Without
        // this, a horizontal line at an exact pixel boundary stayed blank
        // when its right-hand side was an inexact constant ball.
        if (arb_contains_zero(diff.v))
            return 0;
        if (arb_is_positive(diff.v))
            return 1;
        if (arb_is_negative(diff.v))
            return -1;
        if (ok) *ok = false;
        return 0;
    }

    int pointSignCached(const Expr &expr, double x, double y, bool *ok) {
        if (signCache.empty())
            signCache.resize(1u << 15);
        const size_t mask = signCache.size() - 1;
        uint64_t h = 0xcbf29ce484222325ull;
        auto mix = [&h](uint64_t v) {
            h ^= v;
            h *= 0x100000001b3ull;
            h ^= h >> 29;
        };
        mix(uint64_t(reinterpret_cast<uintptr_t>(&expr)));
        mix(std::bit_cast<uint64_t>(x));
        mix(std::bit_cast<uint64_t>(y));
        SignSlot &slot = signCache[size_t(h) & mask];
        if (slot.expr == &expr && slot.x == x && slot.y == y) {
            if (ok) *ok = slot.ok;
            return slot.sign;
        }
        // pointSign leaves *ok untouched on the fast path, so it must start
        // as "proven" here or every cached hit would be treated as unknown.
        bool localOk = true;
        const int res = pointSign(expr, x, y, &localOk);
        slot.expr = &expr;
        slot.x = x;
        slot.y = y;
        slot.sign = static_cast<signed char>(res);
        slot.ok = localOk;
        if (ok) *ok = localOk;
        return res;
    }

    const Expr &equalityDiff(const Expr &eq) {
        auto cached = ivtDiffs.find(&eq);
        if (cached == ivtDiffs.end()) {
            auto diff = std::make_shared<Expr>();
            diff->kind = NodeKind::Sub;
            diff->args.push_back(eq.args[0]);
            diff->args.push_back(eq.args[1]);
            cached = ivtDiffs.emplace(&eq, diff).first;
        }
        return *cached->second;
    }

    bool ivtForEquality(const Expr &eq, const Box &b) {
        if (eq.kind != NodeKind::Eq || eq.args.size() != 2)
            return false;
        const Expr &left = *eq.args[0];
        const Expr &right = *eq.args[1];
        if (!exprContinuousOnBox(left, b) || !exprContinuousOnBox(right, b))
            return false;
        const Expr &diffExpr = equalityDiff(eq);
        // A 3x3 grid keeps thin curves continuous.  Corner-only sampling was
        // measured to lose pixels (10 golden cases, 5-50 each) and an
        // adaptive corner-then-midpoint order changed results without saving
        // any evaluations, because the corners of an undecided pixel almost
        // never disagree.
        // Corners first, then the edge midpoints and the centre.  The loop
        // stops as soon as both signs are witnessed: a sign change anywhere
        // in the grid proves the zero, so the remaining points cannot change
        // the verdict.  This matters because a leaf box on the curve usually
        // shows the sign change at the first two corners.
        const double xs[3] = {b.x0, 0.5 * (b.x0 + b.x1), b.x1};
        const double ys[3] = {b.y0, 0.5 * (b.y0 + b.y1), b.y1};
        static const int kOrder[9][2] = {
            {0, 0}, {2, 0}, {0, 2}, {2, 2}, // corners
            {1, 0}, {0, 1}, {2, 1}, {1, 2}, // edge midpoints
            {1, 1},                         // centre
        };
        bool havePos = false, haveNeg = false;
        bool allOk = true;
        for (int k = 0; k < 9; ++k) {
            bool ok = true;
            const int s = pointSignCached(diffExpr, xs[kOrder[k][1]],
                                          ys[kOrder[k][0]], &ok);
            if (!ok) {
                allOk = false;
                continue;
            }
            if (s == 0)
                return true;
            if (s > 0) havePos = true;
            if (s < 0) haveNeg = true;
            if (havePos && haveNeg)
                return true;
        }
        // Some sample points may be unprovable (for example Arb's atan2 at
        // x=0), but exprContinuousOnBox already established continuity on
        // this box, so a sign change between the provable corners is enough.
        (void)allOk;
        return havePos && haveNeg;
    }

    bool equationIVTInOr(const Expr &e, const Box &b) {
        if (e.kind == NodeKind::Eq)
            return ivtForEquality(e, b);
        if (e.kind == NodeKind::And) {
            std::vector<const Expr *> conjuncts;
            collectConjuncts(e, conjuncts);
            const Expr *eq = nullptr;
            for (const Expr *c : conjuncts)
                if (c->kind == NodeKind::Eq) {
                    eq = c;
                    break;
                }
            if (!eq)
                return false;
            for (const Expr *c : conjuncts) {
                if (c == eq)
                    continue;
                if (evalBool(*c, b) != Tri::True)
                    return false;
            }
            return ivtForEquality(*eq, b);
        }
        if (e.kind == NodeKind::Or) {
            for (const auto &a : e.args)
                if (a && equationIVTInOr(*a, b))
                    return true;
        }
        return false;
    }

    void collectConjuncts(const Expr &e, std::vector<const Expr *> &out) {
        if (e.kind == NodeKind::And) {
            for (const auto &a : e.args)
                if (a)
                    collectConjuncts(*a, out);
        } else {
            out.push_back(&e);
        }
    }

    bool equationIVT(const Box &b) {
        if (!rel.root)
            return false;
        return equationIVTInOr(*rel.root, b);
    }

    // Decide whether a one-pixel box contains a solution.  `undecided` is
    // set when no sample could be decided either way, which the callers
    // report as an uncertain pixel instead of silently guessing "false".
    //
    // The centre alone is a thin-feature trap: a curve narrower than the
    // pixel (or one that passes between the centre and the edge) is simply
    // missed.  With leaf_refine on, the four quarter points back the centre
    // up, so a pixel the curve touches is drawn instead of being dropped.
    // Mark the pixel that contains a *proven* witness point.  The verdict
    // "this box contains a solution" is established by a point sample, and
    // the box can straddle a pixel boundary; marking the box centre (the old
    // markCenterPixel) could paint a pixel that holds no solution at all.
    void markPixelAt(double x, double y, unsigned char value) {
        int j = int(std::floor((x - xmin) / dx));
        int i = int(std::floor((topY - y) / dy));
        j = std::max(0, std::min(w - 1, j));
        i = std::max(0, std::min(h - 1, i));
        combineState(size_t(i) * size_t(w) + size_t(j), value);
    }

    // GrafEq rule 3 (manual section 12.2): a region within a single pixel
    // that can be shown to contain a POINT of the graph is part of the
    // graph.  gcd() is the one function here whose solutions can be
    // measure-zero inside a box: the rays t*(m,n) with t > 1 and coprime
    // m, n.  A point sample only finds such a ray when it happens to land
    // on it, so every box a ray crosses is checked explicitly.  The
    // parameter is chosen dyadic, which makes t*m and t*n exact doubles
    // and gcd(t*m, t*n) exactly t, so the point sample proves the ray
    // point instead of returning Unknown.
    bool rayWitness(const Box &b, double &wx, double &wy) {
        if (!usesGcd)
            return false;
        // Every ray point t*(m,n) with t >= 1 has distance >= 1 from the
        // origin, so a box closer than that holds no ray point at all.
        const double reach = std::max(
            {std::hypot(b.x0, b.y0), std::hypot(b.x0, b.y1),
             std::hypot(b.x1, b.y0), std::hypot(b.x1, b.y1)});
        if (reach < 1.0)
            return false;
        thread_local std::vector<rays::Ray> dirs;
        dirs.clear();
        rays::raysThrough(b, dirs);
        for (const rays::Ray &d : dirs) {
            double t0 = 0.0, t1 = 0.0;
            if (!rays::rayInterval(b, d.m, d.n, t0, t1))
                continue;
            const double lo = std::max(t0, 1.0);
            if (!(t1 > lo))
                continue;
            double t = 0.0;
            for (int j = 0; j <= 16; ++j) {
                const double step = std::ldexp(1.0, -j);
                const double k = std::ceil((lo + step) / step);
                t = k * step;
                if (t < t1)
                    break;
                t = 0.0;
            }
            if (t == 0.0)
                continue;
            const double x = t * double(d.m);
            const double y = t * double(d.n);
            if (!(b.x0 <= x && x <= b.x1 && b.y0 <= y && y <= b.y1))
                continue;
            if (samplePoint(x, y) == Tri::True) {
                wx = x;
                wy = y;
                return true;
            }
        }
        return false;
    }

    // A relation that uses gcd() can be true on a measure-zero set of
    // rational arguments: y = gcd(x, 1) holds only at rational x = p/q with
    // y = 1/q, and gcd(x-y+32, 4) is large only on the lines
    // x-y+32 = p/q.  Dyadic point samples miss those points whenever q has an
    // odd factor, so a leaf that no sample or ray witness decided gets an
    // explicit small-denominator rational search.  This is a witness finder
    // only: any returned point was evaluated exactly inside this box, so a
    // True verdict is sound; not finding one never proves the box empty.
    bool gcdRationalWitness(const Box &b, double &wx, double &wy) {
        if (!usesGcd || !rel.root)
            return false;
        std::vector<const Expr *> gcds;
        collectGcdExprs(rel.root.get(), gcds);
        if (gcds.empty())
            return false;
        // y = gcd(x, k) (or x = gcd(y, k)): the target variable's range
        // filters out gcd results that cannot occur in this leaf, keeping
        // the denominator loop cheap.
        int targetVar = -1;
        const Expr *rootGcd = nullptr;
        if (rel.root->kind == NodeKind::Eq && rel.root->args.size() == 2) {
            const Expr *l = rel.root->args[0].get();
            const Expr *r = rel.root->args[1].get();
            if (l && l->kind == NodeKind::Gcd && r &&
                r->kind == NodeKind::Var &&
                (r->var == Var::X || r->var == Var::Y)) {
                rootGcd = l;
                targetVar = r->var == Var::X ? 0 : 1;
            } else if (r && r->kind == NodeKind::Gcd && l &&
                       l->kind == NodeKind::Var &&
                       (l->var == Var::X || l->var == Var::Y)) {
                rootGcd = r;
                targetVar = l->var == Var::X ? 0 : 1;
            }
        }
        const double tLo = targetVar == 0 ? b.x0 : b.y0;
        const double tHi = targetVar == 0 ? b.x1 : b.y1;
        const bool equalityRoot = rel.root->kind == NodeKind::Eq;
        // Inequality solutions are stripes at rational gcd arguments; the
        // small denominators carry the visible structure and a larger cap
        // only multiplies the witness work.
        long long qcap = 16;
        if (equalityRoot) {
            const double res = std::min(dx, dy);
            qcap = static_cast<long long>(
                       std::ceil(1.0 / std::max(res, 1e-9))) + 8;
            if (qcap < 32)
                qcap = 32;
            if (qcap > 1024)
                qcap = 1024;
            if (targetVar < 0)
                qcap = std::min<long long>(qcap, 64);
        }
        int attempts = 0;
        const int maxAttempts = 1600;
        bool found = false;
        for (const Expr *g : gcds) {
            if (found || attempts >= maxAttempts)
                break;
            if (!g || g->args.size() != 2)
                continue;
            long long k0 = 0, k1 = 0;
            const bool i0 = constIntegerValue(*g->args[0], k0);
            const bool i1 = constIntegerValue(*g->args[1], k1);
            if (i0 == i1)
                continue;
            const Expr *realExpr = i0 ? g->args[1].get() : g->args[0].get();
            long long k = i0 ? k0 : k1;
            if (k < 0)
                k = -k;
            if (k == 0 || k > 256)
                continue;
            fmpq_t A, B, C;
            fmpq_init(A);
            fmpq_init(B);
            fmpq_init(C);
            if (!affineExpr(*realExpr, A, B, C)) {
                fmpq_clear(A);
                fmpq_clear(B);
                fmpq_clear(C);
                continue;
            }
            if (!fmpqFitsSmall(A) || !fmpqFitsSmall(B) ||
                !fmpqFitsSmall(C)) {
                fmpq_clear(A);
                fmpq_clear(B);
                fmpq_clear(C);
                continue;
            }
            const double a = fmpq_get_d(A);
            const double bb = fmpq_get_d(B);
            const double c = fmpq_get_d(C);
            const double e00 = a * b.x0 + bb * b.y0 + c;
            const double e01 = a * b.x0 + bb * b.y1 + c;
            const double e10 = a * b.x1 + bb * b.y0 + c;
            const double e11 = a * b.x1 + bb * b.y1 + c;
            const double eLo = std::min({e00, e01, e10, e11});
            const double eHi = std::max({e00, e01, e10, e11});
            const bool filterThis = (g == rootGcd) && targetVar >= 0;
            fmpq_t v, gq, xq, yq, t1, t2;
            fmpq_init(v);
            fmpq_init(gq);
            fmpq_init(xq);
            fmpq_init(yq);
            fmpq_init(t1);
            fmpq_init(t2);
            auto tryPoint = [&](fmpq_t x, fmpq_t y) -> bool {
                if (attempts >= maxAttempts)
                    return false;
                if (!fmpqInBox(x, y, b))
                    return false;
                long long xn = 0, xd = 1, yn = 0, yd = 1;
                if (!fmpqToLL(x, xn, xd) || !fmpqToLL(y, yn, yd))
                    return false;
                ++attempts;
                if (evalRelationAtExactPoint(rel, xn, xd, yn, yd) != Tri::True)
                    return false;
                wx = fmpq_get_d(x);
                wy = fmpq_get_d(y);
                return true;
            };
            for (long long q = 1;
                 q <= qcap && !found && attempts < maxAttempts; ++q) {
                const double p0d = std::ceil(eLo * double(q) - 1e-9);
                const double p1d = std::floor(eHi * double(q) + 1e-9);
                if (!std::isfinite(p0d) || !std::isfinite(p1d) ||
                    std::abs(p0d) > 1e9 || std::abs(p1d) > 1e9)
                    break;
                long long p0 = static_cast<long long>(p0d);
                long long p1 = static_cast<long long>(p1d);
                if (p1 - p0 > 4096)
                    p1 = p0 + 4096; // only for absurdly wide boxes
                for (long long p = p0;
                     p <= p1 && !found && attempts < maxAttempts; ++p) {
                    if (std::gcd(std::llabs(p), q) != 1)
                        continue;
                    fmpq_set_si(v, p, static_cast<ulong>(q));
                    fmpq_canonicalise(v);
                    const long long d = std::gcd(std::llabs(p), k);
                    fmpq_set_si(gq, d, static_cast<ulong>(q));
                    fmpq_canonicalise(gq);
                    if (filterThis) {
                        fmpqSetDouble(t1, tLo);
                        fmpqSetDouble(t2, tHi);
                        if (fmpq_cmp(gq, t1) < 0 || fmpq_cmp(gq, t2) > 0)
                            continue;
                    }
                    const bool vert = fmpq_is_zero(B);
                    const bool horiz = fmpq_is_zero(A);
                    if (vert && horiz)
                        continue;
                    if (vert) {
                        // x = (v - C) / A; y is free along the line.
                        fmpq_sub(t1, v, C);
                        fmpq_div(xq, t1, A);
                        if (equalityRoot && tryPoint(xq, gq)) {
                            found = true;
                            break;
                        }
                        for (int si = 0; si < (equalityRoot ? 3 : 1); ++si) {
                            const double frac =
                                equalityRoot ? (si == 0 ? 0.25
                                               : si == 1 ? 0.5 : 0.75)
                                             : 0.5;
                            long long n = 0, dd = 0;
                            if (!dyadicSample(b.y0, b.y1, frac, n, dd))
                                continue;
                            fmpq_set_si(yq, n, static_cast<ulong>(dd));
                            fmpq_canonicalise(yq);
                            if (tryPoint(xq, yq)) {
                                found = true;
                                break;
                            }
                        }
                    } else if (horiz) {
                        fmpq_sub(t1, v, C);
                        fmpq_div(yq, t1, B);
                        if (equalityRoot && tryPoint(gq, yq)) {
                            found = true;
                            break;
                        }
                        for (int si = 0; si < (equalityRoot ? 3 : 1); ++si) {
                            const double frac =
                                equalityRoot ? (si == 0 ? 0.25
                                               : si == 1 ? 0.5 : 0.75)
                                             : 0.5;
                            long long n = 0, dd = 0;
                            if (!dyadicSample(b.x0, b.x1, frac, n, dd))
                                continue;
                            fmpq_set_si(xq, n, static_cast<ulong>(dd));
                            fmpq_canonicalise(xq);
                            if (tryPoint(xq, yq)) {
                                found = true;
                                break;
                            }
                        }
                    } else {
                        const double vd = fmpq_get_d(v);
                        const double xa = (vd - c - bb * b.y0) / a;
                        const double xb = (vd - c - bb * b.y1) / a;
                        const double xl = std::max(b.x0, std::min(xa, xb));
                        const double xh = std::min(b.x1, std::max(xa, xb));
                        if (xl <= xh) {
                            for (int si = 0; si < (equalityRoot ? 3 : 1); ++si) {
                            const double frac =
                                equalityRoot ? (si == 0 ? 0.25
                                               : si == 1 ? 0.5 : 0.75)
                                             : 0.5;
                                long long n = 0, dd = 0;
                                if (!dyadicSample(xl, xh, frac, n, dd))
                                    continue;
                                fmpq_set_si(xq, n, static_cast<ulong>(dd));
                                fmpq_canonicalise(xq);
                                fmpq_mul(t1, A, xq);
                                fmpq_sub(t2, v, C);
                                fmpq_sub(t2, t2, t1);
                                fmpq_div(yq, t2, B);
                                if (tryPoint(xq, yq)) {
                                    found = true;
                                    break;
                                }
                            }
                        }
                        if (equalityRoot && !found) {
                            fmpq_mul(t1, B, gq);
                            fmpq_sub(t2, v, C);
                            fmpq_sub(t2, t2, t1);
                            fmpq_div(xq, t2, A);
                            if (tryPoint(xq, gq))
                                found = true;
                        }
                        if (equalityRoot && !found) {
                            fmpq_mul(t1, A, gq);
                            fmpq_sub(t2, v, C);
                            fmpq_sub(t2, t2, t1);
                            fmpq_div(yq, t2, B);
                            if (tryPoint(gq, yq))
                                found = true;
                        }
                    }
                }
            }
            fmpq_clear(v);
            fmpq_clear(gq);
            fmpq_clear(xq);
            fmpq_clear(yq);
            fmpq_clear(t1);
            fmpq_clear(t2);
            fmpq_clear(A);
            fmpq_clear(B);
            fmpq_clear(C);
        }
        return found;
    }

    // sampleLeaf reports whether a point in the box satisfies the relation.
    // `wx`/`wy` receive that point when the verdict came from a point
    // sample (finite coordinates); the IVT branch proves existence without
    // naming a point and leaves them non-finite.
    bool sampleLeaf(const Box &b, bool &undecided, double &wx, double &wy) {
        undecided = false;
        wx = wy = std::numeric_limits<double>::quiet_NaN();
        const double cx = 0.5 * (b.x0 + b.x1);
        const double cy = 0.5 * (b.y0 + b.y1);
        const Tri t = samplePoint(cx, cy);
        if (t == Tri::True) {
            wx = cx;
            wy = cy;
            return true;
        }
        if (t == Tri::Unknown)
            undecided = true;
        if (equationIVT(b))
            return true;
        if (!leafRefine)
            return false;
        const double qx[2] = {b.x0 + 0.25 * (b.x1 - b.x0),
                              b.x0 + 0.75 * (b.x1 - b.x0)};
        const double qy[2] = {b.y0 + 0.25 * (b.y1 - b.y0),
                              b.y0 + 0.75 * (b.y1 - b.y0)};
        for (int i = 0; i < 2; ++i) {
            for (int j = 0; j < 2; ++j) {
                const Tri q = samplePoint(qx[j], qy[i]);
                if (q == Tri::True) {
                    wx = qx[j];
                    wy = qy[i];
                    return true;
                }
                if (q == Tri::Unknown)
                    undecided = true;
            }
        }
        return false;
    }

    // An undecided point sample can be a precision artefact rather than a
    // true uncertainty: sin(1e6*x) or a pole column needs more than the
    // default 80 bits to separate the enclosure from zero.  Retry the leaf
    // at 160 then 320 bits before reporting the pixel as uncertain.  A
    // decision at higher precision is still a proof, so the output never
    // becomes less sound.
    bool sampleLeafEscalated(const Box &b, bool &undecided, double &wx,
                             double &wy) {
        bool r = sampleLeaf(b, undecided, wx, wy);
        if (r || !undecided)
            return r;
        ++escalateCount;
        const slong saved = evalPrecision();
        static const slong levels[] = {160, 320};
        for (slong prec : levels) {
            setEvalPrecision(prec);
            r = sampleLeaf(b, undecided, wx, wy);
            if (r || !undecided)
                break;
        }
        setEvalPrecision(saved);
        return r;
    }

    void handlePixelLeaf(const Box &b) {
        const unsigned char found = curveUncertain ? 2 : 1;
        const bool equalityCurve = isEqualityCurveRelation();
        int px0, px1, py0, py1;
        pixelRange(b, px0, px1, py0, py1);
        if (px1 - px0 > 1 || py1 - py0 > 1) {
            // A box smaller than a pixel can still straddle a pixel boundary.
            // Testing the box's intersection with each pixel it touches
            // decides the pixel that really holds the solution instead of
            // marking the whole two-pixel band undecided (the grey diagonal
            // of y = x).
            for (int y = py0; y < py1; ++y) {
                for (int x = px0; x < px1; ++x) {
                    const double ix0 = std::max(b.x0, xmin + x * dx);
                    const double ix1 = std::min(b.x1, xmin + (x + 1) * dx);
                    const double iy0 = std::max(b.y0, topY - (y + 1) * dy);
                    const double iy1 = std::min(b.y1, topY - y * dy);
                    if (!(ix0 < ix1 && iy0 < iy1))
                        continue;
                    const Box ib{ix0, ix1, iy0, iy1};
                    if (equalityCurve) {
                        const LeafProof proof = proveLeaf(ib, 2);
                        if (proof == LeafProof::Empty)
                            continue;
                        combineState(size_t(y) * size_t(w) + size_t(x),
                                     (proof == LeafProof::Solution && found == 1)
                                         ? 1
                                         : 2);
                        continue;
                    }
                    bool undecided = false;
                    double wx = 0.0, wy = 0.0;
                    const bool inside = sampleLeafEscalated(ib, undecided, wx, wy);
                    if (inside) {
                        if (std::isfinite(wx) && std::isfinite(wy))
                            markPixelAt(wx, wy, found);
                        else
                            markCenterPixel(ib, found);
                    } else if (rayWitness(ib, wx, wy)) {
                        combineState(size_t(y) * size_t(w) + size_t(x), found);
                    } else if (gcdRationalWitness(ib, wx, wy)) {
                        combineState(size_t(y) * size_t(w) + size_t(x), found);
                    } else if (undecided) {
                        combineState(size_t(y) * size_t(w) + size_t(x), 2);
                    } else if (hasEqConjunct) {
                        // Unproven leaf of an equality conjunction: try to
                        // resolve it by splitting a little; only report
                        // uncertain when nothing could be proven.
                        const LeafProof proof = proveLeafConjunct(ib, 2);
                        if (proof == LeafProof::Solution)
                            combineState(size_t(y) * size_t(w) + size_t(x), found);
                        else if (proof == LeafProof::Unknown)
                            combineState(size_t(y) * size_t(w) + size_t(x), 2);
                    }
                }
            }
            return;
        }
        if (equalityCurve) {
            const LeafProof proof = proveLeaf(b, 2);
            if (proof == LeafProof::Solution)
                fillRect(b, found);
            else if (proof == LeafProof::Unknown)
                fillRect(b, 2);
            return;
        }
        bool undecided = false;
        double wx = 0.0, wy = 0.0;
        const bool inside = sampleLeafEscalated(b, undecided, wx, wy);
        if (inside) {
            if (std::isfinite(wx) && std::isfinite(wy)) {
                markPixelAt(wx, wy, found);
            } else {
                // IVT existence without a witness point, in a box that lies
                // inside this one pixel.
                markCenterPixel(b, found);
            }
            return;
        }
        if (rayWitness(b, wx, wy)) {
            markPixelAt(wx, wy, found);
            return;
        }
        if (gcdRationalWitness(b, wx, wy)) {
            markPixelAt(wx, wy, found);
            return;
        }
        if (undecided) {
            fillRect(b, 2);
            return;
        }
        if (hasEqConjunct) {
            // The interval predicate of the box was Unknown; no sample or
            // IVT proved a solution, and nothing proved the box empty.
            // Split a little before giving up; report uncertain only when
            // nothing could be proven.
            const LeafProof proof = proveLeafConjunct(b, 2);
            if (proof == LeafProof::Solution)
                markCenterPixel(b, found);
            else if (proof == LeafProof::Unknown)
                fillRect(b, 2);
            return;
        }
        // Definitely false everywhere we could look.  The usual reason the
        // box reached the leaf is a discontinuity inside the pixel (for
        // example mod() jumping from 2*pi to 0); no coloured
        // hair along such columns either.
    }

    void renderBox(const Box &b, int depth) {
        if (depth > maxDepthSeen)
            maxDepthSeen = depth;
        if (timedOut || wasCancelled) {
            fillRect(b, 2);
            return;
        }
        const Tri t = evalPredicate(b);
        if (t == Tri::True) {
            fillRect(b, 1);
            return;
        }
        if (t == Tri::False)
            return;

        int px0, px1, py0, py1;
        pixelRange(b, px0, px1, py0, py1);
        const bool onePixel = isLeafBox(b, px0, px1, py0, py1);
        if (onePixel) {
            handlePixelLeaf(b);
            return;
        }
        if (depth >= maxDepth) {
            sawDepthCap = true;
            fillRect(b, 2);
            return;
        }

        const double xm = 0.5 * (b.x0 + b.x1);
        const double ym = 0.5 * (b.y0 + b.y1);
        if (xm == b.x0 || xm == b.x1 || ym == b.y0 || ym == b.y1) {
            fillRect(b, 2);
            return;
        }
        const Box q[4] = {
            {b.x0, xm, b.y0, ym},
            {xm, b.x1, b.y0, ym},
            {b.x0, xm, ym, b.y1},
            {xm, b.x1, ym, b.y1},
        };
        for (const Box &child : q)
            renderBox(child, depth + 1);
    }

    void mergeWorkerStats(const Renderer &other) {
        evalCount += other.evalCount.load();
        if (other.maxDepthSeen.load() > maxDepthSeen.load())
            maxDepthSeen.store(other.maxDepthSeen.load());
        if (other.timedOut.load())
            timedOut = true;
        if (other.wasCancelled.load())
            wasCancelled = true;
        if (other.sawDepthCap.load())
            sawDepthCap = true;
        fastCount += other.fastCount.load();
        arbCount += other.arbCount.load();
        escalateCount += other.escalateCount.load();
        fastTrue += other.fastTrue.load();
        fastFalse += other.fastFalse.load();
        arbTrue += other.arbTrue.load();
        arbFalse += other.arbFalse.load();
        arbUnknown += other.arbUnknown.load();
        fastSign += other.fastSign.load();
        arbSign += other.arbSign.load();
        fastStraddle += other.fastStraddle.load();
        cycFast += other.cycFast.load();
        cycArb += other.cycArb.load();
        cycPred += other.cycPred.load();
        cycArbPred += other.cycArbPred.load();
        cycStraddle += other.cycStraddle.load();
    }

    // Parallel traversal of the same quadtree used by the single-thread path.
    // Root boxes are pre-split to a power-of-two depth and workers steal them
    // from a shared queue, so odd image dimensions and uneven curve regions
    // are covered without changing box boundaries or the proof classification.
    // Overlapping pixel writes are combined atomically by combineState().
    void runBoxesParallel(int threads) {
        ParallelBoxQueue queue;
        const int want = std::max(2, std::min(threads, 64));
        int extra = 0;
        while (extra < 4 && (1 << (2 * extra)) < want * 8)
            ++extra;
        const int minSide = std::min(w, h);
        while (extra > 0 && (minSide >> extra) < 4)
            --extra;
        while (extra > 0 && startDepth + extra > maxDepth)
            --extra;
        const int taskDepth = startDepth + extra;

        auto appendTasks = [&](auto &&self, const Box &b, int depth) -> void {
            if (depth >= taskDepth) {
                queue.push(RenderTaskBox{b, depth});
                return;
            }
            const double xm = 0.5 * (b.x0 + b.x1);
            const double ym = 0.5 * (b.y0 + b.y1);
            if (xm == b.x0 || xm == b.x1 || ym == b.y0 || ym == b.y1) {
                queue.push(RenderTaskBox{b, depth});
                return;
            }
            const Box children[4] = {
                {b.x0, xm, b.y0, ym},
                {xm, b.x1, b.y0, ym},
                {b.x0, xm, ym, b.y1},
                {xm, b.x1, ym, b.y1},
            };
            for (const Box &child : children)
                self(self, child, depth + 1);
        };
        appendTasks(appendTasks, Box{xmin, xmax, ymin, ymax}, startDepth);

        RenderOptions workerOpts = opt;
        if (!noDeadline)
            workerOpts.deadline = deadline;
        else {
            workerOpts.deadline = Clock::time_point{};
            workerOpts.timeout_ms = -1;
        }
        std::vector<std::unique_ptr<Renderer>> workers;
        workers.reserve(std::size_t(want));
        for (int i = 0; i < want; ++i)
            workers.push_back(std::make_unique<Renderer>(
                rel, workerOpts, 0, &state.vec()));

        auto drain = [&queue](Renderer &renderer) {
            RenderTaskBox task;
            while (queue.pop(task)) {
                renderer.renderBox(task.box, task.depth);
                queue.complete();
            }
        };
        std::vector<std::thread> pool;
        pool.reserve(std::size_t(want - 1));
        for (int i = 1; i < want; ++i)
            pool.emplace_back([&, i] { drain(*workers[std::size_t(i)]); });
        drain(*workers[0]);
        for (std::thread &t : pool)
            t.join();
        for (const std::unique_ptr<Renderer> &worker : workers)
            mergeWorkerStats(*worker);
    }

    void run(RenderResult &res) {
        const unsigned long long tRun0 = stats ? rdtscNow() : 0;
        if (curveMode) {
            const auto tCurve0 = Clock::now();
            // Give the curve tracer a bounded share of the render budget: a
            // dense, non-smooth solution set makes its bisection thrash for
            // the whole timeout.  If it runs out of time or leaves most of
            // the image undecided, the general box renderer gets the rest.
            const Clock::time_point savedDeadline = deadline;
            const bool savedNoDeadline = noDeadline;
            if (!noDeadline) {
                const auto sub = (deadline - start) / 4;
                const Clock::time_point subDeadline = start + sub;
                if (subDeadline < deadline)
                    deadline = subDeadline;
            }
            renderCurveImage();
            const bool curveTimedOut = timedOut.load();
            deadline = savedDeadline;
            noDeadline = savedNoDeadline;
            if (std::getenv("GQ_DEBUG_FB")) {
                size_t nu0 = 0;
                for (unsigned char s : state)
                    if (s == 2) ++nu0;
                std::fprintf(stderr, "curve stage %.1f ms nu=%zu timedout=%d\\n",
                             std::chrono::duration<double, std::milli>(
                                 Clock::now() - tCurve0).count(), nu0,
                             int(curveTimedOut));
            }
            // The geometric curve tracer refines to a sub-pixel limit.  For
            // relations with dense, non-smooth solution sets it can leave
            // most of the image undecided; the general box renderer decides
            // those pixels with the leaf prover, so fall back to it instead
            // of returning a mostly-uncertain picture.
            size_t nu = 0;
            for (unsigned char s : state)
                if (s == 2)
                    ++nu;
            // Any pixel the curve tracer could not decide is handed to the
            // general renderer: it decides pixels with the leaf prover, and
            // for an odd-root curve like y = x^(1/3) that resolves the whole
            // image instead of leaving a grey band.  Leaving this to the
            // timeout (the curve tracer gets a quarter of the budget) made
            // the output depend on machine speed.
            if (nu > 0 || curveTimedOut) {
                timedOut = false;
                curveMode = false;
                state.assign(size_t(w) * size_t(h), 0);
                coverage.assign(size_t(w) * size_t(h), 0.0f);
                Box rootBox{xmin, xmax, ymin, ymax};
                const unsigned hwThreads = std::thread::hardware_concurrency();
                const bool forceSingle =
                    std::getenv("GQ_SINGLE_THREAD") != nullptr;
                const long long pixels = 1LL * w * h;
                const bool useParallel =
                    !forceSingle && hwThreads >= 2 && pixels >= 120LL * 120LL;
                if (useParallel)
                    runBoxesParallel(int(std::min<unsigned>(hwThreads, 64)));
                else
                    renderBox(rootBox, startDepth);
                if (std::getenv("GQ_DEBUG_FB"))
                    std::fprintf(stderr, "fallback general done %.1f ms\\n",
                                 std::chrono::duration<double, std::milli>(
                                     Clock::now() - tCurve0).count());
            }
        } else {
            Box rootBox{xmin, xmax, ymin, ymax};
            const unsigned hwThreads = std::thread::hardware_concurrency();
            const bool forceSingle =
                std::getenv("GQ_SINGLE_THREAD") != nullptr;
            const long long pixels = 1LL * w * h;
            const bool useParallel =
                !forceSingle && hwThreads >= 2 && pixels >= 120LL * 120LL;
            if (useParallel)
                runBoxesParallel(int(std::min<unsigned>(hwThreads, 64)));
            else
                renderBox(rootBox, startDepth);
        }
        int nt = 0, nf = 0, nu = 0;
        for (unsigned char s : state) {
            if (s == 1) ++nt;
            else if (s == 2) ++nu;
            else ++nf;
        }
        res.width = w;
        res.height = h;
        res.pixels_true = nt;
        res.pixels_uncertain = nu;
        res.pixels_complete = nt + nf;
        res.complete = (nu == 0);
        res.timed_out = timedOut;
        res.max_depth_reached = maxDepthSeen;
        res.antialias_applied = opt.antialias < 1 ? 1 : opt.antialias;
        if (keepState)
            res.state = state.vec();
        // Record *why* the tree stopped.  "No uncertain pixels" and "ran out
        // of time" both used to look like complete = true, which made a
        // truncated render indistinguishable from a finished one.
        if (timedOut)
            res.stop_reason = StopReason::Timeout;
        else if (wasCancelled)
            res.stop_reason = StopReason::Cancelled;
        else if (sawDepthCap)
            res.stop_reason = StopReason::DepthCap;
        else if (nu > 0)
            res.stop_reason = StopReason::LeafLimit;
        else
            res.stop_reason = StopReason::FrontierExhausted;
        if (timedOut || wasCancelled)
            res.complete = false;
        res.eval_count = evalCount;
        if (stats) {
            const unsigned long long totalCyc = rdtscNow() - tRun0;
            std::fprintf(stderr, "fast t=%lld f=%lld | arb t=%lld f=%lld u=%lld | escalate=%lld\n",
                         fastTrue.load(), fastFalse.load(), arbTrue.load(),
                         arbFalse.load(), arbUnknown.load(), escalateCount.load());
            std::fprintf(stderr, "pointSign fast=%lld arb=%lld\n",
                         fastSign.load(), arbSign.load());
            std::fprintf(stderr, "cycles fast=%llu arb=%llu total=%llu\n",
                         cycFast.load(), cycArb.load(), totalCyc);
            std::fprintf(stderr, "cycles fastPred=%llu arbPred=%llu\n",
                         cycPred.load(), cycArbPred.load());
            std::fprintf(stderr, "straddle=%lld cycles=%llu\n",
                         fastStraddle.load(), cycStraddle.load());
        }
        res.time_ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
        res.type = relationTypeName(rel);
        res.rgba.assign(size_t(w) * size_t(h) * 4, 0);
        for (size_t i = 0; i < state.size(); ++i) {
            const unsigned char s = state[i];
            const size_t p = i * 4;
            if (s == 1) {
                res.rgba[p + 3] = (curveMode && i < coverage.size())
                    ? static_cast<unsigned char>(std::clamp(
                          int(255.0f * coverage[i] + 0.5f), 0, 255))
                    : 255;
            } else if (s == 2) {
                res.rgba[p + 3] = 105;
            }
        }
        if (opt.antialias > 1 && !curveMode)
            shadeUncertainPixels(res, opt.antialias, opt.preview_antialias);
        // Shading evaluates the relation again; if the budget ran out there,
        // the result must not still claim to be complete.
        if (timedOut && !res.timed_out) {
            res.timed_out = true;
            res.stop_reason = StopReason::Timeout;
            res.complete = false;
        }
    }

    // ---- progressive, breadth-first refinement ----

    // Same leaf test the one-shot path uses.  `undecided` is true only when
    // no sample could be decided either way; when every sample is proven
    // false the pixel is false, not uncertain.  Reporting a decided-false
    // leaf as uncertain is what turned the thin band around y = sin(x*y)
    // into a permanent pink wedge at x = 1: the interval test on the pixel
    // is conservative (y and sin(x*y) share the variable y), while the
    // point samples are already decisive.
    // Fraction of an n*n sub-sample grid inside a pixel that is definitely a
    // solution.  Only used for uncertain pixels at export quality: a pixel
    // the curve clips gets a proportionally faint alpha instead of a flat
    // half-transparent grey, which is what makes a hand-drawn-looking edge
    // possible at 2x and above.
    double pixelCoverage(int col, int row, int n) {
        const double px = xmin + (col + 0.5) * dx;
        const double py = topY - (row + 0.5) * dy;
        int hits = 0;
        for (int j = 0; j < n; ++j) {
            for (int i = 0; i < n; ++i) {
                if (expired()) {
                    timedOut = true;
                    return double(hits) / double(n * n);
                }
                const double sx = px + (i + 0.5) / n * dx - 0.5 * dx;
                const double sy = py - ((j + 0.5) / n * dy - 0.5 * dy);
                if (evalPredicate(Box{sx, sx, sy, sy}) == Tri::True)
                    ++hits;
            }
        }
        return double(hits) / double(n * n);
    }

    void shadeUncertainPixels(RenderResult &res, int n, bool previewFloor) {
        if (n < 2 || res.rgba.size() != size_t(w) * size_t(h) * 4)
            return;
        for (int row = 0; row < h; ++row) {
            for (int col = 0; col < w; ++col) {
                const size_t p = (size_t(row) * size_t(w) + size_t(col)) * 4;
                if (res.rgba[p + 3] != 105)
                    continue;
                if (expired()) {
                    timedOut = true;
                    return;
                }
                const double cov = pixelCoverage(col, row, n);
                const int a = int(255.0 * cov + 0.5);
                // The preview never lets an undecided pixel vanish (the user
                // has to see that something is there); an export takes the
                // measured coverage as it is.
                const int lo = previewFloor ? 105 : 0;
                res.rgba[p + 3] = (unsigned char)(a < lo ? lo : (a > 255 ? 255 : a));
            }
        }
    }

    void buildProgressiveState() {
        std::fill(state.begin(), state.end(), 0);
        for (const Box &b : resolvedTrue)
            fillRect(b, 1);
        for (const Box &b : resolvedUncertain)
            fillRect(b, 2);
        for (const LeafPixel &p : resolvedTruePixels)
            state[size_t(p.y) * size_t(w) + size_t(p.x)] = 1;
        for (const LeafPixel &p : resolvedUncertainPixels) {
            unsigned char &s = state[size_t(p.y) * size_t(w) + size_t(p.x)];
            if (s != 1)
                s = 2;
        }
        for (const Box &b : frontier)
            fillRect(b, 2);
    }

    void populateResult(RenderResult &res, bool timeoutFlag) {
        populateResult(res, timeoutFlag, false);
    }

    void populateResult(RenderResult &res, bool timeoutFlag, bool shade) {
        int nt = 0, nu = 0;
        for (unsigned char s : state) {
            if (s == 1) ++nt;
            else if (s == 2) ++nu;
        }
        res.width = w;
        res.height = h;
        res.pixels_true = nt;
        res.pixels_uncertain = nu;
        res.pixels_complete = w * h - nu;
        res.complete = (nu == 0);
        res.timed_out = timeoutFlag;
        res.max_depth_reached = maxDepthSeen;
        res.antialias_applied = opt.antialias < 1 ? 1 : opt.antialias;
        if (keepState)
            res.state = state.vec(); // supersamplers need the per-pixel verdicts
        res.eval_count = evalCount;
        res.time_ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
        res.type = relationTypeName(rel);
        res.rgba.assign(size_t(w) * size_t(h) * 4, 0);
        for (size_t i = 0; i < state.size(); ++i) {
            const unsigned char s = state[i];
            const size_t p = i * 4;
            if (s == 1)
                res.rgba[p + 3] = (curveMode && i < coverage.size())
                    ? static_cast<unsigned char>(std::clamp(
                          int(255.0f * coverage[i] + 0.5f), 0, 255))
                    : 255;
            else if (s == 2)
                res.rgba[p + 3] = 105;
        }
        if (shade && opt.antialias > 1 && !curveMode)
            shadeUncertainPixels(res, opt.antialias, opt.preview_antialias);
        // Shading evaluates the relation again; if the budget ran out there,
        // the result must not still claim to be complete.
        if (timedOut && !res.timed_out) {
            res.timed_out = true;
            res.stop_reason = StopReason::Timeout;
            res.complete = false;
        }
    }

    // Classify one box of the progressive frontier.  The outputs are passed
    // in so a parallel pass can give every worker its own vectors; nothing
    // here touches shared mutable state except the atomic flags above and the
    // per-thread evaluator caches.
    void processFrontierBox(const Box &b, int depth, std::vector<Box> &trueOut,
                            std::vector<Box> &uncertainOut,
                            std::vector<Box> &nextOut,
                            std::vector<LeafPixel> &truePix,
                            std::vector<LeafPixel> &uncPix,
                            std::vector<Box> &pixelBoxesOut) {
        if (timedOut || (opt.cancelled && opt.cancelled())) {
            nextOut.push_back(b);
            return;
        }
        const Tri t = evalPredicate(b);
        if (t == Tri::True) {
            trueOut.push_back(b);
            return;
        }
        if (t == Tri::False)
            return;
        if (timedOut) {
            nextOut.push_back(b);
            return;
        }
        int px0, px1, py0, py1;
        pixelRange(b, px0, px1, py0, py1);
        if (isLeafBox(b, px0, px1, py0, py1)) {
            pixelBoxesOut.push_back(b);
            const bool equalityCurve = isEqualityCurveRelation();
            // A leaf box can still straddle a pixel boundary.  Decide each
            // pixel it touches the way the complete renderer does, and
            // record the pixel index: filling the box's rounded pixel range
            // would paint a neighbour that was never proven.
            for (int y = py0; y < py1; ++y) {
                for (int x = px0; x < px1; ++x) {
                    const double ix0 = std::max(b.x0, xmin + x * dx);
                    const double ix1 = std::min(b.x1, xmin + (x + 1) * dx);
                    const double iy0 = std::max(b.y0, topY - (y + 1) * dy);
                    const double iy1 = std::min(b.y1, topY - y * dy);
                    if (!(ix0 < ix1 && iy0 < iy1))
                        continue;
                    const Box cell{ix0, ix1, iy0, iy1};
                    if (equalityCurve) {
                        const LeafProof proof = proveLeaf(cell, 2);
                        if (proof == LeafProof::Solution) {
                            if (curveUncertain)
                                uncPix.push_back(LeafPixel{x, y});
                            else
                                truePix.push_back(LeafPixel{x, y});
                        } else if (proof == LeafProof::Unknown) {
                            uncPix.push_back(LeafPixel{x, y});
                        }
                        continue;
                    }
                    bool undecided = false;
                    double wx = 0.0, wy = 0.0;
                    if (sampleLeafEscalated(cell, undecided, wx, wy) ||
                        rayWitness(cell, wx, wy) ||
                        gcdRationalWitness(cell, wx, wy)) {
                        if (curveUncertain)
                            uncPix.push_back(LeafPixel{x, y});
                        else
                            truePix.push_back(LeafPixel{x, y});
                    } else if (undecided) {
                        uncPix.push_back(LeafPixel{x, y});
                    } else if (hasEqConjunct) {
                        const LeafProof proof = proveLeafConjunct(cell, 2);
                        if (proof == LeafProof::Solution) {
                            if (curveUncertain)
                                uncPix.push_back(LeafPixel{x, y});
                            else
                                truePix.push_back(LeafPixel{x, y});
                        } else if (proof == LeafProof::Unknown) {
                            uncPix.push_back(LeafPixel{x, y});
                        }
                    }
                }
            }
            return;
        }
        if (depth >= maxDepth) {
            sawDepthCap = true;
            uncertainOut.push_back(b);
            return;
        }
        const double xm = 0.5 * (b.x0 + b.x1);
        const double ym = 0.5 * (b.y0 + b.y1);
        if (xm == b.x0 || xm == b.x1 || ym == b.y0 || ym == b.y1) {
            uncertainOut.push_back(b);
            return;
        }
        nextOut.push_back(Box{b.x0, xm, b.y0, ym});
        nextOut.push_back(Box{xm, b.x1, b.y0, ym});
        nextOut.push_back(Box{b.x0, xm, ym, b.y1});
        nextOut.push_back(Box{xm, b.x1, ym, b.y1});
    }

    bool runProgressive(RenderResult &res, double targetPercent,
                        RenderProgressFn progress, void *user) {
        if (curveMode)
            return runCurveProgressive(res, targetPercent, progress, user);
        resolvedTrue.clear();
        resolvedUncertain.clear();
        resolvedTruePixels.clear();
        resolvedUncertainPixels.clear();
        pixelLeafBoxes.clear();
        frontier.clear();
        const double target = targetPercent > 0.0 ? std::min(100.0, targetPercent) : 100.0;
        int depth = 0;
        // P1-6: seed from the previous frame when its view contains this one.
        SeedSet seeds;
        // Only preview targets reuse the previous frame; a complete render
        // (target 100) always starts from scratch so its precision never
        // depends on an earlier frame.
        const bool previewTarget = targetPercent < 100.0 - 1e-9;
        if (previewTarget && buildSeeds(Box{xmin, xmax, ymin, ymax}, seeds)) {
            resolvedTrue = std::move(seeds.decided);
            frontier = std::move(seeds.pending);
            // Start one pass in so the first pass emits a frame instead of
            // holding the screen until the second pass.
            depth = 1;
        } else {
            frontier.push_back(Box{xmin, xmax, ymin, ymax});
        }
        bool emitted = false;
        auto cancelled = [&]() {
            return opt.cancelled && opt.cancelled();
        };
        bool wasCancelled = false;
        while (!frontier.empty() && !timedOut && !cancelled()) {
            std::vector<Box> next;
            next.reserve(frontier.size() * 4);
            // Classify the frontier.  The per-box work is independent, so a
            // pass with enough boxes is split over the cores; the evaluator
            // caches are thread-local, and the shared flags are atomic.
            const unsigned hw = std::thread::hardware_concurrency();
            const bool useThreads = hw >= 2 && frontier.size() >= 2048 &&
                                    !std::getenv("GQ_SINGLE_THREAD");
            if (useThreads) {
                struct Part {
                    std::vector<Box> t, u, n;
                    std::vector<LeafPixel> tp, up;
                    std::vector<Box> pb;
                };
                const int nthreads = int(std::min<unsigned>(hw, 8));
                const std::vector<Box> &front = frontier;
                std::vector<Part> parts;
                parts.resize(std::size_t(nthreads));
                std::vector<std::thread> pool;
                pool.reserve(std::size_t(nthreads));
                for (int t = 0; t < nthreads; ++t) {
                    const std::size_t lo =
                        frontier.size() * std::size_t(t) / std::size_t(nthreads);
                    const std::size_t hi =
                        frontier.size() * std::size_t(t + 1) / std::size_t(nthreads);
                    pool.emplace_back([this, &front, &parts, t, lo, hi, depth]() {
                        Part &p = parts[std::size_t(t)];
                        p.t.reserve((hi - lo) / 4 + 1);
                        p.u.reserve((hi - lo) / 4 + 1);
                        p.n.reserve((hi - lo) + 1);
                        for (std::size_t i = lo; i < hi; ++i)
                            processFrontierBox(front[i], depth, p.t, p.u, p.n,
                                               p.tp, p.up, p.pb);
                    });
                }
                for (auto &th : pool)
                    th.join();
                for (Part &p : parts) {
                    resolvedTrue.insert(resolvedTrue.end(), p.t.begin(), p.t.end());
                    resolvedUncertain.insert(resolvedUncertain.end(), p.u.begin(),
                                             p.u.end());
                    resolvedTruePixels.insert(resolvedTruePixels.end(), p.tp.begin(),
                                              p.tp.end());
                    resolvedUncertainPixels.insert(resolvedUncertainPixels.end(),
                                                   p.up.begin(), p.up.end());
                    pixelLeafBoxes.insert(pixelLeafBoxes.end(), p.pb.begin(),
                                          p.pb.end());
                    next.insert(next.end(), p.n.begin(), p.n.end());
                }
            } else {
                for (const Box &b : frontier)
                    processFrontierBox(b, depth, resolvedTrue, resolvedUncertain,
                                       next, resolvedTruePixels,
                                       resolvedUncertainPixels, pixelLeafBoxes);
            }
            if (cancelled())
                wasCancelled = true;
            frontier.swap(next);
            if (wasCancelled)
                break;
            ++depth;
            if (timedOut)
                break;
            // Show a useful full-canvas mosaic first, not a single all-pink block.
            if (!emitted && depth < 2 && !frontier.empty())
                continue;
            buildProgressiveState();
            populateResult(res, timedOut);
            emitted = true;
            if (progress && !progress(res, user))
                break;
            if (frontier.empty())
                break;
            const int total = w * h;
            const double coverage = total > 0
                ? 100.0 * double(total - res.pixels_uncertain) / double(total)
                : 100.0;
            if (coverage >= target)
                break;
        }
        // Record why the loop stopped, then send one last frame with the
        // final verdicts so the preview shows the state the caller will also
        // read back from the result.
        if (timedOut)
            res.stop_reason = StopReason::Timeout;
        else if (wasCancelled)
            res.stop_reason = StopReason::Cancelled;
        else if (!frontier.empty())
            res.stop_reason = StopReason::TargetReached;
        else if (sawDepthCap)
            res.stop_reason = StopReason::DepthCap;
        else if (res.pixels_uncertain > 0)
            res.stop_reason = StopReason::LeafLimit;
        else
            res.stop_reason = StopReason::FrontierExhausted;
        if (!emitted || (opt.preview_antialias && opt.antialias > 1)) {
            buildProgressiveState();
            populateResult(res, timedOut, opt.preview_antialias);
            if (progress)
                progress(res, user);
        }
        if (keepLeaves) {
            res.leaves.clear();
            res.leaves.reserve(resolvedTrue.size() + resolvedUncertain.size() +
                               pixelLeafBoxes.size() + frontier.size());
            for (const Box &b : resolvedTrue)
                res.leaves.push_back(PrevLeaf{b, 1});
            for (const Box &b : resolvedUncertain)
                res.leaves.push_back(PrevLeaf{b, 2});
            for (const Box &b : pixelLeafBoxes)
                res.leaves.push_back(PrevLeaf{b, 2});
            for (const Box &b : frontier)
                res.leaves.push_back(PrevLeaf{b, 2});
        }
        if (const char *dbg = std::getenv("GQ_RENDER_STATS"))
            if (*dbg && std::string(dbg) != "0")
                std::fprintf(stderr,
                             "render stats: fast=%lld arb=%lld escalate=%lld\n",
                             fastCount.load(), arbCount.load(), escalateCount.load());
        return true;
    }
};

} // namespace

namespace {
std::shared_ptr<Expr> makeExpr(NodeKind kind,
                               std::vector<std::shared_ptr<Expr>> args = {}) {
    auto e = std::make_shared<Expr>();
    e->kind = kind;
    e->args = std::move(args);
    int h = 1;
    for (const auto &a : e->args)
        if (a && a->height + 1 > h)
            h = a->height + 1;
    e->height = h;
    return e;
}

std::shared_ptr<Expr> makeNumber(double v) {
    auto e = makeExpr(NodeKind::Number);
    e->number = v;
    return e;
}

bool containsDivision(const Expr *e) {
    if (!e)
        return false;
    if (e->kind == NodeKind::Div)
        return true;
    for (const auto &a : e->args)
        if (containsDivision(a.get()))
            return true;
    return false;
}

// A rational AST: num / den, where a null den means 1.  Functions that
// contain a division below an opaque node (sin(1/x), sqrt(1/x), ...) are
// rejected instead of rewritten, so this only clears denominators that are
// part of the top-level rational expression.
struct RationalExpr {
    std::shared_ptr<Expr> num;
    std::shared_ptr<Expr> den;
};

std::shared_ptr<Expr> mulRationalPart(const std::shared_ptr<Expr> &a,
                                       const std::shared_ptr<Expr> &b) {
    if (!a)
        return b;
    if (!b)
        return a;
    return makeExpr(NodeKind::Mul, {a, b});
}

void productFactors(const std::shared_ptr<Expr> &e,
                    std::vector<std::shared_ptr<Expr>> &out) {
    if (!e)
        return;
    if (e->kind == NodeKind::Mul) {
        for (const auto &a : e->args)
            productFactors(a, out);
        return;
    }
    // A positive integer power is a repeated factor.  Expanding bounded
    // small powers lets a sum such as x*y + x^2 expose the x shared with a
    // denominator; without this x^2 and x look like unrelated factors.
    if (e->kind == NodeKind::Pow && e->args.size() == 2 &&
        e->args[1] && e->args[1]->kind == NodeKind::Number) {
        const double exponent = e->args[1]->number;
        if (exponent >= 1.0 && exponent <= 32.0 && exponent == std::floor(exponent)) {
            std::vector<std::shared_ptr<Expr>> base;
            productFactors(e->args[0], base);
            for (int i = 0; i < int(exponent); ++i)
                for (const auto &f : base)
                    out.push_back(f);
            return;
        }
    }
    out.push_back(e);
}

std::shared_ptr<Expr> productOf(
    const std::vector<std::shared_ptr<Expr>> &factors) {
    if (factors.empty())
        return nullptr;
    std::shared_ptr<Expr> out = factors[0];
    for (size_t i = 1; i < factors.size(); ++i)
        out = mulRationalPart(out, factors[i]);
    return out;
}

// Pull a factor that appears in every term of a sum/subtraction out in front.
// This catches denominators hidden in a sum, such as (x*y + x)/x, which the
// multiplicative cancellation below would otherwise miss.
std::shared_ptr<Expr> factorCommonFromSum(const std::shared_ptr<Expr> &e) {
    if (!e || (e->kind != NodeKind::Add && e->kind != NodeKind::Sub) ||
        e->args.size() != 2)
        return e;
    std::vector<std::shared_ptr<Expr>> terms[2];
    for (int i = 0; i < 2; ++i)
        productFactors(e->args[std::size_t(i)], terms[i]);
    if (terms[0].empty() || terms[1].empty())
        return e;
    std::vector<std::shared_ptr<Expr>> common;
    std::vector<char> used1(terms[1].size(), 0);
    for (const auto &f : terms[0]) {
        if (!f)
            continue;
        for (size_t j = 0; j < terms[1].size(); ++j) {
            if (!used1[j] && terms[1][j] &&
                exprStructurallyEqual(*f, *terms[1][j])) {
                common.push_back(f);
                used1[j] = 1;
                break;
            }
        }
    }
    if (common.empty())
        return e;
    std::vector<std::shared_ptr<Expr>> residual[2];
    for (int i = 0; i < 2; ++i) {
        std::vector<char> consumed(common.size(), 0);
        for (const auto &f : terms[i]) {
            bool isCommon = false;
            for (size_t k = 0; k < common.size(); ++k) {
                if (!consumed[k] && f && common[k] &&
                    exprStructurallyEqual(*f, *common[k])) {
                    consumed[k] = 1;
                    isCommon = true;
                    break;
                }
            }
            if (!isCommon)
                residual[i].push_back(f);
        }
    }
    std::shared_ptr<Expr> a = productOf(residual[0]);
    std::shared_ptr<Expr> b = productOf(residual[1]);
    if (!a)
        a = makeNumber(1.0);
    if (!b)
        b = makeNumber(1.0);
    std::shared_ptr<Expr> residualSum = makeExpr(e->kind, {a, b});
    return makeExpr(NodeKind::Mul, {productOf(common), residualSum});
}

// Cancel identical multiplicative factors in a rational subtree, keeping the
// original denominator expressions as domain constraints separately.  This
// is what removes an algebraic x=0 component from (x*y)/x before clearing:
// y=(x*y)/x+1 must not become x=0, while the original x!=0 domain still
// excludes the point the cancellation removed.
void reduceRational(RationalExpr &r) {
    if (!r.num || !r.den)
        return;
    r.num = factorCommonFromSum(r.num);
    r.den = factorCommonFromSum(r.den);
    std::vector<std::shared_ptr<Expr>> nf, df;
    productFactors(r.num, nf);
    productFactors(r.den, df);
    if (nf.empty() || df.empty())
        return;
    std::vector<char> used(df.size(), 0);
    std::vector<std::shared_ptr<Expr>> keepNum, keepDen;
    for (const auto &n : nf) {
        bool cancelled = false;
        for (size_t j = 0; j < df.size(); ++j) {
            if (!used[j] && df[j] && n &&
                exprStructurallyEqual(*n, *df[j])) {
                used[j] = 1;
                cancelled = true;
                break;
            }
        }
        if (!cancelled)
            keepNum.push_back(n);
    }
    for (size_t j = 0; j < df.size(); ++j)
        if (!used[j])
            keepDen.push_back(df[j]);
    r.num = productOf(keepNum);
    if (!r.num)
        r.num = makeNumber(1.0);
    r.den = productOf(keepDen);
}

bool toRational(const std::shared_ptr<Expr> &e, RationalExpr &out) {
    if (!e)
        return false;
    switch (e->kind) {
    case NodeKind::Div: {
        RationalExpr a, b;
        if (!toRational(e->args[0], a) || !toRational(e->args[1], b))
            return false;
        out.num = mulRationalPart(a.num, b.den);
        out.den = mulRationalPart(a.den, b.num);
        reduceRational(out);
        return true;
    }
    case NodeKind::Mul: {
        RationalExpr a, b;
        if (!toRational(e->args[0], a) || !toRational(e->args[1], b))
            return false;
        out.num = mulRationalPart(a.num, b.num);
        out.den = mulRationalPart(a.den, b.den);
        reduceRational(out);
        return true;
    }
    case NodeKind::Add:
    case NodeKind::Sub: {
        RationalExpr a, b;
        if (!toRational(e->args[0], a) || !toRational(e->args[1], b))
            return false;
        const NodeKind op = e->kind;
        std::shared_ptr<Expr> left = mulRationalPart(a.num, b.den);
        std::shared_ptr<Expr> right = mulRationalPart(b.num, a.den);
        out.num = makeExpr(op, {left, right});
        out.den = mulRationalPart(a.den, b.den);
        reduceRational(out);
        return true;
    }
    case NodeKind::Neg: {
        RationalExpr a;
        if (!toRational(e->args[0], a))
            return false;
        out.num = makeExpr(NodeKind::Neg, {a.num});
        out.den = a.den;
        return true;
    }
    default:
        for (const auto &a : e->args)
            if (containsDivision(a.get()))
                return false;
        out.num = e;
        out.den.reset();
        return true;
    }
}

void collectDenominators(const Expr *e,
                         std::vector<std::shared_ptr<Expr>> &out) {
    if (!e)
        return;
    if (e->kind == NodeKind::Div && e->args.size() == 2 && e->args[1])
        out.push_back(e->args[1]);
    for (const auto &a : e->args)
        collectDenominators(a.get(), out);
}

// Conservative totality check for additive term cancellation.  Removing a
// term across the two sides of an equality is valid on the whole plane only
// when the term is defined there; otherwise the original equation could be
// false because that term is undefined while the cancelled form holds.
bool exprTotalOnReals(const Expr *e) {
    if (!e)
        return false;
    switch (e->kind) {
    case NodeKind::Number:
    case NodeKind::Pi:
    case NodeKind::E:
    case NodeKind::Var: return true;
    case NodeKind::Add:
    case NodeKind::Sub:
    case NodeKind::Mul:
    case NodeKind::Neg:
    case NodeKind::Abs:
    case NodeKind::Sin:
    case NodeKind::Cos:
    case NodeKind::Exp:
    case NodeKind::Atan:
    case NodeKind::Sinh:
    case NodeKind::Cosh:
    case NodeKind::Tanh:
    case NodeKind::Floor:
    case NodeKind::Ceil:
    case NodeKind::Round:
    case NodeKind::RoundDown:
    case NodeKind::Trunc:
    case NodeKind::Sign:
    case NodeKind::Min:
    case NodeKind::Max:
    case NodeKind::MinN:
    case NodeKind::MaxN:
    case NodeKind::Sinc:
    case NodeKind::If: {
        if (e->args.empty())
            return false;
        for (const auto &a : e->args)
            if (!exprTotalOnReals(a.get()))
                return false;
        return true;
    }
    case NodeKind::Pow: {
        if (e->args.size() != 2 || !exprTotalOnReals(e->args[0].get()) ||
            !e->args[1] || e->args[1]->kind != NodeKind::Number)
            return false;
        const double exponent = e->args[1]->number;
        return exponent >= 0.0 && exponent == std::floor(exponent);
    }
    default: return false;
    }
}

void collectSignedTerms(const std::shared_ptr<Expr> &e, int sign,
                        std::vector<std::pair<std::shared_ptr<Expr>, int>> &out) {
    if (!e)
        return;
    if (e->kind == NodeKind::Add) {
        for (const auto &a : e->args)
            collectSignedTerms(a, sign, out);
        return;
    }
    if (e->kind == NodeKind::Sub && e->args.size() == 2) {
        collectSignedTerms(e->args[0], sign, out);
        collectSignedTerms(e->args[1], -sign, out);
        return;
    }
    if (e->kind == NodeKind::Neg && e->args.size() == 1) {
        collectSignedTerms(e->args[0], -sign, out);
        return;
    }
    out.push_back({e, sign});
}

// Cancel identical total terms that appear on opposite sides, then build the
// remaining signed sum (left - right).  Returns false when nothing cancels,
// so ordinary relations keep the cheaper two-sided equality form.
bool cancelEqualAdditiveTerms(const std::shared_ptr<Expr> &left,
                              const std::shared_ptr<Expr> &right,
                              std::shared_ptr<Expr> &reduced) {
    std::vector<std::pair<std::shared_ptr<Expr>, int>> terms;
    collectSignedTerms(left, 1, terms);
    collectSignedTerms(right, -1, terms);
    std::vector<char> dead(terms.size(), 0);
    bool cancelled = false;
    for (size_t i = 0; i < terms.size(); ++i) {
        if (dead[i] || !terms[i].first)
            continue;
        for (size_t j = i + 1; j < terms.size(); ++j) {
            if (dead[j] || !terms[j].first ||
                terms[i].second == terms[j].second)
                continue;
            if (exprStructurallyEqual(*terms[i].first, *terms[j].first) &&
                exprTotalOnReals(terms[i].first.get())) {
                dead[i] = dead[j] = 1;
                cancelled = true;
                break;
            }
        }
    }
    if (!cancelled)
        return false;
    std::shared_ptr<Expr> sum;
    for (size_t i = 0; i < terms.size(); ++i) {
        if (dead[i] || !terms[i].first)
            continue;
        const bool plus = terms[i].second > 0;
        if (!sum)
            sum = plus ? terms[i].first
                       : makeExpr(NodeKind::Neg, {terms[i].first});
        else
            sum = makeExpr(plus ? NodeKind::Add : NodeKind::Sub,
                           {sum, terms[i].first});
    }
    reduced = sum ? sum : makeNumber(0.0);
    return true;
}

// An If(cond, value, 0/0) node is the parser's domain-guard idiom (inverse
// functions, cleared poles): outside cond the value is undefined.  Hoist the
// guard into domainPredicates and keep only the value, so the equality root
// stays a plain F = 0 equation the curve renderer can trace; an If anywhere
// under the root would force the general path, whose pixel verdicts differ
// from the traced curve.
bool isUndefinedMarker(const Expr *e) {
    return e && e->kind == NodeKind::Div && e->args.size() == 2 &&
           e->args[0] && e->args[0]->kind == NodeKind::Number &&
           e->args[0]->number == 0.0 && e->args[1] &&
           e->args[1]->kind == NodeKind::Number && e->args[1]->number == 0.0;
}

std::shared_ptr<Expr>
extractDomainGuards(const std::shared_ptr<Expr> &e,
                    std::vector<std::shared_ptr<Expr>> &guards) {
    if (!e)
        return e;
    if (e->kind == NodeKind::If && e->args.size() == 3 &&
        isUndefinedMarker(e->args[2].get())) {
        if (e->args[0])
            guards.push_back(e->args[0]);
        return extractDomainGuards(e->args[1], guards);
    }
    bool changed = false;
    std::vector<std::shared_ptr<Expr>> args;
    args.reserve(e->args.size());
    for (const auto &a : e->args) {
        std::shared_ptr<Expr> n = extractDomainGuards(a, guards);
        if (n != a)
            changed = true;
        args.push_back(n);
    }
    if (!changed)
        return e;
    std::shared_ptr<Expr> out = makeExpr(e->kind, std::move(args));
    out->number = e->number;
    out->var = e->var;
    out->paramName = e->paramName;
    return out;
}

// Rewrite an equality with a top-level denominator into F(x,y) = 0 while
// retaining every original denominator as a domain constraint.  Clearing
// lets the curve renderer work through a box that contains a pole, where the
// original division would be undefined, but the cleared equation alone is
// only equivalent on points where all those denominators are nonzero: a
// cancelled factor such as x/x would otherwise add its x=0 line as a
// spurious branch.  The predicates are kept on the Relation and intersected
// into every curve/point decision by the renderer.
Relation clearEqualityDenominators(const Relation &rel) {
    if (!rel.root || rel.root->kind != NodeKind::Eq)
        return rel;
    if (exprUsesGcd(rel.root.get()))
        return rel;
    std::vector<std::shared_ptr<Expr>> guards;
    std::shared_ptr<Expr> guarded = rel.root;
    if (rel.root->args.size() == 2) {
        auto gl = extractDomainGuards(rel.root->args[0], guards);
        auto gr = extractDomainGuards(rel.root->args[1], guards);
        if (gl != rel.root->args[0] || gr != rel.root->args[1])
            guarded = makeExpr(NodeKind::Eq, {gl, gr});
    }
    const bool hasDivision = containsDivision(guarded.get());
    if (!hasDivision && guards.empty())
        return rel;
    Relation out;
    out.originalRoot = rel.root;
    if (!hasDivision) {
        out.root = guarded;
    } else {
        RationalExpr l, r;
        std::shared_ptr<Expr> left, right;
        if (toRational(guarded->args[0], l) &&
            toRational(guarded->args[1], r)) {
            left = mulRationalPart(l.num, r.den);
            right = mulRationalPart(r.num, l.den);
        }
        if (left && right) {
            std::shared_ptr<Expr> reduced;
            if (cancelEqualAdditiveTerms(left, right, reduced))
                // Moving the equation to F=0 lets interval evaluation see the
                // cancellation, e.g. y = y + x becomes -x = 0 instead of two
                // overlapping intervals.
                out.root = makeExpr(NodeKind::Eq, {reduced, makeNumber(0.0)});
            else
                out.root = makeExpr(NodeKind::Eq, {left, right});
        } else {
            out.root = guarded;
        }
        // Collect denominators from the original tree, before rational
        // multiplication introduces/duplicates factors.  A constant nonzero
        // denominator (the common case for 1) carries no useful constraint.
        std::vector<std::shared_ptr<Expr>> dens;
        collectDenominators(guarded.get(), dens);
        for (const auto &den : dens) {
            if (!den)
                continue;
            if (den->kind == NodeKind::Number && den->number != 0.0)
                continue;
            out.domainPredicates.push_back(makeExpr(
                NodeKind::Ne, {den, makeNumber(0.0)}));
        }
    }
    for (const auto &g : guards)
        if (g)
            out.domainPredicates.push_back(g);
    for (const auto &p : rel.domainPredicates)
        out.domainPredicates.push_back(p);
    return out;
}

struct ParametricRenderer {
    using Clock = std::chrono::steady_clock;
    const ParametricCurve &curve;
    const RenderOptions &opt;
    int w = 0, h = 0, maxDepth = 16;
    double xmin = 0, xmax = 0, ymin = 0, ymax = 0, dx = 1, dy = 1;
    bool curveUncertain = false;
    bool timedOut = false, wasCancelled = false, noDeadline = false;
    bool sawDepthCap = false;
    bool traversedAll = false;
    Clock::time_point start{}, deadline{};
    long long evalCount = 0;
    int maxDepthSeen = 0;
    std::vector<unsigned char> state;
    std::vector<float> coverage;

    struct RangeInfo {
        double xlo = 0, xhi = 0, ylo = 0, yhi = 0;
        bool full = false;
        bool finite = false;
    };

    ParametricRenderer(const ParametricCurve &c, const RenderOptions &o)
        : curve(c), opt(o) {
        w = o.width;
        h = o.height;
        xmin = o.xmin; xmax = o.xmax;
        ymin = o.ymin; ymax = o.ymax;
        dx = (xmax - xmin) / w;
        dy = (ymax - ymin) / h;
        maxDepth = o.max_depth > 0 ? o.max_depth : 16;
        curveUncertain = o.curve_pixels_uncertain;
        if (const char *env = std::getenv("GQ_COMPAT_COLORS"))
            if (*env && std::string(env) != "0")
                curveUncertain = true;
        state.assign(size_t(w) * size_t(h), 0);
        coverage.assign(size_t(w) * size_t(h), 0.0f);
        start = Clock::now();
        if (o.deadline.time_since_epoch().count() != 0) {
            noDeadline = false;
            deadline = o.deadline;
        } else if (o.timeout_ms < 0) {
            noDeadline = true;
            deadline = start;
        } else {
            const int ms = o.timeout_ms > 0 ? o.timeout_ms : 4000;
            deadline = start + std::chrono::milliseconds(ms);
        }
    }

    bool aborted() const { return timedOut || wasCancelled; }

    void evalCheck() {
        ++evalCount;
        if ((evalCount & 0x3Fu) != 0)
            return;
        if (opt.cancelled && opt.cancelled())
            wasCancelled = true;
        if (!noDeadline && Clock::now() >= deadline)
            timedOut = true;
    }

    static Box paramBox(double a, double b) {
        Box box;
        box.x0 = a; box.x1 = b;
        box.y0 = a; box.y1 = b;
        return box;
    }

    bool rangeAt(double t0, double t1, RangeInfo &r) {
        const Box box = paramBox(t0, t1);
        Eval ex = evalArith(*curve.x, box);
        evalCheck();
        if (aborted())
            return false;
        Eval ey = evalArith(*curve.y, box);
        evalCheck();
        if (aborted())
            return false;
        r.full = ex.dom == Domain::Full && ey.dom == Domain::Full;
        const bool xf = arb_is_finite(ex.v);
        const bool yf = arb_is_finite(ey.v);
        const double inf = std::numeric_limits<double>::infinity();
        r.finite = xf && yf;
        r.xlo = xf ? arbLowDouble(ex.v) : -inf;
        r.xhi = xf ? arbHighDouble(ex.v) : inf;
        r.ylo = yf ? arbLowDouble(ey.v) : -inf;
        r.yhi = yf ? arbHighDouble(ey.v) : inf;
        return true;
    }

    bool evalPoint(double t, double &x, double &y) {
        const Box box = paramBox(t, t);
        Eval ex = evalArith(*curve.x, box);
        evalCheck();
        if (aborted())
            return false;
        Eval ey = evalArith(*curve.y, box);
        evalCheck();
        if (aborted())
            return false;
        if (ex.dom != Domain::Full || ey.dom != Domain::Full ||
            !arb_is_finite(ex.v) || !arb_is_finite(ey.v))
            return false;
        x = arbMidDouble(ex.v);
        y = arbMidDouble(ey.v);
        return std::isfinite(x) && std::isfinite(y);
    }

    static int lowerIndex(double q, int n) {
        if (!(q > 0.0))
            return 0;
        if (q >= double(n))
            return n;
        return int(std::floor(q));
    }

    static int upperIndex(double q, int n) {
        if (!(q > 0.0))
            return 0;
        if (q >= double(n))
            return n;
        return int(std::ceil(q));
    }

    bool outsideView(double lo, double hi, double vmin, double vmax) const {
        if (std::isfinite(hi) && hi < vmin)
            return true;
        if (std::isfinite(lo) && lo > vmax)
            return true;
        return false;
    }

    void markUncertainRange(const RangeInfo &r) {
        if (std::isnan(r.xlo) || std::isnan(r.xhi) ||
            std::isnan(r.ylo) || std::isnan(r.yhi))
            return;
        const int c0 = lowerIndex((r.xlo - xmin) / dx, w);
        const int c1 = upperIndex((r.xhi - xmin) / dx, w);
        const int r0 = lowerIndex((ymax - r.yhi) / dy, h);
        const int r1 = upperIndex((ymax - r.ylo) / dy, h);
        if (c0 >= c1 || r0 >= r1)
            return;
        for (int row = r0; row < r1; ++row) {
            for (int col = c0; col < c1; ++col) {
                const size_t p = size_t(row) * size_t(w) + size_t(col);
                state[p] = 2;
                coverage[p] = 0.0f;
            }
        }
    }

    static double distPointSegment(double px, double py,
                                   double u0, double v0,
                                   double u1, double v1) {
        const double sx = u1 - u0;
        const double sy = v1 - v0;
        const double len2 = sx * sx + sy * sy;
        double t = 0.0;
        if (len2 > 0.0)
            t = std::clamp(((px - u0) * sx + (py - v0) * sy) / len2,
                           0.0, 1.0);
        return std::hypot(px - (u0 + t * sx), py - (v0 + t * sy));
    }

    void addCurveSegment(double ax, double ay, double bx, double by) {
        const double u0 = (ax - xmin) / dx;
        const double v0 = (ymax - ay) / dy;
        const double u1 = (bx - xmin) / dx;
        const double v1 = (ymax - by) / dy;
        const double sw = std::max(0.25, opt.curve_stroke_width);
        const double radius = 0.5 * sw;
        const double reach = radius + 0.5;
        const int c0 = std::max(0, int(std::floor(std::min(u0, u1) - reach)));
        const int c1 = std::min(w, int(std::ceil(std::max(u0, u1) + reach)) + 1);
        const int r0 = std::max(0, int(std::floor(std::min(v0, v1) - reach)));
        const int r1 = std::min(h, int(std::ceil(std::max(v0, v1) + reach)) + 1);
        const double sx = u1 - u0;
        const double sy = v1 - v0;
        const double len2 = sx * sx + sy * sy;
        const unsigned char found = curveUncertain ? 2 : 1;
        for (int row = r0; row < r1; ++row) {
            const double py = double(row) + 0.5;
            for (int col = c0; col < c1; ++col) {
                const double px = double(col) + 0.5;
                double t = 0.0;
                if (len2 > 0.0)
                    t = std::clamp(((px - u0) * sx + (py - v0) * sy) / len2,
                                   0.0, 1.0);
                const double d = std::hypot(px - (u0 + t * sx),
                                            py - (v0 + t * sy));
                const double cov = std::clamp(radius + 0.5 - d, 0.0, 1.0);
                if (cov <= 0.0)
                    continue;
                const size_t p = size_t(row) * size_t(w) + size_t(col);
                if (cov > coverage[p])
                    coverage[p] = float(cov);
                state[p] = found;
            }
        }
    }

    bool tryTrace(double t0, double t1, const RangeInfo &r, int depthLeft) {
        if (!r.full || !r.finite)
            return false;
        const Box tb = paramBox(t0, t1);
        if (!exprContinuousOnBox(*curve.x, tb) ||
            !exprContinuousOnBox(*curve.y, tb))
            return false;
        double ax = 0, ay = 0, bx = 0, by = 0;
        if (!evalPoint(t0, ax, ay) || !evalPoint(t1, bx, by))
            return false;
        const double u0 = (ax - xmin) / dx;
        const double v0 = (ymax - ay) / dy;
        const double u1 = (bx - xmin) / dx;
        const double v1 = (ymax - by) / dy;
        // The range box is a convex enclosure of the subarc.  Distance to a
        // segment is convex, so checking its four corners bounds every point
        // of the subarc.  A quarter-pixel tolerance keeps each piecewise
        // chord within a quarter of a pixel of the true curve.
        const double cornersX[4] = {r.xlo, r.xhi, r.xlo, r.xhi};
        const double cornersY[4] = {r.ylo, r.ylo, r.yhi, r.yhi};
        for (int i = 0; i < 4; ++i) {
            const double cx = cornersX[i];
            const double cy = cornersY[i];
            if (!std::isfinite(cx) || !std::isfinite(cy))
                return false;
            const double u = (cx - xmin) / dx;
            const double v = (ymax - cy) / dy;
            if (distPointSegment(u, v, u0, v0, u1, v1) > 0.25)
                return false;
        }
        if (outsideView(r.xlo, r.xhi, xmin, xmax) ||
            outsideView(r.ylo, r.yhi, ymin, ymax))
            return true;
        addCurveSegment(ax, ay, bx, by);
        const int used = maxDepth - depthLeft;
        if (used > maxDepthSeen)
            maxDepthSeen = used;
        return true;
    }

    void process(double t0, double t1, int depthLeft) {
        if (aborted())
            return;
        RangeInfo r;
        if (!rangeAt(t0, t1, r))
            return;
        if (outsideView(r.xlo, r.xhi, xmin, xmax) ||
            outsideView(r.ylo, r.yhi, ymin, ymax))
            return;
        if (tryTrace(t0, t1, r, depthLeft))
            return;
        if (depthLeft <= 0) {
            markUncertainRange(r);
            sawDepthCap = true;
            maxDepthSeen = maxDepth;
            return;
        }
        const double mid = 0.5 * (t0 + t1);
        if (!(t0 < mid && mid < t1)) {
            markUncertainRange(r);
            sawDepthCap = true;
            maxDepthSeen = maxDepth;
            return;
        }
        process(t0, mid, depthLeft - 1);
        if (!aborted())
            process(mid, t1, depthLeft - 1);
    }

    RenderResult snapshot(bool intermediate) {
        RenderResult res;
        res.width = w;
        res.height = h;
        res.rgba.assign(size_t(w) * size_t(h) * 4, 0);
        res.type = "parametric";
        res.timed_out = timedOut;
        res.max_depth_reached = maxDepthSeen;
        res.eval_count = evalCount;
        res.time_ms = std::chrono::duration<double, std::milli>(
            Clock::now() - start).count();
        if (opt.keep_state)
            res.state.resize(size_t(w) * size_t(h));
        // Before the parameter sweep finishes, pixels the curve has not reached
        // are still undecided, not false.  Only the finished sweep may clear
        // the rest of the image.  An aborted sweep likewise cannot claim that
        // the missing parameter range contains no curve.
        for (int row = 0; row < h; ++row) {
            for (int col = 0; col < w; ++col) {
                const size_t p = size_t(row) * size_t(w) + size_t(col);
                unsigned char s = state[p];
                if (s == 0 && (intermediate || aborted() || !traversedAll))
                    s = 2;
                if (curveUncertain && s == 1)
                    s = 2;
                const double cov = coverage[p];
                unsigned char alpha = 0;
                if (s == 1) {
                    ++res.pixels_true;
                    alpha = static_cast<unsigned char>(
                        std::clamp(cov, 0.0, 1.0) * 255.0 + 0.5);
                } else if (s == 2) {
                    ++res.pixels_uncertain;
                    const double a = cov > 0.0 ? 0.35 * cov : 0.35;
                    alpha = static_cast<unsigned char>(a * 255.0 + 0.5);
                }
                res.rgba[p * 4 + 0] = alpha;
                res.rgba[p * 4 + 1] = alpha;
                res.rgba[p * 4 + 2] = alpha;
                res.rgba[p * 4 + 3] = alpha;
                if (opt.keep_state)
                    res.state[p] = s;
            }
        }
        // Empty pixels are decided false once the sweep has finished; only
        // an incomplete sweep (or an exhausted budget) leaves them uncertain.
        res.pixels_complete = w * h - res.pixels_uncertain;
        const bool done = !intermediate && !aborted() && traversedAll;
        res.complete = done && res.pixels_uncertain == 0 && !sawDepthCap;
        if (wasCancelled)
            res.stop_reason = StopReason::Cancelled;
        else if (timedOut)
            res.stop_reason = StopReason::Timeout;
        else if (!done)
            res.stop_reason = StopReason::Unknown;
        else if (sawDepthCap)
            res.stop_reason = StopReason::DepthCap;
        else
            res.stop_reason = StopReason::FrontierExhausted;
        return res;
    }

    void run(RenderResult &out, RenderProgressFn progress, void *user) {
        const double period = curve.period;
        const int chunks = period > 0.0 ? 16 : 1;
        for (int i = 0; i < chunks; ++i) {
            const double a = period > 0.0 ? period * double(i) / chunks : 0.0;
            const double b = period > 0.0 ? period * double(i + 1) / chunks : 1.0;
            process(a, b, maxDepth);
            if (aborted())
                break;
            if (progress && i + 1 < chunks) {
                RenderResult snap = snapshot(true);
                progress(snap, user);
            }
        }
        traversedAll = !aborted();
        out = snapshot(false);
        // The GUI keeps the last callback frame as its canvas image and uses
        // the return value only for the status bar.  Publish the finished
        // sweep as a real frame too; otherwise the visible image stays at the
        // 15/16 intermediate, where the unreached background is still
        // uncertain, even though the final statistics claim completion.
        if (progress)
            progress(out, user);
    }
};

// Single-pass render.  Validation, threading and antialiasing belong to
// renderRelation; this only fills `out` for the options it is handed.
bool renderCore(const Relation &relIn, const RenderOptions &opts, RenderResult &out) {
    Relation normalized;
    const Relation *use = &relIn;
    // A top-level denominator creates a pole line.  The geometric curve
    // renderer cannot prove continuity across that line and leaves holes in
    // any branch that crosses it, so normalise the equality to F(x,y)=0 by
    // clearing denominators.  GQ_CLEAR_DENOMS=0 restores the raw AST for
    // debugging.
    bool clearDenoms = true;
    if (const char *v = std::getenv("GQ_CLEAR_DENOMS"))
        if (*v && std::string(v) == "0")
            clearDenoms = false;
    if (clearDenoms) {
        normalized = clearEqualityDenominators(relIn);
        use = &normalized;
    }
    const Relation &rel = *use;
    out = RenderResult{};
    if (!rel.root)
        return false;
    // x=f(t) && y=g(t) is a parametric curve.  Recognise this exact
    // conjunction before the 2-D quadtree sees an unbound parameter, which it
    // can only classify as uncertain.
    ParametricCurve parametric;
    // A gcd relation is defined on rational points only in the places that
    // matter here (measure-zero rays/lines), and the parametric sweep samples
    // finitely many x values, so it would miss them.  Leave every relation
    // calling gcd() to the quadtree renderer, whose leaf witness search
    // handles the rational solutions.
    if (!exprUsesGcd(rel.root.get()) &&
        extractParametricCurve(rel, parametric)) {
        ParametricRenderer renderer(parametric, opts);
        renderer.run(out, nullptr, nullptr);
        return true;
    }
    Renderer renderer(rel, opts);
    renderer.run(out);
    return true;
}

} // namespace

const char *stopReasonName(StopReason reason) {
    switch (reason) {
    case StopReason::TargetReached: return "target reached";
    case StopReason::FrontierExhausted: return "frontier exhausted";
    case StopReason::LeafLimit: return "sub-pixel limit";
    case StopReason::DepthCap: return "depth cap";
    case StopReason::Timeout: return "timeout";
    case StopReason::Cancelled: return "cancelled";
    default: return "unknown";
    }
}

// Highest resolution a single render may ask for.  8192x8192 is 256 MB of
// pixels, which the exporter and the CLI can still allocate.
constexpr int kMaxRenderSize = 8192;

bool renderRelation(const Relation &rel, const RenderOptions &opts, RenderResult &out) {
    out = RenderResult{};
    if (!rel.root)
        return false;
    if (!(opts.xmin < opts.xmax) || !(opts.ymin < opts.ymax) ||
        !std::isfinite(opts.xmin) || !std::isfinite(opts.xmax) ||
        !std::isfinite(opts.ymin) || !std::isfinite(opts.ymax))
        return false;
    if (opts.width < 1 || opts.height < 1 || opts.width > kMaxRenderSize ||
        opts.height > kMaxRenderSize)
        return false;
    // Antialiasing supersamples: the relation is rendered at width*aa by
    // height*aa and every output pixel averages its aa*aa sub-samples.
    int aa = opts.antialias < 1 ? 1 : (opts.antialias > 4 ? 4 : opts.antialias);
    // The geometric curve renderer already antialiases its one-pixel stroke
    // in output space.  Supersampling it as well would both waste aa*aa
    // work and discard the per-subpixel coverage in the averaging loop
    // below (which only counts state==1).  Render once at output resolution.
    if (aa > 1 && rel.root && rel.root->kind == NodeKind::Eq &&
        !exprUsesGcd(rel.root.get())) {
        RenderOptions direct = opts;
        direct.antialias = 1;
        if (!renderCore(rel, direct, out))
            return false;
        out.antialias_applied = aa;
        return true;
    }
    // A fine sub-sample costs 4 bytes of RGBA plus 1 byte of verdict,
    // so 128M sub-samples peak at roughly 640 MB: enough for a 4096x4096
    // export at 2x, while an 8192x8192 export drops to 1x instead of
    // trying to allocate 1.3 GB.
    const long long budget = 128LL * 1024LL * 1024LL;
    while (aa > 1 && 1LL * opts.width * aa * opts.height * aa > budget)
        --aa;
    if (aa == 1) {
        if (!renderCore(rel, opts, out))
            return false;
        out.antialias_applied = 1;
        return true;
    }

    // The sub-samples are point samples, so the leaf box must be allowed to
    // get down to a single sub-sample: raise the depth cap by the number of
    // extra subdivisions and turn the leaf refinement pass off (it samples
    // four quarter points inside one output pixel and would blur the edge).
    RenderOptions fine = opts;
    fine.antialias = 1;
    fine.preview_antialias = false;
    fine.leaf_refine = false;
    fine.keep_state = true;
    fine.curve_stroke_width = double(aa);
    fine.max_depth = opts.max_depth + (aa == 2 ? 1 : 2);
    fine.width = opts.width * aa;
    fine.height = opts.height * aa;
    RenderResult hi;
    if (!renderCore(rel, fine, hi))
        return false;

    const std::size_t n = std::size_t(opts.width) * std::size_t(opts.height);
    out = RenderResult{};
    out.width = opts.width;
    out.height = opts.height;
    out.rgba.assign(n * 4, 0);
    out.eval_count = hi.eval_count;
    out.time_ms = hi.time_ms;
    out.type = hi.type;
    out.timed_out = hi.timed_out;
    out.stop_reason = hi.stop_reason;
    out.max_depth_reached = hi.max_depth_reached;
    out.antialias_applied = aa;
    const int sub = aa * aa;
    for (int row = 0; row < out.height; ++row) {
        for (int col = 0; col < out.width; ++col) {
            int sum = 0;
            bool undecided = false;
            for (int j = 0; j < aa; ++j) {
                for (int i = 0; i < aa; ++i) {
                    const std::size_t q =
                        std::size_t(row * aa + j) * std::size_t(fine.width) +
                        std::size_t(col * aa + i);
                    const unsigned char s = hi.state[q];
                    if (s == 1)
                        sum += 255;
                    else if (s == 2) {
                        // An undecided sub-sample is not evidence of coverage.
                        // Counting it (the old +128) painted pixels the
                        // interval test could not prove and made the reported
                        // "measured coverage" a guess.
                        undecided = true;
                    }
                }
            }
            const std::size_t p = std::size_t(row) * std::size_t(out.width) +
                                  std::size_t(col);
            // Colour comes from the sub-sample nearest the output centre.
            const std::size_t qc =
                std::size_t(row * aa + aa / 2) * std::size_t(fine.width) +
                std::size_t(col * aa + aa / 2);
            out.rgba[p * 4 + 0] = hi.rgba[qc * 4 + 0];
            out.rgba[p * 4 + 1] = hi.rgba[qc * 4 + 1];
            out.rgba[p * 4 + 2] = hi.rgba[qc * 4 + 2];
            const double cov = double(sum) / (255.0 * double(sub));
            out.rgba[p * 4 + 3] = (unsigned char)(int(255.0 * cov + 0.5));
            if (cov >= 0.5)
                ++out.pixels_true;
            else if (cov > 0.0)
                ++out.pixels_partial;
            if (undecided)
                ++out.pixels_uncertain;
        }
    }
    out.pixels_complete = int(n) - out.pixels_uncertain;
    out.complete = out.pixels_uncertain == 0 && !out.timed_out &&
                   out.stop_reason != StopReason::Cancelled;
    return true;
}

bool renderRelationProgressive(const Relation &rel, const RenderOptions &opts,
                               double target_percent,
                               RenderProgressFn progress, void *user,
                               RenderResult &out) {
    out = RenderResult{};
    if (!rel.root)
        return false;
    if (!(opts.xmin < opts.xmax) || !(opts.ymin < opts.ymax) ||
        !std::isfinite(opts.xmin) || !std::isfinite(opts.xmax) ||
        !std::isfinite(opts.ymin) || !std::isfinite(opts.ymax))
        return false;
    if (opts.width < 1 || opts.height < 1 || opts.width > kMaxRenderSize ||
        opts.height > kMaxRenderSize)
        return false;
    // The preview path must use the same algebraic normalisation as the
    // complete renderer; otherwise a denominator makes every dense view
    // exhaust its budget in the progressive front end.
    Relation normalized;
    const Relation *use = &rel;
    bool clearDenoms = true;
    if (const char *v = std::getenv("GQ_CLEAR_DENOMS"))
        if (*v && std::string(v) == "0")
            clearDenoms = false;
    if (clearDenoms) {
        normalized = clearEqualityDenominators(rel);
        use = &normalized;
    }
    ParametricCurve parametric;
    if (!exprUsesGcd(use->root.get()) &&
        extractParametricCurve(*use, parametric)) {
        ParametricRenderer renderer(parametric, opts);
        renderer.run(out, progress, user);
        return true;
    }
    Renderer renderer(*use, opts);
    return renderer.runProgressive(out, target_percent, progress, user);
}

} // namespace gq
