#include "gq.hpp"

#include <flint/fmpq.h>
#include <flint/fmpz.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <atomic>
#include <map>
#include <set>
#include <stdexcept>
#include <vector>

namespace gq {

namespace {
BindingMode envBindingMode() {
    const char *env = std::getenv("GQ_BINDING_MODE");
    if (env) {
        std::string mode(env);
        for (char &c : mode)
            c = char(std::tolower(static_cast<unsigned char>(c)));
        if (mode == "normal")
            return BindingMode::Normal;
    }
    return BindingMode::Compat;
}
std::atomic<int> g_bindingMode{static_cast<int>(envBindingMode())};
} // namespace

void setBindingMode(BindingMode mode) {
    g_bindingMode.store(static_cast<int>(mode), std::memory_order_relaxed);
}

BindingMode getBindingMode() {
    return static_cast<BindingMode>(
        g_bindingMode.load(std::memory_order_relaxed));
}

namespace {

enum class TokType {
    End, Number, Ident, Op, LParen, RParen, LBracket, RBracket, LBrace, RBrace, Comma
};

struct Token {
    TokType type = TokType::End;
    std::string text;
    double number = 0.0;
    int pos = 0;
};

std::string lower(std::string s) {
    for (char &c : s)
        c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::shared_ptr<Expr> makeNode(NodeKind kind) {
    auto e = std::make_shared<Expr>();
    e->kind = kind;
    return e;
}

void updateHeight(Expr &e) {
    int childHeight = 0;
    for (const auto &a : e.args)
        if (a && a->height > childHeight)
            childHeight = a->height;
    e.height = childHeight + 1;
}

std::shared_ptr<Expr> makeNumber(double v) {
    auto e = makeNode(NodeKind::Number);
    e->number = v;
    return e;
}

std::shared_ptr<Expr> makeUnary(NodeKind kind, std::shared_ptr<Expr> a) {
    auto e = makeNode(kind);
    e->args.push_back(std::move(a));
    updateHeight(*e);
    return e;
}

std::shared_ptr<Expr> makeBinary(NodeKind kind, std::shared_ptr<Expr> a,
                                 std::shared_ptr<Expr> b) {
    auto e = makeNode(kind);
    e->args.push_back(std::move(a));
    e->args.push_back(std::move(b));
    updateHeight(*e);
    return e;
}

int countMultiInverse(const Expr &e) {
    int n = e.kind == NodeKind::MultiInv ? 1 : 0;
    for (const auto &a : e.args)
        if (a)
            n += countMultiInverse(*a);
    return n;
}

bool numericConstant(const std::shared_ptr<Expr> &e, double &v) {
    if (!e)
        return false;
    if (e->kind == NodeKind::Number) {
        v = e->number;
        return true;
    }
    if (e->kind == NodeKind::Neg && e->args.size() == 1 &&
        numericConstant(e->args[0], v)) {
        v = -v;
        return true;
    }
    return false;
}

// True when the node is a numeric literal holding an integer value.
bool isIntegerLiteral(const std::shared_ptr<Expr> &e) {
    double v = 0.0;
    if (!numericConstant(e, v) || !std::isfinite(v))
        return false;
    return v == std::floor(v);
}

// Structural key for hash-consing: two nodes with the same key are the same
// expression and can share one node object (the parser substitutes a
// parameter definition at every use, which would otherwise duplicate it).
struct ShareKey {
    NodeKind kind = NodeKind::Number;
    double number = 0.0;
    Var var = Var::X;
    std::string paramName;
    std::vector<const Expr *> args;
    bool operator<(const ShareKey &o) const {
        if (kind != o.kind)
            return kind < o.kind;
        if (number != o.number)
            return number < o.number;
        if (var != o.var)
            return var < o.var;
        if (paramName != o.paramName)
            return paramName < o.paramName;
        return args < o.args;
    }
};

// Number the subtrees that are reached more than once so the evaluator can
// cache their value for the duration of one box.
void assignSharedIds(Expr &e, std::map<const Expr *, int> &visits,
                     std::vector<Expr *> &order) {
    int &n = visits[&e];
    if (n++ > 0)
        return; // children were already walked through this node
    for (auto &a : e.args)
        if (a)
            assignSharedIds(*a, visits, order);
}

std::shared_ptr<Expr> shareSubtrees(
    const std::shared_ptr<Expr> &e,
    std::map<ShareKey, std::shared_ptr<Expr>> &pool) {
    if (!e)
        return e;
    auto copy = std::make_shared<Expr>(*e);
    copy->args.clear();
    for (const auto &a : e->args)
        copy->args.push_back(shareSubtrees(a, pool));
    ShareKey key;
    key.kind = copy->kind;
    key.number = copy->number;
    key.var = copy->var;
    key.paramName = copy->paramName;
    key.args.reserve(copy->args.size());
    for (const auto &a : copy->args)
        key.args.push_back(a.get());
    const auto it = pool.find(key);
    if (it != pool.end())
        return it->second;
    pool.emplace(key, copy);
    return copy;
}

// Solve `expr = target` for a single MultiInv node, inverting only the
// outer operations that preserve equivalence (add/sub/neg and multiplication
// or division by a numeric constant).
bool solveForMultiInverse(const std::shared_ptr<Expr> &expr,
                          const std::shared_ptr<Expr> &target,
                          std::shared_ptr<Expr> &multi,
                          std::shared_ptr<Expr> &solved) {
    if (!expr || !target)
        return false;
    if (expr->kind == NodeKind::MultiInv) {
        multi = expr;
        solved = target;
        return true;
    }
    const int count = countMultiInverse(*expr);
    if (count != 1)
        return false;
    if (expr->args.size() == 1) {
        if (expr->kind == NodeKind::Neg)
            return solveForMultiInverse(expr->args[0],
                                        makeUnary(NodeKind::Neg, target),
                                        multi, solved);
        return false;
    }
    if (expr->args.size() != 2)
        return false;
    const auto &a = expr->args[0];
    const auto &b = expr->args[1];
    const int ca = countMultiInverse(*a);
    const int cb = countMultiInverse(*b);
    switch (expr->kind) {
    case NodeKind::Add:
        if (ca == 1 && cb == 0)
            return solveForMultiInverse(a, makeBinary(NodeKind::Sub, target, b),
                                        multi, solved);
        if (ca == 0 && cb == 1)
            return solveForMultiInverse(b, makeBinary(NodeKind::Sub, target, a),
                                        multi, solved);
        return false;
    case NodeKind::Sub:
        if (ca == 1 && cb == 0)
            return solveForMultiInverse(a, makeBinary(NodeKind::Add, target, b),
                                        multi, solved);
        if (ca == 0 && cb == 1)
            return solveForMultiInverse(b, makeBinary(NodeKind::Sub, a, target),
                                        multi, solved);
        return false;
    case NodeKind::Mul: {
        double c = 0.0;
        if (ca == 1 && cb == 0 && numericConstant(b, c) && c != 0.0)
            return solveForMultiInverse(a, makeBinary(NodeKind::Div, target, b),
                                        multi, solved);
        if (ca == 0 && cb == 1 && numericConstant(a, c) && c != 0.0)
            return solveForMultiInverse(b, makeBinary(NodeKind::Div, target, a),
                                        multi, solved);
        return false;
    }
    case NodeKind::Div: {
        double c = 0.0;
        if (ca == 1 && cb == 0)
            return solveForMultiInverse(a, makeBinary(NodeKind::Mul, target, b),
                                        multi, solved);
        if (ca == 0 && cb == 1 && numericConstant(a, c) && c != 0.0)
            return solveForMultiInverse(b, makeBinary(NodeKind::Div, a, target),
                                        multi, solved);
        return false;
    }
    default:
        return false;
    }
}

std::shared_ptr<Expr> forwardTrigExpr(const std::string &fwd,
                                     const std::shared_ptr<Expr> &t) {
    auto div = [&](std::shared_ptr<Expr> a, std::shared_ptr<Expr> b) {
        return makeBinary(NodeKind::Div, std::move(a), std::move(b));
    };
    auto one = [] { return makeNumber(1.0); };
    if (fwd == "sin") return makeUnary(NodeKind::Sin, t);
    if (fwd == "cos") return makeUnary(NodeKind::Cos, t);
    if (fwd == "tan") return makeUnary(NodeKind::Tan, t);
    if (fwd == "csc") return makeUnary(NodeKind::Csc, t);
    if (fwd == "sec") return makeUnary(NodeKind::Sec, t);
    if (fwd == "cot") return makeUnary(NodeKind::Cot, t);
    if (fwd == "sinh") return makeUnary(NodeKind::Sinh, t);
    if (fwd == "cosh") return makeUnary(NodeKind::Cosh, t);
    if (fwd == "tanh") return makeUnary(NodeKind::Tanh, t);
    if (fwd == "csch")
        return div(one(), makeUnary(NodeKind::Sinh, t));
    if (fwd == "sech")
        return div(one(), makeUnary(NodeKind::Cosh, t));
    if (fwd == "coth")
        return div(one(), makeUnary(NodeKind::Tanh, t));
    if (fwd == "sinq") return makeUnary(NodeKind::SinQ, t);
    if (fwd == "cosq") return makeUnary(NodeKind::CosQ, t);
    if (fwd == "tanq")
        return div(makeUnary(NodeKind::SinQ, t), makeUnary(NodeKind::CosQ, t));
    if (fwd == "cscq")
        return div(one(), makeUnary(NodeKind::SinQ, t));
    if (fwd == "secq")
        return div(one(), makeUnary(NodeKind::CosQ, t));
    if (fwd == "cotq")
        return div(makeUnary(NodeKind::CosQ, t), makeUnary(NodeKind::SinQ, t));
    if (fwd == "sind") return makeUnary(NodeKind::SinD, t);
    if (fwd == "cosd") return makeUnary(NodeKind::CosD, t);
    if (fwd == "tand")
        return div(makeUnary(NodeKind::SinD, t), makeUnary(NodeKind::CosD, t));
    if (fwd == "cscd")
        return div(one(), makeUnary(NodeKind::SinD, t));
    if (fwd == "secd")
        return div(one(), makeUnary(NodeKind::CosD, t));
    if (fwd == "cotd")
        return div(makeUnary(NodeKind::CosD, t), makeUnary(NodeKind::SinD, t));
    return nullptr;
}

bool isBooleanKind(NodeKind k) {
    switch (k) {
    case NodeKind::Eq: case NodeKind::Ne: case NodeKind::Lt:
    case NodeKind::Le: case NodeKind::Gt: case NodeKind::Ge:
    case NodeKind::And: case NodeKind::Or: case NodeKind::Not:
    case NodeKind::True: case NodeKind::False:
        return true;
    default:
        return false;
    }
}

bool isInequalityKind(NodeKind k) {
    return k == NodeKind::Lt || k == NodeKind::Le ||
           k == NodeKind::Gt || k == NodeKind::Ge;
}

NodeKind flipComparison(NodeKind k) {
    switch (k) {
    case NodeKind::Lt: return NodeKind::Gt;
    case NodeKind::Le: return NodeKind::Ge;
    case NodeKind::Gt: return NodeKind::Lt;
    case NodeKind::Ge: return NodeKind::Le;
    default: return k;
    }
}

constexpr double kPi = 3.14159265358979323846;

// Map the forward name stored in a MultiInv ("sin", "cosd", ...) to the
// NodeKind of the corresponding forward function.  NodeKind::MultiInv is the
// sentinel for forward functions that are not a single NodeKind (the
// reciprocal forms such as tanq, which parse to Div nodes).
NodeKind forwardKindOf(const std::string &fwd) {
    if (fwd == "sin") return NodeKind::Sin;
    if (fwd == "cos") return NodeKind::Cos;
    if (fwd == "tan") return NodeKind::Tan;
    if (fwd == "cot") return NodeKind::Cot;
    if (fwd == "sec") return NodeKind::Sec;
    if (fwd == "csc") return NodeKind::Csc;
    if (fwd == "sinh") return NodeKind::Sinh;
    if (fwd == "cosh") return NodeKind::Cosh;
    if (fwd == "tanh") return NodeKind::Tanh;
    if (fwd == "sinq") return NodeKind::SinQ;
    if (fwd == "cosq") return NodeKind::CosQ;
    if (fwd == "sind") return NodeKind::SinD;
    if (fwd == "cosd") return NodeKind::CosD;
    return NodeKind::MultiInv;
}

// An undefined value (0/0), matching the If-domain-guard idiom the parser
// already uses for Arcsind and friends.
std::shared_ptr<Expr> undefinedValue() {
    return makeBinary(NodeKind::Div, makeNumber(0.0), makeNumber(0.0));
}

std::shared_ptr<Expr> guardedBy(const std::shared_ptr<Expr> &cond,
                                const std::shared_ptr<Expr> &value) {
    auto e = makeNode(NodeKind::If);
    e->args = {cond, value, undefinedValue()};
    updateHeight(*e);
    return e;
}

std::shared_ptr<Expr> inUnitInterval(const std::shared_ptr<Expr> &t) {
    return makeBinary(NodeKind::Le, makeUnary(NodeKind::Abs, t),
                      makeNumber(1.0));
}

std::shared_ptr<Expr> outsideUnitInterval(const std::shared_ptr<Expr> &t) {
    return makeBinary(NodeKind::Ge, makeUnary(NodeKind::Abs, t),
                      makeNumber(1.0));
}

// f(arcF(t)) -> If(<domain guard>, t, 0/0).  Only this direction is an
// identity; arcF(f(t)) is the principal inverse (a sawtooth), so it is
// deliberately left alone.  Returns nullptr when `e` is not such a
// composition.
std::shared_ptr<Expr> simplifyNestedInverse(const std::shared_ptr<Expr> &e) {
    if (!e || e->args.size() != 1)
        return nullptr;
    const auto &arg = e->args[0];
    if (!arg || arg->kind != NodeKind::MultiInv || arg->args.size() != 1)
        return nullptr;
    if (forwardKindOf(arg->paramName) != e->kind)
        return nullptr;
    const auto &t = arg->args[0];
    switch (e->kind) {
    case NodeKind::Sin:
    case NodeKind::Cos:
    case NodeKind::SinQ:
    case NodeKind::CosQ:
    case NodeKind::SinD:
    case NodeKind::CosD:
    case NodeKind::Tanh:
        return guardedBy(inUnitInterval(t), t);
    case NodeKind::Sec:
    case NodeKind::Csc:
        return guardedBy(outsideUnitInterval(t), t);
    case NodeKind::Cosh:
        return guardedBy(makeBinary(NodeKind::Ge, t, makeNumber(1.0)), t);
    case NodeKind::Tan:
    case NodeKind::Cot:
    case NodeKind::Sinh:
        return t; // defined (and equal to t) for every real t
    default:
        return nullptr;
    }
}

// A top-level multi-inverse node (arcsin, arccos, ...) whose argument is
// present, or nullptr.
std::shared_ptr<Expr> asMultiInverse(const std::shared_ptr<Expr> &e) {
    if (e && e->kind == NodeKind::MultiInv && e->args.size() == 1 &&
        e->args[0])
        return e;
    return nullptr;
}

// Where arcF(t) is defined: returns false when F is not a recognized
// forward function (then the caller must not rewrite), and leaves `guard`
// empty for the functions defined on all of R.
bool multiInvRangeGuard(const std::string &fwd,
                        const std::shared_ptr<Expr> &t,
                        std::shared_ptr<Expr> &guard) {
    guard.reset();
    switch (forwardKindOf(fwd)) {
    case NodeKind::Sin:
    case NodeKind::Cos:
    case NodeKind::SinQ:
    case NodeKind::CosQ:
    case NodeKind::SinD:
    case NodeKind::CosD:
    case NodeKind::Tanh:
        guard = inUnitInterval(t);
        return true;
    case NodeKind::Sec:
    case NodeKind::Csc:
        guard = outsideUnitInterval(t);
        return true;
    case NodeKind::Cosh:
        guard = makeBinary(NodeKind::Ge, t, makeNumber(1.0));
        return true;
    case NodeKind::Tan:
    case NodeKind::Cot:
    case NodeKind::Sinh:
        return true; // defined on all of R
    default:
        return false;
    }
}
// Conservative "defined on the whole domain" test.  It only justifies
// rewriting a comparison of two identical trees into True/False, so anything
// that can be partial (division, roots, logs, poles, gamma, mod, sets, ...)
// returns false.
bool exprTotal(const Expr &e) {
    switch (e.kind) {
    case NodeKind::Number:
    case NodeKind::Pi:
    case NodeKind::E:
    case NodeKind::Var:
        return true;
    case NodeKind::Add:
    case NodeKind::Sub:
    case NodeKind::Mul:
    case NodeKind::Neg:
    case NodeKind::Abs:
    case NodeKind::Cos:
    case NodeKind::Sin:
    case NodeKind::Sinh:
    case NodeKind::Cosh:
    case NodeKind::Tanh:
    case NodeKind::Asinh:
    case NodeKind::Atan:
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
        for (const auto &a : e.args)
            if (!a || !exprTotal(*a))
                return false;
        return true;
    case NodeKind::Div: {
        if (e.args.size() != 2 || !e.args[0] || !e.args[1])
            return false;
        if (!exprTotal(*e.args[0]) || !exprTotal(*e.args[1]))
            return false;
        // A constant non-zero divisor is safe; the degree suffix (72*pi/180)
        // is the common case.
        const Expr &d = *e.args[1];
        if (d.kind == NodeKind::Number)
            return d.number != 0.0;
        return d.kind == NodeKind::Pi || d.kind == NodeKind::E;
    }
    case NodeKind::Pow: {
        if (e.args.size() != 2 || !e.args[0] || !e.args[1])
            return false;
        if (!exprTotal(*e.args[0]))
            return false;
        if (e.args[1]->kind != NodeKind::Number)
            return false;
        const double n = e.args[1]->number;
        return n >= 0.0 && n == std::floor(n);
    }
    default:
        return false;
    }
}

bool sameTree(const Expr &a, const Expr &b) {
    if (a.kind != b.kind || a.number != b.number || a.var != b.var ||
        a.paramName != b.paramName || a.args.size() != b.args.size())
        return false;
    for (std::size_t i = 0; i < a.args.size(); ++i) {
        if (!a.args[i] || !b.args[i])
            return false;
        if (!sameTree(*a.args[i], *b.args[i]))
            return false;
    }
    return true;
}

// Parameter definitions turn into `cos(x) = cos(x)` after substitution.
// Proving them true at evaluation time is cheap for Arb but it still costs a
// full evaluation of both sides on every box, and it defeats the double
// fast path.  Drop them once here, together with the boolean constants the
// dropping exposes.
std::shared_ptr<Expr> simplifyTautologies(const std::shared_ptr<Expr> &e) {
    if (!e)
        return e;
    auto copy = std::make_shared<Expr>(*e);
    copy->args.clear();
    for (const auto &a : e->args)
        copy->args.push_back(simplifyTautologies(a));
    switch (copy->kind) {
    case NodeKind::And:
        if (copy->args.size() == 2) {
            const NodeKind a = copy->args[0]->kind;
            const NodeKind b = copy->args[1]->kind;
            if (a == NodeKind::False || b == NodeKind::False)
                return makeNode(NodeKind::False);
            if (a == NodeKind::True)
                return copy->args[1];
            if (b == NodeKind::True)
                return copy->args[0];
        }
        break;
    case NodeKind::Or:
        if (copy->args.size() == 2) {
            const NodeKind a = copy->args[0]->kind;
            const NodeKind b = copy->args[1]->kind;
            if (a == NodeKind::True || b == NodeKind::True)
                return makeNode(NodeKind::True);
            if (a == NodeKind::False)
                return copy->args[1];
            if (b == NodeKind::False)
                return copy->args[0];
        }
        break;
    case NodeKind::Not:
        if (copy->args.size() == 1) {
            const NodeKind a = copy->args[0]->kind;
            if (a == NodeKind::True)
                return makeNode(NodeKind::False);
            if (a == NodeKind::False)
                return makeNode(NodeKind::True);
        }
        break;
    case NodeKind::If:
        if (copy->args.size() == 3) {
            if (copy->args[0]->kind == NodeKind::True)
                return copy->args[1];
            if (copy->args[0]->kind == NodeKind::False)
                return copy->args[2];
        }
        break;
    case NodeKind::Eq:
    case NodeKind::Ne:
    case NodeKind::Lt:
    case NodeKind::Le:
    case NodeKind::Gt:
    case NodeKind::Ge:
        if (copy->args.size() == 2 && copy->args[0] && copy->args[1] &&
            sameTree(*copy->args[0], *copy->args[1]) &&
            exprTotal(*copy->args[0])) {
            switch (copy->kind) {
            case NodeKind::Eq:
            case NodeKind::Le:
            case NodeKind::Ge:
                return makeNode(NodeKind::True);
            default:
                return makeNode(NodeKind::False);
            }
        }
        break;
    default:
        break;
    }
    return copy;
}

// Exact binary rational value of a finite double.  This is the value the
// parser stores for a decimal literal: rounding to double is the only
// approximation in the input, and every later step must treat it as exact.
bool doubleToRational(double v, fmpq_t out) {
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

// See core/eval.cpp: keep exact rationals bounded while folding.  Only values
// that round-trip through a double are folded, so anything this large would
// be rejected by exactRationalToDouble anyway.
bool rationalFits(const fmpq_t q) {
    return fmpz_bits(fmpq_numref(q)) <= 2048 &&
           fmpz_bits(fmpq_denref(q)) <= 2048;
}

// Exact value of a constant subtree built only from literals and exact
// arithmetic.  Transcendental constants deliberately return false: folding
// sin(1) or pi to a double would make the renderer prove a statement about
// the rounded constant rather than the written expression.
bool evalConstRational(const Expr &e, fmpq_t out) {
    switch (e.kind) {
    case NodeKind::Number:
        return doubleToRational(e.number, out);
    case NodeKind::Neg: {
        if (e.args.size() != 1 || !evalConstRational(*e.args[0], out))
            return false;
        fmpq_neg(out, out);
        return true;
    }
    case NodeKind::Abs: {
        if (e.args.size() != 1 || !evalConstRational(*e.args[0], out))
            return false;
        fmpq_abs(out, out);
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
        bool ok = evalConstRational(*e.args[0], a) &&
                  evalConstRational(*e.args[1], b);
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
        bool ok = evalConstRational(*e.args[0], a) &&
                  evalConstRational(*e.args[1], b);
        if (ok) {
            if (fmpq_is_zero(a) && fmpz_sgn(fmpq_numref(b)) < 0)
                ok = false;
            else {
                fmpz_t lim;
                fmpz_init(lim);
                fmpz_set_si(lim, 64);
                if (!fmpz_is_one(fmpq_denref(b)) ||
                    fmpz_cmpabs(fmpq_numref(b), lim) > 0) {
                    ok = false;
                } else {
                    const slong n = fmpz_get_si(fmpq_numref(b));
                    const unsigned long long an =
                        n < 0 ? static_cast<unsigned long long>(-n)
                              : static_cast<unsigned long long>(n);
                    if (fmpz_bits(fmpq_numref(a)) * an > 2048 ||
                        fmpz_bits(fmpq_denref(a)) * an > 2048)
                        ok = false;
                    else if (fmpq_is_zero(a) && n < 0)
                        ok = false;
                    else
                        fmpq_pow_si(out, a, n);
                }
                fmpz_clear(lim);
            }
        }
        fmpq_clear(a);
        fmpq_clear(b);
        return ok;
    }
    default:
        return false;
    }
}

// True when `q` is exactly the value of some double.  Comparing the nearest
// double's exact rational value back against `q` also rejects overflow and
// underflow, so a folded literal never replaces a wider value silently.
bool exactRationalToDouble(const fmpq_t q, double &out) {
    const double d = fmpq_get_d(q);
    if (!std::isfinite(d))
        return false;
    fmpq_t back;
    fmpq_init(back);
    const bool same = doubleToRational(d, back) && fmpq_equal(q, back);
    fmpq_clear(back);
    if (same)
        out = d;
    return same;
}

std::shared_ptr<Expr> foldConstants(const std::shared_ptr<Expr> &e) {
    if (!e)
        return e;
    // Keep literals exactly as parsed (including the sign of -0.0); there is
    // nothing to fold and re-encoding a literal through fmpq would only risk
    // changing it.
    if (e->kind == NodeKind::Number)
        return e;
    auto copy = std::make_shared<Expr>(*e);
    copy->args.clear();
    for (const auto &a : e->args)
        copy->args.push_back(foldConstants(a));
    fmpq_t value;
    fmpq_init(value);
    double rounded = 0.0;
    const bool folded = evalConstRational(*copy, value) &&
                        exactRationalToDouble(value, rounded);
    fmpq_clear(value);
    if (folded)
        return makeNumber(rounded);
    return copy;
}

std::shared_ptr<Expr> simplifyNestedInverses(const std::shared_ptr<Expr> &e) {
    if (!e)
        return e;
    if (auto simplified = simplifyNestedInverse(e))
        return simplifyNestedInverses(simplified);
    auto copy = std::make_shared<Expr>(*e);
    copy->args.clear();
    for (const auto &a : e->args)
        copy->args.push_back(simplifyNestedInverses(a));
    return copy;
}

// Principal branch of a multi-inverse, used when rewriting inequalities.
// `valid` is false for functions whose principal branch is not monotone on a
// single interval (csc/arccsc, sec/arcsec and the square/diamond forms), which
// are therefore left conservative.
struct PrincipalBranch {
    bool valid = false;
    bool increasing = true;
    bool hasRangeLo = false, hasRangeHi = false;
    double rangeLo = 0.0, rangeHi = 0.0;
    bool hasDomainLo = false, hasDomainHi = false;
    bool strictDomain = false; // tanh: |t| < 1, not <=
    double domainLo = 0.0, domainHi = 0.0;
};

PrincipalBranch principalBranchOf(const std::string &fwd) {
    PrincipalBranch b;
    const double halfPi = kPi / 2.0;
    if (fwd == "sin") {
        b.valid = true;
        b.increasing = true;
        b.hasRangeLo = b.hasRangeHi = true;
        b.rangeLo = -halfPi;
        b.rangeHi = halfPi;
        b.hasDomainLo = b.hasDomainHi = true;
        b.domainLo = -1.0;
        b.domainHi = 1.0;
    } else if (fwd == "cos") {
        b.valid = true;
        b.increasing = false;
        b.hasRangeLo = b.hasRangeHi = true;
        b.rangeLo = 0.0;
        b.rangeHi = kPi;
        b.hasDomainLo = b.hasDomainHi = true;
        b.domainLo = -1.0;
        b.domainHi = 1.0;
    } else if (fwd == "tan") {
        b.valid = true;
        b.increasing = true;
        b.hasRangeLo = b.hasRangeHi = true;
        b.rangeLo = -halfPi;
        b.rangeHi = halfPi;
    } else if (fwd == "cot") {
        b.valid = true;
        b.increasing = false;
        b.hasRangeLo = b.hasRangeHi = true;
        b.rangeLo = 0.0;
        b.rangeHi = kPi;
    } else if (fwd == "sinh") {
        b.valid = true;
        b.increasing = true;
    } else if (fwd == "cosh") {
        b.valid = true;
        b.increasing = true;
        b.hasRangeLo = true;
        b.rangeLo = 0.0;
        b.hasDomainLo = true;
        b.domainLo = 1.0;
    } else if (fwd == "tanh") {
        b.valid = true;
        b.increasing = true;
        b.hasDomainLo = b.hasDomainHi = true;
        b.strictDomain = true;
        b.domainLo = -1.0;
        b.domainHi = 1.0;
    }
    return b;
}

// Solve `expr <op> target` for a single MultiInv on the left, tracking how the
// comparison direction changes while add/sub/neg and multiplication or
// division by a numeric constant are peeled off.  `finalOp` is the comparison
// between the MultiInv and `solved`.
bool peelInequality(const std::shared_ptr<Expr> &expr,
                    const std::shared_ptr<Expr> &target, NodeKind op,
                    bool flip, std::shared_ptr<Expr> &multi,
                    std::shared_ptr<Expr> &solved, NodeKind &finalOp) {
    if (!expr || !target)
        return false;
    if (expr->kind == NodeKind::MultiInv) {
        multi = expr;
        solved = target;
        finalOp = flip ? flipComparison(op) : op;
        return true;
    }
    if (countMultiInverse(*expr) != 1)
        return false;
    if (expr->args.size() == 1) {
        if (expr->kind == NodeKind::Neg)
            return peelInequality(expr->args[0],
                                  makeUnary(NodeKind::Neg, target), op, !flip,
                                  multi, solved, finalOp);
        return false;
    }
    if (expr->args.size() != 2)
        return false;
    const auto &a = expr->args[0];
    const auto &b = expr->args[1];
    const int ca = countMultiInverse(*a);
    const int cb = countMultiInverse(*b);
    switch (expr->kind) {
    case NodeKind::Add:
        if (ca == 1 && cb == 0)
            return peelInequality(a, makeBinary(NodeKind::Sub, target, b), op,
                                  flip, multi, solved, finalOp);
        if (ca == 0 && cb == 1)
            return peelInequality(b, makeBinary(NodeKind::Sub, target, a), op,
                                  flip, multi, solved, finalOp);
        return false;
    case NodeKind::Sub:
        if (ca == 1 && cb == 0)
            return peelInequality(a, makeBinary(NodeKind::Add, target, b), op,
                                  flip, multi, solved, finalOp);
        if (ca == 0 && cb == 1)
            return peelInequality(b, makeBinary(NodeKind::Sub, a, target),
                                  flipComparison(op), !flip, multi, solved,
                                  finalOp);
        return false;
    case NodeKind::Mul: {
        double c = 0.0;
        if (ca == 1 && cb == 0 && numericConstant(b, c) && c != 0.0)
            return peelInequality(a, makeBinary(NodeKind::Div, target, b), op,
                                  c < 0.0 ? !flip : flip, multi, solved,
                                  finalOp);
        if (ca == 0 && cb == 1 && numericConstant(a, c) && c != 0.0)
            return peelInequality(b, makeBinary(NodeKind::Div, target, a), op,
                                  c < 0.0 ? !flip : flip, multi, solved,
                                  finalOp);
        return false;
    }
    case NodeKind::Div: {
        double c = 0.0;
        if (ca == 1 && cb == 0 && numericConstant(b, c) && c != 0.0)
            return peelInequality(a, makeBinary(NodeKind::Mul, target, b), op,
                                  c < 0.0 ? !flip : flip, multi, solved,
                                  finalOp);
        return false;
    }
    default:
        return false;
    }
}

// Rewrite `arcF(t) <op> S` into a forward comparison restricted to the
// principal branch of `arcF`.  With `arcF(t)` confined to its principal
// range [lo, hi] and F monotone there, the comparison can be pushed through
// F.  Outside [lo, hi] the result is a constant (true above the range for
// `<`, below it for `>`), which is emitted as a disjunct so the rendering is
// exact rather than merely a band:
//   increasing, `arcF(t) < S`  ==  S > hi  or  (S >= lo and t < F(S))
//   increasing, `arcF(t) > S`  ==  S < lo  or  (S <= hi and t > F(S))
// and the mirrored forms for decreasing F (cos, cot).  The domain of t is
// guarded so an out-of-domain t makes the relation false, not true.
// Returns nullptr when the principal branch is not usable (csc/sec and the
// square/diamond forms are discontinuous on their principal interval).
std::shared_ptr<Expr> rewriteInequalityForMulti(
    const std::shared_ptr<Expr> &multi, const std::shared_ptr<Expr> &solved,
    NodeKind op) {
    if (!multi || multi->args.size() != 1 || !solved)
        return nullptr;
    const PrincipalBranch b = principalBranchOf(multi->paramName);
    if (!b.valid)
        return nullptr;
    const auto &t = multi->args[0];
    auto fwd = forwardTrigExpr(multi->paramName, solved);
    if (!fwd)
        return nullptr;
    // Comparing t with F(S) needs the same direction as arcF(t) with S when F
    // increases, and the opposite direction when F decreases.
    const NodeKind tOp = b.increasing ? op : flipComparison(op);
    std::shared_ptr<Expr> body = makeBinary(tOp, t, fwd);
    const bool below = (op == NodeKind::Lt || op == NodeKind::Le);
    if (below) {
        if (b.hasRangeLo)
            body = makeBinary(NodeKind::And,
                              makeBinary(NodeKind::Ge, solved,
                                         makeNumber(b.rangeLo)),
                              body);
        if (b.hasRangeHi)
            body = makeBinary(NodeKind::Or,
                              makeBinary(NodeKind::Gt, solved,
                                         makeNumber(b.rangeHi)),
                              body);
    } else {
        if (b.hasRangeHi)
            body = makeBinary(NodeKind::And,
                              makeBinary(NodeKind::Le, solved,
                                         makeNumber(b.rangeHi)),
                              body);
        if (b.hasRangeLo)
            body = makeBinary(NodeKind::Or,
                              makeBinary(NodeKind::Lt, solved,
                                         makeNumber(b.rangeLo)),
                              body);
    }
    if (b.hasDomainLo && b.hasDomainHi)
        body = makeBinary(
            NodeKind::And,
            makeBinary(NodeKind::And,
                       makeBinary(b.strictDomain ? NodeKind::Gt : NodeKind::Ge,
                                  t, makeNumber(b.domainLo)),
                       makeBinary(b.strictDomain ? NodeKind::Lt : NodeKind::Le,
                                  t, makeNumber(b.domainHi))),
            body);
    else if (b.hasDomainLo)
        body = makeBinary(NodeKind::And,
                          makeBinary(NodeKind::Ge, t, makeNumber(b.domainLo)),
                          body);
    else if (b.hasDomainHi)
        body = makeBinary(NodeKind::And,
                          makeBinary(NodeKind::Le, t, makeNumber(b.domainHi)),
                          body);
    return body;
}

bool containsKind(const Expr &e, NodeKind k) {
    if (e.kind == k)
        return true;
    for (const auto &a : e.args)
        if (a && containsKind(*a, k))
            return true;
    return false;
}

const std::vector<std::string> &knownFunctionNames() {
    static const std::vector<std::string> names = [] {
        std::vector<std::string> v = {
            "arcsin", "arccos", "arctan", "arccsc", "arcsec", "arccot",
            "arcsinq", "arccosq", "arctanq", "arccscq", "arcsecq", "arccotq",
            "arcsind", "arccosd", "arctand", "arccscd", "arcsecd", "arccotd",
            "signum", "sign", "sgn", "gamma", "floor", "ceil", "round", "trunc",
            "arccsch", "arcsech", "arccoth",
            "asinh", "acosh", "atanh", "arcsinh", "arccosh", "arctanh",
            "sinh", "cosh", "tanh", "csch", "sech", "coth",
            "atan2", "sqrt", "abs", "exp", "log10", "log", "ln", "lg",
            "sinq", "cosq", "tanq", "cscq", "secq", "cotq",
            "sind", "cosd", "tand", "cscd", "secd", "cotd",
            "asin", "acos", "atan", "sinc", "gcd", "lcm", "root",
            "angle", "median", "mod", "min_2", "max_2", "min_", "max_",
            "min", "max", "sin", "cos", "tan", "cot", "sec", "csc",
            "false", "true", "notin", "inf", "if", "in", "and", "or", "not",
        };
        std::sort(v.begin(), v.end(), [](const std::string &a, const std::string &b) {
            if (a.size() != b.size()) return a.size() > b.size();
            return a < b;
        });
        return v;
    }();
    return names;
}

bool startsWithCI(const std::string &s, std::size_t pos, const std::string &prefix) {
    if (pos + prefix.size() > s.size()) return false;
    for (std::size_t i = 0; i < prefix.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(s[pos + i])) !=
            std::tolower(static_cast<unsigned char>(prefix[i])))
            return false;
    }
    return true;
}

bool isTrigFunctionName(const std::string &lowerName) {
    static const char *names[] = {
        "sin", "cos", "tan", "cot", "sec", "csc",
        "sinq", "cosq", "tanq", "cscq", "secq", "cotq",
        "sind", "cosd", "tand", "cscd", "secd", "cotd",
        "sinh", "cosh", "tanh", "csch", "sech", "coth",
        "asin", "acos", "atan", "arcsin", "arccos", "arctan",
        "arccsc", "arcsec", "arccot",
        "asinh", "acosh", "atanh", "arcsinh", "arccosh", "arctanh",
        "arccsch", "arcsech", "arccoth",
        "arcsinq", "arccosq", "arctanq", "arccscq", "arcsecq", "arccotq",
        "arcsind", "arccosd", "arctand", "arccscd", "arcsecd", "arccotd",
    };
    for (const char *n : names)
        if (lowerName == n) return true;
    return false;
}

void replaceAll(std::string &s, const std::string &from, const std::string &to) {
    if (from.empty()) return;
    std::size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) {
        s.replace(pos, from.size(), to);
        pos += to.size();
    }
}

std::string preprocessRelation(std::string s) {
    // Strip .gqs font markers such as $f18$.
    for (std::size_t i = 0; i + 2 < s.size();) {
        if (s[i] == '$' && s[i + 1] == 'f') {
            std::size_t j = i + 2;
            while (j < s.size() && std::isdigit(static_cast<unsigned char>(s[j])))
                ++j;
            if (j < s.size() && s[j] == '$') {
                s.erase(i, j - i + 1);
                continue;
            }
        }
        ++i;
    }
    const std::size_t esc = s.find('\x1b');
    if (esc != std::string::npos)
        s.erase(esc);
    const std::size_t nul = s.find('\0');
    if (nul != std::string::npos)
        s.erase(nul);

    // UTF-8 glyphs used by the .gqs editor format and by decoded files.
    replaceAll(s, "\xCF\x80", "pi");
    replaceAll(s, "\xCE\xB8", "theta");
    replaceAll(s, "\xE2\x88\x9A", "sqrt");
    replaceAll(s, "\xE2\x89\xA4", "<=");
    replaceAll(s, "\xE2\x89\xA5", ">=");
    replaceAll(s, "\xE2\x89\xA0", "!=");
    replaceAll(s, "\xE2\x88\x92", "-");
    replaceAll(s, "\xC3\x97", "*");
    replaceAll(s, "\xC3\xB7", "/");
    replaceAll(s, "\xE2\x88\xA7", " and ");
    replaceAll(s, "\xE2\x88\xA8", " or ");
    replaceAll(s, "\xC2\xAC", "!");
    replaceAll(s, "\xE2\x89\x88", "=");
    replaceAll(s, "\xE2\x88\x9E", "inf");
    replaceAll(s, "\xC2\xB1", "+/-");
    replaceAll(s, "\xC2\xA7", "*pi/180");
    replaceAll(s, "\xC2\xB0", "*pi/180"); // degree sign
    replaceAll(s, "\xE2\x80\xB2", "*pi/10800"); // prime / minutes
    replaceAll(s, "\xE2\x80\xB3", "*pi/648000"); // double prime / seconds
    replaceAll(s, "\xC2\xAB", "*");
    replaceAll(s, "\xC2\xBD", " in ");
    replaceAll(s, "\xC2\xB8", "inf");
    replaceAll(s, "\xE2\x88\x88", " in ");
    replaceAll(s, "\xE2\x88\x89", " notin ");
    // Common editor glyphs that sometimes arrive as Latin-1 bytes.  The reference model
    // encodes floor brackets as DB/DD and absolute-value bars as FB/FD; they
    // are distinct operations, not interchangeable vertical bars.
    replaceAll(s, "\xDB", "floor(");
    replaceAll(s, "\xDD", ")");
    replaceAll(s, "\xFB", "|");
    replaceAll(s, "\xFD", "|");
    replaceAll(s, "\xAB", "*");
    replaceAll(s, "\xBD", " in ");
    replaceAll(s, "\xB8", "inf");
    replaceAll(s, "\xF0", "pi");
    replaceAll(s, "\xA7", "*pi/180");
    replaceAll(s, "\t", " and ");
    // ASCII minute/second marks used by angle notation (5'33'').
    replaceAll(s, "''", "*pi/648000");
    replaceAll(s, "\"", "*pi/648000");
    replaceAll(s, "'", "*pi/10800");

    // A spaced || is logical OR; an unspaced double bar is nested absolute
    // value (e.g. ||x|/4|), which the lexer handles as two | tokens.
    replaceAll(s, " || ", " or ");
    return s;
}

class Parser {
public:
    Parser(const std::string &src, BindingMode mode) : src_(src), mode_(mode) {}

