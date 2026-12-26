// Headless regression test for the polar zoom: the scope must magnify about
// the pole, so a scope that starts at r = 0 keeps rmin = 0 and zooming in
// never opens a hole in the middle of the picture.  Wrapped theta wedges
// must scale about their true mid angle.
#include "polar_scope.h"

#include <cmath>
#include <cstdio>

static int checks = 0;
static int passed = 0;

static void check(bool cond, const char *name) {
    ++checks;
    if (cond) {
        ++passed;
        std::printf("ok    %s\n", name);
    } else {
        std::printf("FAIL  %s\n", name);
    }
}

static bool approx(double a, double b, double eps = 1e-9) {
    return std::fabs(a - b) <= eps * (1.0 + std::fabs(a) + std::fabs(b));
}

static GraphDoc baseDoc() {
    GraphDoc d;
    d.xmin = -10.0; d.xmax = 10.0;
    d.ymin = -8.0; d.ymax = 8.0;
    d.polar = true;
    d.polarRMin = 0.0;
    d.polarRMax = 0.0; // automatic: half the view
    d.polarThetaMin = 0.0;
    d.polarThetaMax = 360.0;
    return d;
}

int main() {
    GraphDoc d = baseDoc();
    check(approx(gu::polarRMax(d), 8.0), "automatic rmax is half the view");

    check(gu::zoomPolarScope(d, 0.5), "zoom in accepted");
    check(approx(d.polarRMin, 0.0), "zoom in keeps rmin at the origin");
    check(approx(d.polarRMax, 4.0), "zoom in halves rmax");

    check(gu::zoomPolarScope(d, 2.0), "zoom out accepted");
    check(approx(d.polarRMin, 0.0) && approx(d.polarRMax, 8.0),
          "zoom out restores the range");

    // An explicit annulus scales about the pole, so its hole scales with it.
    d = baseDoc();
    d.polarRMin = 2.0; d.polarRMax = 4.0;
    check(gu::zoomPolarScope(d, 0.5), "annulus zoom accepted");
    check(approx(d.polarRMin, 1.0) && approx(d.polarRMax, 2.0),
          "annulus scales both radii");

    // A full circle stays a full circle.
    d = baseDoc();
    gu::zoomPolarScope(d, 0.5);
    double start = 0.0, span = 0.0;
    check(!gu::polarThetaScope(d, start, span) && approx(span, 360.0),
          "full circle stays full after zoom");

    // Wrapped wedge 300..60 (span 120, mid 0) zoomed in by 0.5 must become
    // a 60-degree wedge still centred on 0, not on 180.
    d = baseDoc();
    d.polarRMin = 0.0; d.polarRMax = 4.0;
    d.polarThetaMin = 300.0; d.polarThetaMax = 60.0;
    check(gu::zoomPolarScope(d, 0.5), "wrapped wedge zoom accepted");
    check(gu::polarThetaScope(d, start, span), "wrapped wedge stays partial");
    check(approx(span, 60.0), "wrapped wedge halves its span");
    double mid = std::fmod(start + span * 0.5, 360.0);
    if (mid < 0.0) mid += 360.0;
    check(approx(mid, 0.0) || approx(mid, 360.0), "wrapped wedge keeps its mid angle");
    check(gu::polarAngleAllowed(d, 350.0) && gu::polarAngleAllowed(d, 10.0),
          "wrapped wedge still covers 350..10 degrees");
    check(!gu::polarAngleAllowed(d, 40.0),
          "wrapped wedge no longer covers 40 degrees");

    // Dragging pans the finished projection without touching the scope.  A
    // drag can never open an annulus hole or change the wedge angle.
    d = baseDoc();
    d.polarRMin = 1.0; d.polarRMax = 3.0;
    d.polarThetaMin = 30.0; d.polarThetaMax = 120.0;
    d.polarPanX = 0.25; d.polarPanY = -0.125;
    check(gu::panPolarView(d, 0.1, -0.2), "polar pan accepted");
    check(approx(d.polarPanX, 0.15) && approx(d.polarPanY, -0.325),
          "pan moves the view right/down by the drag fraction");
    check(approx(d.polarRMin, 1.0) && approx(d.polarRMax, 3.0) &&
          approx(d.polarThetaMin, 30.0) && approx(d.polarThetaMax, 120.0),
          "panning leaves r and theta scope unchanged");
    const double panX = d.polarPanX, panY = d.polarPanY;
    check(!gu::panPolarView(d, NAN, 0.0), "non-finite pan rejected");
    check(approx(d.polarPanX, panX) && approx(d.polarPanY, panY),
          "rejected pan leaves the document unchanged");
    check(gu::zoomPolarScope(d, 0.5), "zoom after pan accepted");
    check(approx(d.polarPanX, panX) && approx(d.polarPanY, panY),
          "zooming keeps the pan offset");

    // A zoom that cannot produce a usable scope leaves the document alone.
    d = baseDoc();
    d.polarRMin = 1.0; d.polarRMax = 2.0;
    GraphDoc before = d;
    check(!gu::zoomPolarScope(d, 0.0), "zero factor rejected");
    check(!gu::zoomPolarScope(d, NAN), "NaN factor rejected");
    check(!gu::zoomPolarScope(d, 1e12), "overflowing zoom rejected");
    check(approx(d.polarRMin, before.polarRMin) && approx(d.polarRMax, before.polarRMax),
          "rejected zoom leaves the scope unchanged");

    std::printf("%d/%d polar zoom checks passed\n", passed, checks);
    return passed == checks ? 0 : 1;
}
