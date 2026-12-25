#include "gq.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <future>
#include <map>
#include <thread>

namespace gq {

namespace {

using Clock = std::chrono::steady_clock;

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
    int maxDepthSeen = 0;
    bool sawDepthCap = false;
    std::vector<unsigned char> state; // 0=false, 1=true, 2=uncertain
    unsigned long long evalCount = 0;
    bool timedOut = false;
    bool noDeadline = false;
    Clock::time_point start;
    Clock::time_point deadline;
    std::vector<Box> resolvedTrue;
    std::vector<Box> resolvedUncertain;
    std::vector<Box> frontier;
    // Cached (left - right) of the equality the IVT test looks at: one
    // expression evaluation per sample point instead of two.
    std::map<const Expr *, std::shared_ptr<Expr>> ivtDiffs;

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
        if (o.timeout_ms < 0) {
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
        if ((evalCount & 0xFFu) == 0 && expired())
            timedOut = true;
    }

    Tri evalPredicate(const Box &b) {
        ++evalCount;
        evalCheck();
        return evalBool(*rel.root, b);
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
        Eval v = evalArith(diffExpr, p);
        ++evalCount;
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
        const double xs[3] = {b.x0, 0.5 * (b.x0 + b.x1), b.x1};
        const double ys[3] = {b.y0, 0.5 * (b.y0 + b.y1), b.y1};
        bool havePos = false, haveNeg = false;
        bool allOk = true;
        for (int i = 0; i < 3; ++i) {
            for (int j = 0; j < 3; ++j) {
                bool ok = true;
                const int s = pointSign(diffExpr, xs[j], ys[i], &ok);
                if (!ok) {
                    allOk = false;
                    continue;
                }
                if (s == 0)
                    return true;
                if (s > 0) havePos = true;
                if (s < 0) haveNeg = true;
            }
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
    bool sampleLeaf(const Box &b, bool &undecided) {
        undecided = false;
        const double cx = 0.5 * (b.x0 + b.x1);
        const double cy = 0.5 * (b.y0 + b.y1);
        const Tri t = samplePoint(cx, cy);
        if (t == Tri::True)
            return true;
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
                if (q == Tri::True)
                    return true;
                if (q == Tri::Unknown)
                    undecided = true;
            }
        }
        return false;
    }

    void handlePixelLeaf(const Box &b) {
        bool undecided = false;
        const bool inside = sampleLeaf(b, undecided);
        const unsigned char found = curveUncertain ? 2 : 1;
        if (inside) {
            markCenterPixel(b, found);
            return;
        }
        if (undecided) {
            markCenterPixel(b, 2);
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
        if (timedOut) {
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
        else if (sawDepthCap)
            res.stop_reason = StopReason::DepthCap;
        else if (nu > 0)
            res.stop_reason = StopReason::LeafLimit;
        else
            res.stop_reason = StopReason::FrontierExhausted;
        res.eval_count = evalCount;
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
    }

    // ---- progressive, breadth-first refinement ----

    bool pixelSatisfies(const Box &b) {
        bool undecided = false;
        return sampleLeaf(b, undecided);
    }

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
    }

    bool runProgressive(RenderResult &res, double targetPercent,
                        RenderProgressFn progress, void *user) {
        resolvedTrue.clear();
        resolvedUncertain.clear();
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
            for (size_t i = 0; i < frontier.size(); ++i) {
                const Box b = frontier[i];
                if (cancelled()) {
                    for (size_t j = i; j < frontier.size(); ++j)
                        next.push_back(frontier[j]);
                    wasCancelled = true;
                    break;
                }
                if (timedOut) {
                    next.push_back(b);
                    continue;
                }
                const Tri t = evalPredicate(b);
                if (t == Tri::True) {
                    resolvedTrue.push_back(b);
                    continue;
                }
                if (t == Tri::False)
                    continue;
                if (timedOut) {
                    next.push_back(b);
                    continue;
                }

                int px0, px1, py0, py1;
                pixelRange(b, px0, px1, py0, py1);
                const bool onePixel = isLeafBox(b, px0, px1, py0, py1);
                if (onePixel) {
                    if (pixelSatisfies(b))
                        resolvedTrue.push_back(b);
                    else
                        resolvedUncertain.push_back(b);
                    continue;
                }
                if (depth >= maxDepth) {
                    resolvedUncertain.push_back(b);
                    continue;
                }
                const double xm = 0.5 * (b.x0 + b.x1);
                const double ym = 0.5 * (b.y0 + b.y1);
                if (xm == b.x0 || xm == b.x1 || ym == b.y0 || ym == b.y1) {
                    resolvedUncertain.push_back(b);
                    continue;
                }
                next.push_back(Box{b.x0, xm, b.y0, ym});
                next.push_back(Box{xm, b.x1, b.y0, ym});
                next.push_back(Box{b.x0, xm, ym, b.y1});
                next.push_back(Box{xm, b.x1, ym, b.y1});
            }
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
    // Large one-shot renders (export / gqcli render) are split into the four
    // quadtree children of the root when both dimensions are even, so the
    // four rectangle roots are pixel-aligned and classify exactly like the
    // single-thread quadtree.  Small/odd images and single-core machines stay
    // on the simple single-thread path.
    const unsigned hwThreads = std::thread::hardware_concurrency();
    const long long pixels = 1LL * opts.width * opts.height;
    const bool forceSingle = std::getenv("GQ_SINGLE_THREAD") != nullptr;
    const bool canSplit = !forceSingle && hwThreads >= 2 &&
        pixels >= 120LL * 120LL && (opts.width % 2) == 0 && (opts.height % 2) == 0;
    if (canSplit) {
        struct Part {
            int col0 = 0;
            int row0 = 0;
            RenderResult res;
        };
        const auto t0 = Clock::now();
        const double xm = 0.5 * (opts.xmin + opts.xmax);
        const double ym = 0.5 * (opts.ymin + opts.ymax);
        const int cw = opts.width / 2;
        const int ch = opts.height / 2;
        const Box cells[4] = {
            {opts.xmin, xm, opts.ymin, ym},
            {xm, opts.xmax, opts.ymin, ym},
            {opts.xmin, xm, ym, opts.ymax},
            {xm, opts.xmax, ym, opts.ymax},
        };
        std::vector<std::future<Part>> futures;
        futures.reserve(4);
        for (int cy = 0; cy < 2; ++cy) {
            for (int cx = 0; cx < 2; ++cx) {
                RenderOptions sub = opts;
                const Box &cell = cells[cy * 2 + cx];
                sub.xmin = cell.x0; sub.xmax = cell.x1;
                sub.ymin = cell.y0; sub.ymax = cell.y1;
                sub.width = cw; sub.height = ch;
                const int col0 = cx * cw;
                // cells[cy*2+cx] uses y = ymin..ym for cy=0 (bottom of
                // the image), so its image rows are the lower half.
                const int row0 = (1 - cy) * ch;
                futures.push_back(std::async(std::launch::async,
                    [&rel, sub, col0, row0] {
                Part part;
                part.col0 = col0;
                part.row0 = row0;
                Renderer renderer(rel, sub, 1);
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
        out.complete = allComplete && out.pixels_uncertain == 0;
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
                        sum += 128;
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
    out.complete = out.pixels_uncertain == 0 && !out.timed_out;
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