    bool parse(Relation &out, ParseError &err) {
        src_ = preprocessRelation(src_);
        if (!lex()) {
            err = err_;
            return false;
        }
        try {
            auto root = parseOr();
            if (peek().type != TokType::End)
                fail("unexpected token '" + peek().text + "'");
            if (!root)
                fail("empty relation");
            checkHeight(root);
            if (!exprIsBoolean(*root)) {
                // A bare expression is interpreted as expression = 0, which is
                // a convenient extension for interactive use.
                root = makeBinary(NodeKind::Eq, root, makeNumber(0.0));
            }
            std::map<std::string, std::shared_ptr<Expr>> definitions;
            collectDefinitions(*root, definitions);
            if (!definitions.empty()) {
                std::set<std::string> active;
                // The equations that define parameters are not constraints:
                // after substitution they compare a value with itself.  Drop
                // them from conjunctions before the tautology pass, which
                // otherwise keeps them whenever the defining expression has a
                // partial domain (atan2 at its origin, a gcd of rationals in
                // dense enumerations) and makes every box containing that
                // point permanently undecided.
                root = dropDefinitionConjuncts(root, definitions);
                root = substituteParams(root, definitions, active);
            }
            // Parameter definitions such as A=cos(x) become tautologies after
            // substitution; drop them before the tree is shared and numbered.
            root = simplifyTautologies(root);
            root = foldConstants(root);
            // f(arcF(t)) first: it removes multi-inverses that would
            // otherwise block the relation-level rewrites below.
            root = simplifyNestedInverses(root);
            root = rewriteMultis(root);
            {
                std::map<ShareKey, std::shared_ptr<Expr>> pool;
                root = shareSubtrees(root, pool);
                std::map<const Expr *, int> visits;
                std::vector<Expr *> order;
                assignSharedIds(*root, visits, order);
                for (const auto &kv : visits)
                    if (kv.second >= 2) {
                        Expr *node = const_cast<Expr *>(kv.first);
                        node->shareId = int(order.size());
                        order.push_back(node);
                    }
                if (const char *dbg = std::getenv("GQ_DEBUG_SHARE"))
                    if (*dbg && std::string(dbg) != "0")
                        std::fprintf(stderr,
                                     "share: %zu unique nodes, %zu cached slots\n",
                                     pool.size(), order.size());
            }
            validate(*root);
            out.root = root;
            return true;
        } catch (const std::exception &e) {
            err = err_;
            if (err.message.empty())
                err.message = e.what();
            return false;
        }
    }

private:
    std::string src_;
    // Snapshot of the binding rule taken when parsing starts.  Reading the
    // process-wide mode here (the old behaviour) let a concurrent
    // setBindingMode() switch rules in the middle of one expression.
    BindingMode mode_ = BindingMode::Compat;
    std::vector<Token> toks_;
    size_t idx_ = 0;
    ParseError err_;
    bool stopAtBar_ = false;
    int depth_ = 0;

