// Parser regression: GrafEq 2.13's unparenthesised function application.
//
// The original's structural relation window (GrafEq 2.13) shows that a trig
// application absorbs a juxtaposed factor even after a parenthesised first
// term, while an explicit '*' before another trig application starts a new
// outer factor.  These are the shapes observed on the installed Hair example
// and the sin(x)*y probe, reproduced here as golden AST comparisons.
#include "gq.hpp"

#include <cstdio>
#include <string>

using namespace gq;

extern "C" int gq_payload_prepare(void);

static void shape(const Expr &e, std::string &out) {
    out += std::to_string(static_cast<int>(e.kind));
    if (e.kind == NodeKind::Var)
        out += ":v" + std::to_string(static_cast<int>(e.var));
    else if (e.kind == NodeKind::Param)
        out += ":p" + e.paramName;
    else if (e.kind == NodeKind::Number) {
        char buf[64];
        std::snprintf(buf, sizeof(buf), ":n%.17g", e.number);
        out += buf;
    }
    out += "(";
    for (const auto &a : e.args) {
        if (a)
            shape(*a, out);
        out += ",";
    }
    out += ")";
}

static std::string parseShape(const char *text, std::string &error) {
    Relation rel;
    ParseError err;
    if (!parseRelation(text, rel, err)) {
        error = err.message;
        return std::string();
    }
    std::string out;
    if (rel.root)
        shape(*rel.root, out);
    return out;
}

int main() {
    gq_payload_prepare();
    struct Case {
        const char *input;
        const char *expected;
        const char *label;
    } cases[] = {
        // GrafEq 2.13, Example Graphs/Single Relation/Linelike/Hair.gqs:
        // sin((x*sin y)*sin(x*y)) = cos(sin((sin x*cos y)*(sin y*cos x)))
        {"sin(x*siny)(sinx*y)=cossin(sinx*cosy)(siny*cosx)",
         "sin((x*sin(y))*sin(x*y))=cos(sin((sin(x)*cos(y))*(sin(y)*cos(x))))",
         "Hair.gqs"},
        {"y=sin(x)(y)", "y=sin(x*y)", "sin(x)(y) absorbs the juxtaposed factor"},
        {"y=sinx*cosy", "y=sin(x)*cos(y)", "sinx*cosy is (sin x)*cos y"},
        {"y=sin2 x", "y=sin(2*x)", "sin2 x is sin(2x)"},
        {"y=sin(x)*y", "y=(sin(x))*y", "sin(x)*y keeps the product outside"},
        {"y=cossin(x)(y)", "y=cos(sin(x*y))", "cossin(x)(y) composes and absorbs"},
    };
    int failed = 0;
    for (const Case &c : cases) {
        std::string ea, eb;
        const std::string a = parseShape(c.input, ea);
        const std::string b = parseShape(c.expected, eb);
        const bool ok = !a.empty() && !b.empty() && a == b;
        std::printf("%s  %s\n", ok ? "ok  " : "FAIL", c.label);
        if (!ok) {
            std::printf("  input:    %s\n  parsed:   %s%s\n  expected: %s%s\n",
                        c.input, a.c_str(), ea.empty() ? "" : " (error)",
                        b.c_str(), eb.empty() ? "" : " (error)");
            ++failed;
        }
    }
    return failed ? 1 : 0;
}
