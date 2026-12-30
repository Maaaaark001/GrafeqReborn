// P1-6 previous-frame seeding: a preview render seeded with the leaves of an
// earlier preview must do strictly less work than a render from scratch, must
// never mark a pixel true that the evaluator proves false, and must leave a
// complete (target 100 %) render untouched so the Complete/export path keeps
// its precision.
#include "gq.hpp"
#include "gq_c.h"

#include <cstdio>
#include <string>
#include <vector>

using namespace gq;

// Unpacks the embedded runtime DLLs when built with GQ_FLINT_STATIC=OFF.
extern "C" int gq_payload_prepare(void);

namespace {

int failures = 0;

void check(bool ok, const std::string &what) {
    if (!ok) {
        std::printf("FAIL %s\n", what.c_str());
        ++failures;
    } else {
        std::printf("ok   %s\n", what.c_str());
    }
}

struct View {
    double x0, x1, y0, y1;
};

RenderOptions options(const View &v) {
    RenderOptions o;
    o.xmin = v.x0;
    o.xmax = v.x1;
    o.ymin = v.y0;
    o.ymax = v.y1;
    o.width = 321;
    o.height = 241;
    o.timeout_ms = -1;
    o.antialias = 1;
    o.keep_state = true;
    o.keep_leaves = true;
    o.max_depth = 16;
    return o;
}

long long countState(const RenderResult &r, unsigned char s) {
    long long n = 0;
    for (unsigned char v : r.state)
        if (v == s)
            ++n;
    return n;
}

} // namespace