    struct DepthGuard {
        int &depth;
        explicit DepthGuard(int &d) : depth(d) { ++depth; }
        ~DepthGuard() { --depth; }
    };

    void checkHeight(const std::shared_ptr<Expr> &e) {
        if (e && e->height > kMaxExpressionDepth)
            fail("expression nesting too deep (limit " +
                 std::to_string(kMaxExpressionDepth) + ")");
    }

    std::shared_ptr<Expr> rewriteMultis(const std::shared_ptr<Expr> &e) {
        if (!e)
            return e;
        if ((e->kind == NodeKind::Eq || e->kind == NodeKind::Ne) &&
            e->args.size() == 2) {
            const auto &left = e->args[0];
            const auto &right = e->args[1];

            // A = |A| holds exactly where A >= 0, -|A| = A where A <= 0 (and
            // the != forms where the sign is strictly opposite).  Rendering
            // these as equality relations sent the whole half-plane through
            // the curve tracer, which timed out on examples such as
            // 81-x^2-y^2=|81-x^2-y^2| and x+y=|x+y|.  At a point where A is
            // undefined both the original and the rewritten relation are
            // false (or unknown on a partially defined box), so the rewrite
            // is sound for the three-valued logic as well.
            for (int side = 0; side < 2; ++side) {
                const auto &absSide = e->args[side];
                const auto &other = e->args[1 - side];
                if (absSide && absSide->kind == NodeKind::Abs &&
                    absSide->args.size() == 1 && absSide->args[0] &&
                    exprStructurallyEqual(*absSide->args[0], *other)) {
                    const NodeKind op = e->kind == NodeKind::Eq
                        ? NodeKind::Ge : NodeKind::Lt;
                    return rewriteMultis(makeBinary(op, other, makeNumber(0.0)));
                }
                if (absSide && absSide->kind == NodeKind::Neg &&
                    absSide->args.size() == 1 && absSide->args[0] &&
                    absSide->args[0]->kind == NodeKind::Abs &&
                    absSide->args[0]->args.size() == 1 &&
                    absSide->args[0]->args[0] &&
                    exprStructurallyEqual(*absSide->args[0]->args[0], *other)) {
                    const NodeKind op = e->kind == NodeKind::Eq
                        ? NodeKind::Le : NodeKind::Gt;
                    return rewriteMultis(makeBinary(op, other, makeNumber(0.0)));
                }
            }

            // A negative base raised to a non-integer power is two-valued:
            // b^r = +-|b|^r.  The reference model decides the whole plane except
            // a thin band along the two mirror curves, so rewrite the
            // equation into the union of the two single-signed equations.
            // An integer exponent stays exact and is left alone.
            if (e->kind == NodeKind::Eq) {
                for (int side = 0; side < 2; ++side) {
                    const auto &pw = e->args[side];
                    if (!pw || pw->kind != NodeKind::Pow ||
                        pw->args.size() != 2)
                        continue;
                    double base = 0.0;
                    if (!numericConstant(pw->args[0], base) || !(base < 0.0))
                        continue;
                    if (isIntegerLiteral(pw->args[1]))
                        continue;
                    auto mag = makeBinary(NodeKind::Pow, makeNumber(-base),
                                          pw->args[1]);
                    const auto &other = e->args[1 - side];
                    return rewriteMultis(makeBinary(
                        NodeKind::Or,
                        makeBinary(NodeKind::Eq, other, mag),
                        makeBinary(NodeKind::Eq, other,
                                   makeUnary(NodeKind::Neg, mag))));
                }
            }

            // arcF(u) = arcF(v) with the same forward function F: the two
            // sides are equal exactly where u == v and both arguments lie in
            // the range of F, and they are never unequal there.  A point
            // where an argument is out of range is not a solution (an
            // undefined value satisfies no relation, the same convention the
            // evaluator already uses for sqrt/ln), so the range tests are
            // plain conjuncts and the whole relation becomes decidable.
            if (auto lu = asMultiInverse(left)) {
                if (auto ru = asMultiInverse(right)) {
                    if (lu->paramName == ru->paramName) {
                        const auto &u = lu->args[0];
                        const auto &v = ru->args[0];
                        std::shared_ptr<Expr> gu, gv;
                        if (multiInvRangeGuard(lu->paramName, u, gu) &&
                            multiInvRangeGuard(lu->paramName, v, gv)) {
                            std::shared_ptr<Expr> cmp =
                                makeBinary(e->kind, u, v);
                            if (gu)
                                cmp = makeBinary(NodeKind::And, cmp, gu);
                            if (gv)
                                cmp = makeBinary(NodeKind::And, cmp, gv);
                            return rewriteMultis(cmp);
                        }
                    }
                }
            }

            const int cl = countMultiInverse(*left);
            const int cr = countMultiInverse(*right);
            std::shared_ptr<Expr> multi, solved;
            bool ok = false;
            if (cl == 1 && cr == 0)
                ok = solveForMultiInverse(left, right, multi, solved);
            else if (cr == 1 && cl == 0)
                ok = solveForMultiInverse(right, left, multi, solved);
            if (ok && multi && multi->args.size() == 1) {
                auto fwd = forwardTrigExpr(multi->paramName, solved);
                if (fwd)
                    return rewriteMultis(
                        makeBinary(e->kind, fwd, multi->args[0]));
            }
        }
        if (isInequalityKind(e->kind) && e->args.size() == 2) {
            const auto &left = e->args[0];
            const auto &right = e->args[1];
            const int cl = countMultiInverse(*left);
            const int cr = countMultiInverse(*right);
            std::shared_ptr<Expr> multi, solved;
            NodeKind finalOp = e->kind;
            bool ok = false;
            if (cl == 1 && cr == 0)
                ok = peelInequality(left, right, e->kind, false, multi,
                                    solved, finalOp);
            else if (cr == 1 && cl == 0)
                ok = peelInequality(right, left, flipComparison(e->kind),
                                    false, multi, solved, finalOp);
            if (ok && multi && multi->args.size() == 1) {
                if (auto rewritten =
                        rewriteInequalityForMulti(multi, solved, finalOp))
                    return rewriteMultis(rewritten);
            }
        }
        auto copy = std::make_shared<Expr>(*e);
        copy->args.clear();
        for (const auto &a : e->args)
            copy->args.push_back(rewriteMultis(a));
        return copy;
    }

