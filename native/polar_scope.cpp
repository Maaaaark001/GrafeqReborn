#include "polar_scope.h"

#include <algorithm>
#include <cmath>

namespace gu {

namespace {
constexpr double kPi = 3.14159265358979323846;
}

double polarAutoR(const GraphDoc &doc) {
    return std::min((doc.xmax - doc.xmin) * 0.5, (doc.ymax - doc.ymin) * 0.5);
}

double polarRMax(const GraphDoc &doc) {
    const double autoR = polarAutoR(doc);
    if (std::isfinite(doc.polarRMax) && doc.polarRMax > 0.0)
        return doc.polarRMax;
    return autoR;
}

double polarRMin(const GraphDoc &doc, double rmax) {
    double r = std::isfinite(doc.polarRMin) ? doc.polarRMin : 0.0;
    if (r < 0.0)
        r = 0.0;
    if (r > rmax)
        r = rmax;
    return r;
}

bool polarThetaScope(const GraphDoc &doc, double &start, double &span) {
    double lo = std::isfinite(doc.polarThetaMin) ? doc.polarThetaMin : 0.0;
    double hi = std::isfinite(doc.polarThetaMax) ? doc.polarThetaMax : 360.0;
    if (hi - lo >= 360.0 - 1e-9) {
        start = 0.0;
        span = 360.0;
        return false; // not partial
    }
    lo = std::fmod(lo, 360.0);
    if (lo < 0.0)
        lo += 360.0;
    double delta = std::fmod(hi - doc.polarThetaMin, 360.0);
    if (delta < 0.0)
        delta += 360.0;
    // Keep a full-circle default from becoming a zero-width sector due to
    // floating-point rounding on 360.
    if (delta < 1e-9 && std::fabs(hi - doc.polarThetaMin) > 1e-9)
        delta = 0.0;
    start = lo;
    span = delta;
    return true;
}

bool polarAngleAllowed(const GraphDoc &doc, double deg) {
    double start = 0.0, span = 360.0;
    if (!polarThetaScope(doc, start, span))
        return true;
    double d = std::fmod(deg - start, 360.0);
    if (d < 0.0)
        d += 360.0;
    return d <= span + 1e-9;
}

bool polarPointAllowed(const GraphDoc &doc, double wx, double wy) {
    const double rmax = polarRMax(doc);
    const double rmin = polarRMin(doc, rmax);
    const double r = std::hypot(wx, wy);
    if (r + 1e-12 < rmin || r - 1e-12 > rmax)
        return false;
    if (r <= 1e-15)
        return rmin <= 0.0;
    double deg = std::atan2(wy, wx) * 180.0 / kPi;
    if (deg < 0.0)
        deg += 360.0;
    return polarAngleAllowed(doc, deg);
}

bool zoomPolarScope(GraphDoc &doc, double factor) {
    if (!(factor > 0.0) || !std::isfinite(factor))
        return false;
    const double rmax0 = polarRMax(doc);
    const double rmin0 = polarRMin(doc, rmax0);
    if (!(rmax0 > 0.0) || !std::isfinite(rmax0))
        return false;
    const double rmin = rmin0 * factor;
    const double rmax = rmax0 * factor;
    if (!std::isfinite(rmin) || !std::isfinite(rmax) ||
        !(rmax > rmin) || rmax > 1e9)
        return false;
    if (rmax - rmin < 1e-8 * std::max(1.0, rmax))
        return false;
    double start = 0.0, span = 360.0;
    if (polarThetaScope(doc, start, span) && span < 360.0 - 1e-9) {
        const double half = std::clamp(span * 0.5 * factor, 0.01, 180.0);
        const double mid = start + span * 0.5;
        double tmin = mid - half;
        while (tmin < 0.0)
            tmin += 360.0;
        while (tmin >= 360.0)
            tmin -= 360.0;
        doc.polarThetaMin = tmin;
        doc.polarThetaMax = tmin + 2.0 * half;
    }
    doc.polarRMin = rmin;
    doc.polarRMax = rmax;
    return true;
}

bool panPolarView(GraphDoc &doc, double dxFraction, double dyFraction) {
    if (!std::isfinite(dxFraction) || !std::isfinite(dyFraction))
        return false;
    const double nx = std::clamp(doc.polarPanX - dxFraction, -100.0, 100.0);
    const double ny = std::clamp(doc.polarPanY + dyFraction, -100.0, 100.0);
    if (nx == doc.polarPanX && ny == doc.polarPanY)
        return false;
    doc.polarPanX = nx;
    doc.polarPanY = ny;
    return true;
}

} // namespace gu
