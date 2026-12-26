#include "rays.h"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <numbers>

namespace rays {
namespace {

// Directions whose length exceeds this are not tabulated.  The table costs
// O(kMaxRayNorm^2) memory once and every query is a pair of binary searches,
// so the cap is a trade between the farthest radius at which gcd(x,y) > 1
// can be excluded and the table size; 64 covers the default views.
constexpr int kMaxRayNorm = 64;
constexpr int kMaxCoord = kMaxRayNorm;

struct Entry {
    double angle = 0.0;  // in [0, 2*pi)
    double norm = 0.0;
    int m = 0;
    int n = 0;
};

const std::vector<Entry> &table() {
    static const std::vector<Entry> entries = [] {
        std::vector<Entry> v;
        v.reserve(11000);
        for (int m = -kMaxCoord; m <= kMaxCoord; ++m) {
            for (int n = -kMaxCoord; n <= kMaxCoord; ++n) {
                if (m == 0 && n == 0)
                    continue;
                if (std::gcd(std::abs(m), std::abs(n)) != 1)
                    continue;
                double a = std::atan2(double(n), double(m));
                if (a < 0.0)
                    a += 2.0 * std::numbers::pi;
                v.push_back(Entry{a, std::hypot(double(m), double(n)), m, n});
            }
        }
        std::sort(v.begin(), v.end(),
                  [](const Entry &a, const Entry &b) { return a.angle < b.angle; });
        return v;
    }();
    return entries;
}

double maxRadius(const Box &box) {
    return std::max({std::hypot(box.x0, box.y0), std::hypot(box.x0, box.y1),
                     std::hypot(box.x1, box.y0), std::hypot(box.x1, box.y1)});
}

// The box's angular window around its centre direction.  False when the box
// is so close to the origin that no window can be trusted, in which case the
// caller scans the whole table.
bool angularWindow(const Box &box, double &centre, double &low, double &high) {
    const double cx = 0.5 * (box.x0 + box.x1);
    const double cy = 0.5 * (box.y0 + box.y1);
    if (std::hypot(cx, cy) <= 1e-9)
        return false;
    // A box that contains the origin sees the whole circle from the origin;
    // corner angles measured from the centre do not describe that window.
    if (box.x0 <= 0.0 && 0.0 <= box.x1)
        return false;
    centre = std::atan2(cy, cx);
    if (centre < 0.0)
        centre += 2.0 * std::numbers::pi;
    low = high = 0.0;
    const double xs[2] = {box.x0, box.x1};
    const double ys[2] = {box.y0, box.y1};
    for (double x : xs) {
        for (double y : ys) {
            if (std::hypot(x, y) <= 1e-12)
                return false;
            double a = std::atan2(y, x);
            if (a < 0.0)
                a += 2.0 * std::numbers::pi;
            double d = a - centre;
            while (d > std::numbers::pi)
                d -= 2.0 * std::numbers::pi;
            while (d < -std::numbers::pi)
                d += 2.0 * std::numbers::pi;
            low = std::min(low, d);
            high = std::max(high, d);
        }
    }
    return true;
}

template <typename F> void forAngleRange(double a0, double a1, F &&f) {
    const std::vector<Entry> &t = table();
    if (a0 >= a1)
        return;
    auto it = std::lower_bound(t.begin(), t.end(), a0,
                               [](const Entry &e, double a) { return e.angle < a; });
    for (; it != t.end() && it->angle <= a1; ++it)
        f(*it);
}

template <typename F> void forRayCandidates(const Box &box, F &&f) {
    const double rmax = maxRadius(box);
    if (!std::isfinite(rmax))
        return;
    double centre = 0.0, low = 0.0, high = 0.0;
    const bool windowed = angularWindow(box, centre, low, high);
    const double pad = 1e-12;
    auto consider = [&](const Entry &e) {
        if (e.norm > rmax + 1e-9)
            return;
        f(e);
    };
    if (!windowed) {
        for (const Entry &e : table())
            consider(e);
        return;
    }
    const double twoPi = 2.0 * std::numbers::pi;
    double a0 = centre + low - pad;
    double a1 = centre + high + pad;
    while (a0 < 0.0) {
        a0 += twoPi;
        a1 += twoPi;
    }
    while (a0 >= twoPi) {
        a0 -= twoPi;
        a1 -= twoPi;
    }
    if (a1 <= twoPi) {
        forAngleRange(a0, a1, consider);
    } else {
        forAngleRange(a0, twoPi, consider);
        forAngleRange(0.0, a1 - twoPi, consider);
    }
}

} // namespace

bool rayInterval(const Box &box, int m, int n, double &t0, double &t1) {
    t0 = 1.0;
    t1 = std::numeric_limits<double>::infinity();
    if (m == 0) {
        if (!(box.x0 <= 0.0 && 0.0 <= box.x1))
            return false;
    } else {
        double lo = double(box.x0) / double(m);
        double hi = double(box.x1) / double(m);
        if (lo > hi)
            std::swap(lo, hi);
        t0 = std::max(t0, lo);
        t1 = std::min(t1, hi);
        if (t0 > t1)
            return false;
    }
    if (n == 0) {
        if (!(box.y0 <= 0.0 && 0.0 <= box.y1))
            return false;
    } else {
        double lo = double(box.y0) / double(n);
        double hi = double(box.y1) / double(n);
        if (lo > hi)
            std::swap(lo, hi);
        t0 = std::max(t0, lo);
        t1 = std::min(t1, hi);
        if (t0 > t1)
            return false;
    }
    return true;
}

void raysThrough(const Box &box, std::vector<Ray> &out) {
    out.clear();
    forRayCandidates(box, [&](const Entry &e) {
        double t0 = 0.0, t1 = 0.0;
        if (rayInterval(box, e.m, e.n, t0, t1))
            out.push_back(Ray{e.m, e.n});
    });
}

bool boxExcludesGcdRays(const Box &box) {
    // The table cannot rule out a direction longer than kMaxRayNorm, so a
    // box that reaches beyond it must not be reported as ray-free.
    const double rmax = maxRadius(box);
    if (!std::isfinite(rmax) || rmax > double(kMaxRayNorm))
        return false;
    bool found = false;
    forRayCandidates(box, [&](const Entry &e) {
        if (found)
            return;
        double t0 = 0.0, t1 = 0.0;
        if (rayInterval(box, e.m, e.n, t0, t1))
            found = true;
    });
    return !found;
}

} // namespace rays