    [[noreturn]] void fail(const std::string &msg) {
        err_.pos = int(peek().pos);
        err_.message = msg;
        throw std::runtime_error(msg);
    }

    const Token &peek(size_t ahead = 0) const {
        if (idx_ + ahead >= toks_.size())
            return toks_.back();
        return toks_[idx_ + ahead];
    }

    Token take() {
        return toks_[idx_++];
    }

    bool matchOp(const char *op) {
        if (peek().type == TokType::Op && peek().text == op) {
            ++idx_;
            return true;
        }
        return false;
    }

    bool matchWord(const char *word) {
        if (peek().type == TokType::Ident && lower(peek().text) == word) {
            ++idx_;
            return true;
        }
        return false;
    }

    bool lex() {
        size_t i = 0;
        while (i < src_.size()) {
            const unsigned char c = static_cast<unsigned char>(src_[i]);
            if (std::isspace(c)) {
                ++i;
                continue;
            }
            Token t;
            t.pos = int(i);
            if (std::isdigit(c) ||
                (c == '.' && i + 1 < src_.size() &&
                 std::isdigit(static_cast<unsigned char>(src_[i + 1])))) {
                const size_t start = i;
                while (i < src_.size() &&
                       (std::isdigit(static_cast<unsigned char>(src_[i])) || src_[i] == '.'))
                    ++i;
                if (i < src_.size() && (src_[i] == 'e' || src_[i] == 'E')) {
                    size_t j = i + 1;
                    if (j < src_.size() && (src_[j] == '+' || src_[j] == '-'))
                        ++j;
                    if (j < src_.size() && std::isdigit(static_cast<unsigned char>(src_[j]))) {
                        i = j;
                        while (i < src_.size() &&
                               std::isdigit(static_cast<unsigned char>(src_[i])))
                            ++i;
                    }
                }
                t.type = TokType::Number;
                t.text = src_.substr(start, i - start);
                char *end = nullptr;
                errno = 0;
                t.number = std::strtod(t.text.c_str(), &end);
                if (!end || *end != '\0' || errno == ERANGE ||
                    !std::isfinite(t.number)) {
                    err_.pos = int(start);
                    err_.message = "number out of range '" + t.text + "'";
                    return false;
                }
                toks_.push_back(t);
                continue;
            }
            if (std::isalpha(c) || c == '_') {
                const size_t start = i;
                bool matched = false;
                // .gqs notation for a logarithm with an explicit
                // base is "log_<base>[<argument>]".  Lex the prefix on its own
                // so the base expression can be parsed normally.
                if (startsWithCI(src_, start, "log_")) {
                    i = start + 4;
                    t.type = TokType::Ident;
                    t.text = src_.substr(start, 4);
                    matched = true;
                }
                for (const std::string &name : knownFunctionNames()) {
                    if (matched)
                        break;
                    if (startsWithCI(src_, start, name)) {
                        i = start + name.size();
                        t.type = TokType::Ident;
                        t.text = src_.substr(start, i - start);
                        matched = true;
                        break;
                    }
                }
                if (!matched) {
                    // Variables and parameters are single letters.
                    // Splitting concatenated names is what turns xcosy into
                    // x*cos(y) and sinxsiny into sin(x)*sin(y).
                    if (startsWithCI(src_, start, "theta")) {
                        i = start + 5;
                        t.text = src_.substr(start, 5);
                    } else if (startsWithCI(src_, start, "pi")) {
                        i = start + 2;
                        t.text = src_.substr(start, 2);
                    } else if (startsWithCI(src_, start, "inf")) {
                        i = start + 3;
                        t.text = src_.substr(start, 3);
                    } else {
                        i = start + 1;
                        t.text = src_.substr(start, 1);
                    }
                    t.type = TokType::Ident;
                }
                toks_.push_back(t);
                continue;
            }
            auto pushOp = [&](const char *s, size_t len) {
                t.type = TokType::Op;
                t.text = std::string(s, len);
                toks_.push_back(t);
                i += len;
            };
            if (i + 1 < src_.size()) {
                const std::string two = src_.substr(i, 2);
                if (two == "<=" || two == ">=" || two == "!=" || two == "==" ||
                    two == "&&") {
                    pushOp(two.c_str(), 2);
                    continue;
                }
            }
            switch (src_[i]) {
            case '(': t.type = TokType::LParen; t.text = "("; ++i; toks_.push_back(t); continue;
            case ')': t.type = TokType::RParen; t.text = ")"; ++i; toks_.push_back(t); continue;
            case '[': t.type = TokType::LBracket; t.text = "["; ++i; toks_.push_back(t); continue;
            case ']': t.type = TokType::RBracket; t.text = "]"; ++i; toks_.push_back(t); continue;
            case '{': t.type = TokType::LBrace; t.text = "{"; ++i; toks_.push_back(t); continue;
            case '}': t.type = TokType::RBrace; t.text = "}"; ++i; toks_.push_back(t); continue;
            case ',': t.type = TokType::Comma; t.text = ","; ++i; toks_.push_back(t); continue;
            case '+': case '-': case '*': case '/': case '^':
            case '=': case '<': case '>': case '!': case '&': case '|':
                t.type = TokType::Op;
                t.text = std::string(1, src_[i]);
                toks_.push_back(t);
                ++i;
                continue;
            default:
                err_.pos = int(i);
                err_.message = std::string("unexpected character '") + src_[i] + "'";
                return false;
            }
        }
        Token end;
        end.type = TokType::End;
        end.pos = int(src_.size());
        toks_.push_back(end);
        return true;
    }

    bool startsImplicit() const {
        const Token &t = peek();
        if (t.type == TokType::Ident) {
            const std::string w = lower(t.text);
            if (w == "and" || w == "or" || w == "not" || w == "if" ||
                w == "in" || w == "notin")
                return false;
            return true;
        }
        if (t.type == TokType::Op && t.text == "|") {
            // A single bar can start an implicit absolute-value factor
            // (e.g. 0.2|mod(...)|); a double bar is logical OR.
            return !stopAtBar_;
        }
        return t.type == TokType::Number || t.type == TokType::LParen ||
               t.type == TokType::LBracket || t.type == TokType::LBrace;
    }

    std::shared_ptr<Expr> parseOr() {
        auto left = parseAnd();
        while (matchOp("||") || matchWord("or"))
            left = makeBinary(NodeKind::Or, left, parseAnd());
        return left;
    }

    std::shared_ptr<Expr> parseAnd() {
        auto left = parseNot();
        while (matchOp("&&") || matchWord("and"))
            left = makeBinary(NodeKind::And, left, parseNot());
        return left;
    }

    std::shared_ptr<Expr> parseNot() {
        if (matchOp("!") || matchWord("not"))
            return makeUnary(NodeKind::Not, parseNot());
        return parseComparison();
    }

    bool isRelop() const {
        const Token &t = peek();
        if (t.type != TokType::Op)
            return false;
        return t.text == "=" || t.text == "==" || t.text == "<" || t.text == "<=" ||
               t.text == ">" || t.text == ">=" || t.text == "!=";
    }

    NodeKind consumeRelop() {
        const std::string op = take().text;
        if (op == "=" || op == "==") return NodeKind::Eq;
        if (op == "!=") return NodeKind::Ne;
        if (op == "<") return NodeKind::Lt;
        if (op == "<=") return NodeKind::Le;
        if (op == ">") return NodeKind::Gt;
        return NodeKind::Ge;
    }

    std::shared_ptr<Expr> parseComparison() {
        auto left = parseAdd();
        std::shared_ptr<Expr> result;
        while (isRelop()) {
            const NodeKind op = consumeRelop();
            auto right = parseAdd();
            auto cmp = makeBinary(op, left, right);
            result = result ? makeBinary(NodeKind::And, result, cmp) : cmp;
            left = right;
        }
        if (matchWord("in")) {
            std::shared_ptr<Expr> membership;
            if (peek().type == TokType::LBrace) {
                take();
                membership = parseMembershipSet(left);
            } else if (peek().type == TokType::LBracket ||
                       peek().type == TokType::LParen) {
                // A bare interval set is also accepted: x in (0,1),
                // x in [0,1], without braces around the interval.
                membership = parseSetPart(left);
            } else {
                fail("expected set after 'in'");
                return nullptr;
            }
            return result ? makeBinary(NodeKind::And, result, membership) : membership;
        }
        if (matchWord("notin")) {
            std::shared_ptr<Expr> membership;
            if (peek().type == TokType::LBrace) {
                take();
                membership = parseMembershipSet(left);
            } else if (peek().type == TokType::LBracket ||
                       peek().type == TokType::LParen) {
                membership = parseSetPart(left);
            } else {
                fail("expected set after 'notin'");
                return nullptr;
            }
            membership = makeUnary(NodeKind::Not, membership);
            return result ? makeBinary(NodeKind::And, result, membership) : membership;
        }
        if (peek().type == TokType::Ident && lower(peek().text) == "not") {
            const std::size_t save = idx_;
            if (matchWord("not") && matchWord("in")) {
                std::shared_ptr<Expr> membership;
                if (peek().type == TokType::LBrace) {
                    take();
                    membership = parseMembershipSet(left);
                } else if (peek().type == TokType::LBracket ||
                           peek().type == TokType::LParen) {
                    membership = parseSetPart(left);
                } else {
                    idx_ = save;
                }
                if (membership) {
                    membership = makeUnary(NodeKind::Not, membership);
                    return result ? makeBinary(NodeKind::And, result, membership) : membership;
                }
            } else {
                idx_ = save;
            }
        }
        return result ? result : left;
    }

