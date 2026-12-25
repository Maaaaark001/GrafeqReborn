// Fast double-interval pre-pass for the renderer.
//
// The rigorous evaluator uses FLINT/Arb at 80 bits.  Most boxes a quadtree
// visits are far from the curve, and a double-precision interval with outward
// rounding is already enough to decide them.  This file evaluates the same
// expression tree in double intervals and returns a verdict only when that
// interval proves it; otherwise the caller falls back to Arb.  Unsupported
// nodes (division by a range containing zero, roots, gamma, ...) return
// Unknown, so the fast path can never weaken soundness.
//
// To keep the enclosure tight for sums of trigonometric terms (the classic
// "Rugs" corpus, for example) the value enclosure uses the mean-value form
// f(B) subset f(c) + f'(B)*(B - c) on top of the plain interval enclosure,
// taking the intersection of the two.
#include "gq.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace gq {
namespace {

constexpr double kPi = 3.1415926535897932384626433832795;
constexpr double kTwoPi = 6.283185307179586476925286766559;
// A few ulps of relative margin for the rounding of a single IEEE operation.
constexpr double kEps = 2e-15;
constexpr double kTiny = 1e-300;
constexpr double kTrigEps = 1e-14;

struct DI {
    double lo = 0.0, hi = 0.0;
    bool ok = false;
};

inline DI bad() { return DI{}; }
inline DI point(double v) {
    if (!std::isfinite(v)) return bad();
    return DI{v, v, true};
}
inline DI make(double lo, double hi) {
    if (!std::isfinite(lo) || !std::isfinite(hi) || !(lo <= hi)) return bad();
    return DI{lo, hi, true};
}
inline double absmax(double a, double b) { return std::max(std::fabs(a), std::fabs(b)); }

DI add(const DI &a, const DI &b) {
    if (!a.ok || !b.ok) return bad();
    const double lo = a.lo + b.lo, hi = a.hi + b.hi;
    const double s = absmax(a.lo, a.hi) + absmax(b.lo, b.hi);
    return make(lo - kEps * s - kTiny, hi + kEps * s + kTiny);
}
DI sub(const DI &a, const DI &b) {
    if (!a.ok || !b.ok) return bad();
    const double lo = a.lo - b.hi, hi = a.hi - b.lo;
    const double s = absmax(a.lo, a.hi) + absmax(b.lo, b.hi);
    return make(lo - kEps * s - kTiny, hi + kEps * s + kTiny);
}
DI neg(const DI &a) {
    if (!a.ok) return bad();
    return DI{-a.hi, -a.lo, true};
}
DI mul(const DI &a, const DI &b) {
    if (!a.ok || !b.ok) return bad();
    const double p1 = a.lo * b.lo, p2 = a.lo * b.hi;
    const double p3 = a.hi * b.lo, p4 = a.hi * b.hi;
    if (!std::isfinite(p1) || !std::isfinite(p2) ||
        !std::isfinite(p3) || !std::isfinite(p4))
        return bad();
    const double lo = std::min(std::min(p1, p2), std::min(p3, p4));
    const double hi = std::max(std::max(p1, p2), std::max(p3, p4));
    const double s = std::max(absmax(lo, hi), 1.0);
    return make(lo - kEps * s - kTiny, hi + kEps * s + kTiny);
}
DI divi(const DI &a, const DI &b) {
    if (!a.ok || !b.ok) return bad();
    if (b.lo <= 0.0 && b.hi >= 0.0) return bad(); // may divide by zero
    const double q1 = a.lo / b.lo, q2 = a.lo / b.hi;
    const double q3 = a.hi / b.lo, q4 = a.hi / b.hi;
    if (!std::isfinite(q1) || !std::isfinite(q2) ||
        !std::isfinite(q3) || !std::isfinite(q4))
        return bad();
    const double lo = std::min(std::min(q1, q2), std::min(q3, q4));
    const double hi = std::max(std::max(q1, q2), std::max(q3, q4));
    const double s = std::max(absmax(lo, hi), 1.0);
    return make(lo - kEps * s - kTiny, hi + kEps * s + kTiny);
}
DI absi(const DI &a) {
    if (!a.ok) return bad();
    if (a.lo <= 0.0 && a.hi >= 0.0)
        return make(0.0, std::max(-a.lo, a.hi));
    return make(std::min(std::fabs(a.lo), std::fabs(a.hi)),
                std::max(std::fabs(a.lo), std::fabs(a.hi)));
}
DI intersect(const DI &a, const DI &b) {
    if (!a.ok) return b;
    if (!b.ok) return a;
    const double lo = std::max(a.lo, b.lo), hi = std::min(a.hi, b.hi);
    if (!(lo <= hi)) return a; // both are sound supersets; keep the safer one
    return DI{lo, hi, true};
}
bool hasInteger(double lo, double hi) {
    // Small relative margin so a critical point sitting on an endpoint
    // cannot be missed because the division rounded.
    const double m = 1e-9 * (1.0 + std::max(std::fabs(lo), std::fabs(hi)));
    return std::ceil(lo - m) <= std::floor(hi + m);
}
DI cosi(const DI &a) {
    if (!a.ok) return bad();
    if (a.hi - a.lo >= kTwoPi) return DI{-1.0, 1.0, true};
    double lo = std::min(std::cos(a.lo), std::cos(a.hi)) - kTrigEps;
    double hi = std::max(std::cos(a.lo), std::cos(a.hi)) + kTrigEps;
    if (hasInteger(a.lo / kTwoPi, a.hi / kTwoPi)) hi = 1.0;
    if (hasInteger((a.lo / kPi - 1.0) * 0.5, (a.hi / kPi - 1.0) * 0.5)) lo = -1.0;
    return DI{std::max(lo, -1.0), std::min(hi, 1.0), true};
}
DI sini(const DI &a) {
    if (!a.ok) return bad();
    if (a.hi - a.lo >= kTwoPi) return DI{-1.0, 1.0, true};
    double lo = std::min(std::sin(a.lo), std::sin(a.hi)) - kTrigEps;
    double hi = std::max(std::sin(a.lo), std::sin(a.hi)) + kTrigEps;
    if (hasInteger((a.lo / kPi - 0.5) * 0.5, (a.hi / kPi - 0.5) * 0.5)) hi = 1.0;
    if (hasInteger((a.lo / kPi + 0.5) * 0.5, (a.hi / kPi + 0.5) * 0.5)) lo = -1.0;
    return DI{std::max(lo, -1.0), std::min(hi, 1.0), true};
}
DI powInt(const DI &a, long long n) {
    if (!a.ok || n < 0) return bad();
    DI result{1.0, 1.0, true};
    DI base = a;
    while (n > 0) {
        if (n & 1) result = mul(result, base);
        n >>= 1;
        if (n > 0) base = mul(base, base);
        if (!result.ok || !base.ok) return bad();
    }
    return result;
}

// Plain interval value (no derivatives), used for point samples, for coarse
// boxes where the mean-value form is not tighter, and as the base enclosure.
bool evalDIFast(const Expr &e, const Box &box, DI &out) {
    switch (e.kind) {
    case NodeKind::Number:
        out = point(e.number);
        return out.ok;
    case NodeKind::Pi:
        out = make(kPi - 1e-15, kPi + 1e-15);
        return true;
    case NodeKind::E:
        out = make(2.718281828459045 - 1e-15, 2.718281828459045 + 1e-15);
        return true;
    case NodeKind::Var:
        if (e.var == Var::X) { out = make(box.x0, box.x1); return out.ok; }
        if (e.var == Var::Y) { out = make(box.y0, box.y1); return out.ok; }
        return false;
    case NodeKind::Neg: {
        DI a;
        if (e.args.size() != 1 || !evalDIFast(*e.args[0], box, a)) return false;
        out = neg(a);
        return out.ok;
    }
    case NodeKind::Abs: {
        DI a;
        if (e.args.size() != 1 || !evalDIFast(*e.args[0], box, a)) return false;
        out = absi(a);
        return out.ok;
    }
    case NodeKind::Add:
    case NodeKind::Sub:
    case NodeKind::Mul:
    case NodeKind::Div: {
        if (e.args.size() != 2) return false;
        DI a, b;
        if (!evalDIFast(*e.args[0], box, a) || !evalDIFast(*e.args[1], box, b))
            return false;
        switch (e.kind) {
        case NodeKind::Add: out = add(a, b); break;
        case NodeKind::Sub: out = sub(a, b); break;
        case NodeKind::Mul: out = mul(a, b); break;
        default: out = divi(a, b); break;
        }
        return out.ok;
    }
    case NodeKind::Cos:
    case NodeKind::Sin: {
        if (e.args.size() != 1) return false;
        DI a;
        if (!evalDIFast(*e.args[0], box, a)) return false;
        out = e.kind == NodeKind::Cos ? cosi(a) : sini(a);
        return out.ok;
    }
    case NodeKind::Pow: {
        if (e.args.size() != 2) return false;
        if (e.args[1]->kind != NodeKind::Number) return false;
        const double n = e.args[1]->number;
        if (!(n >= 0.0) || n != std::floor(n) || n > 64.0) return false;
        DI a;
        if (!evalDIFast(*e.args[0], box, a)) return false;
        out = powInt(a, static_cast<long long>(n));
        return out.ok;
    }
    default:
        return false;
    }
}

// Value plus the two partial derivatives over one box.
struct AD {
    DI v, dx, dy;
    bool ok = false;
};
inline DI zero() { return DI{0.0, 0.0, true}; }
inline DI one() { return DI{1.0, 1.0, true}; }
inline AD adMake(const DI &v, const DI &dx, const DI &dy) {
    return AD{v, dx, dy, v.ok && dx.ok && dy.ok};
}

bool evalAdFast(const Expr &e, const Box &box, AD &out);

bool evalAdFast(const Expr &e, const Box &box, AD &out) {
    switch (e.kind) {
    case NodeKind::Number:
        out = adMake(point(e.number), zero(), zero());
        return out.ok;
    case NodeKind::Pi:
        out = adMake(make(kPi - 1e-15, kPi + 1e-15), zero(), zero());
        return out.ok;
    case NodeKind::E:
        out = adMake(make(2.718281828459045 - 1e-15, 2.718281828459045 + 1e-15),
                     zero(), zero());
        return out.ok;
    case NodeKind::Var:
        if (e.var == Var::X) {
            out = adMake(make(box.x0, box.x1), one(), zero());
            return out.ok;
        }
        if (e.var == Var::Y) {
            out = adMake(make(box.y0, box.y1), zero(), one());
            return out.ok;
        }
        return false;
    case NodeKind::Neg: {
        AD a;
        if (!evalAdFast(*e.args[0], box, a)) return false;
        out = adMake(neg(a.v), neg(a.dx), neg(a.dy));
        return out.ok;
    }
    case NodeKind::Abs: {
        AD a;
        if (!evalAdFast(*e.args[0], box, a)) return false;
        DI dx, dy;
        if (a.v.lo <= 0.0 && a.v.hi >= 0.0) {
            const double mx = absmax(a.dx.lo, a.dx.hi);
            const double my = absmax(a.dy.lo, a.dy.hi);
            dx = DI{-mx, mx, true};
            dy = DI{-my, my, true};
        } else if (a.v.hi < 0.0) {
            dx = neg(a.dx);
            dy = neg(a.dy);
        } else {
            dx = a.dx;
            dy = a.dy;
        }
        out = adMake(absi(a.v), dx, dy);
        return out.ok;
    }
    case NodeKind::Add:
    case NodeKind::Sub: {
        if (e.args.size() != 2) return false;
        AD a, b;
        if (!evalAdFast(*e.args[0], box, a) || !evalAdFast(*e.args[1], box, b))
            return false;
        if (e.kind == NodeKind::Add) {
            out = adMake(add(a.v, b.v), add(a.dx, b.dx), add(a.dy, b.dy));
        } else {
            out = adMake(sub(a.v, b.v), sub(a.dx, b.dx), sub(a.dy, b.dy));
        }
        return out.ok;
    }
    case NodeKind::Mul: {
        if (e.args.size() != 2) return false;
        AD a, b;
        if (!evalAdFast(*e.args[0], box, a) || !evalAdFast(*e.args[1], box, b))
            return false;
        out = adMake(mul(a.v, b.v),
                     add(mul(a.dx, b.v), mul(a.v, b.dx)),
                     add(mul(a.dy, b.v), mul(a.v, b.dy)));
        return out.ok;
    }
    case NodeKind::Div: {
        if (e.args.size() != 2) return false;
        AD a, b;
        if (!evalAdFast(*e.args[0], box, a) || !evalAdFast(*e.args[1], box, b))
            return false;
        if (b.v.lo <= 0.0 && b.v.hi >= 0.0) return false;
        const DI q = divi(a.v, b.v);
        const DI d = divi(sub(mul(a.dx, b.v), mul(a.v, b.dx)), mul(b.v, b.v));
        const DI e2 = divi(sub(mul(a.dy, b.v), mul(a.v, b.dy)), mul(b.v, b.v));
        out = adMake(q, d, e2);
        return out.ok;
    }
    case NodeKind::Cos: {
        if (e.args.size() != 1) return false;
        AD a;
        if (!evalAdFast(*e.args[0], box, a)) return false;
        const DI s = sini(a.v);
        out = adMake(cosi(a.v), neg(mul(s, a.dx)), neg(mul(s, a.dy)));
        return out.ok;
    }
    case NodeKind::Sin: {
        if (e.args.size() != 1) return false;
        AD a;
        if (!evalAdFast(*e.args[0], box, a)) return false;
        const DI c = cosi(a.v);
        out = adMake(sini(a.v), mul(c, a.dx), mul(c, a.dy));
        return out.ok;
    }
    case NodeKind::Pow: {
        if (e.args.size() != 2) return false;
        if (e.args[1]->kind != NodeKind::Number) return false;
        const double n = e.args[1]->number;
        if (!(n >= 0.0) || n != std::floor(n) || n > 64.0) return false;
        AD a;
        if (!evalAdFast(*e.args[0], box, a)) return false;
        const long long k = static_cast<long long>(n);
        if (k == 0) {
            out = adMake(one(), zero(), zero());
            return out.ok;
        }
        const DI d = mul(point(double(k)), powInt(a.v, k - 1));
        out = adMake(powInt(a.v, k), mul(d, a.dx), mul(d, a.dy));
        return out.ok;
    }
    default:
        return false;
    }
}

// Plain interval value plus the mean-value refinement; the intersection of
// the two sound enclosures is still a sound enclosure and much tighter for
// oscillatory sums.
bool evalValueFast(const Expr &e, const Box &box, DI &out) {
    // Point boxes (leaf samples) and coarse boxes do not benefit from the
    // mean-value form; the plain interval is enough and much cheaper.
    const double wx = box.x1 - box.x0, wy = box.y1 - box.y0;
    if (wx <= 0.0 || wy <= 0.0 || std::max(wx, wy) >= 1.0)
        return evalDIFast(e, box, out);
    DI plain;
    if (!evalDIFast(e, box, plain)) return false;
    AD onBox;
    if (!evalAdFast(e, box, onBox)) {
        out = plain;
        return out.ok;
    }
    const double cx = 0.5 * (box.x0 + box.x1);
    const double cy = 0.5 * (box.y0 + box.y1);
    const Box centre{cx, cx, cy, cy};
    DI atCentre;
    if (!evalDIFast(e, centre, atCentre)) {
        out = plain;
        return out.ok;
    }
    const DI dx = make(box.x0 - cx, box.x1 - cx);
    const DI dy = make(box.y0 - cy, box.y1 - cy);
    const DI mv = add(atCentre,
                      add(mul(onBox.dx, dx), mul(onBox.dy, dy)));
    if (!mv.ok) {
        out = plain;
        return out.ok;
    }
    out = intersect(plain, mv);
    return out.ok;
}

} // namespace

