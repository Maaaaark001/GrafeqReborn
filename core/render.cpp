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
#include <future>
#include <limits>
#include <map>
#include <thread>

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

#if defined(__x86_64__) || defined(__i386__)
// Cycle counter for the optional GQ_EVAL_STATS breakdown.  It is only read
// when the statistics are switched on, so a normal render pays nothing.
inline unsigned long long rdtscNow() { return __builtin_ia32_rdtsc(); }
#else
inline unsigned long long rdtscNow() { return 0; }
#endif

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
    bool usesGcd = false;
    // The progressive frontier is classified by several threads at once, so
    // the counters and flags below are atomic.
    std::atomic<int> maxDepthSeen{0};
    std::atomic<bool> sawDepthCap{false};
    std::atomic<bool> wasCancelled{false};
    std::vector<unsigned char> state; // 0=false, 1=true, 2=uncertain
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

    Renderer(const Relation &r, const RenderOptions &o, int depth0 = 0)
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
        if (const char *env = std::getenv("GQ_COMPAT_COLORS"))
            if (*env && std::string(env) != "0")
                curveUncertain = true;
        leafRefine = o.leaf_refine;
        keepState = o.keep_state;
        if (const char *env = std::getenv("GQ_LEAF_REFINE"))
            if (*env && std::string(env) != "0")
                leafRefine = true;
        if (const char *env = std::getenv("GQ_NO_LEAF_REFINE"))
            if (*env && std::string(env) != "0")
                leafRefine = false;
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
        // Double-precision interval pre-pass: decides the easy boxes at a
        // fraction of Arb's cost.  Anything it cannot prove falls through to
        // the rigorous evaluator, so the verdict is always sound.  The
        // GQ_NO_FAST_EVAL switch exists for the regression tests, which
        // compare the two paths pixel for pixel.
        static const bool noFast = []() {
            const char *v = std::getenv("GQ_NO_FAST_EVAL");
            return v && *v && std::string(v) != "0";
        }();
        if (!noFast) {
            const unsigned long long t1 = stats ? rdtscNow() : 0;
            const Tri fast = evalBoolFast(*rel.root, b);
            if (stats) cycPred += rdtscNow() - t1;
            if (fast != Tri::Unknown) {
                ++fastCount;
                if (fast == Tri::True) ++fastTrue; else ++fastFalse;
                return fast;
            }
            // The box provably contains both a satisfying and a failing
            // point, so no sound evaluator can decide it: skip the Arb
            // fallback, which would only spend 80-bit arithmetic to reach
            // the same Unknown.  Boxes without such witnesses still fall
            // through, so nothing that Arb could prove is lost.
            const unsigned long long t3 = stats ? rdtscNow() : 0;
            const bool straddles = evalStraddlesFast(*rel.root, b);
            if (stats) cycStraddle += rdtscNow() - t3;
            if (straddles) {
                ++fastStraddle;
                return Tri::Unknown;
            }
        }
        ++arbCount;
        const unsigned long long t2 = stats ? rdtscNow() : 0;
        const Tri t = evalBool(*rel.root, b);
        if (stats) cycArbPred += rdtscNow() - t2;
        if (t == Tri::True) ++arbTrue; else if (t == Tri::False) ++arbFalse; else ++arbUnknown;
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

    void fillRect(const Box &b, unsigned char value) {
        int px0, px1, py0, py1;
        pixelRange(b, px0, px1, py0, py1);
        if (value == 0)
            return;
        for (int y = py0; y < py1; ++y) {
            unsigned char *row = state.data() + size_t(y) * size_t(w);
            for (int x = px0; x < px1; ++x) {
                if (value == 1)
                    row[x] = 1;
                else if (row[x] != 1)
                    row[x] = 2;
            }
        }
    }

    void markCenterPixel(const Box &b, unsigned char value) {
        const double cx = 0.5 * (b.x0 + b.x1);
        const double cy = 0.5 * (b.y0 + b.y1);
        int j = int(std::floor((cx - xmin) / dx));
        int i = int(std::floor((topY - cy) / dy));
        j = std::max(0, std::min(w - 1, j));
        i = std::max(0, std::min(h - 1, i));
        unsigned char &s = state[size_t(i) * size_t(w) + size_t(j)];
        if (value == 1)
            s = 1;
        else if (s != 1)
            s = 2;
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
        return rel.root && rel.root->kind == NodeKind::Eq &&
               rel.root->args.size() == 2 && !usesGcd;
    }

    enum class LeafProof { Empty, Solution, Unknown };

    LeafProof proveLeaf(const Box &b, int extraDepth) {
        if (timedOut || wasCancelled)
            return LeafProof::Unknown;
        const Tri t = evalPredicate(b);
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

    bool ivtForEquality(const Expr &eq, const Box &b) {
        if (eq.kind != NodeKind::Eq || eq.args.size() != 2)
            return false;
        const Expr &left = *eq.args[0];
        const Expr &right = *eq.args[1];
        if (!exprContinuousOnBox(left, b) || !exprContinuousOnBox(right, b))
            return false;
        auto cached = ivtDiffs.find(&eq);
        if (cached == ivtDiffs.end()) {
            auto diff = std::make_shared<Expr>();
            diff->kind = NodeKind::Sub;
            diff->args.push_back(eq.args[0]);
            diff->args.push_back(eq.args[1]);
            cached = ivtDiffs.emplace(&eq, diff).first;
        }
        const Expr &diffExpr = *cached->second;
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
        if (rel.root->kind == NodeKind::Eq)
            return ivtForEquality(*rel.root, b);
        if (rel.root->kind == NodeKind::Or)
            return equationIVTInOr(*rel.root, b);
        if (rel.root->kind == NodeKind::And) {
            std::vector<const Expr *> conjuncts;
            collectConjuncts(*rel.root, conjuncts);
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
        return false;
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
        unsigned char &s = state[size_t(i) * size_t(w) + size_t(j)];
        if (value == 1)
            s = 1;
        else if (s != 1)
            s = 2;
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
                        unsigned char &s =
                            state[size_t(y) * size_t(w) + size_t(x)];
                        if (proof == LeafProof::Solution && found == 1)
                            s = 1;
                        else if (s != 1)
                            s = 2;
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
                        unsigned char &s =
                            state[size_t(y) * size_t(w) + size_t(x)];
                        if (found == 1)
                            s = 1;
                        else if (s != 1)
                            s = 2;
                    } else if (undecided) {
                        unsigned char &s =
                            state[size_t(y) * size_t(w) + size_t(x)];
                        if (s != 1)
                            s = 2;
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
        if (undecided) {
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

    void run(RenderResult &res) {
        const unsigned long long tRun0 = stats ? rdtscNow() : 0;
        Box rootBox{xmin, xmax, ymin, ymax};
        renderBox(rootBox, startDepth);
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
            res.state = state;
        // Record *why* the tree stopped.  "No uncertain pixels" and "ran out
        // of time" both used to look like complete = true, which made a
        // truncated render indistinguishable from a finished one.
        if (timedOut)
            res.stop_reason = StopReason::Timeout;
        else if (wasCancelled) {
            res.stop_reason = StopReason::Cancelled;
            res.complete = false;
        }
        else if (sawDepthCap)
            res.stop_reason = StopReason::DepthCap;
        else if (nu > 0)
            res.stop_reason = StopReason::LeafLimit;
        else
            res.stop_reason = StopReason::FrontierExhausted;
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
                res.rgba[p + 3] = 255;
            } else if (s == 2) {
                res.rgba[p + 3] = 105;
            }
        }
        if (opt.antialias > 1)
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
            res.state = state; // supersamplers need the per-pixel verdicts
        res.eval_count = evalCount;
        res.time_ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
        res.type = relationTypeName(rel);
        res.rgba.assign(size_t(w) * size_t(h) * 4, 0);
        for (size_t i = 0; i < state.size(); ++i) {
            const unsigned char s = state[i];
            const size_t p = i * 4;
            if (s == 1)
                res.rgba[p + 3] = 255;
            else if (s == 2)
                res.rgba[p + 3] = 105;
        }
        if (shade && opt.antialias > 1)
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
                            std::vector<LeafPixel> &uncPix) {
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
                        rayWitness(cell, wx, wy)) {
                        if (curveUncertain)
                            uncPix.push_back(LeafPixel{x, y});
                        else
                            truePix.push_back(LeafPixel{x, y});
                    } else if (undecided) {
                        uncPix.push_back(LeafPixel{x, y});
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
        resolvedTrue.clear();
        resolvedUncertain.clear();
        resolvedTruePixels.clear();
        resolvedUncertainPixels.clear();
        frontier.clear();
        frontier.push_back(Box{xmin, xmax, ymin, ymax});
        const double target = targetPercent > 0.0 ? std::min(100.0, targetPercent) : 100.0;
        int depth = 0;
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
                                               p.tp, p.up);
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
                    next.insert(next.end(), p.n.begin(), p.n.end());
                }
            } else {
                for (const Box &b : frontier)
                    processFrontierBox(b, depth, resolvedTrue, resolvedUncertain,
                                       next, resolvedTruePixels,
                                       resolvedUncertainPixels);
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
// Single-pass render.  Validation, threading and antialiasing belong to
// renderRelation; this only fills `out` for the options it is handed.
bool renderCore(const Relation &rel, const RenderOptions &opts, RenderResult &out) {
    out = RenderResult{};
    if (!rel.root)
        return false;
    // Large one-shot renders (export / gqcli render) are split into
    // pixel-aligned tiles, each the quadtree node at depth `splitDepth`, so a
    // tile classifies exactly like the single-thread quadtree would.  The
    // old 4-way split capped scaling at four threads; this uses up to 64
    // tiles (a 3-level split), bounded by the core count.  Small/odd images
    // and single-core machines stay on the single-thread path.
    const unsigned hwThreads = std::thread::hardware_concurrency();
    const long long pixels = 1LL * opts.width * opts.height;
    const bool forceSingle = std::getenv("GQ_SINGLE_THREAD") != nullptr;
    int splitDepth = 0;
    if (!forceSingle && hwThreads >= 2 && pixels >= 120LL * 120LL) {
        const int want = int(hwThreads < 64 ? hwThreads : 64);
        while (splitDepth < 3) {
            const int next = splitDepth + 1;
            const int side = 1 << next;
            if ((opts.width % side) != 0 || (opts.height % side) != 0)
                break;
            if ((side * side) >= want)
                break;
            splitDepth = next;
        }
    }
    if (splitDepth > 0) {
        const int side = 1 << splitDepth;
        const int tiles = side * side;
        const int tw = opts.width / side;
        const int th = opts.height / side;
        struct Part {
            int col0 = 0;
            int row0 = 0;
            RenderResult res;
        };
        const auto t0 = Clock::now();
        const double twx = (opts.xmax - opts.xmin) / side;
        const double twy = (opts.ymax - opts.ymin) / side;
        std::vector<std::future<Part>> futures;
        futures.reserve(std::size_t(tiles));
        for (int ty = 0; ty < side; ++ty) {
            for (int tx = 0; tx < side; ++tx) {
                RenderOptions sub = opts;
                // Every tile shares one absolute deadline: a per-tile timeout
                // would let the wall clock run to tiles x budget and leave
                // seams where tiles stop at different depths.
                if (sub.deadline.time_since_epoch().count() == 0 &&
                    opts.timeout_ms >= 0)
                    sub.deadline = t0 + std::chrono::milliseconds(opts.timeout_ms);
                sub.xmin = opts.xmin + tx * twx;
                sub.xmax = sub.xmin + twx;
                // ty = 0 is the bottom tile (ymin..), matching the quadtree
                // order, so its image rows are the last `th` rows.
                sub.ymin = opts.ymin + ty * twy;
                sub.ymax = sub.ymin + twy;
                sub.width = tw;
                sub.height = th;
                const int col0 = tx * tw;
                const int row0 = (side - 1 - ty) * th;
                futures.push_back(std::async(std::launch::async,
                    [&rel, sub, col0, row0, splitDepth] {
                Part part;
                part.col0 = col0;
                part.row0 = row0;
                Renderer renderer(rel, sub, splitDepth);
                renderer.run(part.res);
                return part;
                }));
            }
        }
        out = RenderResult{};
        out.width = opts.width;
        out.height = opts.height;
        out.rgba.assign(std::size_t(opts.width) * std::size_t(opts.height) * 4, 0);
        if (opts.keep_state)
            out.state.assign(std::size_t(opts.width) * std::size_t(opts.height), 0);
        bool allComplete = true;
        for (auto &f : futures) {
            Part part = f.get();
            if (!part.res.complete)
                allComplete = false;
            out.pixels_true += part.res.pixels_true;
            out.pixels_uncertain += part.res.pixels_uncertain;
            out.pixels_complete += part.res.pixels_complete;
            out.eval_count += part.res.eval_count;
            out.timed_out = out.timed_out || part.res.timed_out;
            if (part.res.stop_reason == StopReason::Timeout)
                out.stop_reason = StopReason::Timeout;
            else if (part.res.stop_reason == StopReason::Cancelled &&
                     out.stop_reason != StopReason::Timeout)
                out.stop_reason = StopReason::Cancelled;
            else if (part.res.stop_reason == StopReason::DepthCap &&
                     out.stop_reason != StopReason::Timeout)
                out.stop_reason = StopReason::DepthCap;
            else if (part.res.stop_reason == StopReason::LeafLimit &&
                     out.stop_reason == StopReason::Unknown)
                out.stop_reason = StopReason::LeafLimit;
            if (part.res.max_depth_reached > out.max_depth_reached)
                out.max_depth_reached = part.res.max_depth_reached;
            const std::size_t pixelBytes = 4;
            const int cellW = part.res.width;
            for (int y = 0; y < part.res.height; ++y) {
                unsigned char *dst = out.rgba.data() +
                    (std::size_t(part.row0) + std::size_t(y)) * std::size_t(opts.width) * pixelBytes +
                    std::size_t(part.col0) * pixelBytes;
                const unsigned char *src = part.res.rgba.data() +
                    std::size_t(y) * std::size_t(cellW) * pixelBytes;
                std::memcpy(dst, src, std::size_t(cellW) * pixelBytes);
                if (!out.state.empty()) {
                unsigned char *sdst = out.state.data() +
                    (std::size_t(part.row0) + std::size_t(y)) * std::size_t(opts.width) +
                    std::size_t(part.col0);
                const unsigned char *ssrc = part.res.state.data() +
                    std::size_t(y) * std::size_t(cellW);
                std::memcpy(sdst, ssrc, std::size_t(cellW));
                }
            }
        }
        if (out.stop_reason == StopReason::Unknown)
            out.stop_reason = StopReason::FrontierExhausted;
        out.complete = allComplete && out.pixels_uncertain == 0 &&
                       !out.timed_out &&
                       out.stop_reason != StopReason::Cancelled;
        out.time_ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
        out.type = relationTypeName(rel);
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
    Renderer renderer(rel, opts);
    return renderer.runProgressive(out, target_percent, progress, user);
}

} // namespace gq
