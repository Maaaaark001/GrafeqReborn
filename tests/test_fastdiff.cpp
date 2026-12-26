// Differential soundness test: the double-interval pre-pass may only return
// a verdict the rigorous Arb evaluator agrees with.  It is allowed to be
// weaker (Unknown) but never to contradict.
#include "gq.hpp"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <string>
#include <vector>

using namespace gq;

// Unpacks the embedded runtime DLLs when built with GQ_FLINT_STATIC=OFF.
extern "C" int gq_payload_prepare(void);

namespace {

const char *kExpressions[] = {
    "y = sin(x*y)",
    "y = sin(1/x)",
    "x^2 + y^2 < 9",
    "y = cos(x)^2",
    "sin(x)*sin(y) >= cos(x) + cos(y)",
    "y = x^(1/3)",
    "y = floor(x)",
    "abs(x) + abs(y) < 4",
    "y = tan(x)",
    "y = exp(-x^2)*sin(3x)",
    "y = sin(1000000*x)",
    "x^3 + y^3 = 1",
    "y = ceil(x)",
    "y = round(x)",
    "y = sign(x)",
    "y = min(x, y) + max(x, 0.5)",
    "y = 1/(x^2 - 1)",
    "y = asin(x)",
    "y = log(x)",
    "y = sqrt(x)",
    "y = sinh(x) * cosh(y)",
    "y = tanh(3x)",
    "y = x^5 - x",
    "x^2 = y^2",
    "y = sin(1048576*x)",
    "y = exp(x) + log(y)",
    "y = x^2 - 0.3333333333",
    "y = 0.3333333333",
    "y = abs(x - 0.3)",
    "y = x / (x - 1)",
};

struct Stats {
    long long boxes = 0;
    long long fastDecided = 0;
    long long contradictions = 0;
};

void sampleBoxes(std::mt19937_64 &rng, const Expr &root, const std::string &rel,
                 Stats &st)
{
    static const double kScales[] = {1e-12, 1e-6, 1.0, 1e3, 1e6, 1e12, 1e18};
    for (double scale : kScales) {
        for (int i = 0; i < 400; ++i) {
            std::uniform_real_distribution<double> centre(-scale, scale);
            std::uniform_real_distribution<double> width(0.0, 0.5);
            const double cx = centre(rng), cy = centre(rng);
            const double wx = width(rng) * scale, wy = width(rng) * scale;
            const Box b{cx - wx, cx + wx, cy - wy, cy + wy};
            const Tri fast = evalBoolFast(root, b);
            const Tri arb = evalBool(root, b);
            ++st.boxes;
            if (fast != Tri::Unknown) ++st.fastDecided;
            if (fast != Tri::Unknown && arb != Tri::Unknown && fast != arb) {
                st.contradictions++;
                std::printf("CONTRADICTION %s box=[%.17g,%.17g]x[%.17g,%.17g] "
                            "fast=%d arb=%d\n",
                            rel.c_str(), b.x0, b.x1, b.y0, b.y1, (int)fast, (int)arb);
                return;
            }
        }
    }
}

} // namespace

int main()
{
    gq_payload_prepare();
    std::mt19937_64 rng(20261226);
    Stats total;
    for (const char *rel : kExpressions) {
        Relation parsed;
        ParseError perr;
        if (!parseRelation(rel, parsed, perr, BindingMode::Normal)) {
            std::printf("FAIL parse %s: %s\n", rel, perr.message.c_str());
            return 1;
        }
        Stats st;
        sampleBoxes(rng, *parsed.root, rel, st);
        total.boxes += st.boxes;
        total.fastDecided += st.fastDecided;
        total.contradictions += st.contradictions;
        if (st.contradictions) {
            std::printf("FAIL %s\n", rel);
            return 1;
        }
    }
    std::printf("ok  %lld boxes, %lld decided by fast path, 0 contradictions\n",
                total.boxes, total.fastDecided);
    return total.contradictions ? 1 : 0;
}