Tri evalBoolFast(const Expr &e, const Box &box) {
    switch (e.kind) {
    case NodeKind::True: return Tri::True;
    case NodeKind::False: return Tri::False;
    case NodeKind::Not: {
        if (e.args.size() != 1) return Tri::Unknown;
        const Tri a = evalBoolFast(*e.args[0], box);
        if (a == Tri::True) return Tri::False;
        if (a == Tri::False) return Tri::True;
        return Tri::Unknown;
    }
    case NodeKind::And: {
        if (e.args.size() != 2) return Tri::Unknown;
        const Tri a = evalBoolFast(*e.args[0], box);
        if (a == Tri::False) return Tri::False;
        const Tri b = evalBoolFast(*e.args[1], box);
        if (b == Tri::False) return Tri::False;
        if (a == Tri::True && b == Tri::True) return Tri::True;
        return Tri::Unknown;
    }
    case NodeKind::Or: {
        if (e.args.size() != 2) return Tri::Unknown;
        const Tri a = evalBoolFast(*e.args[0], box);
        if (a == Tri::True) return Tri::True;
        const Tri b = evalBoolFast(*e.args[1], box);
        if (b == Tri::True) return Tri::True;
        if (a == Tri::False && b == Tri::False) return Tri::False;
        return Tri::Unknown;
    }
    case NodeKind::If: {
        if (e.args.size() != 3) return Tri::Unknown;
        const Tri cond = evalBoolFast(*e.args[0], box);
        if (cond == Tri::True) return evalBoolFast(*e.args[1], box);
        if (cond == Tri::False) return evalBoolFast(*e.args[2], box);
        const Tri a = evalBoolFast(*e.args[1], box);
        const Tri b = evalBoolFast(*e.args[2], box);
        if (a == Tri::True && b == Tri::True) return Tri::True;
        if (a == Tri::False && b == Tri::False) return Tri::False;
        return Tri::Unknown;
    }
    case NodeKind::Eq:
    case NodeKind::Ne:
    case NodeKind::Lt:
    case NodeKind::Le:
    case NodeKind::Gt:
    case NodeKind::Ge: {
        if (e.args.size() != 2) return Tri::Unknown;
        // Identical trees on total functions compare as equal; the Arb
        // evaluator has the same shortcut, and without it every parameter
        // definition that survived substitution would fall back to Arb.
        if (exprStructurallyEqual(*e.args[0], *e.args[1])) {
            DI probe;
            if (evalValueFast(*e.args[0], box, probe)) {
                switch (e.kind) {
                case NodeKind::Eq:
                case NodeKind::Le:
                case NodeKind::Ge:
                    return Tri::True;
                default:
                    return Tri::False;
                }
            }
        }
        DI a, b;
        if (!evalValueFast(*e.args[0], box, a) ||
            !evalValueFast(*e.args[1], box, b) || !a.ok || !b.ok)
            return Tri::Unknown;
        switch (e.kind) {
        case NodeKind::Eq:
            if (a.hi < b.lo || b.hi < a.lo) return Tri::False;
            if (a.lo == a.hi && b.lo == b.hi && a.lo == b.lo) return Tri::True;
            return Tri::Unknown;
        case NodeKind::Ne:
            if (a.hi < b.lo || b.hi < a.lo) return Tri::True;
            if (a.lo == a.hi && b.lo == b.hi && a.lo == b.lo) return Tri::False;
            return Tri::Unknown;
        case NodeKind::Lt:
            if (a.hi < b.lo) return Tri::True;
            if (a.lo >= b.hi) return Tri::False;
            return Tri::Unknown;
        case NodeKind::Le:
            if (a.hi <= b.lo) return Tri::True;
            if (a.lo > b.hi) return Tri::False;
            return Tri::Unknown;
        case NodeKind::Gt:
            if (a.lo > b.hi) return Tri::True;
            if (a.hi <= b.lo) return Tri::False;
            return Tri::Unknown;
        case NodeKind::Ge:
            if (a.lo >= b.hi) return Tri::True;
            if (a.hi < b.lo) return Tri::False;
            return Tri::Unknown;
        default:
            return Tri::Unknown;
        }
    }
    default:
        return Tri::Unknown;
    }
}

bool evalSignFast(const Expr &diff, const Box &point, int *sign) {
    // Same pre-pass as evalBoolFast, but for a single point: the interval of
    // f(point) decides the side unless it straddles zero.  A point that lies
    // on the curve within the rounding margin stays undecided here and is
    // recognised by Arb (which reports the zero-width ball), so the fast path
    // never turns a root into a side.
    DI d;
    if (!evalValueFast(diff, point, d) || !d.ok)
        return false;
    if (d.lo > 0.0) {
        *sign = 1;
        return true;
    }
    if (d.hi < 0.0) {
        *sign = -1;
        return true;
    }
    return false;
}

} // namespace gq
