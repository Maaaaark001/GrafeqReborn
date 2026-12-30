// The frontier work queue must produce exactly the same pixel verdicts as the
// single-threaded traversal, including for odd image dimensions.  The shared
// state buffer is updated with atomic combines; this test would catch a
// direct write that reorders or loses a true/uncertain verdict under workers.
#include "gq.hpp"

#include <cstdio>
#include <cstdlib>
#include <string>

using namespace gq;

extern "C" int gq_payload_prepare(void);

namespace {

void setSingleThread(bool enabled) {
#ifdef _WIN32
    _putenv_s("GQ_SINGLE_THREAD", enabled ? "1" : "");
#else
    if (enabled)
        setenv("GQ_SINGLE_THREAD", "1", 1);
    else
        unsetenv("GQ_SINGLE_THREAD");
#endif
}

} // namespace

int main() {
    gq_payload_prepare();
    struct Case {
        const char *name;
        const char *relation;
        int width, height;
    };
    const Case cases[] = {
        {"curve-odd", "y = sin(x*y)", 161, 151},
        {"disk-odd", "x^2 + y^2 < 4", 137, 111},
    };
    int bad = 0;
    for (const Case &c : cases) {
        Relation rel;
        ParseError err;
        if (!parseRelation(c.relation, rel, err, BindingMode::Normal)) {
            std::printf("FAIL parse %s: %s\n", c.relation, err.message.c_str());
            return 1;
        }
        RenderOptions opt;
        opt.xmin = -3.0;
        opt.xmax = 3.0;
        opt.ymin = -3.0;
        opt.ymax = 3.0;
        opt.width = c.width;
        opt.height = c.height;
        opt.timeout_ms = -1;
        opt.antialias = 1;
        opt.keep_state = true;

        RenderResult serial;
        setSingleThread(true);
        if (!renderRelation(rel, opt, serial)) {
            std::printf("FAIL serial render %s\n", c.name);
            return 1;
        }
        setSingleThread(false);
        long long badRuns = 0;
        for (int run = 0; run < 6; ++run) {
            RenderResult parallel;
            if (!renderRelation(rel, opt, parallel)) {
                std::printf("FAIL parallel render %s\n", c.name);
                return 1;
            }
            if (parallel.state.size() != serial.state.size()) {
                ++badRuns;
                continue;
            }
            for (size_t i = 0; i < serial.state.size(); ++i)
                if (parallel.state[i] != serial.state[i])
                    ++badRuns;
        }
        std::printf("%-8s %3dx%-3d differing verdicts across 6 runs: %lld\n",
                    c.name, c.width, c.height, badRuns);
        if (badRuns != 0) {
            std::printf("FAIL %s: parallel and serial disagree\n", c.name);
            ++bad;
        }
    }
    return bad == 0 ? 0 : 1;
}