    std::shared_ptr<Expr> parseSetPart(const std::shared_ptr<Expr> &lhs) {
        if (peek().type == TokType::LBracket || peek().type == TokType::LParen) {
            const bool closedLow = peek().type == TokType::LBracket;
            take();
            auto lo = parseOr();
            if (peek().type != TokType::Comma)
                fail("interval set needs ',' between bounds");
            take();
            auto hi = parseOr();
            bool closedHigh = false;
            if (peek().type == TokType::RBracket) {
                closedHigh = true;
                take();
            } else if (peek().type == TokType::RParen) {
                take();
            } else {
                fail("expected closing interval bracket");
            }
            auto lower = makeBinary(closedLow ? NodeKind::Ge : NodeKind::Gt, lhs, lo);
            auto upper = makeBinary(closedHigh ? NodeKind::Le : NodeKind::Lt, lhs, hi);
            return makeBinary(NodeKind::And, lower, upper);
        }
        auto value = parseOr();
        return makeBinary(NodeKind::Eq, lhs, value);
    }

    std::shared_ptr<Expr> parseMembershipSet(const std::shared_ptr<Expr> &lhs) {
        std::vector<std::shared_ptr<Expr>> parts;
        for (;;) {
            auto part = parseSetPart(lhs);
            parts.push_back(part);
            if (peek().type == TokType::Comma) {
                take();
                continue;
            }
            break;
        }
        if (peek().type != TokType::RBrace)
            fail("expected '}' after set");
        take();
        auto result = parts[0];
        for (std::size_t i = 1; i < parts.size(); ++i)
            result = makeBinary(NodeKind::Or, result, parts[i]);
        return result;
    }

    std::shared_ptr<Expr> parseAdd() {
        auto left = parseMul();
        for (;;) {
            if (matchOp("+")) {
                left = makeBinary(NodeKind::Add, left, parseMul());
                checkHeight(left);
            } else if (matchOp("-")) {
                left = makeBinary(NodeKind::Sub, left, parseMul());
                checkHeight(left);
            } else
                break;
        }
        return left;
    }

    std::shared_ptr<Expr> parseMul() {
        auto left = parseUnary();
        for (;;) {
            if (matchOp("*")) {
                left = makeBinary(NodeKind::Mul, left, parseUnary());
                checkHeight(left);
            } else if (matchOp("/")) {
                left = makeBinary(NodeKind::Div, left, parseUnary());
                checkHeight(left);
            } else if (startsImplicit()) {
                left = makeBinary(NodeKind::Mul, left, parsePower());
                checkHeight(left);
            } else {
                break;
            }
        }
        return left;
    }

    std::shared_ptr<Expr> parseUnary() {
        // Every nested expression (parentheses, unary chains, power towers,
        // function arguments) passes through here, so one guard bounds the
        // whole recursive descent.
        DepthGuard guard(depth_);
        if (depth_ > kMaxExpressionDepth)
            fail("expression nesting too deep (limit " +
                 std::to_string(kMaxExpressionDepth) + ")");
        if (matchOp("+"))
            return parseUnary();
        if (matchOp("-"))
            return makeUnary(NodeKind::Neg, parseUnary());
        if (matchOp("!") || matchWord("not"))
            return makeUnary(NodeKind::Not, parseUnary());
        return parsePower();
    }

    std::shared_ptr<Expr> parsePower() {
        auto base = parsePostfix();
        if (matchOp("^"))
            base = makeBinary(NodeKind::Pow, base, parseUnary());
        return base;
    }

    // The manual places postfix operations (factorial) above exponentiation:
    // 2^3! is 2^(3!) and 3!^2 is (3!)^2.
    std::shared_ptr<Expr> parsePostfix() {
        auto base = parsePrimary();
        // Postfix factorial; Gamma(x+1) is defined for the real values used
        // by the graphing examples (including negative non-integers).
        while (matchOp("!")) {
            auto plusOne = makeBinary(NodeKind::Add, base, makeNumber(1.0));
            base = makeUnary(NodeKind::Gamma, plusOne);
            checkHeight(base);
        }
        return base;
    }

    // A function without parentheses consumes a multiplicative
    // term: sin2x = sin(2x), sinx y = sin(x y), sin2/3sqrt(x) =
    // sin((2/3)sqrt(x)).  A trigonometric function after a value starts a
    // new outer factor: sin x cos y = sin(x)*cos(y).
    std::shared_ptr<Expr> parseFunctionArgument() {
        auto result = parseUnary();
        for (;;) {
            // A multiplication written in front of another trig application
            // ends the unparenthesised argument: sinx*cosy is (sin x)*cos y,
            // while sinx*y is sin(x*y) and sinx/2 is sin(x/2).  GrafEq 2.13's
            // structural window confirms this for the Hair example.
            if (peek().type == TokType::Op &&
                (peek().text == "*" || peek().text == "/") &&
                peek(1).type == TokType::Ident &&
                isTrigFunctionName(lower(peek(1).text)))
                break;
            if (matchOp("*")) {
                result = makeBinary(NodeKind::Mul, result, parseUnary());
                checkHeight(result);
            } else if (matchOp("/")) {
                result = makeBinary(NodeKind::Div, result, parseUnary());
                checkHeight(result);
            } else if (startsImplicit()) {
                if (peek().type == TokType::Ident &&
                    isTrigFunctionName(lower(peek().text)))
                    break;
                result = makeBinary(NodeKind::Mul, result, parsePower());
                checkHeight(result);
            } else {
                break;
            }
        }
        return result;
    }

    std::vector<std::shared_ptr<Expr>> parseParenArgs(const std::string &name) {
        if (!(peek().type == TokType::LParen || peek().type == TokType::LBracket))
            fail("function '" + name + "' requires parentheses");
        const TokType close = (peek().type == TokType::LParen) ? TokType::RParen
                                                               : TokType::RBracket;
        take();
        const bool savedBar = stopAtBar_;
        stopAtBar_ = false;
        std::vector<std::shared_ptr<Expr>> args;
        args.push_back(parseOr());
        while (peek().type == TokType::Comma) {
            take();
            args.push_back(parseOr());
        }
        stopAtBar_ = savedBar;
        if (peek().type != close)
            fail("expected closing parenthesis or bracket");
        take();
        return args;
    }

    std::shared_ptr<Expr> makeFunctionResult(const std::string &name,
                                             NodeKind kind, int arity,
                                             bool multifunction = false) {
        auto absorbsFollowingPower = [](NodeKind k) {
            switch (k) {
            case NodeKind::Sin: case NodeKind::Cos: case NodeKind::Tan:
            case NodeKind::Cot: case NodeKind::Sec: case NodeKind::Csc:
            case NodeKind::SinQ: case NodeKind::CosQ:
            case NodeKind::SinD: case NodeKind::CosD:
            case NodeKind::Asin: case NodeKind::Acos: case NodeKind::Atan:
            case NodeKind::Sinh: case NodeKind::Cosh: case NodeKind::Tanh:
            case NodeKind::Asinh: case NodeKind::Acosh: case NodeKind::Atanh:
                return true;
            default:
                return false;
            }
        };
        static const std::map<std::string, std::string> multiForward = {
            {"arcsin", "sin"}, {"arccos", "cos"}, {"arctan", "tan"},
            {"arccsc", "csc"}, {"arcsec", "sec"}, {"arccot", "cot"},
            {"arcsinh", "sinh"}, {"arccosh", "cosh"}, {"arctanh", "tanh"},
            {"arccsch", "csch"}, {"arcsech", "sech"}, {"arccoth", "coth"},
            {"arcsinq", "sinq"}, {"arccosq", "cosq"}, {"arctanq", "tanq"},
            {"arccscq", "cscq"}, {"arcsecq", "secq"}, {"arccotq", "cotq"},
            {"arcsind", "sind"}, {"arccosd", "cosd"}, {"arctand", "tand"},
            {"arccscd", "cscd"}, {"arcsecd", "secd"}, {"arccotd", "cotd"},
        };
        const auto multiIt = multifunction ? multiForward.find(name)
                                           : multiForward.end();
        const bool makeMulti = multiIt != multiForward.end();
        std::shared_ptr<Expr> arg;
        if (peek().type == TokType::LParen || peek().type == TokType::LBracket) {
            auto args = parseParenArgs(name);
            if (kind == NodeKind::Atan2) {
                if (args.size() != 2)
                    fail("atan2 requires two arguments");
            } else if ((kind == NodeKind::Min || kind == NodeKind::Max)) {
                if (args.size() < 2)
                    fail(name + " requires at least two arguments");
            } else if (kind == NodeKind::Log && args.size() == 2) {
                // log(x, base) -> ln(x) / ln(base)
                return makeBinary(NodeKind::Div, makeUnary(NodeKind::Log, args[0]),
                                  makeUnary(NodeKind::Log, args[1]));
            } else if (args.size() != std::size_t(arity)) {
                fail("function '" + name + "' expects " +
                     std::to_string(arity) + " argument(s)");
            }
            // In compatibility mode, a power written after a trigonometric call
            // belongs to the argument: sin(x-9)^2 is sin((x-9)^2), while
            // sin^2(x-9) is (sin(x-9))^2.  Floor/if/etc. keep the ordinary
            // postfix-power meaning (floor(x)^2 = (floor x)^2).
            if (mode_ == BindingMode::Compat &&
                args.size() == 1 && absorbsFollowingPower(kind) &&
                matchOp("^")) {
                args[0] = makeBinary(NodeKind::Pow, args[0], parseUnary());
            }
            // GrafEq's trig application keeps a juxtaposed factor inside the
            // argument even when the first term was parenthesised:
            // sin(A)(B) is sin(A*B), and sin(x)y is sin(x*y).  An explicit
            // "*" and a following trig name are outside instead: sin(x)*y is
            // (sin x)*y.  The structural window of GrafEq 2.13 shows both
            // forms for the Hair example.
            if (args.size() == 1 && isTrigFunctionName(name)) {
                auto merged = args[0];
                while (startsImplicit()) {
                    if (peek().type == TokType::Ident &&
                        isTrigFunctionName(lower(peek().text)))
                        break;
                    merged = makeBinary(NodeKind::Mul, merged, parsePower());
                    checkHeight(merged);
                }
                args[0] = merged;
            }
            if (makeMulti) {
                auto e = makeNode(NodeKind::MultiInv);
                e->paramName = multiIt->second;
                e->args = std::move(args);
                updateHeight(*e);
                return e;
            }
            auto e = makeNode(kind);
            e->args = std::move(args);
            updateHeight(*e);
            return applyUnitScale(name, e);
        }
        if (arity != 1)
            fail("function '" + name + "' requires parentheses");
        // sin^2x is (sin x)^2, not sin(x^2).
        std::shared_ptr<Expr> exponent;
        if (matchOp("^"))
            exponent = parseUnary();
        arg = parseFunctionArgument();
        if (makeMulti) {
            auto e = makeNode(NodeKind::MultiInv);
            e->paramName = multiIt->second;
            e->args = {arg};
            updateHeight(*e);
            return e;
        }
        auto e = makeNode(kind);
        e->args = {arg};
        updateHeight(*e);
        std::shared_ptr<Expr> base = applyUnitScale(name, e);
        if (exponent)
            return makeBinary(NodeKind::Pow, base, exponent);
        return base;
    }

    std::shared_ptr<Expr> applyUnitScale(const std::string &name,
                                         std::shared_ptr<Expr> node) {
        if (!node || node->args.empty())
            return node;
        auto arg = node->args[0];
        auto unary = [&](NodeKind k) { return makeUnary(k, arg); };
        auto ratio = [&](NodeKind k, std::shared_ptr<Expr> a,
                         std::shared_ptr<Expr> b) {
            return makeBinary(k, a, b);
        };
        auto oneOver = [&](std::shared_ptr<Expr> a) {
            return makeBinary(NodeKind::Div, makeNumber(1.0), a);
        };
        auto ifNeg = [&](std::shared_ptr<Expr> thenE,
                         std::shared_ptr<Expr> elseE) {
            auto e = makeNode(NodeKind::If);
            e->args = {makeBinary(NodeKind::Lt, arg, makeNumber(0.0)),
                       thenE, elseE};
            updateHeight(*e);
            return e;
        };
        auto definedOn = [&](std::shared_ptr<Expr> cond,
                             std::shared_ptr<Expr> value) {
            auto e = makeNode(NodeKind::If);
            e->args = {cond, value,
                       makeBinary(NodeKind::Div, makeNumber(0.0), makeNumber(0.0))};
            updateHeight(*e);
            return e;
        };
        auto withinUnit = [&]() {
            return makeBinary(NodeKind::Le, unary(NodeKind::Abs), makeNumber(1.0));
        };
        auto outsideUnit = [&]() {
            return makeBinary(NodeKind::Ge, unary(NodeKind::Abs), makeNumber(1.0));
        };

        // Square (L-infinity) and diamond (L1) trigonometry.
        if (name == "sinq" || name == "cosq" || name == "sind" || name == "cosd")
            return node;
        if (name == "tanq") return ratio(NodeKind::Div, unary(NodeKind::SinQ), unary(NodeKind::CosQ));
        if (name == "cotq") return ratio(NodeKind::Div, unary(NodeKind::CosQ), unary(NodeKind::SinQ));
        if (name == "secq") return ratio(NodeKind::Div, makeNumber(1.0), unary(NodeKind::CosQ));
        if (name == "cscq") return ratio(NodeKind::Div, makeNumber(1.0), unary(NodeKind::SinQ));
        if (name == "csch") return ratio(NodeKind::Div, makeNumber(1.0), unary(NodeKind::Sinh));
        if (name == "sech") return ratio(NodeKind::Div, makeNumber(1.0), unary(NodeKind::Cosh));
        if (name == "coth") return ratio(NodeKind::Div, makeNumber(1.0), unary(NodeKind::Tanh));
        if (name == "tand") return ratio(NodeKind::Div, unary(NodeKind::SinD), unary(NodeKind::CosD));
        if (name == "cotd") return ratio(NodeKind::Div, unary(NodeKind::CosD), unary(NodeKind::SinD));
        if (name == "secd") return ratio(NodeKind::Div, makeNumber(1.0), unary(NodeKind::CosD));
        if (name == "cscd") return ratio(NodeKind::Div, makeNumber(1.0), unary(NodeKind::SinD));

        if (name == "arcsinq")
            return definedOn(withinUnit(), unary(NodeKind::Atan));
        if (name == "arctanq")
            return unary(NodeKind::Atan);
        if (name == "arccosq") {
            auto halfPi = makeBinary(NodeKind::Div, makeNode(NodeKind::Pi),
                                     makeNumber(2.0));
            return definedOn(withinUnit(),
                             makeBinary(NodeKind::Sub, halfPi, unary(NodeKind::Atan)));
        }
        if (name == "arccscq")
            return definedOn(outsideUnit(),
                             makeUnary(NodeKind::Atan, oneOver(arg)));
        if (name == "arcsecq") {
            auto halfPi = makeBinary(NodeKind::Div, makeNode(NodeKind::Pi),
                                     makeNumber(2.0));
            return definedOn(outsideUnit(),
                             makeBinary(NodeKind::Sub, halfPi,
                                        makeUnary(NodeKind::Atan, oneOver(arg))));
        }
        if (name == "arccotq") {
            auto halfPi = makeBinary(NodeKind::Div, makeNode(NodeKind::Pi),
                                     makeNumber(2.0));
            return makeBinary(NodeKind::Sub, halfPi, unary(NodeKind::Atan));
        }

        if (name == "arctand")
            return unary(NodeKind::Atan);
        if (name == "arcsind")
            return definedOn(withinUnit(), ifNeg(
                         makeBinary(NodeKind::Atan2, arg,
                                    makeBinary(NodeKind::Add, makeNumber(1.0), arg)),
                         makeBinary(NodeKind::Atan2, arg,
                                    makeBinary(NodeKind::Sub, makeNumber(1.0), arg))));
        if (name == "arccosd")
            return definedOn(withinUnit(), ifNeg(
                         makeBinary(NodeKind::Atan2,
                                    makeBinary(NodeKind::Add, makeNumber(1.0), arg), arg),
                         makeBinary(NodeKind::Atan2,
                                    makeBinary(NodeKind::Sub, makeNumber(1.0), arg), arg)));
        if (name == "arccscd") {
            auto inv = oneOver(arg);
            return definedOn(outsideUnit(), ifNeg(
                         makeBinary(NodeKind::Atan2, inv,
                                    makeBinary(NodeKind::Add, makeNumber(1.0), inv)),
                         makeBinary(NodeKind::Atan2, inv,
                                    makeBinary(NodeKind::Sub, makeNumber(1.0), inv))));
        }
        if (name == "arcsecd") {
            auto inv = oneOver(arg);
            return definedOn(outsideUnit(), ifNeg(
                         makeBinary(NodeKind::Atan2,
                                    makeBinary(NodeKind::Add, makeNumber(1.0), inv), inv),
                         makeBinary(NodeKind::Atan2,
                                    makeBinary(NodeKind::Sub, makeNumber(1.0), inv), inv)));
        }
        if (name == "arccotd") {
            auto halfPi = makeBinary(NodeKind::Div, makeNode(NodeKind::Pi),
                                     makeNumber(2.0));
            return makeBinary(NodeKind::Sub, halfPi, unary(NodeKind::Atan));
        }
        if (name == "arcsinh") return unary(NodeKind::Asinh);
        if (name == "arccosh") return unary(NodeKind::Acosh);
        if (name == "arctanh") return unary(NodeKind::Atanh);
        if (name == "arccsch")
            return makeUnary(NodeKind::Asinh, oneOver(arg));
        if (name == "arcsech")
            return makeUnary(NodeKind::Acosh, oneOver(arg));
        if (name == "arccoth")
            return makeUnary(NodeKind::Atanh, oneOver(arg));

        if (name == "arccot") {
            auto halfPi = makeBinary(NodeKind::Div, makeNode(NodeKind::Pi),
                                     makeNumber(2.0));
            return makeBinary(NodeKind::Sub, halfPi, unary(NodeKind::Atan));
        }
        if (name == "arccsc" || name == "arcsec") {
            node->args[0] = oneOver(arg);
            return node;
        }
        return node;
    }

