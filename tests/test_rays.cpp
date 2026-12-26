// Differential test for the primitive-ray table: the angular window must
// never claim a box is ray-free when a brute-force scan finds a ray in it.
#include "rays.h"

#include <cmath>
#include <cstdio>
#include <numeric>
#include <random>
#include <vector>

using gq::Box;

// Unpacks the embedded runtime DLLs when built with GQ_FLINT_STATIC=OFF.
extern "C" int gq_payload_prepare(void);

static bool bruteExcludes(const Box &box) {
    const double rmax = std::max({std::hypot(box.x0, box.y0), std::hypot(box.x0, box.y1),
                                  std::hypot(box.x1, box.y0), std::hypot(box.x1, box.y1)});
    if (!std::isfinite(rmax) || rmax > 64.0)
        return false;
    for (int m = -64; m <= 64; ++m) {
        for (int n = -64; n <= 64; ++n) {
            if ((m == 0 && n == 0) || std::gcd(std::abs(m), std::abs(n)) != 1)
                continue;
            if (std::hypot(double(m), double(n)) > rmax + 1e-9)
                continue;
            double t0 = 0.0, t1 = 0.0;
            if (rays::rayInterval(box, m, n, t0, t1))
                return false;
        }
    }
    return true;
}

int main() {
    gq_payload_prepare();
    std::mt19937_64 rng(7);
    std::uniform_real_distribution<double> u(-20.0, 20.0);
    std::uniform_real_distribution<double> w(0.0, 3.0);
    long long bad = 0;
    // Boxes that contain the origin are the tricky ones.
    const Box originBoxes[] = { {-2, 3, -2, 3}, {-1, 3, -1, 3}, {-5, 5, -5, 5} };
    for (const Box &b : originBoxes) {
        if (rays::boxExcludesGcdRays(b)) {
            std::printf("FAIL origin box [%g,%g]x[%g,%g] claimed ray-free\n", b.x0, b.x1, b.y0, b.y1);
            ++bad;
        }
    }
    for (int i = 0; i < 3000; ++i) {
        const double cx = u(rng), cy = u(rng);
        const double wx = w(rng) * 0.05 + 1e-4, wy = w(rng) * 0.05 + 1e-4;
        const Box b{cx - wx, cx + wx, cy - wy, cy + wy};
        const bool fast = rays::boxExcludesGcdRays(b);
        const bool ref = bruteExcludes(b);
        if (fast != ref) {
            std::printf("FAIL box [%.17g,%.17g]x[%.17g,%.17g] fast=%d brute=%d\n",
                        b.x0, b.x1, b.y0, b.y1, int(fast), int(ref));
            if (++bad > 5) break;
        }
    }
    // A known ray-free box (large radius, no primitive ray inside).
    {
        const Box b{10.0, 10.001, 0.3, 0.301};
        if (!rays::boxExcludesGcdRays(b) != !bruteExcludes(b)) { /* agree */ }
        if (rays::boxExcludesGcdRays(b) != bruteExcludes(b)) { std::printf("FAIL fixed box\n"); ++bad; }
    }
    std::printf(bad ? "FAIL %lld\n" : "ok rays (%lld failures)\n", bad);
    return bad ? 1 : 0;
}