int main() {
    gq_payload_prepare();
    Relation rel;
    ParseError err;
    // Equality relations use the geometric curve tracer; previous-frame
    // seeding applies to the quadtree renderer used by inequalities.
    if (!parseRelation("sin(x*y) > 0.3", rel, err, BindingMode::Normal)) {
        std::printf("FAIL parse: %s\n", err.message.c_str());
        return 1;
    }
    const View wide{-3.0, 3.0, -2.0, 2.0};
    const View narrow{-1.0, 1.0, -0.8, 0.8};
    const Box wideBox{wide.x0, wide.x1, wide.y0, wide.y1};
    const double kPreview = 99.0;

    // ---- preview path (what the GUI paints) ----
    RenderResult first;
    if (!renderRelationProgressive(rel, options(wide), kPreview, nullptr,
                                  nullptr, first)) {
        std::printf("FAIL first preview render\n");
        return 1;
    }
    check(!first.leaves.empty(), "first preview frame produced leaves");
    RenderResult plain;
    if (!renderRelationProgressive(rel, options(narrow), kPreview, nullptr,
                                  nullptr, plain)) {
        std::printf("FAIL plain preview render\n");
        return 1;
    }
    RenderOptions seededOpts = options(narrow);
    seededOpts.previous_leaves = &first.leaves;
    seededOpts.previous_view = wideBox;
    RenderResult seeded;
    if (!renderRelationProgressive(rel, seededOpts, kPreview, nullptr,
                                  nullptr, seeded)) {
        std::printf("FAIL seeded preview render\n");
        return 1;
    }
    std::printf("preview evals: seeded=%llu plain=%llu; true: %lld/%lld;",
                seeded.eval_count, plain.eval_count, countState(seeded, 1),
                countState(plain, 1));
    std::printf(" uncertain: %lld/%lld\n", countState(seeded, 2),
                countState(plain, 2));
    check(seeded.eval_count < plain.eval_count,
          "preview: seeded render did fewer evaluations");
    // A pixel the seeded render proves true must not be one the interval
    // evaluator proves false.
    long long unsound = 0;
    for (size_t i = 0; i < seeded.state.size() && i < plain.state.size(); ++i) {
        if (seeded.state[i] != 1 || plain.state[i] == 1)
            continue;
        const int x = int(i % size_t(seeded.width));
        const int y = int(i / size_t(seeded.width));
        const Box pixel{narrow.x0 + x * (narrow.x1 - narrow.x0) / seeded.width,
                        narrow.x0 + (x + 1) * (narrow.x1 - narrow.x0) / seeded.width,
                        narrow.y1 - (y + 1) * (narrow.y1 - narrow.y0) / seeded.height,
                        narrow.y1 - y * (narrow.y1 - narrow.y0) / seeded.height};
        if (evalBoolFast(*rel.root, pixel) == Tri::False)
            ++unsound;
    }
    check(unsound == 0, "preview: no seeded-true pixel is provably false");

    // ---- complete path: seeding must be ignored ----
    RenderResult plainComplete;
    if (!renderRelationProgressive(rel, options(narrow), 100.0, nullptr,
                                  nullptr, plainComplete)) {
        std::printf("FAIL plain complete render\n");
        return 1;
    }
    RenderResult seededComplete;
    if (!renderRelationProgressive(rel, seededOpts, 100.0, nullptr, nullptr,
                                  seededComplete)) {
        std::printf("FAIL seeded complete render\n");
        return 1;
    }
    check(seededComplete.state == plainComplete.state,
          "complete render ignores previous-frame leaves");

    // ---- a view outside the previous one must fall back cleanly ----
    const View wider{-4.0, 4.0, -2.0, 2.0};
    RenderResult plainWide;
    if (!renderRelationProgressive(rel, options(wider), kPreview, nullptr,
                                  nullptr, plainWide)) {
        std::printf("FAIL plain wide render\n");
        return 1;
    }
    RenderOptions outsideOpts = options(wider);
    outsideOpts.previous_leaves = &first.leaves;
    outsideOpts.previous_view = wideBox;
    RenderResult outside;
    if (!renderRelationProgressive(rel, outsideOpts, kPreview, nullptr,
                                  nullptr, outside)) {
        std::printf("FAIL outside render\n");
        return 1;
    }
    check(outside.state == plainWide.state,
          "a view outside the previous one renders as usual");

    // ---- C API path used by the GUI (gq_render_progressive_seeded) ----
    {
        const int W = 161, H = 121;
        std::vector<GqPrevLeaf> leaves(65536);
        int leafCount = 0;
        char err[256] = {};
        char type[64] = {};
        GqStats stats{};
        stats.struct_size = int(sizeof(stats));
        auto run = [&](const std::vector<GqPrevLeaf> *seed, double sx0,
                       double sx1, double sy0, double sy1, bool collect,
                       std::vector<unsigned char> &rgba) {
            return gq_render_progressive_seeded(
                "sin(x*y) > 0.3", wide.x0, wide.x1, wide.y0, wide.y1, W, H,
                -1, kPreview, nullptr, nullptr, nullptr, nullptr,
                seed ? seed->data() : nullptr, seed ? int(seed->size()) : 0,
                sx0, sx1, sy0, sy1,
                collect ? leaves.data() : nullptr,
                collect ? int(leaves.size()) : 0, &leafCount,
                rgba.data(), int(rgba.size()), err, int(sizeof(err)), type,
                int(sizeof(type)), &stats);
        };
        std::vector<unsigned char> rgbaWide(std::size_t(W) * H * 4);
        std::vector<unsigned char> rgbaPlain(std::size_t(W) * H * 4);
        std::vector<unsigned char> rgbaSeeded(std::size_t(W) * H * 4);
        check(run(nullptr, 0, 0, 0, 0, true, rgbaWide) == 1 && leafCount > 0,
              "C API: first frame returns its leaves");
        std::vector<GqPrevLeaf> seed(leaves.begin(), leaves.begin() + leafCount);
        check(run(nullptr, 0, 0, 0, 0, false, rgbaPlain) == 1,
              "C API: unseeded preview renders");
        check(run(&seed, wide.x0, wide.x1, wide.y0, wide.y1, false,
                  rgbaSeeded) == 1,
              "C API: seeded preview renders");
        long long truePlain = 0, trueSeeded = 0, disagree = 0;
        for (std::size_t i = 0; i < rgbaPlain.size(); i += 4) {
            const bool tp = rgbaPlain[i + 3] == 255;
            const bool ts = rgbaSeeded[i + 3] == 255;
            if (tp) ++truePlain;
            if (ts) ++trueSeeded;
            if (tp != ts) ++disagree;
        }
        std::printf("C API true pixels: plain=%lld seeded=%lld differing=%lld\n",
                    truePlain, trueSeeded, disagree);
        check(truePlain == trueSeeded && disagree == 0,
              "C API: seeded and unseeded agree on proven pixels");
    }

    if (failures) {
        std::printf("FAIL %d\n", failures);
        return 1;
    }
    std::printf("ok seed (P1-6 previous-frame reuse)\n");
    return 0;
}
