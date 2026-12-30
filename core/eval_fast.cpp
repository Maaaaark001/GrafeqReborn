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
#include <cstdlib>

#include <algorithm>
#include <cmath>
#include <limits>

namespace gq {
namespace {

constexpr double kPi = 3.1415926535897932384626433832795;
constexpr double kTwoPi = 6.283185307179586476925286766559;
// A few ulps of relative margin for the rounding of a single IEEE operation.
constexpr double kEps = 2e-15;
constexpr double kFuncEps = 1e-14;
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

// Outward-rounded enclosure of a monotone transcendental: the libm value at
// an endpoint is taken as exact up to kFuncEps of relative error, which
// covers correctly-rounded and near-correctly-rounded implementations.
DI widen(double l, double h) {
    if (!std::isfinite(l) || !std::isfinite(h)) return bad();
    return make(l - kFuncEps * std::max(std::fabs(l), 1.0) - kTiny,
                h + kFuncEps * std::max(std::fabs(h), 1.0) + kTiny);
}
DI monoInc(const DI &a, double (*f)(double)) {
    if (!a.ok) return bad();
    return widen(f(a.lo), f(a.hi));
}
DI monoDec(const DI &a, double (*f)(double)) {
    if (!a.ok) return bad();
    return widen(f(a.hi), f(a.lo));
}
DI expi(const DI &a) { return monoInc(a, std::exp); }
DI logi(const DI &a) {
    if (!a.ok || a.lo <= 0.0) return bad();
    return monoInc(a, std::log);
}
DI log10i(const DI &a) {
    if (!a.ok || a.lo <= 0.0) return bad();
    return monoInc(a, std::log10);
}
DI log2i(const DI &a) {
    if (!a.ok || a.lo <= 0.0) return bad();
    return monoInc(a, std::log2);
}
DI sqrti(const DI &a) {
    if (!a.ok || a.lo < 0.0) return bad();
    return monoInc(a, std::sqrt);
}
DI tani(const DI &a) {
    if (!a.ok) return bad();
    const DI c = cosi(a);
    if (!c.ok || (c.lo <= 0.0 && c.hi >= 0.0)) return bad();
    return widen(std::tan(a.lo), std::tan(a.hi));
}
DI asini(const DI &a) {
    if (!a.ok || a.lo < -1.0 || a.hi > 1.0) return bad();
    return monoInc(a, std::asin);
}
DI acosi(const DI &a) {
    if (!a.ok || a.lo < -1.0 || a.hi > 1.0) return bad();
    return monoDec(a, std::acos);
}
DI atani(const DI &a) { return monoInc(a, std::atan); }
DI sinhi(const DI &a) { return monoInc(a, std::sinh); }
DI coshi(const DI &a) {
    if (!a.ok) return bad();
    const double l = std::cosh(a.lo), h = std::cosh(a.hi);
    double lo = std::min(l, h);
    if (a.lo <= 0.0 && a.hi >= 0.0) lo = 1.0;
    return widen(lo, std::max(l, h));
}
DI tanhi(const DI &a) { return monoInc(a, std::tanh); }
DI floori(const DI &a) {
    if (!a.ok) return bad();
    return make(std::floor(a.lo), std::ceil(a.hi));
}
DI ceili(const DI &a) {
    if (!a.ok) return bad();
    return make(std::ceil(a.lo), std::ceil(a.hi));
}
DI trunci(const DI &a) {
    if (!a.ok) return bad();
    return make(std::trunc(a.lo), std::trunc(a.hi));
}
DI roundi(const DI &a) {
    if (!a.ok) return bad();
    return make(std::round(a.lo), std::round(a.hi));
}
DI signi(const DI &a) {
    if (!a.ok) return bad();
    const double sl = a.lo > 0.0 ? 1.0 : (a.lo < 0.0 ? -1.0 : 0.0);
    const double sh = a.hi > 0.0 ? 1.0 : (a.hi < 0.0 ? -1.0 : 0.0);
    return make(sl, sh);
}
DI mini(const DI &a, const DI &b) {
    if (!a.ok || !b.ok) return bad();
    return make(std::min(a.lo, b.lo), std::min(a.hi, b.hi));
}
DI maxi(const DI &a, const DI &b) {
    if (!a.ok || !b.ok) return bad();
    return make(std::max(a.lo, b.lo), std::max(a.hi, b.hi));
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
    case NodeKind::Sqrt:
    case NodeKind::Exp:
    case NodeKind::Log:
    case NodeKind::Log10:
    case NodeKind::Log2:
    case NodeKind::Tan:
    case NodeKind::Asin:
    case NodeKind::Acos:
    case NodeKind::Atan:
    case NodeKind::Sinh:
    case NodeKind::Cosh:
    case NodeKind::Tanh:
    case NodeKind::Floor:
    case NodeKind::Ceil:
    case NodeKind::Trunc:
    case NodeKind::Round:
    case NodeKind::Sign: {
        DI a;
        if (e.args.size() != 1 || !evalDIFast(*e.args[0], box, a)) return false;
        switch (e.kind) {
        case NodeKind::Sqrt: out = sqrti(a); break;
        case NodeKind::Exp: out = expi(a); break;
        case NodeKind::Log: out = logi(a); break;
        case NodeKind::Log10: out = log10i(a); break;
        case NodeKind::Log2: out = log2i(a); break;
        case NodeKind::Tan: out = tani(a); break;
        case NodeKind::Asin: out = asini(a); break;
        case NodeKind::Acos: out = acosi(a); break;
        case NodeKind::Atan: out = atani(a); break;
        case NodeKind::Sinh: out = sinhi(a); break;
        case NodeKind::Cosh: out = coshi(a); break;
        case NodeKind::Tanh: out = tanhi(a); break;
        case NodeKind::Floor: out = floori(a); break;
        case NodeKind::Ceil: out = ceili(a); break;
        case NodeKind::Trunc: out = trunci(a); break;
        case NodeKind::Round: out = roundi(a); break;
        default: out = signi(a); break;
        }
        return out.ok;
    }
    case NodeKind::Min:
    case NodeKind::Max: {
        if (e.args.size() != 2) return false;
        DI a, b;
        if (!evalDIFast(*e.args[0], box, a) || !evalDIFast(*e.args[1], box, b))
            return false;
        out = e.kind == NodeKind::Min ? mini(a, b) : maxi(a, b);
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
    // The remaining elementary functions: value from the monotone helpers
    // above, derivative from the chain rule.  A derivative that cannot be
    // enclosed (a pole inside the box, a domain violation) leaves ok=false
    // so the caller keeps the plain interval enclosure.
    case NodeKind::Sqrt: {
        if (e.args.size() != 1) return false;
        AD a;
        if (!evalAdFast(*e.args[0], box, a)) return false;
        const DI v = sqrti(a.v);
        const DI g = divi(one(), add(v, v));
        out = adMake(v, mul(g, a.dx), mul(g, a.dy));
        return out.ok;
    }
    case NodeKind::Exp: {
        if (e.args.size() != 1) return false;
        AD a;
        if (!evalAdFast(*e.args[0], box, a)) return false;
        const DI v = expi(a.v);
        out = adMake(v, mul(v, a.dx), mul(v, a.dy));
        return out.ok;
    }
    case NodeKind::Log:
    case NodeKind::Log10:
    case NodeKind::Log2: {
        if (e.args.size() != 1) return false;
        AD a;
        if (!evalAdFast(*e.args[0], box, a)) return false;
        DI v, g;
        if (e.kind == NodeKind::Log) {
            v = logi(a.v);
            g = divi(one(), a.v);
        } else if (e.kind == NodeKind::Log10) {
            v = log10i(a.v);
            g = divi(one(), mul(a.v, point(2.302585092994046)));
        } else {
            v = log2i(a.v);
            g = divi(one(), mul(a.v, point(0.6931471805599453)));
        }
        out = adMake(v, mul(g, a.dx), mul(g, a.dy));
        return out.ok;
    }
    case NodeKind::Tan: {
        if (e.args.size() != 1) return false;
        AD a;
        if (!evalAdFast(*e.args[0], box, a)) return false;
        const DI v = tani(a.v);
        const DI g = add(one(), mul(v, v));
        out = adMake(v, mul(g, a.dx), mul(g, a.dy));
        return out.ok;
    }
    case NodeKind::Asin:
    case NodeKind::Acos: {
        if (e.args.size() != 1) return false;
        AD a;
        if (!evalAdFast(*e.args[0], box, a)) return false;
        const DI t = sub(one(), mul(a.v, a.v));
        const DI g = divi(one(), sqrti(t));
        if (e.kind == NodeKind::Asin)
            out = adMake(asini(a.v), mul(g, a.dx), mul(g, a.dy));
        else
            out = adMake(acosi(a.v), neg(mul(g, a.dx)), neg(mul(g, a.dy)));
        return out.ok;
    }
    case NodeKind::Atan: {
        if (e.args.size() != 1) return false;
        AD a;
        if (!evalAdFast(*e.args[0], box, a)) return false;
        const DI g = divi(one(), add(one(), mul(a.v, a.v)));
        out = adMake(atani(a.v), mul(g, a.dx), mul(g, a.dy));
        return out.ok;
    }
    case NodeKind::Sinh:
    case NodeKind::Cosh:
    case NodeKind::Tanh: {
        if (e.args.size() != 1) return false;
        AD a;
        if (!evalAdFast(*e.args[0], box, a)) return false;
        if (e.kind == NodeKind::Sinh) {
            const DI v = sinhi(a.v), g = coshi(a.v);
            out = adMake(v, mul(g, a.dx), mul(g, a.dy));
        } else if (e.kind == NodeKind::Cosh) {
            const DI v = coshi(a.v), g = sinhi(a.v);
            out = adMake(v, mul(g, a.dx), mul(g, a.dy));
        } else {
            const DI v = tanhi(a.v);
            const DI g = sub(one(), mul(v, v));
            out = adMake(v, mul(g, a.dx), mul(g, a.dy));
        }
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
// The mean-value form of an enclosure.  `plain` is the already computed plain
// interval of `e` over `box`; it is used when the derivative cannot be
// enclosed, and when the mean-value form does not apply at all.
static bool evalMeanValueFast(const Expr &e, const Box &box, const DI &plain,
                              DI &out) {
    const double wx = box.x1 - box.x0, wy = box.y1 - box.y0;
    if (wx <= 0.0 || wy <= 0.0 || std::max(wx, wy) >= 1.0) {
        out = plain;
        return out.ok;
    }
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

bool evalValueFast(const Expr &e, const Box &box, DI &out) {
    // Point boxes (leaf samples) and coarse boxes do not benefit from the
    // mean-value form; the plain interval is enough and much cheaper.
    const double wx = box.x1 - box.x0, wy = box.y1 - box.y0;
    if (wx <= 0.0 || wy <= 0.0 || std::max(wx, wy) >= 1.0)
        return evalDIFast(e, box, out);
    DI plain;
    if (!evalDIFast(e, box, plain)) return false;
    return evalMeanValueFast(e, box, plain, out);
}

// Decide a comparison from two interval enclosures; Unknown when they
// overlap.  The same rules are used for the plain and the mean-value
// enclosures so the two paths cannot drift apart.
Tri compareIntervals(NodeKind kind, const DI &a, const DI &b) {
    if (!a.ok || !b.ok) return Tri::Unknown;
    switch (kind) {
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
        // The plain interval decides most boxes far from the curve; the
        // mean-value form (three traversals plus a centre evaluation) only
        // pays off where the plain enclosure overlaps, so it runs only
        // after that cheaper attempt comes back undecided.
        if (evalDIFast(*e.args[0], box, a) && evalDIFast(*e.args[1], box, b)) {
            const Tri t = compareIntervals(e.kind, a, b);
            if (t != Tri::Unknown) return t;
            // Point boxes and boxes wider than one unit get nothing from the
            // mean-value form, so the second attempt would repeat exactly the
            // evaluation above and reach the same Unknown.
            const double wx = box.x1 - box.x0, wy = box.y1 - box.y0;
            if (wx <= 0.0 || wy <= 0.0 || std::max(wx, wy) >= 1.0)
                return Tri::Unknown;
            // Reuse the plain enclosures just computed instead of paying for
            // them a second time inside evalValueFast.
            if (!evalMeanValueFast(*e.args[0], box, a, a) ||
                !evalMeanValueFast(*e.args[1], box, b, b))
                return Tri::Unknown;
            return compareIntervals(e.kind, a, b);
        }
        return Tri::Unknown;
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

// Witness search for a box the fast path could not decide.  Two points inside
// the closed box where the difference lhs - rhs takes strictly opposite signs
// rule out every verdict a sound evaluator could give: the box is not
// uniformly true (one point fails the relation) and not uniformly false
// (the other point satisfies it).  For the equality relations the satisfying
// point cannot be observed at a point, so it comes from the intermediate
// value theorem instead: lhs and rhs continuous on the box and a sign change
// of their difference imply a zero somewhere in the box.  The caller may then
// return Unknown without asking Arb.
bool evalStraddlesFast(const Expr &e, const Box &box) {
    if (!(box.x1 > box.x0) || !(box.y1 > box.y0)) return false;
    // Only a comparison at the top of the tree can be refuted by witnesses in
    // the difference alone; a composite predicate needs one per branch.
    const NodeKind k = e.kind;
    if (k != NodeKind::Eq && k != NodeKind::Ne && k != NodeKind::Lt &&
        k != NodeKind::Le && k != NodeKind::Gt && k != NodeKind::Ge)
        return false;
    if (e.args.size() != 2) return false;
    const Expr &lhs = *e.args[0];
    const Expr &rhs = *e.args[1];
    bool sawPos = false, sawNeg = false;
    auto witness = [&](double x, double y) {
        const Box p{x, x, y, y};
        DI a, b;
        if (!evalValueFast(lhs, p, a) || !evalValueFast(rhs, p, b)) return false;
        if (!a.ok || !b.ok) return false;
        const DI d = sub(a, b);
        if (!d.ok) return false;
        if (d.lo > 0.0) sawPos = true;
        else if (d.hi < 0.0) sawNeg = true;
        return sawPos && sawNeg;
    };
    // Corners first; stop as soon as both signs are witnessed.
    bool both = false;
    const double xs[2] = {box.x0, box.x1};
    const double ys[2] = {box.y0, box.y1};
    for (int i = 0; i < 4 && !both; ++i)
        both = witness(xs[i & 1], ys[i >> 1]);
    if (!both) return false;
    // Strict inequalities are refuted pointwise, so they need no continuity;
    // Eq/Ne lean on the zero that continuity guarantees.
    if (k == NodeKind::Eq || k == NodeKind::Ne) {
        if (!exprContinuousOnBox(lhs, box) || !exprContinuousOnBox(rhs, box))
            return false;
    }
    return true;
}


} // namespace gq