    std::shared_ptr<Expr> parseArgList(TokType close, bool requireAtLeastOne = true) {
        auto closeType = close;
        std::vector<std::shared_ptr<Expr>> args;
        if (peek().type != closeType) {
            args.push_back(parseOr());
            while (peek().type == TokType::Comma) {
                take();
                args.push_back(parseOr());
            }
        }
        if (!requireAtLeastOne && args.empty())
            return nullptr;
        if (peek().type != closeType)
            fail("expected closing parenthesis or bracket");
        take();
        if (args.empty())
            fail("empty argument list");
        if (args.size() == 1)
            return args[0];
        auto list = makeNode(NodeKind::Add); // never used as a list; marker only
        list->args = args;
        updateHeight(*list);
        return list;
    }

    std::shared_ptr<Expr> parsePrimary() {
        const Token t = peek();
        if (t.type == TokType::Number) {
            take();
            return makeNumber(t.number);
        }
        if (t.type == TokType::LParen || t.type == TokType::LBracket) {
            const TokType close = (t.type == TokType::LParen) ? TokType::RParen : TokType::RBracket;
            take();
            const bool savedBar = stopAtBar_;
            stopAtBar_ = false;
            auto inside = parseOr();
            stopAtBar_ = savedBar;
            if (peek().type != close)
                fail("expected closing parenthesis or bracket");
            take();
            return inside;
        }
        if (t.type == TokType::Op && t.text == "|") {
            take();
            const bool savedBar = stopAtBar_;
            stopAtBar_ = true;
            auto inside = parseOr();
            stopAtBar_ = savedBar;
            if (!(peek().type == TokType::Op && peek().text == "|"))
                fail("expected closing '|'");
            take();
            return makeUnary(NodeKind::Abs, inside);
        }
        if (t.type == TokType::LBrace) {
            take();
            auto first = parseOr();
            if (matchWord("if")) {
                std::vector<std::shared_ptr<Expr>> values;
                std::vector<std::shared_ptr<Expr>> conds;
                values.push_back(first);
                conds.push_back(parseOr());
                while (peek().type == TokType::Comma) {
                    take();
                    auto v = parseOr();
                    if (!matchWord("if"))
                        fail("expected 'if' in conditional definition");
                    values.push_back(v);
                    conds.push_back(parseOr());
                }
                if (peek().type != TokType::RBrace)
                    fail("expected '}' after conditional definition");
                take();
                auto result = makeNumber(0.0);
                for (std::size_t i = values.size(); i-- > 0;) {
                    auto ifn = makeNode(NodeKind::If);
                    ifn->args = {conds[i], values[i], result};
                    updateHeight(*ifn);
                    result = ifn;
                }
                return result;
            }
            std::vector<std::shared_ptr<Expr>> values;
            values.push_back(first);
            while (peek().type == TokType::Comma) {
                take();
                values.push_back(parseOr());
            }
            if (peek().type != TokType::RBrace)
                fail("expected '}' after set definition");
            take();
            auto e = makeNode(NodeKind::Set);
            e->args = std::move(values);
            updateHeight(*e);
            return e;
        }
        if (t.type != TokType::Ident)
            fail("expected expression");
        const std::string rawName = t.text;
        const std::string name = lower(rawName);
        const bool lowercaseArc =
            rawName.size() > 3 && rawName[0] >= 'a' && rawName[0] <= 'z' &&
            rawName.compare(0, 3, "arc") == 0;
        // Names are case-sensitive for variables and constants: X/Y/R are
        // distinct variables from x/y/r, and E/Pi are variable names (the
        // constants are the lowercase pi and e only).
        if (t.text == "pi") { take(); return makeNode(NodeKind::Pi); }
        if (t.text == "e") { take(); return makeNode(NodeKind::E); }
        if (name == "true") { take(); return makeNode(NodeKind::True); }
        if (name == "false") { take(); return makeNode(NodeKind::False); }
        if (t.text == "x" || t.text == "y" || t.text == "r" ||
            t.text == "theta") {
            take();
            auto e = makeNode(NodeKind::Var);
            e->var = t.text == "x" ? Var::X : t.text == "y" ? Var::Y
                    : t.text == "r" ? Var::R : Var::Theta;
            return e;
        }

        if (name == "inf") {
            take();
            return makeNode(NodeKind::Inf);
        }
        if (name == "if") {
            take();
            if (peek().type == TokType::LParen || peek().type == TokType::LBracket) {
                const TokType close = (peek().type == TokType::LParen) ? TokType::RParen
                                                                       : TokType::RBracket;
                take();
                auto cond = parseOr();
                if (peek().type != TokType::Comma)
                    fail("expected ',' in if(condition, then, else)");
                take();
                auto thenE = parseOr();
                if (peek().type != TokType::Comma)
                    fail("expected ',' in if(condition, then, else)");
                take();
                auto elseE = parseOr();
                if (peek().type != close)
                    fail("expected closing delimiter after if(...)");
                take();
                auto e = makeNode(NodeKind::If);
                e->args = {cond, thenE, elseE};
                updateHeight(*e);
                return e;
            }
            fail("if requires parentheses");
        }
        if (name == "angle" || name == "log_angle") {
            take();
            auto args = parseParenArgs(name);
            if (args.size() != 2)
                fail(name + " requires two arguments");
            auto angle = makeBinary(NodeKind::Atan2, args[1], args[0]);
            return name == "log_angle" ? makeUnary(NodeKind::Log, angle) : angle;
        }
        if (name == "log_") {
            take();
            auto base = parsePower();
            if (peek().type != TokType::LBracket)
                fail("log_ base must be followed by [argument]");
            auto args = parseParenArgs("log_");
            if (args.size() != 1)
                fail("log_ takes one argument in brackets");
            return makeBinary(NodeKind::Div, makeUnary(NodeKind::Log, args[0]),
                              makeUnary(NodeKind::Log, base));
        }
        if (name == "root") {
            take();
            auto args = parseParenArgs(name);
            if (args.size() != 2)
                fail("root requires an index and a radicand");
            auto e = makeNode(NodeKind::Root);
            e->args = {args[0], args[1]};
            updateHeight(*e);
            return e;
        }
        if (name == "gcd" || name == "lcm") {
            take();
            auto args = parseParenArgs(name);
            if (args.size() < 2)
                fail(name + " requires at least two arguments");
            auto e = makeNode(name == "gcd" ? NodeKind::Gcd : NodeKind::Lcm);
            e->args = std::move(args);
            updateHeight(*e);
            return e;
        }
        if (name == "min_2" || name == "max_2" ||
            name == "min_" || name == "max_") {
            take();
            std::shared_ptr<Expr> order;
            std::vector<std::shared_ptr<Expr>> values;
            if (name == "min_2" || name == "max_2") {
                order = makeNumber(2.0);
                values = parseParenArgs(name);
            } else if (peek().type == TokType::LParen ||
                       peek().type == TokType::LBracket) {
                auto first = parseParenArgs(name);
                if (peek().type == TokType::LParen ||
                    peek().type == TokType::LBracket) {
                    if (first.size() != 1)
                        fail(name + " expects one order expression before the value list");
                    order = first[0];
                    values = parseParenArgs(name);
                } else {
                    if (first.size() < 2)
                        fail(name + " requires an order and at least one value");
                    order = first[0];
                    values.assign(first.begin() + 1, first.end());
                }
            } else {
                order = parseUnary();
                values = parseParenArgs(name);
            }
            if (values.empty())
                fail(name + " requires at least one value");
            auto e = makeNode(name.rfind("min", 0) == 0 ? NodeKind::MinN
                                                        : NodeKind::MaxN);
            e->args.push_back(std::move(order));
            for (auto &v : values)
                e->args.push_back(std::move(v));
            updateHeight(*e);
            return e;
        }
        if (name == "min" || name == "max") {
            take();
            auto args = parseParenArgs(name);
            if (args.size() < 2)
                fail(name + " requires at least two values");
            auto e = makeNode(name == "min" ? NodeKind::Min : NodeKind::Max);
            e->args = std::move(args);
            updateHeight(*e);
            return e;
        }
        if (name == "mod") {
            take();
            auto args = parseParenArgs(name);
            if (args.size() != 2)
                fail("mod requires two arguments");
            auto e = makeNode(NodeKind::Mod);
            e->args = {args[0], args[1]};
            updateHeight(*e);
            return e;
        }
        if (name == "median") {
            take();
            auto args = parseParenArgs(name);
            if (args.size() < 2)
                fail("median requires at least two arguments");
            const int n = int(args.size());
            if (n % 2 == 1) {
                auto e = makeNode(NodeKind::MinN);
                e->args.push_back(makeNumber(double(n / 2 + 1)));
                e->args.insert(e->args.end(), args.begin(), args.end());
                updateHeight(*e);
                return e;
            }
            auto lower = makeNode(NodeKind::MinN);
            lower->args.push_back(makeNumber(double(n / 2)));
            lower->args.insert(lower->args.end(), args.begin(), args.end());
            updateHeight(*lower);
            auto upper = makeNode(NodeKind::MinN);
            upper->args.push_back(makeNumber(double(n / 2 + 1)));
            upper->args.insert(upper->args.end(), args.begin(), args.end());
            updateHeight(*upper);
            return makeBinary(NodeKind::Div,
                              makeBinary(NodeKind::Add, lower, upper),
                              makeNumber(2.0));
        }
        static const std::map<std::string, std::pair<NodeKind, int>> funcs = {
            {"sin", {NodeKind::Sin, 1}}, {"cos", {NodeKind::Cos, 1}},
            {"tan", {NodeKind::Tan, 1}}, {"cot", {NodeKind::Cot, 1}},
            {"sec", {NodeKind::Sec, 1}}, {"csc", {NodeKind::Csc, 1}},
            {"sinq", {NodeKind::SinQ, 1}}, {"cosq", {NodeKind::CosQ, 1}},
            {"tanq", {NodeKind::Tan, 1}}, {"cotq", {NodeKind::Cot, 1}},
            {"secq", {NodeKind::Sec, 1}}, {"cscq", {NodeKind::Csc, 1}},
            {"sind", {NodeKind::SinD, 1}}, {"cosd", {NodeKind::CosD, 1}},
            {"tand", {NodeKind::Tan, 1}}, {"cotd", {NodeKind::Cot, 1}},
            {"secd", {NodeKind::Sec, 1}}, {"cscd", {NodeKind::Csc, 1}},
            {"arcsin", {NodeKind::Asin, 1}}, {"arccos", {NodeKind::Acos, 1}},
            {"arctan", {NodeKind::Atan, 1}}, {"asin", {NodeKind::Asin, 1}},
            {"acos", {NodeKind::Acos, 1}}, {"atan", {NodeKind::Atan, 1}},
            {"arcsinq", {NodeKind::Asin, 1}}, {"arccosq", {NodeKind::Acos, 1}},
            {"arctanq", {NodeKind::Atan, 1}}, {"arccscq", {NodeKind::Asin, 1}},
            {"arcsecq", {NodeKind::Acos, 1}}, {"arccotq", {NodeKind::Atan, 1}},
            {"arcsind", {NodeKind::Asin, 1}}, {"arccosd", {NodeKind::Acos, 1}},
            {"arctand", {NodeKind::Atan, 1}}, {"arccscd", {NodeKind::Asin, 1}},
            {"arcsecd", {NodeKind::Acos, 1}}, {"arccotd", {NodeKind::Atan, 1}},
            {"arccsc", {NodeKind::Asin, 1}}, {"arcsec", {NodeKind::Acos, 1}},
            {"arccot", {NodeKind::Atan, 1}},
            {"atan2", {NodeKind::Atan2, 2}},
            {"sinh", {NodeKind::Sinh, 1}}, {"cosh", {NodeKind::Cosh, 1}},
            {"tanh", {NodeKind::Tanh, 1}}, {"asinh", {NodeKind::Asinh, 1}},
            {"acosh", {NodeKind::Acosh, 1}}, {"atanh", {NodeKind::Atanh, 1}},
            {"arcsinh", {NodeKind::Asinh, 1}}, {"arccosh", {NodeKind::Acosh, 1}},
            {"arctanh", {NodeKind::Atanh, 1}},
            {"csch", {NodeKind::Sinh, 1}}, {"sech", {NodeKind::Cosh, 1}},
            {"coth", {NodeKind::Tanh, 1}}, {"arccsch", {NodeKind::Asinh, 1}},
            {"arcsech", {NodeKind::Acosh, 1}}, {"arccoth", {NodeKind::Atanh, 1}},
            {"sqrt", {NodeKind::Sqrt, 1}}, {"exp", {NodeKind::Exp, 1}},
            {"ln", {NodeKind::Log, 1}}, {"log", {NodeKind::Log10, 1}},
            {"log10", {NodeKind::Log10, 1}}, {"lg", {NodeKind::Log2, 1}},
            {"abs", {NodeKind::Abs, 1}},
            {"floor", {NodeKind::Floor, 1}}, {"ceil", {NodeKind::Ceil, 1}},
            {"round", {NodeKind::Round, 1}}, {"trunc", {NodeKind::Trunc, 1}},
            {"sign", {NodeKind::Sign, 1}}, {"sgn", {NodeKind::Sign, 1}},
            {"signum", {NodeKind::Sign, 1}}, {"sinc", {NodeKind::Sinc, 1}},
            {"gamma", {NodeKind::Gamma, 1}},
        };
        if (t.text == "round") {
            take();
            return makeFunctionResult(name, NodeKind::RoundDown, 1, false);
        }
        auto it = funcs.find(name);
        if (it != funcs.end()) {
            take();
            return makeFunctionResult(name, it->second.first, it->second.second,
                                      lowercaseArc);
        }
        if (name.size() == 1 && std::isalpha(static_cast<unsigned char>(name[0]))) {
            take();
            auto e = makeNode(NodeKind::Param);
            e->paramName = t.text;
            return e;
        }
        fail("unknown identifier '" + t.text + "'");
    }

