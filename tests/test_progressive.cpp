// The progressive renderer (what the GUI paints) and the complete renderer
// (what the exporter and the CLI use) must agree pixel for pixel.  A leaf
// box that straddles a pixel boundary used to be filled with the box's
// rounded pixel range by the progressive path, so the GUI painted a
// neighbour pixel that was never proven.
#include "gq.hpp"

#include <cstdio>
#include <string>

using namespace gq;

// Unpacks the embedded runtime DLLs when built with GQ_FLINT_STATIC=OFF.
extern "C" int gq_payload_prepare(void);

namespace {

struct Case {
    const char *name;
    const char *relation;
    double xmin, xmax, ymin, ymax;
    int width, height;
};

struct FrameState {
    int frames = 0;
    long long lastUncertain = -1;
    bool monotonic = true;
};

bool collectFrames(const RenderResult &res, void *user)
{
    FrameState *s = static_cast<FrameState *>(user);
    ++s->frames;
    if (s->lastUncertain >= 0 && res.pixels_uncertain > s->lastUncertain)
        s->monotonic = false;
    s->lastUncertain = res.pixels_uncertain;
    return true;
}

// The first case is GrafEq's `Mixed Solid and Linelike` example: its gcd()
// rays are one pixel wide, so a one-pixel offset is a visibly missing ray.
const Case kCases[] = {
    {"jupiter",
     "max_floor(2+sinsqrt(x^2+y^2))(gcd(x,y),sinx+siny,xcosy+ycosx) > 1",
     -9.531392, 13.906477, -7.500127, 12.589475, 180, 150},
    {"curve", "y = sin(x*y)", -3.0, 3.0, -3.0, 3.0, 160, 160},
    {"disk", "x^2 + y^2 < 9", -4.0, 4.0, -4.0, 4.0, 120, 120},
};

} // namespace

int main() {
    gq_payload_prepare();
    int bad = 0;
    for (const Case &c : kCases) {
        Relation rel;
        ParseError err;
        if (!parseRelation(c.relation, rel, err, BindingMode::Normal)) {
            std::printf("FAIL parse %s: %s\n", c.relation, err.message.c_str());
            return 1;
        }
        RenderOptions opt;
        opt.xmin = c.xmin;
        opt.xmax = c.xmax;
        opt.ymin = c.ymin;
        opt.ymax = c.ymax;
        opt.width = c.width;
        opt.height = c.height;
        opt.timeout_ms = -1;
        opt.antialias = 1;
        opt.keep_state = true;

        RenderResult full;
        const size_t n = size_t(c.width) * size_t(c.height);
        if (!renderRelation(rel, opt, full) || full.state.size() != n) {
            std::printf("FAIL complete render %s\n", c.relation);
            return 1;
        }
        RenderResult prog;
        if (!renderRelationProgressive(rel, opt, 100.0, nullptr, nullptr, prog) ||
            prog.state.size() != n) {
            std::printf("FAIL progressive render %s\n", c.relation);
            return 1;
        }

        long long diff = 0;
        long long trueFull = 0, trueProg = 0;
        for (size_t i = 0; i < n; ++i) {
            const unsigned char a = full.state[i];
            const unsigned char b = prog.state[i];
            trueFull += a == 1;
            trueProg += b == 1;
            if (a != b)
                ++diff;
        }
        std::printf("%-8s %3dx%-3d true %6lld / %6lld  differing %lld\n", c.name,
                    c.width, c.height, trueFull, trueProg, diff);
        if (diff != 0) {
            std::printf("FAIL %s: progressive and complete disagree on %lld pixels\n",
                        c.relation, diff);
            ++bad;
        }
    }
    // The geometric curve renderer is the one path that used to freeze with no
    // intermediate frames.  A high-frequency curve must report several
    // passes and its unresolved-pixel count must never grow.
    {
        Relation rel;
        ParseError err;
        if (!parseRelation("y = sin(10/x)", rel, err, BindingMode::Normal)) {
            std::printf("FAIL parse high-frequency curve: %s\n", err.message.c_str());
            return 1;
        }
        RenderOptions opt;
        opt.xmin = -1.2957799;
        opt.xmax = 1.3256601;
        opt.ymin = -1.0551075;
        opt.ymax = 1.0420445;
        opt.width = 320;
        opt.height = 260;
        opt.timeout_ms = -1;
        opt.antialias = 1;
        opt.keep_state = true;
        FrameState frames;
        RenderResult prog;
        if (!renderRelationProgressive(rel, opt, 99.9, collectFrames, &frames, prog) ||
            frames.frames < 2 || !frames.monotonic) {
            std::printf("FAIL high-frequency curve: frames=%d monotonic=%d\n",
                        frames.frames, int(frames.monotonic));
            ++bad;
        } else {
            std::printf("ok  high-frequency curve emitted %d progressive frames\n",
                        frames.frames);
        }
    }
    if (bad)
        return 1;
    std::printf("ok  progressive and complete renders agree pixel for pixel\n");
    return 0;
}