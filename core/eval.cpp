#include "gq.hpp"
#include "rays.h"

#include <flint/arf.h>
#include <flint/fmpq.h>
#include <flint/fmpz.h>

#include <algorithm>
#include <unordered_map>
#include <set>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numeric>
#include <vector>

namespace gq {

namespace {
thread_local slong gEvalPrec = kPrec;
// Case split of an integer-valued step subexpression inside one comparison.
// When set, evalArith() returns this constant for exactly that node: used by
// evalBool() to prove a box impossible (or entirely true) by enumerating the
// finitely many values a floor/mod/gcd/sign node can take in the box.
thread_local const Expr *gSplitTarget = nullptr;
thread_local long long gSplitValue = 0;
}

void setEvalPrecision(slong bits) {
    // Clamp to a sane range: 53 bits is double precision, 2048 bits is
    // plenty for any expression this renderer will ever see.
    if (bits < 53)
        bits = 53;
    if (bits > 2048)
        bits = 2048;
    gEvalPrec = bits;
}

slong evalPrecision() {
    return gEvalPrec;
}

Eval::Eval() {
    arb_init(v);
    arb_zero(v);
    dom = Domain::Full;
}

Eval::~Eval() {
    arb_clear(v);
}

Eval::Eval(const Eval &other) {
    arb_init(v);
    arb_set(v, other.v);
    dom = other.dom;
}

Eval::Eval(Eval &&other) noexcept {
    arb_init(v);
    arb_swap(v, other.v);
    dom = other.dom;
}

Eval &Eval::operator=(const Eval &other) {
    if (this != &other) {
        arb_set(v, other.v);
        dom = other.dom;
    }
    return *this;
}

Eval &Eval::operator=(Eval &&other) noexcept {
    if (this != &other) {
        arb_swap(v, other.v);
        dom = other.dom;
    }
    return *this;
}

double arbMidDouble(const arb_t x) {
    return arf_get_d(arb_midref(x), ARF_RND_NEAR);
}

void arbBounds(const arb_t x, double *lo, double *hi) {
    arf_t a, b;
    arf_init(a);
    arf_init(b);
    arb_get_lbound_arf(a, x, gEvalPrec);
    arb_get_ubound_arf(b, x, gEvalPrec);
    if (lo) *lo = arf_get_d(a, ARF_RND_FLOOR);
    if (hi) *hi = arf_get_d(b, ARF_RND_CEIL);
    arf_clear(a);
    arf_clear(b);
}

namespace {

Eval makeEmpty() {
    Eval e;
    e.dom = Domain::Empty;
    arb_zero(e.v);
    return e;
}

Eval makePartial() {
    Eval e;
    e.dom = Domain::Partial;
    arb_zero(e.v);
    return e;
}

void setInterval(Eval &e, double lo, double hi) {
    if (!(lo <= hi)) {
        e.dom = Domain::Empty;
        arb_zero(e.v);
        return;
    }
    arb_set_d(e.v, lo);
    if (lo != hi) {
        arb_t b;
        arb_init(b);
        arb_set_d(b, hi);
        arb_union(e.v, e.v, b, gEvalPrec);
        arb_clear(b);
    }
    e.dom = Domain::Full;
}

Domain combineDomain(Domain a, Domain b) {
    if (a == Domain::Empty || b == Domain::Empty)
        return Domain::Empty;
    if (a == Domain::Partial || b == Domain::Partial)
        return Domain::Partial;
    return Domain::Full;
}

bool isIntegerValued(const Expr &e);

// Integer orders in [1, n] that the enclosure of the order argument allows.
// Returns false when the enclosure is too wide to enumerate.  lo > hi means
// no admissible order exists, so the function is undefined in the box.
bool admissibleOrders(const Eval &order, int n, int &lo, int &hi) {
    double olo = 0.0, ohi = 0.0;
    arbBounds(order.v, &olo, &ohi);
    if (!std::isfinite(olo) || !std::isfinite(ohi))
        return false;
    const double l = std::max(1.0, olo);
    const double h = std::min(double(n), ohi);
    if (!(l <= h)) {
        lo = 1;
        hi = 0;
        return true;
    }
    // arbBounds rounds outward, so the integer conversion can only gain a
    // candidate; keep a step of slack on both sides rather than risk
    // dropping an order the box really attains.  Extra candidates only
    // widen the hull, which stays sound.
    lo = std::max(1, int(std::ceil(l)) - 1);
    hi = std::min(n, int(std::floor(h)) + 1);
    if (lo > hi) {
        lo = 1;
        hi = 0;
    }
    return true;
}

Eval evalOrderStatistic(const Expr &e, const Box &box, bool largest) {
    if (e.args.size() < 2)
        return makePartial();
    Eval order = evalArith(*e.args[0], box);
    if (order.dom == Domain::Empty)
        return makeEmpty();
    if (order.dom != Domain::Full)
        return makePartial();
    const int n = int(e.args.size()) - 1;
    if (n < 1)
        return makePartial();
    fmpz_t orderZ;
    fmpz_init(orderZ);
    const bool pinned = arb_get_unique_fmpz(orderZ, order.v) != 0;
    const slong orderInt = pinned ? fmpz_get_si(orderZ) : 0;
    fmpz_clear(orderZ);
    int orderLo = 0, orderHi = 0;
    if (pinned) {
        orderLo = orderHi = int(orderInt);
    } else if (isIntegerValued(*e.args[0])) {
        // A guard such as max_floor(2+sinsqrt(x^2+y^2)) passes floor(2+sin r),
        // which is 1, 2 or 3 depending on where the box lies in the radial
        // band.  Refusing to decide whenever the enclosure holds more than
        // one integer erased Jupiter's Dawn, whose guard is ambiguous over
        // most of the view, so take the hull over every admissible order
        // instead.
        if (!admissibleOrders(order, n, orderLo, orderHi))
            return makePartial();
    } else {
        return makePartial();
    }
    if (orderLo > orderHi)
        return makeEmpty();   // undefined everywhere in the box
    if (orderLo < 1 || orderHi > n)
        return makeEmpty();
    const int idxLo = largest ? (n + 1 - orderHi) : orderLo;
    const int idxHi = largest ? (n + 1 - orderLo) : orderHi;

    std::vector<double> lowers, uppers;
    lowers.reserve(std::size_t(n));
    uppers.reserve(std::size_t(n));
    Domain dom = Domain::Full;
    for (std::size_t i = 1; i < e.args.size(); ++i) {
        Eval v = evalArith(*e.args[i], box);
        if (v.dom == Domain::Empty)
            return makeEmpty();
        dom = combineDomain(dom, v.dom);
        double lo = 0.0, hi = 0.0;
        arbBounds(v.v, &lo, &hi);
        if (!std::isfinite(lo) || !std::isfinite(hi))
            return makePartial();
        lowers.push_back(lo);
        uppers.push_back(hi);
    }
    std::sort(lowers.begin(), lowers.end());
    std::sort(uppers.begin(), uppers.end());
    // The k-th order statistic is monotone in every argument, so the k-th
    // smallest of the lower bounds and the k-th smallest of the upper bounds
    // enclose it.  With several admissible orders the hull over them is
    // still an enclosure of every value the box can take.
    Eval out;
    setInterval(out, lowers[std::size_t(idxLo - 1)], uppers[std::size_t(idxHi - 1)]);
    out.dom = combineDomain(dom, out.dom);
    return out;
}

bool isIntegerNumber(const Expr &e, double *value) {
    if (e.kind != NodeKind::Number)
        return false;
    if (!std::isfinite(e.number) || std::floor(e.number) != e.number)
        return false;
    if (std::abs(e.number) > 1e9)
        return false;
    if (value)
        *value = e.number;
    return true;
}

// floor(x / b) for a finite double x and a positive integer b, computed
// exactly.  std::floor(x / b) rounds the quotient first and can return b one
// too small when x/b lands exactly on an integer whose double quotient was
// rounded down; for a mod()/floor() discontinuity that error becomes a whole
// extra sawtooth period in the interval hull.
long long floorDivDouble(double x, long long b) {
    if (x == 0.0)
        return 0;
    int e = 0;
    const double m = std::frexp(x, &e);
    const long long mant = std::llround(m * 9007199254740992.0);
    const int shift = e - 53;
    const __int128 bb = static_cast<__int128>(b);
    __int128 q = 0;
    if (shift >= 0) {
        const __int128 num = static_cast<__int128>(mant) << shift;
        q = num / bb;
        if (num < 0 && num % bb != 0)
            --q;
    } else if (-shift > 62) {
        q = mant < 0 ? -1 : 0;
    } else {
        const __int128 den = bb << (-shift);
        const __int128 num = static_cast<__int128>(mant);
        q = num / den;
        if (num < 0 && num % den != 0)
            --q;
    }
    return static_cast<long long>(q);
}

// True when every value the expression can take on any box is an integer:
// floor(y), round(x), x - floor(x) ...  The interval hull of such an
// expression is [k, m] with k and m integers, and the Gamma of every value in
// it is an integer factorial, so the hull of the endpoint factorials is sound.
// Without this check the same hull would be applied to an ordinary interval
// such as [1.2, 1.4], whose floor/ceil are 1 and 2 but whose Gamma range
// [0.8856, 1] is not covered by [fac(0), fac(1)] = [1, 1].
bool isIntegerValued(const Expr &e) {
    switch (e.kind) {
    case NodeKind::Number:
        return std::isfinite(e.number) && std::floor(e.number) == e.number;
    case NodeKind::Floor:
    case NodeKind::Ceil:
    case NodeKind::Round:
    case NodeKind::RoundDown:
    case NodeKind::Trunc:
    case NodeKind::Sign:
        return true;
    case NodeKind::Neg:
    case NodeKind::Abs:
    case NodeKind::Gcd:
    case NodeKind::Lcm:
    case NodeKind::Mod:
    case NodeKind::Min:
    case NodeKind::Max:
    case NodeKind::MinN:
    case NodeKind::MaxN:
    case NodeKind::Add:
    case NodeKind::Sub:
    case NodeKind::Mul: {
        if (e.args.empty())
            return false;
        for (const auto &a : e.args)
            if (!a || !isIntegerValued(*a))
                return false;
        return true;
    }
    default:
        return false;
    }
}

// Arb stores balls (centre +/- radius), so an even power of an interval that
// crosses zero comes back as a ball around zero with a negative lower bound
// (for example [-3,3]^2 -> 0 +/- 9).  That loses the fact that x^2 >= 0 and
// leaves expressions such as a canopy circle straddling a mod() jump
// unresolved along the whole vertical column.  Compute integer powers from
// the interval endpoints instead, widening the double endpoints outward so
// the resulting interval remains a superset of the true range.
void powIntegerInterval(arb_t out, const arb_t a, unsigned long n) {
    if (n == 0) {
        arb_set_ui(out, 1);
        return;
    }
    if (arb_is_exact(a)) {
        arb_pow_ui(out, a, n, gEvalPrec);
        return;
    }
    arf_t loArf, hiArf;
    arf_init(loArf);
    arf_init(hiArf);
    arb_get_lbound_arf(loArf, a, gEvalPrec);
    arb_get_ubound_arf(hiArf, a, gEvalPrec);
    const double dlo = arf_get_d(loArf, ARF_RND_FLOOR);
    const double dhi = arf_get_d(hiArf, ARF_RND_CEIL);
    arf_clear(loArf);
    arf_clear(hiArf);
    auto down = [](double v) {
        for (int i = 0; i < 8; ++i)
            v = std::nextafter(v, -std::numeric_limits<double>::infinity());
        return v;
    };
    auto up = [](double v) {
        for (int i = 0; i < 8; ++i)
            v = std::nextafter(v, std::numeric_limits<double>::infinity());
        return v;
    };
    double lo = 0.0, hi = 0.0;
    if ((n & 1u) == 0 && dlo <= 0.0 && dhi >= 0.0) {
        lo = 0.0;
        hi = up(std::pow(std::max(std::fabs(dlo), std::fabs(dhi)),
                         static_cast<double>(n)));
    } else if ((n & 1u) == 0) {
        const double a1 = std::fabs(dlo);
        const double a2 = std::fabs(dhi);
        lo = down(std::pow(std::min(a1, a2), static_cast<double>(n)));
        hi = up(std::pow(std::max(a1, a2), static_cast<double>(n)));
    } else {
        lo = down(std::pow(dlo, static_cast<double>(n)));
        hi = up(std::pow(dhi, static_cast<double>(n)));
    }
    if (!std::isfinite(lo) || !std::isfinite(hi)) {
        arb_pow_ui(out, a, n, gEvalPrec);
        return;
    }
    arb_set_d(out, lo);
    if (hi != lo) {
        arb_t top;
        arb_init(top);
        arb_set_d(top, hi);
        arb_union(out, out, top, gEvalPrec);
        arb_clear(top);
    }
}

// True when the interval holds at least one integer.  The double hull of an
// arb interval is a superset, so an over-report only costs conservatism.
bool intervalHoldsInteger(const arb_t x) {
    double lo = 0.0, hi = 0.0;
    arbBounds(x, &lo, &hi);
    if (!std::isfinite(lo) || !std::isfinite(hi))
        return true;
    return std::ceil(lo) <= std::floor(hi);
}

// Bound the size of exact rationals produced while classifying an exponent.
// A rational this large cannot be a small odd-denominator exponent, and
// letting nested powers grow without a bound turns a short expression into
// gigabytes of integers.
bool rationalFits(const fmpq_t q) {
    return fmpz_bits(fmpq_numref(q)) <= 2048 &&
           fmpz_bits(fmpq_denref(q)) <= 2048;
}

// Exact rational value of an expression built only from literals and
// arithmetic.  Constant exponents such as 1/3 stay as written (the folder
// only replaces a constant when the double round-trips exactly), so a
// negative base can take the real odd-root branch instead of being declared
// undefined.
bool exactRationalValue(const Expr &e, fmpq_t out) {
    switch (e.kind) {
    case NodeKind::Number: {
        const double v = e.number;
        if (!std::isfinite(v))
            return false;
        int exp2 = 0;
        const double m = std::frexp(v, &exp2);
        // v = m * 2^exp2 with |m| in [0.5, 1); m * 2^53 is an integer.
        const long long mant = std::llround(m * 9007199254740992.0);
        fmpz_t num, den;
        fmpz_init(num);
        fmpz_init(den);
        fmpz_set_si(num, mant);
        fmpz_one(den);
        const int shift = exp2 - 53;
        if (shift >= 0)
            fmpz_mul_2exp(num, num, static_cast<flint_bitcnt_t>(shift));
        else
            fmpz_mul_2exp(den, den, static_cast<flint_bitcnt_t>(-shift));
        fmpq_set_fmpz_frac(out, num, den);
        fmpz_clear(num);
        fmpz_clear(den);
        return true;
    }
    case NodeKind::Neg: {
        if (e.args.size() != 1 || !exactRationalValue(*e.args[0], out))
            return false;
        fmpq_neg(out, out);
        return true;
    }
    case NodeKind::Add:
    case NodeKind::Sub:
    case NodeKind::Mul:
    case NodeKind::Div: {
        if (e.args.size() != 2)
            return false;
        fmpq_t a, b;
        fmpq_init(a);
        fmpq_init(b);
        bool ok = exactRationalValue(*e.args[0], a) &&
                  exactRationalValue(*e.args[1], b);
        if (ok) {
            if (e.kind == NodeKind::Add)
                fmpq_add(out, a, b);
            else if (e.kind == NodeKind::Sub)
                fmpq_sub(out, a, b);
            else if (e.kind == NodeKind::Mul)
                fmpq_mul(out, a, b);
            else if (fmpq_is_zero(b))
                ok = false;
            else
                fmpq_div(out, a, b);
            if (ok && !rationalFits(out))
                ok = false;
        }
        fmpq_clear(a);
        fmpq_clear(b);
        return ok;
    }
    case NodeKind::Pow: {
        if (e.args.size() != 2)
            return false;
        fmpq_t a, b;
        fmpq_init(a);
        fmpq_init(b);
        bool ok = exactRationalValue(*e.args[0], a) &&
                  exactRationalValue(*e.args[1], b);
        if (ok) {
            fmpz_t lim;
            fmpz_init(lim);
            fmpz_set_si(lim, 64);
            if (!fmpz_is_one(fmpq_denref(b)) ||
                fmpz_cmpabs(fmpq_numref(b), lim) > 0)
                ok = false;
            else {
                const slong n = fmpz_get_si(fmpq_numref(b));
                const unsigned long long an =
                    n < 0 ? static_cast<unsigned long long>(-n)
                          : static_cast<unsigned long long>(n);
                if ((fmpz_bits(fmpq_numref(a)) * an > 2048 ||
                     fmpz_bits(fmpq_denref(a)) * an > 2048))
                    ok = false;
                else if (fmpq_is_zero(a) && n < 0)
                    ok = false;
                else
                    fmpq_pow_si(out, a, n);
            }
            fmpz_clear(lim);
        }
        fmpq_clear(a);
        fmpq_clear(b);
        return ok;
    }
    default:
        return false;
    }
}

// Range of b^(p/q) over `base` when q is odd and p/q is in lowest terms.
// Returns false when the range cannot be bounded (base contains 0 and p < 0).
bool oddRationalPower(const arb_t base, slong p, ulong q, arb_t out) {
    if (q == 0 || (q % 2) == 0)
        return false;
    if (p < 0 && arb_contains_zero(base))
        return false;
    arb_t absb, root, mag;
    arb_init(absb);
    arb_init(root);
    arb_init(mag);
    arb_abs(absb, base);
    arb_root_ui(root, absb, q, gEvalPrec);
    fmpz_t pe;
    fmpz_init(pe);
    fmpz_set_si(pe, p);
    arb_pow_fmpz(mag, root, pe, gEvalPrec);
    fmpz_clear(pe);
    bool ok = arb_is_finite(mag);
    if (ok) {
        const bool oddP = (p % 2) != 0;
        if (arb_is_negative(base)) {
            if (oddP)
                arb_neg(out, mag);
            else
                arb_set(out, mag);
        } else if (arb_is_positive(base) || arb_is_zero(base)) {
            arb_set(out, mag);
        } else if (oddP) {
            // Base straddles zero: the odd root keeps the sign of the base.
            arb_t lo;
            arb_init(lo);
            arb_neg(lo, mag);
            arb_union(out, lo, mag, gEvalPrec);
            arb_clear(lo);
        } else {
            arb_set(out, mag);
        }
    }
    arb_clear(absb);
    arb_clear(root);
    arb_clear(mag);
    return ok;
}

// Only these node kinds can produce a rational value from the arithmetic
// above.  Skipping the exact-rational walk for variables and transcendental
// exponents avoids an fmpq allocation on every box of x^y or e^x.
bool couldBeRational(const Expr &e) {
    switch (e.kind) {
    case NodeKind::Number:
    case NodeKind::Neg:
    case NodeKind::Abs:
    case NodeKind::Add:
    case NodeKind::Sub:
    case NodeKind::Mul:
    case NodeKind::Div:
    case NodeKind::Pow:
        return true;
    default:
        return false;
    }
}

Eval evalPower(const Expr &baseExpr, const Expr &expExpr, const Box &box) {
    Eval base = evalArith(baseExpr, box);
    if (base.dom == Domain::Empty)
        return makeEmpty();

    double expValue = 0.0;
    if (isIntegerNumber(expExpr, &expValue)) {
        Eval out;
        out.dom = base.dom;
        if (expValue == 0.0) {
            arb_set_si(out.v, 1);
            return out;
        }
        const unsigned long n = (unsigned long)std::llround(std::abs(expValue));
        if (expValue > 0.0) {
            powIntegerInterval(out.v, base.v, n);
            if (!arb_is_finite(out.v))
                out.dom = Domain::Partial;
            return out;
        }
        if (arb_contains_zero(base.v)) {
            if (arb_is_zero(base.v))
                return makeEmpty();
            return makePartial();
        }
        powIntegerInterval(out.v, base.v, n);
        arb_inv(out.v, out.v, gEvalPrec);
        if (!arb_is_finite(out.v))
            out.dom = Domain::Partial;
        return out;
    }

    Eval exp = evalArith(expExpr, box);
    if (exp.dom == Domain::Empty)
        return makeEmpty();
    if (base.dom != Domain::Full || exp.dom != Domain::Full)
        return makePartial();

    // A constant rational exponent with an odd denominator is real for
    // negative bases too (x^(1/3) is the cube root), so handle it before the
    // positive-base-only path.  A variable exponent keeps the conservative
    // treatment below: only isolated rational exponents are real.
    {
        fmpq_t qexp;
        fmpq_init(qexp);
        const bool rationalOdd =
            couldBeRational(expExpr) && exactRationalValue(expExpr, qexp) &&
            fmpz_is_odd(fmpq_denref(qexp));
        if (rationalOdd) {
            fmpz_t lim;
            fmpz_init(lim);
            fmpz_set_si(lim, 4096);
            const bool small = fmpz_cmp_ui(fmpq_denref(qexp), 4096) <= 0 &&
                               fmpz_cmpabs(fmpq_numref(qexp), lim) <= 0;
            fmpz_clear(lim);
            if (small) {
                const ulong q = fmpz_get_ui(fmpq_denref(qexp));
                const slong p = fmpz_get_si(fmpq_numref(qexp));
                Eval out;
                out.dom = base.dom;
                if (oddRationalPower(base.v, p, q, out.v)) {
                    fmpq_clear(qexp);
                    if (!arb_is_finite(out.v))
                        out.dom = Domain::Partial;
                    return out;
                }
            }
            fmpq_clear(qexp);
            return makePartial();
        }
        fmpq_clear(qexp);
    }

    // Real powers with a non-integer exponent need a positive base.
    if (arb_is_positive(base.v)) {
        Eval out;
        arb_pow(out.v, base.v, exp.v, gEvalPrec);
        if (!arb_is_finite(out.v))
            out.dom = Domain::Partial;
        return out;
    }
    if (arb_is_zero(base.v)) {
        if (arb_is_positive(exp.v)) {
            Eval out;
            arb_zero(out.v);
            return out;
        }
        return makePartial();
    }
    if (arb_is_negative(base.v)) {
        // A negative base has no real power except at isolated rational
        // exponents with an odd denominator, a set of measure zero.  A thin
        // uncertain band along y = +-|b|^x is left and the rest of the plane
        // is decided false, so a pixel stays uncertain only when an integer
        // exponent can occur inside it.
        if (intervalHoldsInteger(exp.v))
            return makePartial();
        return makeEmpty();
    }
    return makePartial();
}

Eval evalDomainUnary(const Expr &e, const Box &box, NodeKind kind) {
    Eval x = evalArith(*e.args[0], box);
    if (x.dom == Domain::Empty)
        return makeEmpty();
    if (x.dom == Domain::Partial)
        return makePartial();

    Eval out;
    switch (kind) {
    case NodeKind::Sqrt:
        if (arb_is_negative(x.v))
            return makeEmpty();
        if (!arb_is_nonnegative(x.v))
            return makePartial();
        arb_sqrt(out.v, x.v, gEvalPrec);
        break;
    case NodeKind::Log:
    case NodeKind::Log10:
        if (arb_is_nonpositive(x.v))
            return makeEmpty();
        if (!arb_is_positive(x.v))
            return makePartial();
        if (kind == NodeKind::Log10)
            arb_log_base_ui(out.v, x.v, 10, gEvalPrec);
        else
            arb_log(out.v, x.v, gEvalPrec);
        break;
    case NodeKind::Asin:
    case NodeKind::Acos: {
        double lo = 0.0, hi = 0.0;
        arbBounds(x.v, &lo, &hi);
        if (hi < -1.0 || lo > 1.0)
            return makeEmpty();
        if (lo < -1.0 || hi > 1.0)
            return makePartial();
        if (kind == NodeKind::Asin)
            arb_asin(out.v, x.v, gEvalPrec);
        else
            arb_acos(out.v, x.v, gEvalPrec);
        break;
    }
    case NodeKind::Acosh: {
        double lo = 0.0, hi = 0.0;
        arbBounds(x.v, &lo, &hi);
        if (hi < 1.0)
            return makeEmpty();
        if (lo < 1.0)
            return makePartial();
        arb_acosh(out.v, x.v, gEvalPrec);
        break;
    }
    case NodeKind::Atanh: {
        double lo = 0.0, hi = 0.0;
        arbBounds(x.v, &lo, &hi);
        if (hi <= -1.0 || lo >= 1.0)
            return makeEmpty();
        if (lo <= -1.0 || hi >= 1.0)
            return makePartial();
        arb_atanh(out.v, x.v, gEvalPrec);
        break;
    }
    default:
        break;
    }
    if (!arb_is_finite(out.v))
        out.dom = Domain::Partial;
    return out;
}

} // namespace

namespace {
std::vector<long long> divisorsOf(long long k);
double maxPossibleRealGcd(double aLo, double aHi, long long k,
                          const std::vector<long long> &divs);
} // namespace

namespace {

// Per-box cache for shared subtrees.  The parser substitutes a parameter
// definition at every use, so after hash-consing a node such as
// `mod(x,0.8)+0.1` is reached seven times in one piecewise chain.
// The parser numbers those nodes (`Expr::shareId`) and the evaluator keeps
// one value per slot, valid for the box of the current top-level call.
thread_local int gEvalDepth = 0;
thread_local std::vector<Eval> gSlotValues;
thread_local std::vector<unsigned> gSlotGeneration;
thread_local unsigned gGeneration = 1;

struct EvalDepthGuard {
    EvalDepthGuard() { ++gEvalDepth; }
    ~EvalDepthGuard() { --gEvalDepth; }
};

} // namespace

// When the argument is an interval of whole integers (for example floor(y)!),
// Gamma is only ever evaluated at those integers and the image is the hull of
// their factorials.  Gamma is increasing for x >= 2, so the hull of the two
// endpoint factorials is a sound superset there.  For intervals that touch
// [1,2) the hull is NOT sound: Gamma(1.5) = 0.8862 lies below Gamma(1) = 1,
// so those fall through to arb_gamma.  Without this shortcut Arb's general
// gamma walks the interval and every box that straddles an integer pays for
// it, which dominated piecewise-factorial relations.
static bool factorialHull(const arb_t in, arb_t out) {
    arb_t lo, hi;
    arb_init(lo);
    arb_init(hi);
    arb_floor(lo, in, gEvalPrec);
    arb_ceil(hi, in, gEvalPrec);
    fmpz_t p, q, span;
    fmpz_init(p);
    fmpz_init(q);
    fmpz_init(span);
    bool ok = false;
    if (arb_get_unique_fmpz(p, lo) && arb_get_unique_fmpz(q, hi)) {
        fmpz_sub(span, q, p);
        if (fmpz_cmp_ui(p, 1) >= 0 && fmpz_cmp_ui(q, 1001) <= 0 &&
            fmpz_sgn(span) >= 0 && fmpz_cmp_ui(span, 64) <= 0) {
            fmpz_t a, b, v;
            fmpz_init(a);
            fmpz_init(b);
            fmpz_init(v);
            fmpz_sub_ui(a, p, 1);
            fmpz_sub_ui(b, q, 1);
            arb_t bl, bh;
            arb_init(bl);
            arb_init(bh);
            fmpz_fac_ui(v, fmpz_get_ui(a));
            arb_set_fmpz(bl, v);
            fmpz_fac_ui(v, fmpz_get_ui(b));
            arb_set_fmpz(bh, v);
            arb_union(out, bl, bh, gEvalPrec);
            arb_clear(bl);
            arb_clear(bh);
            fmpz_clear(a);
            fmpz_clear(b);
            fmpz_clear(v);
            ok = true;
        }
    }
    fmpz_clear(p);
    fmpz_clear(q);
    fmpz_clear(span);
    arb_clear(lo);
    arb_clear(hi);
    return ok;
}

// ---- exact rational points for measure-zero witness evaluation ----------
//
// A gcd of rational arguments is exact, but at a non-dyadic rational point
// (1/3, say) an Arb ball is not exact, so the interval gcd code can only
// return the hull [0, d/q] and an equality such as y = gcd(x, 1) never
// becomes True.  The renderer's witness search therefore evaluates the
// whole relation at an exact fmpq point: pure rational arithmetic and
// gcd/lcm use fmpq, and anything transcendental still goes through Arb at
// the exact coordinates.  The state is per-thread because render workers
// evaluate boxes concurrently.
namespace {

struct ExactPointState {
    bool active = false;
    fmpq_t x, y;
    ExactPointState() {
        fmpq_init(x);
        fmpq_init(y);
    }
    ~ExactPointState() {
        fmpq_clear(x);
        fmpq_clear(y);
    }
};

ExactPointState &exactPointState() {
    thread_local ExactPointState state;
    return state;
}

// Exact fmpq of a finite double: d = mant * 2^exp with mant an integer.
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

bool evalExactRational(const Expr &e, fmpq_t out) {
    const ExactPointState &pt = exactPointState();
    switch (e.kind) {
    case NodeKind::Number:
        if (!std::isfinite(e.number))
            return false;
        fmpqSetDouble(out, e.number);
        return true;
    case NodeKind::Var:
        if (!pt.active)
            return false;
        if (e.var == Var::X) {
            fmpq_set(out, pt.x);
            return true;
        }
        if (e.var == Var::Y) {
            fmpq_set(out, pt.y);
            return true;
        }
        return false;
    case NodeKind::Neg:
        if (!evalExactRational(*e.args[0], out))
            return false;
        fmpq_neg(out, out);
        return true;
    case NodeKind::Abs:
        if (!evalExactRational(*e.args[0], out))
            return false;
        if (fmpq_sgn(out) < 0)
            fmpq_neg(out, out);
        return true;
    case NodeKind::Sign: {
        fmpq_t a;
        fmpq_init(a);
        bool ok = evalExactRational(*e.args[0], a);
        if (ok) {
            const int s = fmpq_sgn(a);
            fmpq_set_si(out, s, 1);
        }
        fmpq_clear(a);
        return ok;
    }
    case NodeKind::Add:
    case NodeKind::Sub:
    case NodeKind::Mul:
    case NodeKind::Div: {
        fmpq_t a, b;
        fmpq_init(a);
        fmpq_init(b);
        bool ok = evalExactRational(*e.args[0], a) &&
                  evalExactRational(*e.args[1], b);
        if (ok) {
            if (e.kind == NodeKind::Add)
                fmpq_add(out, a, b);
            else if (e.kind == NodeKind::Sub)
                fmpq_sub(out, a, b);
            else if (e.kind == NodeKind::Mul)
                fmpq_mul(out, a, b);
            else if (fmpq_is_zero(b))
                ok = false;
            else
                fmpq_div(out, a, b);
        }
        fmpq_clear(a);
        fmpq_clear(b);
        return ok;
    }
    case NodeKind::Pow: {
        fmpq_t a, b;
        fmpq_init(a);
        fmpq_init(b);
        bool ok = evalExactRational(*e.args[0], a) &&
                  evalExactRational(*e.args[1], b);
        if (ok) {
            if (!fmpz_is_one(fmpq_denref(b)) ||
                !fmpz_fits_si(fmpq_numref(b))) {
                ok = false;
            } else {
                const slong ex = fmpz_get_si(fmpq_numref(b));
                if (ex > 4096 || ex < -4096) {
                    ok = false;
                } else if (ex >= 0) {
                    fmpq_pow_si(out, a, ex);
                } else if (fmpq_is_zero(a)) {
                    ok = false;
                } else {
                    fmpq_t inv;
                    fmpq_init(inv);
                    fmpq_pow_si(inv, a, -ex);
                    fmpq_inv(out, inv);
                    fmpq_clear(inv);
                }
            }
        }
        fmpq_clear(a);
        fmpq_clear(b);
        return ok;
    }
    case NodeKind::Gcd:
    case NodeKind::Lcm: {
        if (e.args.size() != 2)
            return false;
        fmpq_t a, b, g;
        fmpq_init(a);
        fmpq_init(b);
        fmpq_init(g);
        bool ok = evalExactRational(*e.args[0], a) &&
                  evalExactRational(*e.args[1], b);
        if (ok) {
            fmpq_gcd(g, a, b);
            if (e.kind == NodeKind::Gcd) {
                fmpq_set(out, g);
            } else if (fmpq_is_zero(g)) {
                ok = false;
            } else {
                fmpq_mul(out, a, b);
                fmpq_div(out, out, g);
            }
        }
        fmpq_clear(a);
        fmpq_clear(b);
        fmpq_clear(g);
        return ok;
    }
    default:
        return false;
    }
}

// Decide a predicate whose comparisons are exact rational arithmetic.
// `decided` is false when some comparison needs transcendental/high-precision
// arithmetic; the caller then runs the Arb path at the same exact point.
Tri evalBoolExact(const Expr &e, bool &decided) {
    decided = false;
    switch (e.kind) {
    case NodeKind::True:
        decided = true;
        return Tri::True;
    case NodeKind::False:
        decided = true;
        return Tri::False;
    case NodeKind::Not: {
        bool d = false;
        const Tri t = evalBoolExact(*e.args[0], d);
        if (!d)
            return Tri::Unknown;
        decided = true;
        if (t == Tri::True)
            return Tri::False;
        if (t == Tri::False)
            return Tri::True;
        return Tri::Unknown;
    }
    case NodeKind::And: {
        bool all = true;
        for (const auto &a : e.args) {
            bool d = false;
            const Tri t = evalBoolExact(*a, d);
            if (d && t == Tri::False) {
                decided = true;
                return Tri::False;
            }
            if (!d || t != Tri::True)
                all = false;
        }
        if (all) {
            decided = true;
            return Tri::True;
        }
        return Tri::Unknown;
    }
    case NodeKind::Or: {
        bool all = true;
        for (const auto &a : e.args) {
            bool d = false;
            const Tri t = evalBoolExact(*a, d);
            if (d && t == Tri::True) {
                decided = true;
                return Tri::True;
            }
            if (!d || t != Tri::False)
                all = false;
        }
        if (all) {
            decided = true;
            return Tri::False;
        }
        return Tri::Unknown;
    }
    case NodeKind::Eq:
    case NodeKind::Ne:
    case NodeKind::Lt:
    case NodeKind::Le:
    case NodeKind::Gt:
    case NodeKind::Ge: {
        if (e.args.size() != 2)
            return Tri::Unknown;
        fmpq_t a, b;
        fmpq_init(a);
        fmpq_init(b);
        bool ok = evalExactRational(*e.args[0], a) &&
                  evalExactRational(*e.args[1], b);
        Tri result = Tri::Unknown;
        if (ok) {
            const int c = fmpq_cmp(a, b);
            switch (e.kind) {
            case NodeKind::Eq: result = c == 0 ? Tri::True : Tri::False; break;
            case NodeKind::Ne: result = c != 0 ? Tri::True : Tri::False; break;
            case NodeKind::Lt: result = c < 0 ? Tri::True : Tri::False; break;
            case NodeKind::Le: result = c <= 0 ? Tri::True : Tri::False; break;
            case NodeKind::Gt: result = c > 0 ? Tri::True : Tri::False; break;
            case NodeKind::Ge: result = c >= 0 ? Tri::True : Tri::False; break;
            default: break;
            }
            decided = true;
        }
        fmpq_clear(a);
        fmpq_clear(b);
        return result;
    }
    default:
        return Tri::Unknown;
    }
}

} // namespace

static Eval evalArithImpl(const Expr &e, const Box &box);

Eval evalArith(const Expr &e, const Box &box) {
    if (gSplitTarget && &e == gSplitTarget) {
        Eval out;
        arb_set_d(out.v, static_cast<double>(gSplitValue));
        return out;
    }
    if (gEvalDepth == 0) {
        // A new box: every cached value is stale.
        if (++gGeneration == 0) {
            std::fill(gSlotGeneration.begin(), gSlotGeneration.end(), 0);
            gGeneration = 1;
        }
    }
    const int slot = e.shareId;
    if (slot >= 0) {
        const size_t s = size_t(slot);
        if (s >= gSlotValues.size()) {
            gSlotValues.resize(s + 1);
            gSlotGeneration.resize(s + 1, 0);
        }
        if (gSlotGeneration[s] == gGeneration)
            return gSlotValues[s];
    }
    if (gEvalDepth > kMaxExpressionDepth)
        return makePartial();
    Eval value;
    {
        EvalDepthGuard guard;
        value = evalArithImpl(e, box);
    }
    if (slot >= 0) {
        const size_t s = size_t(slot);
        gSlotValues[s] = value;
        gSlotGeneration[s] = gGeneration;
    }
    return value;
}

static Eval evalArithImpl(const Expr &e, const Box &box) {
    switch (e.kind) {
    case NodeKind::Number: {
        Eval out;
        arb_set_d(out.v, e.number);
        return out;
    }
    case NodeKind::Pi: {
        Eval out;
        arb_const_pi(out.v, gEvalPrec);
        return out;
    }
    case NodeKind::E: {
        Eval out;
        arb_const_e(out.v, gEvalPrec);
        return out;
    }
    case NodeKind::Var: {
        Eval out;
        const ExactPointState &ep = exactPointState();
        if (ep.active) {
            if (e.var == Var::X) {
                arb_set_fmpq(out.v, ep.x, gEvalPrec);
                return out;
            }
            if (e.var == Var::Y) {
                arb_set_fmpq(out.v, ep.y, gEvalPrec);
                return out;
            }
            if (e.var == Var::R || e.var == Var::Theta) {
                arb_t ax, ay;
                arb_init(ax);
                arb_init(ay);
                arb_set_fmpq(ax, ep.x, gEvalPrec);
                arb_set_fmpq(ay, ep.y, gEvalPrec);
                if (e.var == Var::R) {
                    arb_hypot(out.v, ax, ay, gEvalPrec);
                } else if (arb_contains_zero(ax) && arb_contains_zero(ay) &&
                           arb_is_zero(ax) && arb_is_zero(ay)) {
                    arb_zero(out.v);
                    out.dom = Domain::Partial;
                } else {
                    arb_atan2(out.v, ay, ax, gEvalPrec);
                    if (!arb_is_finite(out.v))
                        out.dom = Domain::Partial;
                }
                arb_clear(ax);
                arb_clear(ay);
                return out;
            }
        }
        if (e.var == Var::X) {
            setInterval(out, box.x0, box.x1);
            return out;
        }
        if (e.var == Var::Y) {
            setInterval(out, box.y0, box.y1);
            return out;
        }
        if (e.var == Var::R) {
            Eval x, y;
            setInterval(x, box.x0, box.x1);
            setInterval(y, box.y0, box.y1);
            arb_hypot(out.v, x.v, y.v, gEvalPrec);
            return out;
        }
        // theta = atan2(y, x). Be conservative around the origin and the
        // negative x-axis branch cut.  For boxes that cross the negative
        // x-axis (but not the origin) use an interval around pi, which is the
        // same angle modulo 2*pi and avoids leaving a spurious uncertain line
        // on the branch cut.
        Eval x, y;
        setInterval(x, box.x0, box.x1);
        setInterval(y, box.y0, box.y1);
        const bool origin = (box.x0 <= 0.0 && box.x1 >= 0.0 &&
                             box.y0 <= 0.0 && box.y1 >= 0.0);
        if (origin) {
            arb_zero(out.v);
            out.dom = Domain::Partial;
            return out;
        }
        if (box.x1 < 0.0 && box.y0 <= 0.0 && box.y1 >= 0.0) {
            const double maxAbsY = std::max(std::abs(box.y0), std::abs(box.y1));
            const double minAbsX = -box.x1;
            const double d = std::atan2(maxAbsY, minAbsX);
            const double pi = std::acos(-1.0);
            setInterval(out, pi - d, pi + d);
            return out;
        }
        if (box.x0 == 0.0 && box.x1 == 0.0) {
            // On the positive/negative y-axis Arb's atan2 tends to return a
            // wide interval around the branch cut; the angle is exactly
            // +/-pi/2 there, which matters for theta=constant pixel tests.
            if (box.y0 > 0.0 && box.y1 > 0.0) {
                arb_const_pi(out.v, gEvalPrec);
                arb_t two;
                arb_init(two);
                arb_set_d(two, 2.0);
                arb_div(out.v, out.v, two, gEvalPrec);
                arb_clear(two);
                return out;
            }
            if (box.y0 < 0.0 && box.y1 < 0.0) {
                arb_const_pi(out.v, gEvalPrec);
                arb_t two;
                arb_init(two);
                arb_set_d(two, 2.0);
                arb_div(out.v, out.v, two, gEvalPrec);
                arb_clear(two);
                arb_neg(out.v, out.v);
                return out;
            }
        }
        arb_atan2(out.v, y.v, x.v, gEvalPrec);
        if (!arb_is_finite(out.v))
            out.dom = Domain::Partial;
        return out;
    }
    case NodeKind::Add:
    case NodeKind::Sub:
    case NodeKind::Mul:
    case NodeKind::Div: {
        Eval a = evalArith(*e.args[0], box);
        Eval b = evalArith(*e.args[1], box);
        if (a.dom == Domain::Empty || b.dom == Domain::Empty)
            return makeEmpty();
        // Partial-domain evaluations carry a placeholder zero in v, not a
        // meaningful interval.  Never feed that placeholder into arithmetic
        // or a zero test: return a partial evaluation instead.
        if (a.dom != Domain::Full || b.dom != Domain::Full)
            return makePartial();
        Eval out;
        out.dom = combineDomain(a.dom, b.dom);
        if (e.kind == NodeKind::Add) {
            arb_add(out.v, a.v, b.v, gEvalPrec);
        } else if (e.kind == NodeKind::Sub) {
            arb_sub(out.v, a.v, b.v, gEvalPrec);
        } else if (e.kind == NodeKind::Mul) {
            arb_mul(out.v, a.v, b.v, gEvalPrec);
        } else {
            if (arb_contains_zero(b.v)) {
                if (arb_is_zero(b.v))
                    return makeEmpty();
                return makePartial();
            }
            arb_div(out.v, a.v, b.v, gEvalPrec);
        }
        if (!arb_is_finite(out.v))
            out.dom = Domain::Partial;
        return out;
    }
    case NodeKind::Pow:
        return evalPower(*e.args[0], *e.args[1], box);
    case NodeKind::Neg: {
        Eval a = evalArith(*e.args[0], box);
        if (a.dom == Domain::Empty)
            return makeEmpty();
        Eval out;
        out.dom = a.dom;
        arb_neg(out.v, a.v);
        return out;
    }
    case NodeKind::Abs: {
        Eval a = evalArith(*e.args[0], box);
        if (a.dom == Domain::Empty)
            return makeEmpty();
        Eval out;
        out.dom = a.dom;
        arb_abs(out.v, a.v);
        return out;
    }
    case NodeKind::Sqrt:
    case NodeKind::Log:
    case NodeKind::Log10:
    case NodeKind::Asin:
    case NodeKind::Acos:
    case NodeKind::Acosh:
    case NodeKind::Atanh:
        return evalDomainUnary(e, box, e.kind);
    case NodeKind::Exp: {
        Eval a = evalArith(*e.args[0], box);
        if (a.dom == Domain::Empty) return makeEmpty();
        Eval out; out.dom = a.dom; arb_exp(out.v, a.v, gEvalPrec); return out;
    }
    case NodeKind::Sin:
    case NodeKind::Cos:
    case NodeKind::Tan:
    case NodeKind::Cot:
    case NodeKind::Sec:
    case NodeKind::Csc: {
        Eval a = evalArith(*e.args[0], box);
        if (a.dom == Domain::Empty) return makeEmpty();
        Eval out;
        out.dom = a.dom;
        switch (e.kind) {
        case NodeKind::Sin: arb_sin(out.v, a.v, gEvalPrec); break;
        case NodeKind::Cos: arb_cos(out.v, a.v, gEvalPrec); break;
        case NodeKind::Tan: arb_tan(out.v, a.v, gEvalPrec); break;
        case NodeKind::Cot: arb_cot(out.v, a.v, gEvalPrec); break;
        case NodeKind::Sec: arb_sec(out.v, a.v, gEvalPrec); break;
        case NodeKind::Csc: arb_csc(out.v, a.v, gEvalPrec); break;
        default: break;
        }
        if (!arb_is_finite(out.v)) {
            if (box.x0 == box.x1 && box.y0 == box.y1)
                return makeEmpty();
            return makePartial();
        }
        return out;
    }
    case NodeKind::SinQ:
    case NodeKind::CosQ:
    case NodeKind::SinD:
    case NodeKind::CosD: {
        Eval a = evalArith(*e.args[0], box);
        if (a.dom == Domain::Empty)
            return makeEmpty();
        // GrafEq's square (q) and diamond (d) trigonometric functions are
        // not the circular ones with 2*pi.  The diamond sine/cosine trace the
        // diamond |u|+|v|=1 at uniform perimeter speed: a triangle wave of
        // period 4, (2/pi)*asin(sin(pi*t/2)) and (2/pi)*asin(cos(pi*t/2)).
        // The square sine/cosine trace the square max(|u|,|v|)=1 at uniform
        // perimeter speed: a trapezoid of period 8, the triangle wave of
        // amplitude 2 clipped to [-1,1].
        const bool tri = (e.kind == NodeKind::SinD || e.kind == NodeKind::CosD);
        const bool sine = (e.kind == NodeKind::SinD || e.kind == NodeKind::SinQ);
        arb_t pi, u, s, r, one, mone, lo_eps, hi_eps, eps;
        arb_init(pi);
        arb_init(u);
        arb_init(s);
        arb_init(r);
        arb_init(one);
        arb_init(mone);
        arb_init(lo_eps);
        arb_init(hi_eps);
        arb_init(eps);
        arb_const_pi(pi, gEvalPrec);
        arb_div_ui(u, pi, tri ? 2 : 4, gEvalPrec);
        arb_mul(u, u, a.v, gEvalPrec);
        if (sine)
            arb_sin(s, u, gEvalPrec);
        else
            arb_cos(s, u, gEvalPrec);
        // Keep the asin argument strictly inside its domain: the true values
        // of sin/cos always lie in [-1,1], and at the endpoints asin is
        // exactly +/-pi/2.  Arb's asin returns NaN on an interval that
        // touches +/-1, so evaluate it on the interior and widen to the
        // endpoint when the argument can reach it.  This keeps a rigorous
        // enclosure while removing the boundary NaN at the wave peaks.
        arb_set_ui(one, 1);
        arb_neg(mone, one);
        const bool nearNeg = arb_contains(s, mone);
        const bool nearPos = arb_contains(s, one);
        arb_mul_2exp_si(eps, one, -static_cast<slong>(gEvalPrec > 8 ? gEvalPrec - 4 : 4));
        arb_sub(hi_eps, one, eps, gEvalPrec);
        arb_neg(lo_eps, hi_eps);
        arb_max(s, s, lo_eps, gEvalPrec);
        arb_min(s, s, hi_eps, gEvalPrec);
        arb_asin(r, s, gEvalPrec);
        if (nearNeg) {
            arb_t endv;
            arb_init(endv);
            arb_div_ui(endv, pi, 2, gEvalPrec);
            arb_neg(endv, endv);
            arb_union(r, r, endv, gEvalPrec);
            arb_clear(endv);
        }
        if (nearPos) {
            arb_t endv;
            arb_init(endv);
            arb_div_ui(endv, pi, 2, gEvalPrec);
            arb_union(r, r, endv, gEvalPrec);
            arb_clear(endv);
        }
        if (tri)
            arb_mul_ui(r, r, 2, gEvalPrec);
        else
            arb_mul_ui(r, r, 4, gEvalPrec);
        arb_div(r, r, pi, gEvalPrec);
        if (!tri) {
            arb_max(r, r, mone, gEvalPrec);
            arb_min(r, r, one, gEvalPrec);
        }
        Eval out;
        out.dom = a.dom;
        arb_set(out.v, r);
        arb_clear(eps);
        arb_clear(hi_eps);
        arb_clear(lo_eps);
        arb_clear(mone);
        arb_clear(one);
        arb_clear(r);
        arb_clear(s);
        arb_clear(u);
        arb_clear(pi);
        return out;
    }
    case NodeKind::Atan: {
        Eval a = evalArith(*e.args[0], box);
        if (a.dom == Domain::Empty) return makeEmpty();
        Eval out; out.dom = a.dom; arb_atan(out.v, a.v, gEvalPrec); return out;
    }
    case NodeKind::Atan2: {
        Eval y = evalArith(*e.args[0], box);
        Eval x = evalArith(*e.args[1], box);
        if (y.dom == Domain::Empty || x.dom == Domain::Empty)
            return makeEmpty();
        if (y.dom != Domain::Full || x.dom != Domain::Full)
            return makePartial();
        if (arb_contains_zero(y.v) && arb_contains_zero(x.v)) {
            if (arb_is_zero(y.v) && arb_is_zero(x.v))
                return makeEmpty();
            return makePartial();
        }
        if (arb_contains_nonpositive(x.v) && arb_contains_zero(y.v))
            return makePartial();
        Eval out;
        arb_atan2(out.v, y.v, x.v, gEvalPrec);
        if (!arb_is_finite(out.v))
            out.dom = Domain::Partial;
        return out;
    }
    case NodeKind::Sinh: case NodeKind::Cosh: case NodeKind::Tanh:
    case NodeKind::Asinh: {
        Eval a = evalArith(*e.args[0], box);
        if (a.dom == Domain::Empty) return makeEmpty();
        Eval out; out.dom = a.dom;
        if (e.kind == NodeKind::Sinh) arb_sinh(out.v, a.v, gEvalPrec);
        else if (e.kind == NodeKind::Cosh) arb_cosh(out.v, a.v, gEvalPrec);
        else if (e.kind == NodeKind::Tanh) arb_tanh(out.v, a.v, gEvalPrec);
        else arb_asinh(out.v, a.v, gEvalPrec);
        return out;
    }
    case NodeKind::Floor: case NodeKind::Ceil: case NodeKind::Round:
    case NodeKind::RoundDown: case NodeKind::Trunc: {
        if (e.args[0] && e.args[0]->kind == NodeKind::Var &&
            (e.args[0]->var == Var::X || e.args[0]->var == Var::Y)) {
            const bool isX = e.args[0]->var == Var::X;
            const double lo = isX ? box.x0 : box.y0;
            const double hi = isX ? box.x1 : box.y1;
            double flo = 0.0, fhi = 0.0;
            switch (e.kind) {
            case NodeKind::Floor:
                flo = std::floor(lo);
                fhi = std::floor(hi);
                break;
            case NodeKind::Ceil:
                flo = std::ceil(lo);
                fhi = std::ceil(hi);
                break;
            case NodeKind::Round:
                flo = std::floor(lo + 0.5);
                fhi = std::floor(hi + 0.5);
                break;
            case NodeKind::RoundDown:
                flo = std::ceil(lo - 0.5);
                fhi = std::ceil(hi - 0.5);
                break;
            default:
                flo = std::trunc(lo);
                fhi = std::trunc(hi);
                break;
            }
            if (std::isfinite(flo) && std::isfinite(fhi) &&
                std::fabs(flo) < 1e12 && std::fabs(fhi) < 1e12) {
                Eval out;
                setInterval(out, flo, fhi);
                out.dom = Domain::Full;
                return out;
            }
        }
        Eval a = evalArith(*e.args[0], box);
        if (a.dom == Domain::Empty) return makeEmpty();
        Eval out; out.dom = a.dom;
        if (e.kind == NodeKind::Floor) {
            arb_floor(out.v, a.v, gEvalPrec);
        } else if (e.kind == NodeKind::Ceil) {
            arb_ceil(out.v, a.v, gEvalPrec);
        } else if (e.kind == NodeKind::Round) {
            arb_t half;
            arb_init(half);
            arb_set_d(half, 0.5);
            arb_add(out.v, a.v, half, gEvalPrec);
            arb_floor(out.v, out.v, gEvalPrec);
            arb_clear(half);
        } else if (e.kind == NodeKind::RoundDown) {
            arb_t half;
            arb_init(half);
            arb_set_d(half, 0.5);
            arb_sub(out.v, a.v, half, gEvalPrec);
            arb_ceil(out.v, out.v, gEvalPrec);
            arb_clear(half);
        } else {
            arb_trunc(out.v, a.v, gEvalPrec);
        }
        return out;
    }
    case NodeKind::Sign: {
        Eval a = evalArith(*e.args[0], box);
        if (a.dom == Domain::Empty) return makeEmpty();
        Eval out;
        if (arb_is_positive(a.v)) {
            arb_set_si(out.v, 1);
        } else if (arb_is_negative(a.v)) {
            arb_set_si(out.v, -1);
        } else if (arb_is_zero(a.v)) {
            arb_zero(out.v);
        } else {
            arb_sgn(out.v, a.v);
        }
        out.dom = a.dom;
        return out;
    }
    case NodeKind::Min:
    case NodeKind::Max: {
        Eval out = evalArith(*e.args[0], box);
        if (out.dom == Domain::Empty)
            return makeEmpty();
        bool partial = out.dom != Domain::Full;
        for (size_t i = 1; i < e.args.size(); ++i) {
            Eval a = evalArith(*e.args[i], box);
            if (a.dom == Domain::Empty)
                return makeEmpty();
            if (a.dom != Domain::Full)
                partial = true;
            out.dom = combineDomain(out.dom, a.dom);
            if (e.kind == NodeKind::Min)
                arb_min(out.v, out.v, a.v, gEvalPrec);
            else
                arb_max(out.v, out.v, a.v, gEvalPrec);
        }
        if (partial)
            return makePartial();
        return out;
    }
    case NodeKind::MinN:
        return evalOrderStatistic(e, box, false);
    case NodeKind::MaxN:
        return evalOrderStatistic(e, box, true);
    case NodeKind::Mod: {
        if (e.args.size() == 2 && e.args[0] &&
            e.args[0]->kind == NodeKind::Var &&
            (e.args[0]->var == Var::X || e.args[0]->var == Var::Y) &&
            e.args[1] && e.args[1]->kind == NodeKind::Number) {
            const double rawB = e.args[1]->number;
            if (std::isfinite(rawB) && rawB == std::floor(rawB) &&
                std::fabs(rawB) >= 1.0 && std::fabs(rawB) <= 1e6) {
                const bool isX = e.args[0]->var == Var::X;
                const double lo = isX ? box.x0 : box.y0;
                const double hi = isX ? box.x1 : box.y1;
                const double b = std::fabs(rawB);
                const long long bInt = static_cast<long long>(b);
                const long long qlo = floorDivDouble(lo, bInt);
                const long long qhi = floorDivDouble(hi, bInt);
                Eval out;
                if (qlo == qhi) {
                    double m0 = lo - static_cast<double>(qlo) * b;
                    double m1 = hi - static_cast<double>(qhi) * b;
                    for (int i = 0; i < 4; ++i) {
                        m0 = std::nextafter(
                            m0, -std::numeric_limits<double>::infinity());
                        m1 = std::nextafter(
                            m1, std::numeric_limits<double>::infinity());
                    }
                    m0 = std::max(0.0, std::min(b, m0));
                    m1 = std::max(0.0, std::min(b, m1));
                    setInterval(out, m0, m1);
                } else {
                    setInterval(out, 0.0, b);
                }
                out.dom = Domain::Full;
                return out;
            }
        }
        Eval a = evalArith(*e.args[0], box);
        Eval b = evalArith(*e.args[1], box);
        if (a.dom == Domain::Empty || b.dom == Domain::Empty)
            return makeEmpty();
        if (a.dom != Domain::Full || b.dom != Domain::Full)
            return makePartial();
        arb_t absb;
        arb_init(absb);
        arb_abs(absb, b.v);
        if (arb_contains_zero(absb)) {
            arb_clear(absb);
            if (arb_is_zero(b.v))
                return makeEmpty();
            return makePartial();
        }
        Eval out;
        out.dom = combineDomain(a.dom, b.dom);
        // mod is defined as the non-negative remainder, so a negative
        // divisor uses |b| (mod(5,-3) = 2, not -1).
        double alo = 0.0, ahi = 0.0, blo = 0.0, bhi = 0.0;
        arbBounds(a.v, &alo, &ahi);
        arbBounds(absb, &blo, &bhi);
        // When the dividend spans at least one whole divisor the remainder
        // sweeps all of [0, |b|), which is exactly the hull we would return.
        // Deciding that in double arithmetic avoids the arb division/floor
        // round trip, whose precision has to grow to resolve a quotient of
        // 1e15 (the `mod(n!, 10^-|1.25x|)` case).
        if (std::isfinite(alo) && std::isfinite(ahi) && std::isfinite(bhi) &&
            bhi > 0.0 && ahi - alo >= bhi) {
            // The dividend spans at least one whole divisor, so the
            // remainder can be anywhere in [0, |b|).  Computing the
            // quotient instead would divide by a possibly tiny divisor and
            // then cancel, which is both slower and no tighter.
            arb_t lo, hi;
            arb_init(lo);
            arb_init(hi);
            arb_zero(lo);
            arb_set(hi, absb);
            arb_union(out.v, lo, hi, gEvalPrec);
            arb_clear(lo);
            arb_clear(hi);
            arb_clear(absb);
            return out;
        }
        arb_t q;
        arb_init(q);
        arb_div(q, a.v, absb, gEvalPrec);
        arb_floor(q, q, gEvalPrec);
        arb_mul(q, q, absb, gEvalPrec);
        arb_sub(out.v, a.v, q, gEvalPrec);
        arb_clear(q);
        // A remainder is always in [0, |b|).  When the quotient is huge
        // (mod(n!, 10^-|1.25x|)) the subtraction above cancels almost
        // completely and the naive hull is far wider than the truth, so
        // intersect with the guaranteed range.
        arb_t range;
        arb_init(range);
        arb_zero(range);
        arb_union(range, range, absb, gEvalPrec);
        arb_intersection(out.v, out.v, range, gEvalPrec);
        arb_clear(range);
        arb_clear(absb);
        return out;
    }
    case NodeKind::Sinc: {
        Eval a = evalArith(*e.args[0], box);
        if (a.dom == Domain::Empty) return makeEmpty();
        if (a.dom != Domain::Full) return makePartial();
        if (arb_is_zero(a.v)) {
            Eval out; arb_set_si(out.v, 1); return out;
        }
        if (arb_contains_zero(a.v))
            return makePartial();
        Eval out;
        out.dom = a.dom;
        arb_sinc(out.v, a.v, gEvalPrec);
        if (!arb_is_finite(out.v))
            out.dom = Domain::Partial;
        return out;
    }
    case NodeKind::Gamma: {
        Eval a = evalArith(*e.args[0], box);
        if (a.dom == Domain::Empty) return makeEmpty();
        if (a.dom != Domain::Full) return makePartial();
        // Gamma has poles at 0, -1, -2, ...; it is finite on the negative
        // non-integer intervals as well (the manual calls it a continuous
        // extension of factorial).
        if (!arb_is_positive(a.v)) {
            if (arb_contains_zero(a.v) ||
                (arb_contains_int(a.v) && !arb_is_positive(a.v)))
                return makePartial();
        }
        if (arb_contains_zero(a.v))
            return makePartial();
        Eval out;
        out.dom = a.dom;
        // Exact non-negative integers use the factorial definition; Arb's
        // general gamma interval can straddle the exact value, which made
        // curves such as y=3! invisible to point/equality tests.
        fmpz_t z;
        fmpz_init(z);
        if (arb_is_int(a.v) && arb_get_unique_fmpz(z, a.v)) {
            const slong zi = fmpz_get_si(z);
            if (zi >= 1 && zi <= 1000)
                arb_fac_ui(out.v, static_cast<ulong>(zi - 1), gEvalPrec);
            else
                arb_gamma(out.v, a.v, gEvalPrec);
        } else if (!(isIntegerValued(*e.args[0]) && factorialHull(a.v, out.v))) {
            arb_gamma(out.v, a.v, gEvalPrec);
        }
        fmpz_clear(z);
        if (!arb_is_finite(out.v))
            out.dom = Domain::Partial;
        return out;
    }
    case NodeKind::If: {
        const Tri cond = evalBool(*e.args[0], box);
        if (cond == Tri::True)
            return evalArith(*e.args[1], box);
        if (cond == Tri::False)
            return evalArith(*e.args[2], box);
        Eval a = evalArith(*e.args[1], box);
        Eval b = evalArith(*e.args[2], box);
        if (a.dom == Domain::Empty && b.dom == Domain::Empty)
            return makeEmpty();
        Eval out;
        out.dom = (a.dom == Domain::Full && b.dom == Domain::Full)
                    ? Domain::Full : Domain::Partial;
        arb_union(out.v, a.v, b.v, gEvalPrec);
        return out;
    }
    case NodeKind::Param:
        // An unbound parameter is a free variable for the graph; keep the
        // result uncertain instead of inventing a value.
        return makePartial();
    case NodeKind::Inf: {
        Eval out;
        arb_set_d(out.v, 1e308);
        return out;
    }
    case NodeKind::Set: {
        if (e.args.empty())
            return makePartial();
        Eval out = evalArith(*e.args[0], box);
        if (out.dom == Domain::Empty)
            return makeEmpty();
        bool partial = out.dom != Domain::Full;
        for (std::size_t i = 1; i < e.args.size(); ++i) {
            Eval a = evalArith(*e.args[i], box);
            if (a.dom == Domain::Empty)
                return makeEmpty();
            if (a.dom != Domain::Full)
                partial = true;
            out.dom = combineDomain(out.dom, a.dom);
            arb_t lo, hi;
            arb_init(lo);
            arb_init(hi);
            arb_min(lo, out.v, a.v, gEvalPrec);
            arb_max(hi, out.v, a.v, gEvalPrec);
            arb_set(out.v, lo);
            arb_union(out.v, out.v, hi, gEvalPrec);
            arb_clear(lo);
            arb_clear(hi);
        }
        if (partial)
            return makePartial();
        return out;
    }
    case NodeKind::Log2: {
        Eval a = evalArith(*e.args[0], box);
        if (a.dom == Domain::Empty) return makeEmpty();
        if (a.dom != Domain::Full) return makePartial();
        if (arb_is_nonpositive(a.v)) return makeEmpty();
        if (!arb_is_positive(a.v)) return makePartial();
        Eval out;
        out.dom = a.dom;
        arb_log_base_ui(out.v, a.v, 2, gEvalPrec);
        return out;
    }
    case NodeKind::Root: {
        Eval idx = evalArith(*e.args[0], box);
        Eval val = evalArith(*e.args[1], box);
        if (idx.dom == Domain::Empty || val.dom == Domain::Empty)
            return makeEmpty();
        if (idx.dom != Domain::Full || val.dom != Domain::Full)
            return makePartial();
        if (!arb_is_int(idx.v) || arb_is_zero(idx.v))
            return makePartial();
        fmpz_t n;
        fmpz_init(n);
        if (!arb_get_unique_fmpz(n, idx.v)) {
            fmpz_clear(n);
            return makePartial();
        }
        const slong nn = fmpz_get_si(n);
        fmpz_clear(n);
        if (nn == 0)
            return makePartial();
        if (nn == 2) {
            if (arb_is_negative(val.v)) return makeEmpty();
            if (!arb_is_nonnegative(val.v)) return makePartial();
            Eval out;
            out.dom = val.dom;
            arb_sqrt(out.v, val.v, gEvalPrec);
            return out;
        }
        const bool odd = (nn % 2) != 0;
        bool neg = false;
        arb_t rad;
        arb_init(rad);
        if (arb_is_negative(val.v)) {
            if (!odd) {
                arb_clear(rad);
                return makeEmpty();
            }
            arb_neg(rad, val.v);
            neg = true;
        } else if (!arb_is_nonnegative(val.v)) {
            arb_clear(rad);
            return makePartial();
        } else {
            arb_set(rad, val.v);
        }
        if (nn < 0) {
            arb_clear(rad);
            return makePartial();
        }
        // Use the rigorous k-th root rather than raising to the double
        // approximation of 1/nn, which is not the exact exponent and can
        // exclude the true root.
        Eval out;
        out.dom = val.dom;
        arb_root_ui(out.v, rad, static_cast<ulong>(nn), gEvalPrec);
        if (!arb_is_finite(out.v))
            out.dom = Domain::Partial;
        if (neg)
            arb_neg(out.v, out.v);
        arb_clear(rad);
        return out;
    }
    case NodeKind::Gcd:
    case NodeKind::Lcm: {
        if (e.args.size() < 2)
            return makePartial();
        // At an exact rational witness point the gcd/lcm of rational
        // arguments is a rational.  Compute it with fmpq before the interval
        // path, whose [0, d/q] hull can never prove a measure-zero equality.
        if (e.args.size() == 2 && exactPointState().active) {
            fmpq_t q0, q1, g, prod, lcmv;
            fmpq_init(q0);
            fmpq_init(q1);
            fmpq_init(g);
            fmpq_init(prod);
            fmpq_init(lcmv);
            bool ok = evalExactRational(*e.args[0], q0) &&
                      evalExactRational(*e.args[1], q1);
            if (ok) {
                fmpq_gcd(g, q0, q1);
                Eval out;
                if (e.kind == NodeKind::Gcd) {
                    arb_set_fmpq(out.v, g, gEvalPrec);
                } else if (!fmpq_is_zero(g)) {
                    fmpq_mul(prod, q0, q1);
                    fmpq_div(lcmv, prod, g);
                    arb_set_fmpq(out.v, lcmv, gEvalPrec);
                } else {
                    ok = false;
                }
                fmpq_clear(q0);
                fmpq_clear(q1);
                fmpq_clear(g);
                fmpq_clear(prod);
                fmpq_clear(lcmv);
                if (ok)
                    return out;
            } else {
                fmpq_clear(q0);
                fmpq_clear(q1);
                fmpq_clear(g);
                fmpq_clear(prod);
                fmpq_clear(lcmv);
            }
        }
        std::vector<Eval> vals;
        vals.reserve(e.args.size());
        for (const auto &arg : e.args) {
            Eval v = evalArith(*arg, box);
            if (v.dom == Domain::Empty) return makeEmpty();
            if (v.dom != Domain::Full) return makePartial();
            vals.push_back(std::move(v));
        }
        // Exact rational arguments (any mix of integers and reals): both the
        // generalized gcd and lcm are exact.  For a = p/q and b = r/s in
        // lowest terms, the largest rational d with a/d and b/d integral is
        // gcd(p*s, r*q)/(q*s), so gcd(a,b) is a point interval rather than an
        // over-approximation; lcm(a,b) = a*b/gcd(a,b).  This also reproduces
        // The documented rule gcd(p/q, k) = gcd(p, k)/q.
        if (vals.size() == 2 && arb_is_exact(vals[0].v) &&
            arb_is_exact(vals[1].v)) {
            fmpq_t q0, q1, g, prod, lcmv;
            fmpq_init(q0);
            fmpq_init(q1);
            fmpq_init(g);
            fmpq_init(prod);
            fmpq_init(lcmv);
            arb_get_simplest_fmpq(q0, vals[0].v);
            arb_get_simplest_fmpq(q1, vals[1].v);
            if (arb_contains_fmpq(vals[0].v, q0) &&
                arb_contains_fmpq(vals[1].v, q1)) {
                fmpq_gcd(g, q0, q1);
                fmpq_t *res = &g;
                if (e.kind != NodeKind::Gcd) {
                    fmpq_mul(prod, q0, q1);
                    fmpq_div(lcmv, prod, g);
                    res = &lcmv;
                }
                Eval out;
                arb_set_fmpq(out.v, *res, gEvalPrec);
                fmpq_clear(q0);
                fmpq_clear(q1);
                fmpq_clear(g);
                fmpq_clear(prod);
                fmpq_clear(lcmv);
                return out;
            }
            fmpq_clear(q0);
            fmpq_clear(q1);
            fmpq_clear(g);
            fmpq_clear(prod);
            fmpq_clear(lcmv);
        }
        if (e.kind == NodeKind::Gcd && vals.size() == 2) {
            fmpz_t i0, i1;
            fmpz_init(i0);
            fmpz_init(i1);
            const bool i0Int = arb_is_int(vals[0].v) &&
                arb_get_unique_fmpz(i0, vals[0].v);
            const bool i1Int = arb_is_int(vals[1].v) &&
                arb_get_unique_fmpz(i1, vals[1].v);
            if (i0Int != i1Int) {
                const slong kRaw = i0Int ? fmpz_get_si(i0) : fmpz_get_si(i1);
                const long long kk = kRaw < 0
                    ? -static_cast<long long>(kRaw)
                    : static_cast<long long>(kRaw);
                const Eval &real = i0Int ? vals[1] : vals[0];
                if (kk > 0 && kk <= 256) {
                    double lo = 0.0, hi = 0.0;
                    arbBounds(real.v, &lo, &hi);
                    if (hi > lo) {
                        const double maxG = maxPossibleRealGcd(
                            lo, hi, kk, divisorsOf(kk));
                        if (maxG >= 0.0 && std::isfinite(maxG)) {
                            fmpz_clear(i0);
                            fmpz_clear(i1);
                            Eval out;
                            arb_t top;
                            arb_init(top);
                            arb_set_d(out.v, 0.0);
                            arb_set_d(top, maxG);
                            arb_union(out.v, out.v, top, gEvalPrec);
                            arb_clear(top);
                            return out;
                        }
                    }
                }
            }
            fmpz_clear(i0);
            fmpz_clear(i1);
            // gcd(x,y) > 1 only on the rays t*(m,n) with coprime integers
            // m, n and t > 1, so a box that no primitive ray meets has
            // gcd in [0, 1].  Deciding that is what makes the gcd() rays of
            // Jupiter's Dawn visible: without it every box of the annulus
            // keeps the wide [0, max|arg|] fallback below and the relation
            // stays unknown across the whole picture.
            if (rays::boxExcludesGcdRays(box)) {
                Eval out;
                arb_t top;
                arb_init(top);
                arb_set_d(top, 1.0);
                arb_union(out.v, out.v, top, gEvalPrec);
                arb_clear(top);
                return out;
            }
            // Both arguments are genuinely real: for nonzero rational a,b,
            // gcd(a,b) <= min(|a|,|b|).  If either interval can be zero,
            // gcd(0,b)=|b|, so use the larger absolute bound.  Returning the
            // rigorous over-approximation [0, upper] lets enclosing
            // comparisons such as gcd(|x|,...)<=1 resolve regions where
            // |x|<1.  Exact-integer cases stay on the exact path below.
            if (!i0Int && !i1Int) {
                double lo0 = 0.0, hi0 = 0.0, lo1 = 0.0, hi1 = 0.0;
                arbBounds(vals[0].v, &lo0, &hi0);
                arbBounds(vals[1].v, &lo1, &hi1);
                const double m0 = std::max(std::abs(lo0), std::abs(hi0));
                const double m1 = std::max(std::abs(lo1), std::abs(hi1));
                const bool anyZero = (lo0 <= 0.0 && hi0 >= 0.0) ||
                                     (lo1 <= 0.0 && hi1 >= 0.0);
                const double upper = anyZero ? std::max(m0, m1)
                                             : std::min(m0, m1);
                if (std::isfinite(upper) && upper >= 0.0) {
                    Eval out;
                    arb_t top;
                    arb_init(top);
                    arb_set_d(out.v, 0.0);
                    arb_set_d(top, upper);
                    arb_union(out.v, out.v, top, gEvalPrec);
                    arb_clear(top);
                    return out;
                }
            }
        }
        fmpz_t acc, tmp;
        fmpz_init(acc);
        fmpz_init(tmp);
        if (!arb_is_int(vals[0].v) || !arb_get_unique_fmpz(acc, vals[0].v)) {
            fmpz_clear(acc);
            fmpz_clear(tmp);
            return makePartial();
        }
        for (std::size_t i = 1; i < vals.size(); ++i) {
            if (!arb_is_int(vals[i].v) || !arb_get_unique_fmpz(tmp, vals[i].v)) {
                fmpz_clear(acc);
                fmpz_clear(tmp);
                return makePartial();
            }
            if (e.kind == NodeKind::Gcd)
                fmpz_gcd(acc, acc, tmp);
            else
                fmpz_lcm(acc, acc, tmp);
        }
        Eval out;
        arb_set_fmpz(out.v, acc);
        fmpz_clear(acc);
        fmpz_clear(tmp);
        return out;
    }
    default:
        return makePartial();
    }
}

namespace {

bool structurallyEqual(const Expr &a, const Expr &b) {
    if (a.kind != b.kind || a.number != b.number || a.var != b.var ||
        a.paramName != b.paramName || a.args.size() != b.args.size())
        return false;
    for (std::size_t i = 0; i < a.args.size(); ++i) {
        if (!a.args[i] || !b.args[i])
            return false;
        if (!structurallyEqual(*a.args[i], *b.args[i]))
            return false;
    }
    return true;
}

long long floorDivLL(long long a, long long b) {
    long long q = a / b;
    const long long r = a % b;
    if (r < 0)
        --q;
    return q;
}

long long ceilDivLL(long long a, long long b) {
    return -floorDivLL(-a, b);
}

bool hasCoprimeInRange(long long L, long long U, long long M) {
    if (L > U)
        return false;
    if (M == 1)
        return true;
    std::vector<long long> primes;
    long long n = M;
    for (long long p = 2; p * p <= n; ++p) {
        if (n % p == 0) {
            primes.push_back(p);
            while (n % p == 0)
                n /= p;
        }
    }
    if (n > 1)
        primes.push_back(n);
    if (primes.size() >= 20)
        return true; // too many factors; be conservative
    long long count = U - L + 1;
    const int np = int(primes.size());
    for (int mask = 1; mask < (1 << np); ++mask) {
        long long prod = 1;
        int bits = 0;
        for (int i = 0; i < np; ++i) {
            if (mask & (1 << i)) {
                prod *= primes[std::size_t(i)];
                ++bits;
            }
        }
        const long long multiples = floorDivLL(U, prod) - floorDivLL(L - 1, prod);
        if (bits & 1)
            count -= multiples;
        else
            count += multiples;
        if (count > 0 && mask == (1 << np) - 1)
            break;
    }
    return count > 0;
}

std::vector<long long> divisorsOf(long long k) {
    std::vector<long long> out;
    for (long long d = 1; d * d <= k; ++d) {
        if (k % d == 0) {
            out.push_back(d);
            if (d != k / d)
                out.push_back(k / d);
        }
    }
    std::sort(out.begin(), out.end(), std::greater<long long>());
    return out;
}

// For rational a = p/q in lowest terms and nonzero integer k,
// gcd(a, k) = gcd(p, k) / q.  Return the largest possible value over the
// interval [aLo, aHi].
double maxPossibleRealGcd(double aLo, double aHi, long long k,
                          const std::vector<long long> &divs) {
    const double width = aHi - aLo;
    if (!(width > 0.0) || k == 0)
        return 0.0;
    const long long qmax = std::min<long long>(
        2000, static_cast<long long>(std::ceil(1.0 / std::max(width, 1e-12))) + 2);
    double best = 0.0;
    for (long long q = 1; q <= qmax; ++q) {
        if (double(k) / double(q) <= best * (1.0 - 1e-14))
            break;
        const double plD = std::ceil(aLo * double(q));
        const double puD = std::floor(aHi * double(q));
        if (!std::isfinite(plD) || !std::isfinite(puD) ||
            std::fabs(plD) > 1e15 || std::fabs(puD) > 1e15)
            return true; // range too large to enumerate: stay conservative
        const long long pL = static_cast<long long>(plD);
        const long long pU = static_cast<long long>(puD);
        if (pL > pU)
            continue;
        for (long long d : divs) {
            if (double(d) / double(q) <= best)
                continue;
            if (std::gcd(d, q) != 1)
                continue;
            const long long mL = ceilDivLL(pL, d);
            const long long mU = floorDivLL(pU, d);
            if (mL > mU)
                continue;
            const long long M = (k / d) * q;
            if (hasCoprimeInRange(mL, mU, M)) {
                best = double(d) / double(q);
                break;
            }
        }
    }
    return best;
}

// True if some rational p/q in [aLo, aHi] has gcd(p/q, k) in [bLo, bHi].
bool existsRealGcdInInterval(double aLo, double aHi, long long k,
                             const std::vector<long long> &divs,
                             double bLo, double bHi) {
    if (!(bLo <= bHi) || bHi <= 0.0)
        return false;
    if (bLo <= 0.0) {
        // gcd values are positive and approach 0 through large denominators;
        // any non-degenerate interval contains rationals of arbitrary
        // denominator.
        return true;
    }
    if (!(aHi > aLo))
        return true; // degenerate input: stay conservative
    const double qcap = std::ceil(double(k) / bLo) + 1.0;
    if (!(qcap < 4000.0))
        return true;
    const long long qmax = static_cast<long long>(qcap);
    for (long long q = 1; q <= qmax; ++q) {
        if (double(k) / double(q) < bLo)
            break;
        const double plD = std::ceil(aLo * double(q));
        const double puD = std::floor(aHi * double(q));
        if (!std::isfinite(plD) || !std::isfinite(puD) ||
            std::fabs(plD) > 1e15 || std::fabs(puD) > 1e15)
            return true; // range too large to enumerate: stay conservative
        const long long pL = static_cast<long long>(plD);
        const long long pU = static_cast<long long>(puD);
        if (pL > pU)
            continue;
        for (long long d : divs) {
            const double value = double(d) / double(q);
            if (value < bLo)
                break; // divs are descending
            if (value > bHi)
                continue;
            if (std::gcd(d, q) != 1)
                continue;
            const long long mL = ceilDivLL(pL, d);
            const long long mU = floorDivLL(pU, d);
            if (mL > mU)
                continue;
            const long long M = (k / d) * q;
            if (hasCoprimeInRange(mL, mU, M))
                return true;
        }
    }
    return false;
}

// Special comparison handling for gcd(real interval, exact integer).
// gcd is generalized to reals: for reduced a=p/q, gcd(a,k)=gcd(p,k)/q.
// Comparing that value set with an interval can be decided much more tightly
// than a plain hull [0, max].  Eq/Ne use the coprime search; inequalities use
// the proven supremum of the gcd value set (and the fact that gcd > 0 for
// integer k > 0) to return True/False where possible.
bool compareRealGcd(const Expr &e, const Box &box, Tri &result) {
    if ((e.kind != NodeKind::Eq && e.kind != NodeKind::Ne &&
         e.kind != NodeKind::Lt && e.kind != NodeKind::Le &&
         e.kind != NodeKind::Gt && e.kind != NodeKind::Ge) ||
        e.args.size() != 2)
        return false;
    const std::shared_ptr<Expr> *gExpr = nullptr;
    const std::shared_ptr<Expr> *other = nullptr;
    NodeKind op = e.kind;
    if (e.args[0] && e.args[0]->kind == NodeKind::Gcd) {
        gExpr = &e.args[0];
        other = &e.args[1];
    } else if (e.args[1] && e.args[1]->kind == NodeKind::Gcd) {
        gExpr = &e.args[1];
        other = &e.args[0];
        // Flip the comparison so op is always gcd OP target.
        if (op == NodeKind::Lt) op = NodeKind::Gt;
        else if (op == NodeKind::Le) op = NodeKind::Ge;
        else if (op == NodeKind::Gt) op = NodeKind::Lt;
        else if (op == NodeKind::Ge) op = NodeKind::Le;
    } else {
        return false;
    }
    const Expr &g = **gExpr;
    if (g.args.size() != 2)
        return false;
    Eval a = evalArith(*g.args[0], box);
    Eval b = evalArith(*g.args[1], box);
    if (a.dom != Domain::Full || b.dom != Domain::Full)
        return false;
    fmpz_t fa, fb;
    fmpz_init(fa);
    fmpz_init(fb);
    const bool aInt = arb_is_int(a.v) && arb_get_unique_fmpz(fa, a.v);
    const bool bInt = arb_is_int(b.v) && arb_get_unique_fmpz(fb, b.v);
    if (aInt == bInt) {
        fmpz_clear(fa);
        fmpz_clear(fb);
        return false; // both integers -> generic path; neither -> unknown
    }
    const slong ks = aInt ? fmpz_get_si(fa) : fmpz_get_si(fb);
    Eval real = aInt ? b : a;
    fmpz_clear(fa);
    fmpz_clear(fb);
    long long k = ks < 0 ? -static_cast<long long>(ks) : static_cast<long long>(ks);
    if (k == 0 || k > 256)
        return false;
    Eval target = evalArith(**other, box);
    if (target.dom == Domain::Empty) {
        result = Tri::False;
        return true;
    }
    if (target.dom != Domain::Full) {
        result = Tri::Unknown;
        return true;
    }
    double aLo = 0.0, aHi = 0.0, bLo = 0.0, bHi = 0.0;
    arbBounds(real.v, &aLo, &aHi);
    arbBounds(target.v, &bLo, &bHi);
    // A degenerate (point) interval has no positive width, and
    // maxPossibleRealGcd below returns 0 for it.  Falling through to the
    // generic evaluator keeps the exact rational gcd: gcd(0.5, 1) = 0.5 used
    // to be reported as false.  The generic path is conservative for any
    // ball whose double bounds merely round to a point as well.
    if (!(aHi > aLo))
        return false;
    const std::vector<long long> divs = divisorsOf(k);
    const double maxG = maxPossibleRealGcd(aLo, aHi, k, divs);
    // maxPossibleRealGcd stops at a denominator cap.  For a larger
    // denominator q the value d/q is at most k/q <= k/(qmax+1), so the true
    // supremum is bounded by the larger of the two.  Without this tail the
    // inequality tests below could claim a value is below a threshold that a
    // larger denominator still reaches.
    const long long qcap = std::min<long long>(
        2000, static_cast<long long>(std::ceil(1.0 / std::max(aHi - aLo, 1e-12))) + 2);
    const double tailBound = double(k) / double(qcap + 1);
    const double supG = std::max(maxG, tailBound);
    if (op == NodeKind::Eq || op == NodeKind::Ne) {
        const bool exists = bLo <= maxG &&
            existsRealGcdInInterval(aLo, aHi, k, divs, bLo, bHi);
        if (!exists)
            result = op == NodeKind::Eq ? Tri::False : Tri::True;
        else
            result = Tri::Unknown;
        return true;
    }
    // gcd(x,k) >= 1/q > 0 for every rational x and integer k > 0.
    switch (op) {
    case NodeKind::Lt:
        if (bHi <= 0.0) { result = Tri::False; return true; }
        if (supG < bLo) { result = Tri::True; return true; }
        break;
    case NodeKind::Le:
        if (bHi < 0.0) { result = Tri::False; return true; }
        if (supG <= bLo) { result = Tri::True; return true; }
        break;
    case NodeKind::Gt:
        if (bHi <= 0.0) { result = Tri::True; return true; }
        if (supG <= bLo) { result = Tri::False; return true; }
        break;
    case NodeKind::Ge:
        if (bHi <= 0.0) { result = Tri::True; return true; }
        if (supG < bLo) { result = Tri::False; return true; }
        break;
    default:
        break;
    }
    result = Tri::Unknown;
    return true;
}

// ------------------------------------------------------- mean-value form
// Rigorous first-order mean-value form for a scalar expression on a box:
//   D(box) ⊆ D(c) + ∂D/∂x(box)·(box.x − cx) + ∂D/∂y(box)·(box.y − cy)
// where c is the centre of the box.  The derivative enclosures are computed
// with the same interval arithmetic as the value, so the form is sound; a
// node whose partial derivatives are not defined on the whole box makes the
// form unavailable.  It is consulted only when the plain interval
// evaluation of a comparison is undecided: the plain form loses because a
// variable occurs several times (sin(x)/x − y near x = 0, sin(x) − x), and
// the mean-value form separates those terms again.

struct AdBox {
    Eval v;
    arb_t dx;
    arb_t dy;
    AdBox() {
        arb_init(dx);
        arb_init(dy);
        arb_zero(dx);
        arb_zero(dy);
    }
    ~AdBox() {
        arb_clear(dx);
        arb_clear(dy);
    }
    AdBox(const AdBox &) = delete;
    AdBox &operator=(const AdBox &) = delete;
    AdBox(AdBox &&o) noexcept : v(std::move(o.v)) {
        arb_init(dx);
        arb_init(dy);
        arb_swap(dx, o.dx);
        arb_swap(dy, o.dy);
    }
};

// True when the enclosure is a single integer of moderate size.
static bool adExactInt(const arb_t x, double &out) {
    if (!arb_is_int(x))
        return false;
    fmpz_t z;
    fmpz_init(z);
    bool ok = arb_get_unique_fmpz(z, x);
    if (ok) {
        out = fmpz_get_d(z);
        if (!std::isfinite(out) || std::fabs(out) > 1e6)
            ok = false;
    }
    fmpz_clear(z);
    return ok;
}

// Evaluate a subtree at a point box with a fresh cache generation, so that
// shared-subtree slots cached for the enclosing interval box are not reused.
static Eval evalArithFresh(const Expr &e, const Box &box) {
    const int savedDepth = gEvalDepth;
    unsigned g = gGeneration + 1u;
    if (g == 0u) {
        std::fill(gSlotGeneration.begin(), gSlotGeneration.end(), 0u);
        g = 1u;
    }
    gGeneration = g;
    // A non-zero depth keeps evalArith from bumping the generation again;
    // every slot written here carries generation g.
    gEvalDepth = std::max(1, savedDepth);
    Eval out = evalArith(e, box);
    gEvalDepth = savedDepth;
    // Never hand generation g back to the enclosing evaluation: its next
    // top-level call bumps by one and would otherwise hit the slots just
    // filled for this different box (stale values for shared subtrees).
    unsigned next = g + 1u;
    if (next == 0u) {
        std::fill(gSlotGeneration.begin(), gSlotGeneration.end(), 0u);
        next = 1u;
    }
    gGeneration = next;
    return out;
}

// Value and the two partial-derivative enclosures of `e` over `box`.  Returns
// false when a derivative is not defined on the whole box, or when the node
// kind is not differentiated (the caller then falls back to the plain form).
static bool evalAdArb(const Expr &e, const Box &box, AdBox &out) {
    const slong P = gEvalPrec;
    if (gSplitTarget && &e == gSplitTarget) {
        out.v = evalArith(e, box);
        if (out.v.dom != Domain::Full)
            return false;
        arb_zero(out.dx);
        arb_zero(out.dy);
        return true;
    }
    switch (e.kind) {
    case NodeKind::Number:
    case NodeKind::Pi:
    case NodeKind::E: {
        out.v = evalArith(e, box);
        if (out.v.dom != Domain::Full)
            return false;
        arb_zero(out.dx);
        arb_zero(out.dy);
        return true;
    }
    case NodeKind::Var: {
        out.v = evalArith(e, box);
        if (out.v.dom != Domain::Full)
            return false;
        if (e.var == Var::X) {
            arb_set_d(out.dx, 1.0);
            arb_zero(out.dy);
            return true;
        }
        if (e.var == Var::Y) {
            arb_zero(out.dx);
            arb_set_d(out.dy, 1.0);
            return true;
        }
        if (e.var == Var::R) {
            // r = sqrt(x²+y²): dr/dx = x/r, dr/dy = y/r; undefined at r = 0.
            if (arb_contains_zero(out.v.v))
                return false;
            Eval x, y;
            setInterval(x, box.x0, box.x1);
            setInterval(y, box.y0, box.y1);
            arb_div(out.dx, x.v, out.v.v, P);
            arb_div(out.dy, y.v, out.v.v, P);
            return arb_is_finite(out.dx) && arb_is_finite(out.dy);
        }
        // theta = atan2(y, x): undefined at the origin and discontinuous on
        // the negative x-axis, so only the half plane x > 0 is admitted.
        if (!(box.x0 > 0.0))
            return false;
        Eval x, y;
        setInterval(x, box.x0, box.x1);
        setInterval(y, box.y0, box.y1);
        arb_t r2, t;
        arb_init(r2);
        arb_init(t);
        arb_mul(r2, x.v, x.v, P);
        arb_mul(t, y.v, y.v, P);
        arb_add(r2, r2, t, P);
        bool ok = !arb_contains_zero(r2);
        if (ok) {
            // ∂θ/∂x = -y/r², ∂θ/∂y = x/r²
            arb_neg(t, y.v);
            arb_div(out.dx, t, r2, P);
            arb_div(out.dy, x.v, r2, P);
            ok = arb_is_finite(out.dx) && arb_is_finite(out.dy);
        }
        arb_clear(r2);
        arb_clear(t);
        return ok;
    }
    case NodeKind::Add:
    case NodeKind::Sub:
    case NodeKind::Mul:
    case NodeKind::Div: {
        if (e.args.size() != 2)
            return false;
        AdBox a, b;
        if (!evalAdArb(*e.args[0], box, a) || !evalAdArb(*e.args[1], box, b))
            return false;
        arb_t t1, t2, t3;
        arb_init(t1);
        arb_init(t2);
        arb_init(t3);
        bool ok = true;
        if (e.kind == NodeKind::Add) {
            arb_add(out.v.v, a.v.v, b.v.v, P);
            arb_add(out.dx, a.dx, b.dx, P);
            arb_add(out.dy, a.dy, b.dy, P);
        } else if (e.kind == NodeKind::Sub) {
            arb_sub(out.v.v, a.v.v, b.v.v, P);
            arb_sub(out.dx, a.dx, b.dx, P);
            arb_sub(out.dy, a.dy, b.dy, P);
        } else if (e.kind == NodeKind::Mul) {
            // (a·b)' = a'·b + a·b'
            arb_mul(out.v.v, a.v.v, b.v.v, P);
            arb_mul(t1, a.dx, b.v.v, P);
            arb_mul(t2, a.v.v, b.dx, P);
            arb_add(out.dx, t1, t2, P);
            arb_mul(t1, a.dy, b.v.v, P);
            arb_mul(t2, a.v.v, b.dy, P);
            arb_add(out.dy, t1, t2, P);
        } else {
            if (arb_contains_zero(b.v.v)) {
                ok = false;
            } else {
                // (a/b)' = (a'·b − a·b') / b²
                arb_div(out.v.v, a.v.v, b.v.v, P);
                arb_mul(t1, b.v.v, b.v.v, P);
                arb_mul(t2, a.dx, b.v.v, P);
                arb_mul(t3, a.v.v, b.dx, P);
                arb_sub(t3, t2, t3, P);
                arb_div(out.dx, t3, t1, P);
                arb_mul(t2, a.dy, b.v.v, P);
                arb_mul(t3, a.v.v, b.dy, P);
                arb_sub(t3, t2, t3, P);
                arb_div(out.dy, t3, t1, P);
            }
        }
        arb_clear(t1);
        arb_clear(t2);
        arb_clear(t3);
        if (!ok)
            return false;
        out.v.dom = Domain::Full;
        return arb_is_finite(out.v.v) && arb_is_finite(out.dx) &&
               arb_is_finite(out.dy);
    }
    case NodeKind::Neg: {
        if (e.args.size() != 1)
            return false;
        AdBox a;
        if (!evalAdArb(*e.args[0], box, a))
            return false;
        out.v = std::move(a.v);
        arb_neg(out.dx, a.dx);
        arb_neg(out.dy, a.dy);
        return true;
    }
    case NodeKind::Abs: {
        if (e.args.size() != 1)
            return false;
        AdBox a;
        if (!evalAdArb(*e.args[0], box, a))
            return false;
        if (arb_is_positive(a.v.v)) {
            arb_abs(out.v.v, a.v.v);
            arb_set(out.dx, a.dx);
            arb_set(out.dy, a.dy);
        } else if (arb_is_negative(a.v.v)) {
            arb_abs(out.v.v, a.v.v);
            arb_neg(out.dx, a.dx);
            arb_neg(out.dy, a.dy);
        } else {
            return false; // |x| is not differentiable where the sign is open
        }
        out.v.dom = Domain::Full;
        return arb_is_finite(out.dx) && arb_is_finite(out.dy);
    }
    case NodeKind::Pow: {
        if (e.args.size() != 2)
            return false;
        AdBox a, b;
        if (!evalAdArb(*e.args[0], box, a) || !evalAdArb(*e.args[1], box, b))
            return false;
        const bool constExp = arb_is_zero(b.dx) && arb_is_zero(b.dy);
        arb_t f, t;
        arb_init(f);
        arb_init(t);
        bool ok = true;
        double n = 0.0;
        if (constExp && adExactInt(b.v.v, n)) {
            // Integer exponent: polynomial, defined on the whole real line for
            // n ≥ 0, and on the non-zero reals for n < 0.
            if (n == 0.0) {
                arb_set_si(out.v.v, 1);
                arb_zero(out.dx);
                arb_zero(out.dy);
            } else if (n == 1.0) {
                arb_set(out.v.v, a.v.v);
                arb_set(out.dx, a.dx);
                arb_set(out.dy, a.dy);
            } else {
                if (n < 0.0 && arb_contains_zero(a.v.v)) {
                    ok = false;
                } else {
                    arb_pow(out.v.v, a.v.v, b.v.v, P);
                    // d/dx aⁿ = n·aⁿ⁻¹·a'
                    if (n >= 2.0) {
                        powIntegerInterval(f, a.v.v, static_cast<unsigned long>(n - 1.0));
                    } else {
                        // n < 0: aⁿ⁻¹ = aⁿ / a
                        arb_div(f, out.v.v, a.v.v, P);
                    }
                    arb_set_d(t, n);
                    arb_mul(f, f, t, P);
                    arb_mul(out.dx, f, a.dx, P);
                    arb_mul(out.dy, f, a.dy, P);
                }
            }
        } else {
            // Real exponent: a > 0 makes a^b differentiable on the box.
            if (!arb_is_positive(a.v.v)) {
                ok = false;
            } else {
                arb_pow(out.v.v, a.v.v, b.v.v, P);
                // a^b·(b'·ln a + b·a'/a)
                arb_t lna, bx, by, t2;
                arb_init(lna);
                arb_init(bx);
                arb_init(by);
                arb_init(t2);
                arb_log(lna, a.v.v, P);
                arb_mul(bx, b.dx, lna, P);
                arb_mul(t2, b.v.v, a.dx, P);
                arb_div(t2, t2, a.v.v, P);
                arb_add(bx, bx, t2, P);
                arb_mul(out.dx, out.v.v, bx, P);
                arb_mul(by, b.dy, lna, P);
                arb_mul(t2, b.v.v, a.dy, P);
                arb_div(t2, t2, a.v.v, P);
                arb_add(by, by, t2, P);
                arb_mul(out.dy, out.v.v, by, P);
                arb_clear(lna);
                arb_clear(bx);
                arb_clear(by);
                arb_clear(t2);
            }
        }
        arb_clear(f);
        arb_clear(t);
        if (!ok)
            return false;
        out.v.dom = Domain::Full;
        return arb_is_finite(out.v.v) && arb_is_finite(out.dx) &&
               arb_is_finite(out.dy);
    }
    case NodeKind::Exp:
    case NodeKind::Log:
    case NodeKind::Log10:
    case NodeKind::Log2:
    case NodeKind::Sqrt:
    case NodeKind::Asin:
    case NodeKind::Acos:
    case NodeKind::Acosh:
    case NodeKind::Atanh:
    case NodeKind::Atan:
    case NodeKind::Sin:
    case NodeKind::Cos:
    case NodeKind::Tan:
    case NodeKind::Cot:
    case NodeKind::Sec:
    case NodeKind::Csc:
    case NodeKind::Sinh:
    case NodeKind::Cosh:
    case NodeKind::Tanh:
    case NodeKind::Asinh: {
        if (e.args.size() != 1)
            return false;
        AdBox a;
        if (!evalAdArb(*e.args[0], box, a))
            return false;
        arb_t f, t, u;
        arb_init(f);
        arb_init(t);
        arb_init(u);
        bool ok = true;
        switch (e.kind) {
        case NodeKind::Exp:
            arb_exp(out.v.v, a.v.v, P);
            arb_set(f, out.v.v);
            break;
        case NodeKind::Log:
            if (!arb_is_positive(a.v.v)) { ok = false; break; }
            arb_log(out.v.v, a.v.v, P);
            arb_set_si(f, 1);
            arb_div(f, f, a.v.v, P);
            break;
        case NodeKind::Log10:
            if (!arb_is_positive(a.v.v)) { ok = false; break; }
            arb_log(out.v.v, a.v.v, P);
            arb_const_log10(t, P);
            arb_div(out.v.v, out.v.v, t, P);
            arb_set_si(f, 1);
            arb_mul(t, t, a.v.v, P);
            arb_div(f, f, t, P);
            break;
        case NodeKind::Log2:
            if (!arb_is_positive(a.v.v)) { ok = false; break; }
            arb_log(out.v.v, a.v.v, P);
            arb_const_log2(t, P);
            arb_div(out.v.v, out.v.v, t, P);
            arb_set_si(f, 1);
            arb_mul(t, t, a.v.v, P);
            arb_div(f, f, t, P);
            break;
        case NodeKind::Sqrt:
            // The derivative needs a > 0; at a = 0 it is unbounded.
            if (!arb_is_positive(a.v.v)) { ok = false; break; }
            arb_sqrt(out.v.v, a.v.v, P);
            arb_set_si(f, 1);
            arb_set_d(t, 2.0);
            arb_mul(t, t, out.v.v, P);
            arb_div(f, f, t, P);
            break;
        case NodeKind::Asin:
        case NodeKind::Acos: {
            // |a| < 1 on the whole box.
            arb_set_si(t, 1);
            arb_sub(t, t, a.v.v, P);
            arb_set_si(u, 1);
            arb_add(u, u, a.v.v, P);
            if (!arb_is_positive(t) || !arb_is_positive(u)) { ok = false; break; }
            if (e.kind == NodeKind::Asin) arb_asin(out.v.v, a.v.v, P);
            else arb_acos(out.v.v, a.v.v, P);
            arb_mul(t, t, u, P);
            arb_sqrt(t, t, P);
            arb_set_si(f, 1);
            arb_div(f, f, t, P);
            if (e.kind == NodeKind::Acos) arb_neg(f, f);
            break;
        }
        case NodeKind::Acosh: {
            arb_set_si(t, 1);
            arb_sub(t, a.v.v, t, P);
            if (!arb_is_positive(t)) { ok = false; break; }
            arb_acosh(out.v.v, a.v.v, P);
            arb_set_si(u, 1);
            arb_add(u, a.v.v, u, P);
            arb_mul(t, t, u, P);
            arb_sqrt(t, t, P);
            arb_set_si(f, 1);
            arb_div(f, f, t, P);
            break;
        }
        case NodeKind::Atanh: {
            arb_set_si(t, 1);
            arb_sub(t, t, a.v.v, P);
            arb_set_si(u, 1);
            arb_add(u, u, a.v.v, P);
            if (!arb_is_positive(t) || !arb_is_positive(u)) { ok = false; break; }
            arb_atanh(out.v.v, a.v.v, P);
            arb_mul(t, t, u, P);
            arb_set_si(f, 1);
            arb_div(f, f, t, P);
            break;
        }
        case NodeKind::Atan: {
            arb_atan(out.v.v, a.v.v, P);
            arb_mul(t, a.v.v, a.v.v, P);
            arb_set_si(u, 1);
            arb_add(t, t, u, P);
            arb_set_si(f, 1);
            arb_div(f, f, t, P);
            break;
        }
        case NodeKind::Sin:
            arb_sin(out.v.v, a.v.v, P);
            arb_cos(f, a.v.v, P);
            break;
        case NodeKind::Cos:
            arb_cos(out.v.v, a.v.v, P);
            arb_sin(f, a.v.v, P);
            arb_neg(f, f);
            break;
        case NodeKind::Tan:
            arb_cos(t, a.v.v, P);
            if (arb_contains_zero(t)) { ok = false; break; }
            arb_tan(out.v.v, a.v.v, P);
            arb_mul(f, t, t, P);
            arb_set_si(u, 1);
            arb_div(f, u, f, P);
            break;
        case NodeKind::Cot:
            arb_sin(t, a.v.v, P);
            if (arb_contains_zero(t)) { ok = false; break; }
            arb_cot(out.v.v, a.v.v, P);
            arb_mul(f, t, t, P);
            arb_set_si(u, -1);
            arb_div(f, u, f, P);
            break;
        case NodeKind::Sec:
            arb_cos(t, a.v.v, P);
            if (arb_contains_zero(t)) { ok = false; break; }
            arb_sec(out.v.v, a.v.v, P);
            arb_sin(u, a.v.v, P);
            arb_mul(t, t, t, P);
            arb_div(f, u, t, P);
            break;
        case NodeKind::Csc:
            arb_sin(t, a.v.v, P);
            if (arb_contains_zero(t)) { ok = false; break; }
            arb_csc(out.v.v, a.v.v, P);
            arb_cos(u, a.v.v, P);
            arb_neg(u, u);
            arb_mul(t, t, t, P);
            arb_div(f, u, t, P);
            break;
        case NodeKind::Sinh:
            arb_sinh(out.v.v, a.v.v, P);
            arb_cosh(f, a.v.v, P);
            break;
        case NodeKind::Cosh:
            arb_cosh(out.v.v, a.v.v, P);
            arb_sinh(f, a.v.v, P);
            break;
        case NodeKind::Tanh:
            arb_tanh(out.v.v, a.v.v, P);
            arb_mul(t, out.v.v, out.v.v, P);
            arb_set_si(u, 1);
            arb_sub(f, u, t, P);
            break;
        case NodeKind::Asinh:
            arb_asinh(out.v.v, a.v.v, P);
            arb_mul(t, a.v.v, a.v.v, P);
            arb_set_si(u, 1);
            arb_add(t, t, u, P);
            arb_sqrt(t, t, P);
            arb_set_si(f, 1);
            arb_div(f, f, t, P);
            break;
        default:
            ok = false;
            break;
        }
        if (ok) {
            arb_mul(out.dx, f, a.dx, P);
            arb_mul(out.dy, f, a.dy, P);
            out.v.dom = Domain::Full;
            ok = arb_is_finite(out.v.v) && arb_is_finite(out.dx) &&
                 arb_is_finite(out.dy);
        }
        arb_clear(f);
        arb_clear(t);
        arb_clear(u);
        return ok;
    }
    case NodeKind::Floor:
    case NodeKind::Ceil:
    case NodeKind::Round:
    case NodeKind::RoundDown:
    case NodeKind::Trunc:
    case NodeKind::Sign: {
        if (e.args.size() != 1)
            return false;
        out.v = evalArith(e, box);
        if (out.v.dom != Domain::Full)
            return false;
        // A step function whose value is a single integer on the box is
        // constant there, so its derivative is zero.
        if (!arb_is_int(out.v.v))
            return false;
        arb_zero(out.dx);
        arb_zero(out.dy);
        return true;
    }
    case NodeKind::Min:
    case NodeKind::Max: {
        if (e.args.size() != 2)
            return false;
        AdBox a, b;
        if (!evalAdArb(*e.args[0], box, a) || !evalAdArb(*e.args[1], box, b))
            return false;
        bool takeA;
        if (e.kind == NodeKind::Min) {
            if (arb_lt(a.v.v, b.v.v)) takeA = true;
            else if (arb_gt(a.v.v, b.v.v)) takeA = false;
            else return false;
            arb_min(out.v.v, a.v.v, b.v.v, P);
        } else {
            if (arb_gt(a.v.v, b.v.v)) takeA = true;
            else if (arb_lt(a.v.v, b.v.v)) takeA = false;
            else return false;
            arb_max(out.v.v, a.v.v, b.v.v, P);
        }
        const AdBox &pick = takeA ? a : b;
        arb_set(out.dx, pick.dx);
        arb_set(out.dy, pick.dy);
        out.v.dom = Domain::Full;
        return true;
    }
    case NodeKind::Mod: {
        if (e.args.size() != 2)
            return false;
        AdBox a, b;
        if (!evalAdArb(*e.args[0], box, a) || !evalAdArb(*e.args[1], box, b))
            return false;
        if (arb_contains_zero(b.v.v))
            return false;
        const int sb = arb_is_positive(b.v.v) ? 1 : -1;
        arb_t absb, q, k, t, t2;
        arb_init(absb);
        arb_init(q);
        arb_init(k);
        arb_init(t);
        arb_init(t2);
        arb_abs(absb, b.v.v);
        arb_div(q, a.v.v, absb, P);
        arb_floor(k, q, P);
        bool ok = arb_is_int(k);
        double kd = 0.0;
        if (ok)
            ok = adExactInt(k, kd);
        if (ok) {
            // mod(a, b) = a − |b|·floor(a/|b|) with floor(a/|b|) = k constant.
            arb_mul(t, absb, k, P);
            arb_sub(out.v.v, a.v.v, t, P);
            arb_set_si(t, sb);
            arb_mul(t, t, k, P);
            arb_mul(t2, t, b.dx, P);
            arb_sub(out.dx, a.dx, t2, P);
            arb_mul(t2, t, b.dy, P);
            arb_sub(out.dy, a.dy, t2, P);
            out.v.dom = Domain::Full;
            ok = arb_is_finite(out.v.v) && arb_is_finite(out.dx) &&
                 arb_is_finite(out.dy);
        }
        arb_clear(absb);
        arb_clear(q);
        arb_clear(k);
        arb_clear(t);
        arb_clear(t2);
        return ok;
    }
    case NodeKind::Sinc: {
        if (e.args.size() != 1)
            return false;
        AdBox a;
        if (!evalAdArb(*e.args[0], box, a))
            return false;
        if (arb_contains_zero(a.v.v))
            return false; // the derivative formula divides by x
        arb_t f, t;
        arb_init(f);
        arb_init(t);
        arb_sinc(out.v.v, a.v.v, P);
        // sinc'(x) = (cos x − sinc x) / x
        arb_cos(t, a.v.v, P);
        arb_sub(t, t, out.v.v, P);
        arb_div(f, t, a.v.v, P);
        arb_mul(out.dx, f, a.dx, P);
        arb_mul(out.dy, f, a.dy, P);
        arb_clear(f);
        arb_clear(t);
        out.v.dom = Domain::Full;
        return arb_is_finite(out.v.v) && arb_is_finite(out.dx) &&
               arb_is_finite(out.dy);
    }
    case NodeKind::Root: {
        if (e.args.size() != 2)
            return false;
        AdBox n, a;
        if (!evalAdArb(*e.args[0], box, n) || !evalAdArb(*e.args[1], box, a))
            return false;
        if (!arb_is_zero(n.dx) || !arb_is_zero(n.dy))
            return false;
        double nd = 0.0;
        if (!adExactInt(n.v.v, nd) || nd < 1.0)
            return false;
        if (arb_contains_zero(a.v.v))
            return false; // derivative at 0 is unbounded
        out.v = evalArith(e, box);
        if (out.v.dom != Domain::Full)
            return false;
        // d/da a^(1/n) = a^(1/n) / (n·a)
        arb_t f, t;
        arb_init(f);
        arb_init(t);
        arb_set_d(t, nd);
        arb_mul(t, t, a.v.v, P);
        arb_div(f, out.v.v, t, P);
        arb_mul(out.dx, f, a.dx, P);
        arb_mul(out.dy, f, a.dy, P);
        arb_clear(f);
        arb_clear(t);
        return arb_is_finite(out.dx) && arb_is_finite(out.dy);
    }
    case NodeKind::Atan2: {
        if (e.args.size() != 2)
            return false;
        AdBox y, x;
        if (!evalAdArb(*e.args[0], box, y) || !evalAdArb(*e.args[1], box, x))
            return false;
        // atan2 is differentiable away from the origin and the branch cut.
        if (arb_contains_zero(x.v.v) && arb_contains_zero(y.v.v))
            return false;
        if (arb_contains_nonpositive(x.v.v) && arb_contains_zero(y.v.v))
            return false;
        arb_t r2, t, f;
        arb_init(r2);
        arb_init(t);
        arb_init(f);
        arb_mul(r2, x.v.v, x.v.v, P);
        arb_mul(t, y.v.v, y.v.v, P);
        arb_add(r2, r2, t, P);
        bool ok = !arb_contains_zero(r2);
        if (ok) {
            // ∂θ/∂x = -y/r², ∂θ/∂y = x/r²; chain rule through x, y.
            arb_mul(t, y.v.v, x.dx, P);
            arb_mul(f, x.v.v, y.dx, P);
            arb_sub(t, f, t, P);
            arb_div(out.dx, t, r2, P);
            arb_mul(t, y.v.v, x.dy, P);
            arb_mul(f, x.v.v, y.dy, P);
            arb_sub(t, f, t, P);
            arb_div(out.dy, t, r2, P);
            out.v = evalArith(e, box);
            ok = out.v.dom == Domain::Full && arb_is_finite(out.dx) &&
                 arb_is_finite(out.dy);
        }
        arb_clear(r2);
        arb_clear(t);
        arb_clear(f);
        return ok;
    }
    case NodeKind::SinQ:
    case NodeKind::CosQ:
    case NodeKind::SinD:
    case NodeKind::CosD: {
        if (e.args.size() != 1)
            return false;
        AdBox a;
        if (!evalAdArb(*e.args[0], box, a))
            return false;
        out.v = evalArith(e, box);
        if (out.v.dom != Domain::Full)
            return false;
        // Square/diamond trig are continuous and piecewise linear in the
        // argument with derivative bounded a.e. by 1, so the Lipschitz bound
        // gives a rigorous derivative enclosure even where it jumps.
        arb_t lip, t, nv;
        arb_init(lip);
        arb_init(t);
        arb_init(nv);
        arb_set_d(lip, 1.0);
        arb_abs(t, a.dx);
        arb_mul(t, t, lip, P);
        arb_neg(nv, t);
        arb_add(out.dx, nv, t, P);
        arb_abs(t, a.dy);
        arb_mul(t, t, lip, P);
        arb_neg(nv, t);
        arb_add(out.dy, nv, t, P);
        arb_clear(nv);
        arb_clear(t);
        arb_clear(lip);
        return arb_is_finite(out.dx) && arb_is_finite(out.dy);
    }
    case NodeKind::If: {
        if (e.args.size() != 3)
            return false;
        const Tri c = evalBool(*e.args[0], box);
        if (c == Tri::True)
            return evalAdArb(*e.args[1], box, out);
        if (c == Tri::False)
            return evalAdArb(*e.args[2], box, out);
        return false;
    }
    default:
        return false;
    }
}

// D = lhs − rhs on the box, enclosed with the first-order mean-value form.
static bool meanValueDiff(const Expr &lhs, const Expr &rhs, const Box &box,
                          Eval &out) {
    // The AD walk evaluates node values through evalArith on the same box;
    // pin the cache generation so it does not bump it once per node.
    struct AdCacheGuard {
        int savedDepth;
        explicit AdCacheGuard(int d) : savedDepth(d) { gEvalDepth = std::max(1, d); }
        ~AdCacheGuard() { gEvalDepth = savedDepth; }
    } adGuard(gEvalDepth);
    AdBox a, b;
    if (!evalAdArb(lhs, box, a) || !evalAdArb(rhs, box, b))
        return false;
    const double cx = 0.5 * (box.x0 + box.x1);
    const double cy = 0.5 * (box.y0 + box.y1);
    if (!std::isfinite(cx) || !std::isfinite(cy))
        return false;
    if (!(cx >= box.x0 && cx <= box.x1 && cy >= box.y0 && cy <= box.y1))
        return false;
    const Box centre{cx, cx, cy, cy};
    Eval ac = evalArithFresh(lhs, centre);
    Eval bc = evalArithFresh(rhs, centre);
    if (ac.dom != Domain::Full || bc.dom != Domain::Full)
        return false;
    const slong P = gEvalPrec;
    arb_t dx, dy, rx, ry, t1, t2;
    arb_init(dx);
    arb_init(dy);
    arb_init(rx);
    arb_init(ry);
    arb_init(t1);
    arb_init(t2);
    arb_sub(dx, a.dx, b.dx, P);
    arb_sub(dy, a.dy, b.dy, P);
    // rx = [box.x0 − cx, box.x1 − cx], ry = [box.y0 − cy, box.y1 − cy]
    arb_set_d(rx, box.x0);
    arb_set_d(t1, cx);
    arb_sub(rx, rx, t1, P);
    arb_set_d(t2, box.x1);
    arb_sub(t2, t2, t1, P);
    arb_union(rx, rx, t2, P);
    arb_set_d(ry, box.y0);
    arb_set_d(t1, cy);
    arb_sub(ry, ry, t1, P);
    arb_set_d(t2, box.y1);
    arb_sub(t2, t2, t1, P);
    arb_union(ry, ry, t2, P);
    arb_sub(out.v, ac.v, bc.v, P);
    arb_mul(t1, dx, rx, P);
    arb_add(out.v, out.v, t1, P);
    arb_mul(t2, dy, ry, P);
    arb_add(out.v, out.v, t2, P);
    out.dom = Domain::Full;
    const bool ok = arb_is_finite(out.v);
    arb_clear(dx);
    arb_clear(dy);
    arb_clear(rx);
    arb_clear(ry);
    arb_clear(t1);
    arb_clear(t2);
    return ok;
}

} // namespace

// Public wrapper for the fast evaluator's identical-tree shortcut.
bool exprStructurallyEqual(const Expr &a, const Expr &b) {
    return structurallyEqual(a, b);
}

static Tri evalBoolImpl(const Expr &e, const Box &box, int splitDepth,
                        int &budget);

namespace {

constexpr int kSplitMaxBranches = 8;
constexpr int kSplitMaxDepth = 4;
constexpr int kSplitBudget = 64;

struct SplitCandidate {
    const Expr *node = nullptr;
    long long kmin = 0;
    long long kmax = 0;
};

// Integer values an integer-valued expression can take on this box, widened
// to a superset.  A superset is all a False/True proof needs: if every branch
// in the superset settles the comparison the same way, so does the actual
// value at every point of the box.
bool integerRangeOfStep(const Expr &e, const Box &box, long long &kmin,
                        long long &kmax) {
    // floor(mod(a, k)) for a positive integer constant k is always one of
    // 0..k-1.  The generic ball evaluation of mod() can overshoot just below
    // zero or up to k through outward rounding, which would add a whole
    // spurious branch at each end (and at x = -10 exactly in binary squares).
    if (e.kind == NodeKind::Floor && e.args.size() == 1 && e.args[0] &&
        e.args[0]->kind == NodeKind::Mod && e.args[0]->args.size() == 2 &&
        e.args[0]->args[1] && e.args[0]->args[1]->kind == NodeKind::Number) {
        const double b = std::fabs(e.args[0]->args[1]->number);
        if (std::isfinite(b) && b == std::floor(b) && b >= 1.0 &&
            b <= 1e6) {
            const Eval v = evalArith(e, box);
            if (v.dom != Domain::Full)
                return false;
            kmin = 0;
            kmax = static_cast<long long>(b) - 1;
            return true;
        }
    }
    if (!isIntegerValued(e))
        return false;
    const Eval v = evalArith(e, box);
    if (v.dom != Domain::Full)
        return false;
    arf_t lo, hi;
    arf_init(lo);
    arf_init(hi);
    arb_get_lbound_arf(lo, v.v, 64);
    arb_get_ubound_arf(hi, v.v, 64);
    const double dlo = arf_get_d(lo, ARF_RND_FLOOR);
    const double dhi = arf_get_d(hi, ARF_RND_CEIL);
    arf_clear(lo);
    arf_clear(hi);
    if (!std::isfinite(dlo) || !std::isfinite(dhi) || dlo < -1e6 ||
        dhi > 1e6)
        return false;
    kmin = static_cast<long long>(std::ceil(dlo));
    kmax = static_cast<long long>(std::floor(dhi));
    return kmin <= kmax;
}

void collectSplitCandidates(const Expr &e, const Box &box,
                            std::vector<SplitCandidate> &out,
                            std::set<const Expr *> &seen) {
    switch (e.kind) {
    case NodeKind::Floor:
    case NodeKind::Ceil:
    case NodeKind::Round:
    case NodeKind::RoundDown:
    case NodeKind::Trunc:
    case NodeKind::Sign:
    case NodeKind::Gcd:
    case NodeKind::Lcm:
    case NodeKind::Mod: {
        if (seen.insert(&e).second) {
            long long lo = 0, hi = 0;
            if (integerRangeOfStep(e, box, lo, hi) && hi > lo &&
                hi - lo + 1 <= kSplitMaxBranches)
                out.push_back({&e, lo, hi});
        }
        break;
    }
    default:
        break;
    }
    for (const auto &a : e.args)
        if (a)
            collectSplitCandidates(*a, box, out, seen);
}

// Replace the chosen step node by each value it can take and re-evaluate the
// comparison.  All branches false proves the box empty; all branches true
// proves it filled.  A mixed or Undecided branch gives no proof.
bool evalComparisonSplit(const Expr &e, const Box &box, int splitDepth,
                         int &budget, Tri &result) {
    if (splitDepth <= 0 || budget <= 0 || e.args.size() != 2)
        return false;
    std::vector<SplitCandidate> cand;
    std::set<const Expr *> seen;
    collectSplitCandidates(*e.args[0], box, cand, seen);
    collectSplitCandidates(*e.args[1], box, cand, seen);
    if (cand.empty())
        return false;
    std::sort(cand.begin(), cand.end(),
              [](const SplitCandidate &a, const SplitCandidate &b) {
                  // Split the inner-most step that selects the branch first:
                  // floor/ceil values decide mod/gcd/sign operands, while a
                  // gcd whose arguments still vary has a wide, mostly
                  // unattainable hull (e.g. gcd(0, m) when m >= 1).
                  auto rank = [](NodeKind k) {
                      switch (k) {
                      case NodeKind::Floor:
                      case NodeKind::Ceil:
                      case NodeKind::Round:
                      case NodeKind::RoundDown:
                      case NodeKind::Trunc:
                          return 0;
                      case NodeKind::Sign:
                          return 1;
                      case NodeKind::Mod:
                          return 2;
                      case NodeKind::Gcd:
                      case NodeKind::Lcm:
                          return 3;
                      default:
                          return 4;
                      }
                  };
                  const int ra = rank(a.node->kind);
                  const int rb = rank(b.node->kind);
                  if (ra != rb)
                      return ra < rb;
                  const long long ca = a.kmax - a.kmin;
                  const long long cb = b.kmax - b.kmin;
                  if (ca != cb)
                      return ca < cb;
                  return a.node < b.node;
              });
    const SplitCandidate c = cand.front();
    const Expr *savedTarget = gSplitTarget;
    const long long savedValue = gSplitValue;
    bool allTrue = true, allFalse = true, aborted = false;
    for (long long k = c.kmin; k <= c.kmax; ++k) {
        if (budget <= 0) {
            aborted = true;
            break;
        }
        gSplitTarget = c.node;
        gSplitValue = k;
        --budget;
        const Tri r = evalBoolImpl(e, box, splitDepth - 1, budget);
        if (r == Tri::Unknown) {
            aborted = true;
            break;
        }
        if (r != Tri::True)
            allTrue = false;
        if (r != Tri::False)
            allFalse = false;
    }
    gSplitTarget = savedTarget;
    gSplitValue = savedValue;
    if (!aborted && allTrue) {
        result = Tri::True;
        return true;
    }
    if (!aborted && allFalse) {
        result = Tri::False;
        return true;
    }
    return false;
}

} // namespace

Tri evalBool(const Expr &e, const Box &box) {
    int budget = kSplitBudget;
    return evalBoolImpl(e, box, kSplitMaxDepth, budget);
}

static Tri evalBoolImpl(const Expr &e, const Box &box, int splitDepth,
                        int &budget) {
    switch (e.kind) {
    case NodeKind::True: return Tri::True;
    case NodeKind::False: return Tri::False;
    case NodeKind::Not: {
        const Tri a = evalBoolImpl(*e.args[0], box, splitDepth, budget);
        if (a == Tri::True) return Tri::False;
        if (a == Tri::False) return Tri::True;
        return Tri::Unknown;
    }
    case NodeKind::And: {
        const Tri a = evalBoolImpl(*e.args[0], box, splitDepth, budget);
        if (a == Tri::False) return Tri::False;
        const Tri b = evalBoolImpl(*e.args[1], box, splitDepth, budget);
        if (b == Tri::False) return Tri::False;
        if (a == Tri::True && b == Tri::True) return Tri::True;
        return Tri::Unknown;
    }
    case NodeKind::Or: {
        const Tri a = evalBoolImpl(*e.args[0], box, splitDepth, budget);
        if (a == Tri::True) return Tri::True;
        const Tri b = evalBoolImpl(*e.args[1], box, splitDepth, budget);
        if (b == Tri::True) return Tri::True;
        if (a == Tri::False && b == Tri::False) return Tri::False;
        return Tri::Unknown;
    }
    case NodeKind::If: {
        const Tri cond = evalBoolImpl(*e.args[0], box, splitDepth, budget);
        if (cond == Tri::True)
            return evalBoolImpl(*e.args[1], box, splitDepth, budget);
        if (cond == Tri::False)
            return evalBoolImpl(*e.args[2], box, splitDepth, budget);
        const Tri a = evalBoolImpl(*e.args[1], box, splitDepth, budget);
        const Tri b = evalBoolImpl(*e.args[2], box, splitDepth, budget);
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
        // Identical operand trees denote the same value, not two independent
        // interval estimates.  Arb's interval comparison cannot prove
        // sin(x) <= sin(x) from a single non-degenerate ball, which used to
        // leave identities such as x^2=x^2 entirely unresolved.
        Tri special = Tri::Unknown;
        Eval a = evalArith(*e.args[0], box);
        Eval b = evalArith(*e.args[1], box);
        // Identical operand trees denote the same value, but only where both
        // sides are defined on the whole box: 1/x = 1/x is not true at x = 0.
        if (a.dom == Domain::Full && b.dom == Domain::Full &&
            structurallyEqual(*e.args[0], *e.args[1])) {
            switch (e.kind) {
            case NodeKind::Eq:
            case NodeKind::Le:
            case NodeKind::Ge:
                return Tri::True;
            case NodeKind::Ne:
            case NodeKind::Lt:
            case NodeKind::Gt:
                return Tri::False;
            default:
                break;
            }
        }
        if (compareRealGcd(e, box, special))
            return special;
        if (a.dom == Domain::Empty || b.dom == Domain::Empty)
            return Tri::False;
        if (a.dom == Domain::Partial || b.dom == Domain::Partial)
            return Tri::Unknown;
        switch (e.kind) {
        case NodeKind::Eq:
            if (arb_ne(a.v, b.v)) return Tri::False;
            // Two identical balls are an over-approximation, not a shared
            // value: different functions can produce the same ball.  Only
            // two exact points that agree prove equality.
            if (arb_is_exact(a.v) && arb_is_exact(b.v) && arb_eq(a.v, b.v))
                return Tri::True;
            break;
        case NodeKind::Ne:
            if (arb_ne(a.v, b.v)) return Tri::True;
            if (arb_is_exact(a.v) && arb_is_exact(b.v) && arb_eq(a.v, b.v))
                return Tri::False;
            break;
        case NodeKind::Lt:
            if (arb_lt(a.v, b.v)) return Tri::True;
            if (arb_ge(a.v, b.v)) return Tri::False;
            break;
        case NodeKind::Le:
            if (arb_le(a.v, b.v)) return Tri::True;
            if (arb_gt(a.v, b.v)) return Tri::False;
            break;
        case NodeKind::Gt:
            if (arb_gt(a.v, b.v)) return Tri::True;
            if (arb_le(a.v, b.v)) return Tri::False;
            break;
        case NodeKind::Ge:
            if (arb_ge(a.v, b.v)) return Tri::True;
            if (arb_lt(a.v, b.v)) return Tri::False;
            break;
        default:
            break;
        }
        // First-order mean-value form of lhs − rhs: tighter when a variable
        // occurs several times and the plain interval evaluation loses the
        // dependence (sin(x)/x − y near x = 0, sin(x) − x).
        Eval mv;
        if (meanValueDiff(*e.args[0], *e.args[1], box, mv)) {
            switch (e.kind) {
            case NodeKind::Eq:
                if (!arb_contains_zero(mv.v)) return Tri::False;
                if (arb_is_zero(mv.v)) return Tri::True;
                break;
            case NodeKind::Ne:
                if (!arb_contains_zero(mv.v)) return Tri::True;
                if (arb_is_zero(mv.v)) return Tri::False;
                break;
            case NodeKind::Lt:
                if (arb_is_negative(mv.v)) return Tri::True;
                if (arb_is_nonnegative(mv.v)) return Tri::False;
                break;
            case NodeKind::Le:
                if (arb_is_nonpositive(mv.v)) return Tri::True;
                if (arb_is_positive(mv.v)) return Tri::False;
                break;
            case NodeKind::Gt:
                if (arb_is_positive(mv.v)) return Tri::True;
                if (arb_is_nonpositive(mv.v)) return Tri::False;
                break;
            case NodeKind::Ge:
                if (arb_is_nonnegative(mv.v)) return Tri::True;
                if (arb_is_negative(mv.v)) return Tri::False;
                break;
            default:
                break;
            }
        }
        Tri splitResult = Tri::Unknown;
        if (evalComparisonSplit(e, box, splitDepth, budget, splitResult))
            return splitResult;
        return Tri::Unknown;
    }
    default:
        return Tri::Unknown;
    }
}

Tri evalRelationAtExactPoint(const Relation &rel, long long xn, long long xd,
                             long long yn, long long yd) {
    if (xd == 0 || yd == 0)
        return Tri::Unknown;
    if (xd < 0) {
        xn = -xn;
        xd = -xd;
    }
    if (yd < 0) {
        yn = -yn;
        yd = -yd;
    }
    ExactPointState &pt = exactPointState();
    fmpq_set_si(pt.x, xn, static_cast<ulong>(xd));
    fmpq_set_si(pt.y, yn, static_cast<ulong>(yd));
    fmpq_canonicalise(pt.x);
    fmpq_canonicalise(pt.y);
    pt.active = true;
    struct Guard {
        ExactPointState *state;
        ~Guard() { state->active = false; }
    } guard{&pt};
    Box box;
    const double px = fmpq_get_d(pt.x);
    const double py = fmpq_get_d(pt.y);
    box.x0 = box.x1 = px;
    box.y0 = box.y1 = py;
    bool domainAll = true;
    for (const auto &p : rel.domainPredicates) {
        bool decided = false;
        Tri d = evalBoolExact(*p, decided);
        if (!decided)
            d = evalBool(*p, box);
        if (d == Tri::False)
            return Tri::False;
        if (d != Tri::True)
            domainAll = false;
    }
    const Expr &root =
        (domainAll && rel.originalRoot) ? *rel.originalRoot : *rel.root;
    bool decided = false;
    Tri t = evalBoolExact(root, decided);
    if (!decided)
        t = evalBool(root, box);
    if (t == Tri::True && !domainAll)
        return Tri::Unknown;
    return t;
}

bool exprContinuous(const Expr &e) {
    switch (e.kind) {
    case NodeKind::Param:
    case NodeKind::Set:
    case NodeKind::MultiInv:
    case NodeKind::Gcd:
    case NodeKind::Lcm:
    case NodeKind::Root:
        return false;
    case NodeKind::Div:
    case NodeKind::Tan: case NodeKind::Cot: case NodeKind::Sec: case NodeKind::Csc:
    case NodeKind::Atan2: case NodeKind::Floor: case NodeKind::Ceil:
    case NodeKind::Round: case NodeKind::RoundDown: case NodeKind::Trunc:
    case NodeKind::Sign: case NodeKind::Mod:
    case NodeKind::Sinc: case NodeKind::If:
    case NodeKind::Eq: case NodeKind::Ne: case NodeKind::Lt:
    case NodeKind::Le: case NodeKind::Gt: case NodeKind::Ge:
    case NodeKind::And: case NodeKind::Or: case NodeKind::Not:
        return false;
    case NodeKind::Pow: {
        if (e.args.size() != 2)
            return false;
        double n = 0.0;
        if (!isIntegerNumber(*e.args[1], &n))
            return false;
        return exprContinuous(*e.args[0]);
    }
    default:
        for (const auto &a : e.args)
            if (a && !exprContinuous(*a))
                return false;
        return true;
    }
}

bool exprContinuousOnBox(const Expr &e, const Box &box) {
    switch (e.kind) {
    case NodeKind::Var:
        if (e.var == Var::Theta) {
            // atan2 is discontinuous across the negative x-axis cut and
            // undefined at the origin; boxes crossing either cannot use IVT.
            if (box.x0 <= 0.0 && box.x1 >= 0.0 &&
                box.y0 <= 0.0 && box.y1 >= 0.0)
                return false;
            if (box.x1 < 0.0 && box.y0 <= 0.0 && box.y1 >= 0.0)
                return false;
        }
        return true;
    case NodeKind::Gamma: {
        if (e.args.size() != 1 || !exprContinuousOnBox(*e.args[0], box))
            return false;
        Eval a = evalArith(*e.args[0], box);
        if (a.dom != Domain::Full)
            return false;
        return !arb_contains_zero(a.v) &&
               !(arb_contains_int(a.v) && !arb_is_positive(a.v));
    }
    case NodeKind::Div: {
        if (e.args.size() != 2)
            return false;
        Eval den = evalArith(*e.args[1], box);
        if (den.dom != Domain::Full || arb_contains_zero(den.v))
            return false;
        return exprContinuousOnBox(*e.args[0], box) &&
               exprContinuousOnBox(*e.args[1], box);
    }
    case NodeKind::Tan:
    case NodeKind::Cot:
    case NodeKind::Sec:
    case NodeKind::Csc: {
        if (e.args.size() != 1 || !exprContinuousOnBox(*e.args[0], box))
            return false;
        Eval arg = evalArith(*e.args[0], box);
        if (arg.dom != Domain::Full)
            return false;
        Eval c;
        if (e.kind == NodeKind::Tan || e.kind == NodeKind::Sec)
            arb_cos(c.v, arg.v, gEvalPrec);
        else
            arb_sin(c.v, arg.v, gEvalPrec);
        return !arb_contains_zero(c.v);
    }
    case NodeKind::Floor:
    case NodeKind::Ceil:
    case NodeKind::Round:
    case NodeKind::RoundDown:
    case NodeKind::Trunc: {
        if (e.args.size() != 1 || !exprContinuousOnBox(*e.args[0], box))
            return false;
        Eval val = evalArith(e, box);
        if (val.dom != Domain::Full)
            return false;
        double lo = 0.0, hi = 0.0;
        arbBounds(val.v, &lo, &hi);
        if (e.kind == NodeKind::Floor)
            return std::floor(lo) == std::floor(hi);
        if (e.kind == NodeKind::Ceil)
            return std::ceil(lo) == std::ceil(hi);
        if (e.kind == NodeKind::Round)
            return std::floor(lo + 0.5) == std::floor(hi + 0.5);
        if (e.kind == NodeKind::RoundDown)
            return std::ceil(lo - 0.5) == std::ceil(hi - 0.5);
        return std::trunc(lo) == std::trunc(hi);
    }
    case NodeKind::Sign: {
        if (e.args.size() != 1 || !exprContinuousOnBox(*e.args[0], box))
            return false;
        Eval arg = evalArith(*e.args[0], box);
        return arg.dom == Domain::Full && !arb_contains_zero(arg.v);
    }
    case NodeKind::If: {
        if (e.args.size() != 3)
            return false;
        const Tri c = evalBool(*e.args[0], box);
        if (c == Tri::True)
            return exprContinuousOnBox(*e.args[1], box);
        if (c == Tri::False)
            return exprContinuousOnBox(*e.args[2], box);
        return false;
    }
    case NodeKind::Sqrt:
    case NodeKind::Log:
    case NodeKind::Log10:
    case NodeKind::Log2:
    case NodeKind::Asin:
    case NodeKind::Acos:
    case NodeKind::Acosh:
    case NodeKind::Atanh: {
        Eval val = evalArith(e, box);
        return val.dom == Domain::Full && exprContinuousOnBox(*e.args[0], box);
    }
    case NodeKind::Pow: {
        if (e.args.size() != 2)
            return false;
        double n = 0.0;
        if (isIntegerNumber(*e.args[1], &n)) {
            if (!exprContinuousOnBox(*e.args[0], box))
                return false;
            if (n < 0) {
                Eval base = evalArith(*e.args[0], box);
                return base.dom == Domain::Full && !arb_contains_zero(base.v);
            }
            return true;
        }
        // A constant rational exponent with an odd denominator is the real
        // odd root, continuous across the whole real line (and unbounded at
        // zero for a negative exponent).
        {
            fmpq_t qexp;
            fmpq_init(qexp);
            const bool oddRoot =
                exactRationalValue(*e.args[1], qexp) &&
                fmpz_is_odd(fmpq_denref(qexp));
            const bool negativePower =
                oddRoot && fmpz_sgn(fmpq_numref(qexp)) < 0;
            fmpq_clear(qexp);
            if (oddRoot) {
                if (!exprContinuousOnBox(*e.args[0], box))
                    return false;
                if (negativePower) {
                    Eval base = evalArith(*e.args[0], box);
                    return base.dom == Domain::Full &&
                           !arb_contains_zero(base.v);
                }
                return true;
            }
        }
        // A real power with a variable exponent is continuous wherever the
        // base is strictly positive (for example x^x on x > 0).
        if (!exprContinuousOnBox(*e.args[0], box) ||
            !exprContinuousOnBox(*e.args[1], box))
            return false;
        Eval base = evalArith(*e.args[0], box);
        Eval exp = evalArith(*e.args[1], box);
        return base.dom == Domain::Full && exp.dom == Domain::Full &&
               arb_is_positive(base.v) && !arb_contains_zero(exp.v);
    }
    case NodeKind::Atan2: {
        if (e.args.size() != 2 ||
            !exprContinuousOnBox(*e.args[0], box) ||
            !exprContinuousOnBox(*e.args[1], box))
            return false;
        Eval yy = evalArith(*e.args[0], box);
        Eval xx = evalArith(*e.args[1], box);
        if (yy.dom != Domain::Full || xx.dom != Domain::Full)
            return false;
        double xlo = 0.0, xhi = 0.0, ylo = 0.0, yhi = 0.0;
        arbBounds(xx.v, &xlo, &xhi);
        arbBounds(yy.v, &ylo, &yhi);
        // atan2 is discontinuous along the negative x-axis (y=0, x<=0)
        // and undefined at the origin; boxes intersecting that set cannot
        // use the IVT.
        if (ylo <= 0.0 && yhi >= 0.0 && xlo <= 0.0)
            return false;
        return true;
    }
    case NodeKind::Mod: {
        if (e.args.size() != 2 ||
            !exprContinuousOnBox(*e.args[0], box) ||
            !exprContinuousOnBox(*e.args[1], box))
            return false;
        Eval a = evalArith(*e.args[0], box);
        Eval b = evalArith(*e.args[1], box);
        if (a.dom != Domain::Full || b.dom != Domain::Full)
            return false;
        if (arb_contains_zero(b.v))
            return false;
        // mod(a, b) = a - |b| * floor(a / |b|) is continuous on a box where
        // floor(a / |b|) is a single constant integer, i.e. the quotient
        // never crosses a multiple of the divisor inside the box.  Without
        // this, every box containing mod() was rejected as discontinuous and
        // the IVT could never prove a branch of mod/floor relations.
        arb_t absb, q;
        arb_init(absb);
        arb_init(q);
        arb_abs(absb, b.v);
        arb_div(q, a.v, absb, gEvalPrec);
        arb_floor(q, q, gEvalPrec);
        const bool constant = arb_is_int(q);
        arb_clear(q);
        arb_clear(absb);
        return constant;
    }
    case NodeKind::Sinc:
    case NodeKind::MultiInv:
    case NodeKind::Param:
    case NodeKind::Gcd:
    case NodeKind::Lcm:
    case NodeKind::Eq:
    case NodeKind::Ne:
    case NodeKind::Lt:
    case NodeKind::Le:
    case NodeKind::Gt:
    case NodeKind::Ge:
    case NodeKind::And:
    case NodeKind::Or:
    case NodeKind::Not:
    case NodeKind::True:
    case NodeKind::False:
        return false;
    case NodeKind::Root: {
        if (e.args.size() != 2 ||
            !exprContinuousOnBox(*e.args[0], box) ||
            !exprContinuousOnBox(*e.args[1], box))
            return false;
        double idx = 0.0;
        if (!isIntegerNumber(*e.args[0], &idx) || idx == 0.0)
            return false;
        const bool odd = std::fabs(std::fmod(idx, 2.0)) == 1.0;
        Eval val = evalArith(*e.args[1], box);
        if (val.dom != Domain::Full)
            return false;
        if (odd)
            return idx > 0.0 || !arb_contains_zero(val.v);
        return arb_is_positive(val.v);
    }
    default:
        for (const auto &a : e.args)
            if (a && !exprContinuousOnBox(*a, box))
                return false;
        return true;
    }
}

} // namespace gq