    bool containsParam(const Expr &e, const std::string &name) const {
        if (e.kind == NodeKind::Param && e.paramName == name)
            return true;
        for (const auto &a : e.args)
            if (a && containsParam(*a, name))
                return true;
        return false;
    }

    void collectDefinitions(const Expr &e,
                            std::map<std::string, std::shared_ptr<Expr>> &defs) {
        if (e.kind == NodeKind::Eq && e.args.size() == 2) {
            auto tryDef = [&](const std::shared_ptr<Expr> &lhs,
                              const std::shared_ptr<Expr> &rhs) {
                if (!lhs || !rhs || lhs->kind != NodeKind::Param)
                    return;
                if (exprIsBoolean(*rhs) || containsParam(*rhs, lhs->paramName))
                    return;
                if (!defs.count(lhs->paramName))
                    defs[lhs->paramName] = rhs;
            };
            tryDef(e.args[0], e.args[1]);
            tryDef(e.args[1], e.args[0]);
        }
        for (const auto &a : e.args)
            if (a) collectDefinitions(*a, defs);
    }

    bool isDefinitionEquation(
        const Expr &e,
        const std::map<std::string, std::shared_ptr<Expr>> &defs) const {
        if (e.kind != NodeKind::Eq || e.args.size() != 2 || !e.args[0] ||
            !e.args[1])
            return false;
        auto matches = [&](const std::shared_ptr<Expr> &lhs,
                           const std::shared_ptr<Expr> &rhs) {
            if (!lhs || lhs->kind != NodeKind::Param)
                return false;
            auto it = defs.find(lhs->paramName);
            return it != defs.end() && it->second == rhs;
        };
        return matches(e.args[0], e.args[1]) ||
               matches(e.args[1], e.args[0]);
    }

    std::shared_ptr<Expr> dropDefinitionConjuncts(
        const std::shared_ptr<Expr> &e,
        const std::map<std::string, std::shared_ptr<Expr>> &defs) {
        if (!e)
            return e;
        if (e->kind == NodeKind::And) {
            std::vector<std::shared_ptr<Expr>> kept;
            for (const auto &a : e->args) {
                if (!a)
                    continue;
                if (isDefinitionEquation(*a, defs))
                    continue;
                kept.push_back(dropDefinitionConjuncts(a, defs));
            }
            if (kept.empty())
                return makeNode(NodeKind::True);
            if (kept.size() == 1)
                return kept[0];
            auto copy = std::make_shared<Expr>(*e);
            copy->args = std::move(kept);
            updateHeight(*copy);
            return copy;
        }
        bool changed = false;
        std::vector<std::shared_ptr<Expr>> args;
        args.reserve(e->args.size());
        for (const auto &a : e->args) {
            std::shared_ptr<Expr> n = a ? dropDefinitionConjuncts(a, defs) : a;
            if (n != a)
                changed = true;
            args.push_back(n);
        }
        if (!changed)
            return e;
        auto copy = std::make_shared<Expr>(*e);
        copy->args = std::move(args);
        updateHeight(*copy);
        return copy;
    }

    std::shared_ptr<Expr> substituteParams(
        const std::shared_ptr<Expr> &e,
        const std::map<std::string, std::shared_ptr<Expr>> &defs,
        std::set<std::string> &active) {
        if (!e)
            return nullptr;
        if (e->kind == NodeKind::Param) {
            auto it = defs.find(e->paramName);
            if (it != defs.end() && !active.count(e->paramName)) {
                if (int(active.size()) >= kMaxExpressionDepth)
                    fail("parameter definitions nest too deeply (limit " +
                         std::to_string(kMaxExpressionDepth) + ")");
                active.insert(e->paramName);
                auto result = substituteParams(it->second, defs, active);
                active.erase(e->paramName);
                return result;
            }
            auto copy = makeNode(NodeKind::Param);
            copy->paramName = e->paramName;
            return copy;
        }
        auto copy = std::make_shared<Expr>(*e);
        copy->args.clear();
        for (const auto &a : e->args)
            copy->args.push_back(substituteParams(a, defs, active));
        return copy;
    }

    void validate(const Expr &e) {
        auto needArith = [&](const Expr &a) {
            if (exprIsBoolean(a))
                fail("boolean expression used where a number is expected");
        };
        auto needBool = [&](const Expr &a) {
            if (!exprIsBoolean(a))
                fail("expected a relation or boolean expression");
        };
        switch (e.kind) {
        case NodeKind::Eq: case NodeKind::Ne: case NodeKind::Lt:
        case NodeKind::Le: case NodeKind::Gt: case NodeKind::Ge:
            if (e.args.size() != 2) fail("comparison requires two operands");
            needArith(*e.args[0]); needArith(*e.args[1]);
            break;
        case NodeKind::And: case NodeKind::Or:
            for (const auto &a : e.args) needBool(*a);
            break;
        case NodeKind::Not:
            if (e.args.size() != 1) fail("not requires one operand");
            needBool(*e.args[0]);
            break;
        case NodeKind::If:
            if (e.args.size() != 3) fail("if requires three operands");
            needBool(*e.args[0]);
            validate(*e.args[1]);
            validate(*e.args[2]);
            break;
        case NodeKind::True: case NodeKind::False:
            break;
        default:
            for (const auto &a : e.args) {
                if (a && exprIsBoolean(*a))
                    fail("boolean expression used where a number is expected");
                if (a) validate(*a);
            }
            break;
        }
        if (isBooleanKind(e.kind)) {
            for (const auto &a : e.args)
                if (a && !exprIsBoolean(*a) && e.kind != NodeKind::If)
                    validate(*a);
        }
    }
};

} // namespace

bool exprIsBoolean(const Expr &e) {
    return isBooleanKind(e.kind);
}

namespace {

// A set literal used as a value ({-1,0,1} in arithmetic) is a
// multifunction: the relation is evaluated once for each member.  Expand
// the AST into an OR of concrete branches.  The cap keeps pathological
// products finite; beyond it the evaluator's conservative hull is used.
constexpr std::size_t kMaxSetBranches = 32;

std::vector<std::shared_ptr<Expr>> expandSetBranches(const std::shared_ptr<Expr> &e,
                                                     bool &ok) {
    if (!e)
        return {};
    if (e->kind == NodeKind::Set) {
        std::vector<std::shared_ptr<Expr>> out;
        for (const auto &arg : e->args) {
            auto branches = expandSetBranches(arg, ok);
            if (!ok)
                return {};
            out.insert(out.end(), branches.begin(), branches.end());
            if (out.size() > kMaxSetBranches) {
                ok = false;
                return {};
            }
        }
        return out;
    }
    std::vector<std::shared_ptr<Expr>> out;
    auto node = std::make_shared<Expr>(*e);
    out.push_back(node);
    for (std::size_t i = 0; i < e->args.size(); ++i) {
        if (!e->args[i])
            continue;
        auto branches = expandSetBranches(e->args[i], ok);
        if (!ok)
            return {};
        if (branches.size() == 1 &&
            branches[0].get() == e->args[i].get())
            continue;
        std::vector<std::shared_ptr<Expr>> next;
        for (const auto &partial : out) {
            for (const auto &branch : branches) {
                auto copy = std::make_shared<Expr>(*partial);
                copy->args[i] = branch;
                next.push_back(std::move(copy));
                if (next.size() > kMaxSetBranches) {
                    ok = false;
                    return {};
                }
            }
        }
        out = std::move(next);
    }
    return out;
}

// Declared here, defined with the parametric helpers below.
std::shared_ptr<Expr> splitNegativeBasePowers(const std::shared_ptr<Expr> &root);

// expandSetBranches() and splitNegativeBasePowers() copy the parsed tree after
// Parser::parse() has already shared identical subtrees, which leaves several
// byte-identical copies with different addresses.  The evaluator's share
// cache, and the step case-split (which overrides one node by address), rely
// on those copies being one object: re-share and renumber the final tree.
std::shared_ptr<Expr> finalizeParsedTree(const std::shared_ptr<Expr> &root) {
    if (!root)
        return root;
    {
        std::set<const Expr *> seen;
        std::vector<Expr *> stack{root.get()};
        while (!stack.empty()) {
            Expr *n = stack.back();
            stack.pop_back();
            if (!seen.insert(n).second)
                continue;
            n->shareId = -1;
            for (const auto &a : n->args)
                if (a)
                    stack.push_back(a.get());
        }
    }
    std::map<ShareKey, std::shared_ptr<Expr>> pool;
    std::shared_ptr<Expr> shared = shareSubtrees(root, pool);
    std::map<const Expr *, int> visits;
    std::vector<Expr *> order;
    assignSharedIds(*shared, visits, order);
    int slot = 0;
    for (const auto &kv : visits)
        if (kv.second >= 2)
            const_cast<Expr *>(kv.first)->shareId = slot++;
    return shared;
}

} // namespace

bool parseRelation(const std::string &source, Relation &out, ParseError &err,
                   BindingMode mode) {
    err = ParseError{};
    const std::string pre = preprocessRelation(source);
    std::size_t plusMinus = 0;
    for (std::size_t p = 0; (p = pre.find("+/-", p)) != std::string::npos; p += 3)
        ++plusMinus;
    if (plusMinus > 0 && plusMinus <= 6) {
        std::shared_ptr<Expr> combined;
        const std::size_t variants = std::size_t(1) << plusMinus;
        for (std::size_t mask = 0; mask < variants; ++mask) {
            std::string variant = pre;
            std::size_t bit = 0;
            for (std::size_t p = 0; (p = variant.find("+/-", p)) != std::string::npos;
                 ++bit, p += 1) {
                variant.replace(p, 3, ((mask >> bit) & 1) ? "+" : "-");
            }
            Parser parser(variant, mode);
            Relation part;
            ParseError partErr;
            if (!parser.parse(part, partErr)) {
                err = partErr;
                return false;
            }
            if (!part.root) {
                err.message = "empty plus/minus branch";
                return false;
            }
            combined = combined ? makeBinary(NodeKind::Or, combined, part.root)
                                : part.root;
        }
        out.root = finalizeParsedTree(splitNegativeBasePowers(combined));
        return true;
    }
    if (plusMinus > 6) {
        std::string variant = pre;
        for (std::size_t p = 0; (p = variant.find("+/-", p)) != std::string::npos;)
            variant.replace(p, 3, "+");
        Parser parser(variant, mode);
        if (!parser.parse(out, err))
            return false;
        out.root = finalizeParsedTree(out.root);
        return true;
    }
    Parser parser(source, mode);
    if (!parser.parse(out, err))
        return false;
    bool ok = true;
    auto branches = expandSetBranches(out.root, ok);
    if (!ok)
        return true;
    if (branches.empty()) {
        out.root = makeNode(NodeKind::False);
        return true;
    }
    if (branches.size() == 1) {
        out.root = finalizeParsedTree(splitNegativeBasePowers(branches[0]));
        return true;
    }
    std::shared_ptr<Expr> combined = branches[0];
    for (std::size_t i = 1; i < branches.size(); ++i)
        combined = makeBinary(NodeKind::Or, combined, branches[i]);
    out.root = finalizeParsedTree(splitNegativeBasePowers(combined));
    return true;
}

namespace {

// ---- Explicit planar parametric curves ---------------------------------
// A free parameter is an unbound name (`t`).  Two-variable relation
// semantics treat it as an unknown, which is right for an arbitrary free
// variable but makes the explicit system x=f(t), y=g(t) entirely undecidable.
// Recognise that exact shape and render its projection instead.

bool exprUsesVar(const Expr &e, Var v) {
    if (e.kind == NodeKind::Var && e.var == v)
        return true;
    for (const auto &a : e.args)
        if (a && exprUsesVar(*a, v))
            return true;
    return false;
}

void collectParamNames(const Expr &e, std::set<std::string> &names) {
    if (e.kind == NodeKind::Param)
        names.insert(e.paramName);
    for (const auto &a : e.args)
        if (a)
            collectParamNames(*a, names);
}

// The right-hand side of x = f(t) or y = g(t) may contain the recognised
// parameter and constants/functions, but no x/y/r/theta and no other free
// parameter.
bool rhsUsesOnlyParam(const Expr &e, const std::string &param) {
    if (e.kind == NodeKind::Var)
        return false;
    if (e.kind == NodeKind::Param && e.paramName != param)
        return false;
    for (const auto &a : e.args)
        if (a && !rhsUsesOnlyParam(*a, param))
            return false;
    return true;
}

std::shared_ptr<Expr> replaceParam(const std::shared_ptr<Expr> &e,
                                   const std::string &param) {
    if (!e)
        return nullptr;
    if (e->kind == NodeKind::Param && e->paramName == param) {
        auto v = makeNode(NodeKind::Var);
        v->var = Var::X;
        return v;
    }
    auto copy = std::make_shared<Expr>(*e);
    copy->shareId = -1;
    copy->args.clear();
    for (const auto &a : e->args)
        copy->args.push_back(replaceParam(a, param));
    return copy;
}

void splitConjuncts(const std::shared_ptr<Expr> &e,
                    std::vector<std::shared_ptr<Expr>> &out) {
    if (!e)
        return;
    if (e->kind == NodeKind::And) {
        for (const auto &a : e->args)
            splitConjuncts(a, out);
        return;
    }
    out.push_back(e);
}

// Evaluate an x-independent expression to a double.  Used only to recover
// the constant term of a candidate affine phase; non-finite or undefined
// expressions reject the affine test.
bool constantValue(const Expr &e, double &value) {
    Box box{0.0, 0.0, 0.0, 0.0};
    Eval v = evalArith(e, box);
    if (v.dom == Domain::Empty || !arb_is_finite(v.v))
        return false;
    value = arbMidDouble(v.v);
    return std::isfinite(value);
}

// Decide whether `e` is affine in the placeholder variable X: e = a*X + b.
// This is what lets sin(3t+1) expose its exact fundamental period.
bool affineInParam(const Expr &e, double &a, double &b) {
    if (!exprUsesVar(e, Var::X)) {
        a = 0.0;
        return constantValue(e, b);
    }
    switch (e.kind) {
    case NodeKind::Var:
        if (e.args.empty() && e.var == Var::X) {
            a = 1.0; b = 0.0;
            return true;
        }
        return false;
    case NodeKind::Neg:
        if (e.args.size() != 1 || !affineInParam(*e.args[0], a, b))
            return false;
        a = -a; b = -b;
        return true;
    case NodeKind::Add:
    case NodeKind::Sub: {
        if (e.args.empty())
            return false;
        a = 0.0; b = 0.0;
        for (std::size_t i = 0; i < e.args.size(); ++i) {
            double ai = 0.0, bi = 0.0;
            if (!affineInParam(*e.args[i], ai, bi))
                return false;
            const double sign = (e.kind == NodeKind::Sub && i > 0) ? -1.0 : 1.0;
            a += sign * ai;
            b += sign * bi;
        }
        return true;
    }
    case NodeKind::Mul: {
        double ra = 0.0, rb = 1.0;
        for (const auto &arg : e.args) {
            double ai = 0.0, bi = 0.0;
            if (!affineInParam(*arg, ai, bi))
                return false;
            if (ra != 0.0 && ai != 0.0)
                return false;
            const double na = ra * bi + ai * rb;
            rb *= bi;
            ra = na;
        }
        a = ra; b = rb;
        return true;
    }
    case NodeKind::Div: {
        if (e.args.size() != 2)
            return false;
        double a1 = 0.0, b1 = 0.0, a2 = 0.0, b2 = 0.0;
        if (!affineInParam(*e.args[0], a1, b1) ||
            !affineInParam(*e.args[1], a2, b2))
            return false;
        if (a2 != 0.0 || b2 == 0.0)
            return false;
        a = a1 / b2; b = b1 / b2;
        return true;
    }
    case NodeKind::Pow: {
        if (e.args.size() != 2)
            return false;
        double ba = 0.0, bb = 0.0;
        if (!affineInParam(*e.args[0], ba, bb) ||
            exprUsesVar(*e.args[1], Var::X))
            return false;
        double exponent = 0.0;
        if (!constantValue(*e.args[1], exponent))
            return false;
        const double rounded = std::round(exponent);
        if (std::fabs(rounded - exponent) > 1e-12)
            return ba == 0.0; // a constant base meets the affine test
        if (rounded == 0.0) { a = 0.0; b = 1.0; return true; }
        if (rounded == 1.0) { a = ba; b = bb; return true; }
        if (ba != 0.0)
            return false;
        a = 0.0;
        return constantValue(e, b);
    }
    default:
        return false;
    }
}


// Smallest common period of two candidate periods, or <= 0 when no common
// period exists within the search bound.  Period 0 means constant.
double lcmPeriod(double p, double q) {
    if (p <= 0.0)
        return q;
    if (q <= 0.0)
        return p;
    for (int m = 1; m <= 512; ++m) {
        const double candidate = p * double(m);
        const double n = std::round(candidate / q);
        if (n >= 1.0 && std::fabs(candidate - q * n) <= 1e-9 * std::fabs(candidate))
            return candidate;
    }
    return -1.0;
}

// Return a true common period of `e` in the placeholder variable X.  A false
// result means no period could be established; it must not be read as
// "aperiodic with certainty".  Using a safe over-estimate (for example the
// full 2*pi for tan) is always sound.
bool periodOf(const Expr &e, double &period) {
    if (!exprUsesVar(e, Var::X)) {
        period = 0.0;
        return true;
    }
    auto trigPeriod = [&]() -> bool {
        double a = 0.0, b = 0.0;
        if (!affineInParam(*e.args[0], a, b)) {
            return periodOf(*e.args[0], period);
        }
        if (std::fabs(a) <= 1e-15) {
            period = 0.0;
            return true;
        }
        period = 2.0 * kPi / std::fabs(a);
        return true;
    };
    switch (e.kind) {
    case NodeKind::Sin: case NodeKind::Cos:
    case NodeKind::Tan: case NodeKind::Cot:
    case NodeKind::Sec: case NodeKind::Csc:
    case NodeKind::SinQ: case NodeKind::CosQ:
    case NodeKind::SinD: case NodeKind::CosD:
        if (e.args.size() == 1)
            return trigPeriod();
        break;
    default:
        break;
    }
    double common = 0.0;
    for (const auto &a : e.args) {
        double p = 0.0;
        if (!a || !periodOf(*a, p))
            return false;
        common = lcmPeriod(common, p);
        // A constant subtree contributes period 0.  lcmPeriod(0, q) is the
        // other argument, and two constants leave 0 (still valid: no time
        // dependence at all).  Only a negative result means the periods do
        // not share a common multiple within the search bound.
        if (common < 0.0)
            return false;
    }
    if (e.args.empty())
        return false;
    period = common;
    return true;
}

// ---- Negative-base powers with a variable exponent ---------------------
// For b < 0 the real value of b^e exists only when e = p/q in lowest terms
// with q odd, and then it is (-1)^p |b|^e.  Both parities of p occur densely
// in any interval of exponents, so the solution set of a relation such as
// y = x^x is dense on the two curves y = +-|x|^x while the interval
// evaluator cannot represent the sign ambiguity.  Split the relation into its
// sign cases so the renderer can prove the branches individually:
//   (b >= 0: b^e) or (b < 0: |b|^e) or (b < 0: -|b|^e)
// Constant exponents are left alone: a constant rational exponent has one
// definite sign, and the evaluator already handles integer and odd-denominator
// powers exactly.
bool exprHasFreeVariable(const Expr &e) {
    if (e.kind == NodeKind::Var || e.kind == NodeKind::Param)
        return true;
    for (const auto &a : e.args)
        if (a && exprHasFreeVariable(*a))
            return true;
    return false;
}

bool baseProvablyNonNegative(const Expr &e) {
    switch (e.kind) {
    case NodeKind::Number:
        return e.number >= 0.0;
    case NodeKind::Abs:
    case NodeKind::Sqrt:
    case NodeKind::Exp:
        return true;
    case NodeKind::Pow:
        if (e.args.size() == 2) {
            const Expr &ex = *e.args[1];
            if (ex.kind == NodeKind::Number && std::isfinite(ex.number) &&
                ex.number == std::floor(ex.number) &&
                ((long long)ex.number) % 2 == 0)
                return true;
        }
        return false;
    default:
        return false;
    }
}

void collectNegBasePows(const std::shared_ptr<Expr> &e,
                        std::vector<const Expr *> &out, size_t limit) {
    if (!e || out.size() >= limit)
        return;
    if (e->kind == NodeKind::Pow && e->args.size() == 2 && e->args[0] &&
        e->args[1] && exprHasFreeVariable(*e->args[1]) &&
        !baseProvablyNonNegative(*e->args[0])) {
        out.push_back(e.get());
        return;
    }
    for (const auto &a : e->args)
        collectNegBasePows(a, out, limit);
}

std::shared_ptr<Expr> rebuildWithNegPow(
    const std::shared_ptr<Expr> &e, const std::vector<const Expr *> &targets,
    const std::vector<int> &choices) {
    if (!e)
        return e;
    for (size_t i = 0; i < targets.size(); ++i) {
        if (e.get() == targets[i]) {
            const auto &b = e->args[0];
            const auto &x = e->args[1];
            if (choices[i] == 0)
                return e;
            auto mag = makeBinary(NodeKind::Pow, makeUnary(NodeKind::Abs, b), x);
            if (choices[i] == 1)
                return mag;
            return makeUnary(NodeKind::Neg, mag);
        }
    }
    if (e->args.empty())
        return e;
    bool changed = false;
    std::vector<std::shared_ptr<Expr>> kids;
    kids.reserve(e->args.size());
    for (const auto &a : e->args) {
        auto r = rebuildWithNegPow(a, targets, choices);
        if (r != a)
            changed = true;
        kids.push_back(r);
    }
    if (!changed)
        return e;
    auto out = makeNode(e->kind);
    out->number = e->number;
    out->var = e->var;
    out->paramName = e->paramName;
    out->args = std::move(kids);
    updateHeight(*out);
    return out;
}

std::shared_ptr<Expr> splitNegativeBasePowers(const std::shared_ptr<Expr> &root) {
    std::vector<const Expr *> targets;
    collectNegBasePows(root, targets, 2);
    if (targets.empty())
        return root;
    const size_t k = targets.size();
    size_t combos = 1;
    for (size_t i = 0; i < k; ++i)
        combos *= 3;
    std::shared_ptr<Expr> combined;
    for (size_t c = 0; c < combos; ++c) {
        std::vector<int> choices(k, 0);
        size_t v = c;
        for (size_t i = 0; i < k; ++i) {
            choices[i] = int(v % 3);
            v /= 3;
        }
        auto body = rebuildWithNegPow(root, targets, choices);
        std::shared_ptr<Expr> branch;
        for (size_t i = 0; i < k; ++i) {
            const auto &b = targets[i]->args[0];
            std::shared_ptr<Expr> cond;
            if (choices[i] == 0)
                cond = makeBinary(NodeKind::Ge, b, makeNumber(0.0));
            else
                cond = makeBinary(NodeKind::Lt, b, makeNumber(0.0));
            branch = branch ? makeBinary(NodeKind::And, branch, cond) : cond;
        }
        branch = branch ? makeBinary(NodeKind::And, branch, body) : body;
        combined = combined ? makeBinary(NodeKind::Or, combined, branch) : branch;
    }
    return combined;
}

} // namespace

bool extractParametricCurve(const Relation &rel, ParametricCurve &out) {
    out = ParametricCurve{};
    const bool dbg = []() {
        const char *v = std::getenv("GQ_DEBUG_PARAM");
        return v && *v && std::string(v) != "0";
    }();
    if (!rel.root) {
        if (dbg) std::fprintf(stderr, "param: no root\n");
        return false;
    }
    std::set<std::string> params;
    collectParamNames(*rel.root, params);
    if (params.size() != 1) {
        if (dbg) std::fprintf(stderr, "param: %zu free parameters\n", params.size());
        return false;
    }
    const std::string &param = *params.begin();

    std::vector<std::shared_ptr<Expr>> parts;
    splitConjuncts(rel.root, parts);
    if (parts.empty())
        return false;
    std::shared_ptr<Expr> xrhs, yrhs;
    bool haveX = false, haveY = false;
    for (const auto &part : parts) {
        if (!part || part->kind != NodeKind::Eq || part->args.size() != 2)
            return false;
        bool matched = false;
        for (int side = 0; side < 2 && !matched; ++side) {
            const auto &coord = part->args[std::size_t(side)];
            const auto &rhs = part->args[std::size_t(1 - side)];
            if (!coord || !rhs || coord->kind != NodeKind::Var ||
                !rhsUsesOnlyParam(*rhs, param))
                continue;
            if (coord->var == Var::X && !haveX) {
                xrhs = rhs; haveX = true; matched = true;
            } else if (coord->var == Var::Y && !haveY) {
                yrhs = rhs; haveY = true; matched = true;
            }
        }
        if (!matched) {
            if (dbg) std::fprintf(stderr, "param: part kind %d did not isolate x or y\n",
                                 int(part ? part->kind : NodeKind::Number));
            return false;
        }
    }
    if (!haveX || !haveY) {
        if (dbg) std::fprintf(stderr, "param: haveX=%d haveY=%d\n", int(haveX), int(haveY));
        return false;
    }

    std::shared_ptr<Expr> xs = replaceParam(xrhs, param);
    std::shared_ptr<Expr> ys = replaceParam(yrhs, param);
    if (!xs || !ys)
        return false;
    double px = 0.0, py = 0.0;
    if (!periodOf(*xs, px) || !periodOf(*ys, py)) {
        if (dbg) std::fprintf(stderr, "param: no period: x=%d y=%d\n",
                              int(periodOf(*xs, px)), int(periodOf(*ys, py)));
        return false;
    }
    double period = lcmPeriod(px, py);
    if (period < 0.0) {
        if (dbg) std::fprintf(stderr, "param: no common period %g/%g\n", px, py);
        return false;
    }
    out.x = xs;
    out.y = ys;
    out.period = period;
    return true;
}

std::string relationTypeName(const Relation &r) {
    if (!r.root)
        return "implicit";
    ParametricCurve parametric;
    if (extractParametricCurve(r, parametric))
        return "parametric";
    if (r.root->kind == NodeKind::Eq && r.root->args.size() == 2) {
        auto isVar = [](const std::shared_ptr<Expr> &e, Var v) {
            return e && e->kind == NodeKind::Var && e->var == v;
        };
        auto containsVar = [](const std::shared_ptr<Expr> &e, Var v, auto &&self) -> bool {
            if (!e) return false;
            if (e->kind == NodeKind::Var && e->var == v) return true;
            for (const auto &a : e->args)
                if (self(a, v, self)) return true;
            return false;
        };
        if (isVar(r.root->args[0], Var::Y) &&
            !containsVar(r.root->args[1], Var::Y, containsVar))
            return "explicit_x";
        if (isVar(r.root->args[1], Var::Y) &&
            !containsVar(r.root->args[0], Var::Y, containsVar))
            return "explicit_x";
        if (isVar(r.root->args[0], Var::X) &&
            !containsVar(r.root->args[1], Var::X, containsVar))
            return "explicit_y";
        if (isVar(r.root->args[1], Var::X) &&
            !containsVar(r.root->args[0], Var::X, containsVar))
            return "explicit_y";
    }
    return "implicit";
}

} // namespace gq
