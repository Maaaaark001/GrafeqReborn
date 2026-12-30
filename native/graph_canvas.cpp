#include "graph_canvas.h"

#include "gq_c.h"
#include "polar_scope.h"
#include "png_writer.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <windowsx.h>

namespace {

using namespace gu;

constexpr wchar_t kCanvasClass[] = L"GrafEqRebornCanvas";

double niceStep(double span) {
    if (!(span > 0.0) || !std::isfinite(span))
        return 1.0;
    const double raw = span / 10.0;
    const double mag = std::pow(10.0, std::floor(std::log10(raw)));
    const double n = raw / mag;
    const double f = n < 1.5 ? 1.0 : n < 3.0 ? 2.0 : n < 7.0 ? 5.0 : 10.0;
    return f * mag;
}

constexpr double kPi = 3.14159265358979323846;

// True when the span is wide enough to contain several distinct doubles at
// its own magnitude.  A span of one ULP makes every `x += step` a no-op.
bool spanUsable(double lo, double hi) {
    if (!std::isfinite(lo) || !std::isfinite(hi) || !(hi > lo))
        return false;
    const double scale = std::max(std::fabs(lo), std::fabs(hi));
    if (scale == 0.0)
        return true;
    const double ulp = std::nextafter(scale, std::numeric_limits<double>::infinity()) - scale;
    return (hi - lo) >= 16.0 * ulp;
}

struct PolarProjection {
    bool polar = false;
    double xmin = 0, xmax = 1, ymin = 0, ymax = 1;
    double rmin = 0, rmax = 10;
    double thetaStart = 0, thetaSpan = 360;
    bool partial = false;
};

PolarProjection computeProjection(const GraphDoc &doc, int width, int height) {
    PolarProjection p;
    if (!doc.polar || width <= 0 || height <= 0) {
        p.xmin = doc.xmin; p.xmax = doc.xmax;
        p.ymin = doc.ymin; p.ymax = doc.ymax;
        return p;
    }
    p.polar = true;
    p.rmax = polarRMax(doc);
    if (!(p.rmax > 0.0) || !std::isfinite(p.rmax))
        p.rmax = 10.0;
    p.rmin = polarRMin(doc, p.rmax);
    p.partial = polarThetaScope(doc, p.thetaStart, p.thetaSpan);
    if (p.thetaSpan < 1e-6)
        p.thetaSpan = 1e-6;
    double bx0 = 1e300, bx1 = -1e300, by0 = 1e300, by1 = -1e300;
    auto addAngle = [&](double deg) {
        const double a = deg * kPi / 180.0;
        const double x = p.rmax * std::cos(a);
        const double y = p.rmax * std::sin(a);
        bx0 = std::min(bx0, x); bx1 = std::max(bx1, x);
        by0 = std::min(by0, y); by1 = std::max(by1, y);
    };
    if (!p.partial || p.thetaSpan >= 360.0 - 1e-9) {
        bx0 = -p.rmax; bx1 = p.rmax;
        by0 = -p.rmax; by1 = p.rmax;
    } else {
        addAngle(p.thetaStart);
        addAngle(p.thetaStart + p.thetaSpan);
        double base = std::floor(p.thetaStart / 90.0) * 90.0;
        for (double a = base - 90.0; a <= p.thetaStart + p.thetaSpan + 90.0; a += 90.0) {
            if (a > p.thetaStart + 1e-9 && a < p.thetaStart + p.thetaSpan - 1e-9)
                addAngle(a);
        }
    }
    const double bw = std::max(bx1 - bx0, 1e-9);
    const double bh = std::max(by1 - by0, 1e-9);
    double scale = std::min(double(width) / bw, double(height) / bh);
    if (!(scale > 0.0) || !std::isfinite(scale))
        scale = 1.0;
    const double cx = (bx0 + bx1) * 0.5;
    const double cy = (by0 + by1) * 0.5;
    p.xmin = cx - double(width) * 0.5 / scale;
    p.xmax = cx + double(width) * 0.5 / scale;
    p.ymin = cy - double(height) * 0.5 / scale;
    p.ymax = cy + double(height) * 0.5 / scale;
    // Dragging translates the finished projection.  The scope (rmin/rmax and
    // theta) stays intact, so panning can never open a hole in the plot or
    // rotate/clip a wedge that the user did not explicitly ask for.
    const double panX = std::isfinite(doc.polarPanX)
                           ? std::clamp(doc.polarPanX, -100.0, 100.0) : 0.0;
    const double panY = std::isfinite(doc.polarPanY)
                           ? std::clamp(doc.polarPanY, -100.0, 100.0) : 0.0;
    const double spanX = p.xmax - p.xmin;
    const double spanY = p.ymax - p.ymin;
    p.xmin += panX * spanX;
    p.xmax += panX * spanX;
    p.ymin += panY * spanY;
    p.ymax += panY * spanY;
    return p;
}

int polarPx(double wx, const PolarProjection &p, int w) {
    return int(std::lround((wx - p.xmin) / (p.xmax - p.xmin) * double(w) - 0.5));
}

int polarPy(double wy, const PolarProjection &p, int h) {
    return int(std::lround((p.ymax - wy) / (p.ymax - p.ymin) * double(h) - 0.5));
}

int mapX(double x, double xmin, double xmax, int w) {
    return int(std::lround((x - xmin) / (xmax - xmin) * double(w - 1)));
}

int mapY(double y, double ymin, double ymax, int h) {
    return int(std::lround(double(h - 1) - (y - ymin) / (ymax - ymin) * double(h - 1)));
}

void fillBackground(unsigned char *bits, int w, int h, COLORREF color) {
    const unsigned char b = GetBValue(color);
    const unsigned char g = GetGValue(color);
    const unsigned char r = GetRValue(color);
    for (int i = 0; i < w * h; ++i) {
        bits[std::size_t(i) * 4 + 0] = b;
        bits[std::size_t(i) * 4 + 1] = g;
        bits[std::size_t(i) * 4 + 2] = r;
        bits[std::size_t(i) * 4 + 3] = 255;
    }
}

void drawGraph(HDC dc, int w, int h, const GraphDoc &doc,
               const std::vector<Layer> &layers, bool rendering) {
    if (w <= 0 || h <= 0)
        return;
    const double xmin = doc.xmin, xmax = doc.xmax;
    const double ymin = doc.ymin, ymax = doc.ymax;
    if (!(xmax > xmin) || !(ymax > ymin))
        return;
    const HPEN gridPen = CreatePen(PS_SOLID, 1, RGB(226, 229, 235));
    const HPEN axisPen = CreatePen(PS_SOLID, 1, RGB(35, 43, 55));
    const HPEN tickPen = CreatePen(PS_SOLID, 1, RGB(35, 43, 55));
    const HPEN oldPen = static_cast<HPEN>(SelectObject(dc, gridPen));
    const HBRUSH oldBrush = static_cast<HBRUSH>(SelectObject(dc, GetStockObject(NULL_BRUSH)));
    const HFONT oldFont = static_cast<HFONT>(SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT)));
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(35, 43, 55));
    const UINT oldAlign = SetTextAlign(dc, TA_CENTER | TA_TOP);
    const double sx = niceStep(xmax - xmin);
    const double sy = niceStep(ymax - ymin);
    // Grid/tick lines in index space.  `v += step` can stop advancing when
    // the view is centred on a huge coordinate and the span is only a few
    // ULPs wide; a fixed cap plus a no-progress check keeps the paint loop
    // finite (and the caller rejects such views, but old files may contain
    // them).
    auto forEachStep = [](double lo, double hi, double step, auto &&fn) {
        if (!(step > 0.0) || !(hi > lo) || !std::isfinite(step))
            return;
        double v = std::ceil(lo / step) * step;
        if (!std::isfinite(v))
            return;
        for (int i = 0; i < 4096; ++i) {
            if (!(v <= hi + step * 1e-6))
                break;
            if (v >= lo - step * 1e-6)
                fn(v);
            const double next = v + step;
            if (!(next > v))
                break;
            v = next;
        }
    };
    const bool axisXVisible = ymin <= 0.0 && ymax >= 0.0;
    const bool axisYVisible = xmin <= 0.0 && xmax >= 0.0;

    if (doc.polar) {
        // Polar view: the configured r/theta range is the viewport.  The
        // wedge's Cartesian bounding box is fitted into the canvas with
        // equal x/y scale (so circles stay circular and partial sectors fill
        // the window instead of being clipped out of a fixed x/y rectangle).
        const PolarProjection proj = computeProjection(doc, w, h);
        const double scopeR = proj.rmax;
        const double innerR = proj.rmin;
        auto mapPX = [&](double wx) { return polarPx(wx, proj, w); };
        auto mapPY = [&](double wy) { return polarPy(wy, proj, h); };
        const double rstep = niceStep(std::max(scopeR - innerR, 1e-9) * 2.0);
        std::vector<double> ringRadii;
        if (innerR > 1e-12)
            ringRadii.push_back(innerR);
        const double firstRing = std::ceil((innerR + 1e-12) / rstep) * rstep;
        for (double r = firstRing; r <= scopeR * 1.000001 && ringRadii.size() < 64;
             r += rstep) {
            if (r > innerR + rstep * 1e-6)
                ringRadii.push_back(r);
        }
        if (ringRadii.empty() || ringRadii.back() < scopeR * (1.0 - 1e-9)) {
            if (scopeR > innerR + 1e-12)
                ringRadii.push_back(scopeR);
        }
        const bool partialTheta = proj.partial && proj.thetaSpan < 360.0 - 1e-9;
        const double thetaStart = proj.thetaStart;
        const double thetaSpan = proj.thetaSpan;
        auto angleAllowed = [&](double deg) {
            return polarAngleAllowed(doc, deg);
        };
        if (doc.grid) {
            std::vector<POINT> ring;
            ring.reserve(361);
            for (double r : ringRadii) {
                ring.clear();
                const double a0 = partialTheta ? thetaStart : 0.0;
                const double a1 = partialTheta ? thetaStart + thetaSpan : 360.0;
                const int steps = partialTheta
                    ? std::max(2, int(std::ceil((a1 - a0) / 3.0)))
                    : 360;
                for (int i = 0; i <= steps; ++i) {
                    const double a = (a0 + (a1 - a0) * double(i) / double(steps)) *
                                     kPi / 180.0;
                    POINT pt;
                    pt.x = mapPX(r * std::cos(a));
                    pt.y = mapPY(r * std::sin(a));
                    ring.push_back(pt);
                }
                Polyline(dc, ring.data(), int(ring.size()));
            }
        }
        if (doc.axes || doc.grid) {
            SelectObject(dc, axisPen);
            auto drawRay = [&](double deg) {
                const double a = deg * kPi / 180.0;
                const int px = mapPX(scopeR * std::cos(a));
                const int py = mapPY(scopeR * std::sin(a));
                const int qx = mapPX(innerR * std::cos(a));
                const int qy = mapPY(innerR * std::sin(a));
                MoveToEx(dc, qx, qy, nullptr);
                LineTo(dc, px, py);
            };
            if (partialTheta) {
                drawRay(thetaStart);
                drawRay(thetaStart + thetaSpan);
                double base = std::ceil((thetaStart + 1e-9) / 30.0) * 30.0;
                for (double a = base; a < thetaStart + thetaSpan - 1e-9; a += 30.0) {
                    if (std::fabs(a - thetaStart) > 1e-6 &&
                        std::fabs(a - (thetaStart + thetaSpan)) > 1e-6)
                        drawRay(a);
                }
            } else {
                for (int deg = 0; deg < 360; deg += 30)
                    drawRay(double(deg));
            }
        }
        if (doc.ticks) {
            char label[64];
            SelectObject(dc, tickPen);
            const double tickAngle = angleAllowed(0.0)
                ? 0.0
                : thetaStart + thetaSpan * 0.5;
            const double ta = tickAngle * kPi / 180.0;
            const double pxPerUnit = double(w) / (proj.xmax - proj.xmin);
            for (double r : ringRadii) {
                const int px = mapPX(r * std::cos(ta));
                const int py = mapPY(r * std::sin(ta));
                const int dx = int(std::lround(-std::sin(ta) * 4.0));
                const int dy = int(std::lround(-std::cos(ta) * 4.0));
                if (!(pxPerUnit > 0.0))
                    continue;
                MoveToEx(dc, px - dx, py - dy, nullptr);
                LineTo(dc, px + dx, py + dy);
                std::snprintf(label, sizeof(label), "%.4g", r);
                SetTextAlign(dc, TA_LEFT | TA_TOP);
                TextOutA(dc, px + 4, py + 4, label, int(std::strlen(label)));
            }
            SetTextAlign(dc, TA_CENTER | TA_BOTTOM);
            for (int deg = 0; deg < 360; deg += 90) {
                if (!angleAllowed(double(deg)))
                    continue;
                const double a = double(deg) * kPi / 180.0;
                const int px = mapPX(0.82 * scopeR * std::cos(a));
                const int py = mapPY(0.82 * scopeR * std::sin(a));
                std::snprintf(label, sizeof(label), "%d", deg);
                TextOutA(dc, px, py, label, int(std::strlen(label)));
            }
            SetTextAlign(dc, TA_CENTER | TA_TOP);
        }
    } else if (doc.grid) {
        forEachStep(xmin, xmax, sx, [&](double x) {
            const int px = mapX(x, xmin, xmax, w);
            MoveToEx(dc, px, 0, nullptr);
            LineTo(dc, px, h);
        });
        forEachStep(ymin, ymax, sy, [&](double y) {
            const int py = mapY(y, ymin, ymax, h);
            MoveToEx(dc, 0, py, nullptr);
            LineTo(dc, w, py);
        });
    }
    if (!doc.polar && doc.axes) {
        SelectObject(dc, axisPen);
        if (axisYVisible) {
            const int px = mapX(0.0, xmin, xmax, w);
            MoveToEx(dc, px, 0, nullptr);
            LineTo(dc, px, h);
        }
        if (axisXVisible) {
            const int py = mapY(0.0, ymin, ymax, h);
            MoveToEx(dc, 0, py, nullptr);
            LineTo(dc, w, py);
        }
    }
    if (!doc.polar && doc.ticks) {
        char label[64];
        SelectObject(dc, tickPen);
        forEachStep(xmin, xmax, sx, [&](double x) {
            if (std::fabs(x) < sx * 1e-6)
                return;
            const int px = mapX(x, xmin, xmax, w);
            int py = axisXVisible ? mapY(0.0, ymin, ymax, h) : h - 1;
            MoveToEx(dc, px, py - 4, nullptr);
            LineTo(dc, px, py + 4);
            std::snprintf(label, sizeof(label), "%.4g", x);
            TextOutA(dc, px, axisXVisible ? py + 6 : py - 18,
                     label, int(std::strlen(label)));
        });
        SetTextAlign(dc, (axisYVisible ? TA_RIGHT : TA_LEFT) | TA_TOP);
        forEachStep(ymin, ymax, sy, [&](double y) {
            if (std::fabs(y) < sy * 1e-6)
                return;
            const int py = mapY(y, ymin, ymax, h);
            int px = axisYVisible ? mapX(0.0, xmin, xmax, w) : 0;
            MoveToEx(dc, px - 4, py, nullptr);
            LineTo(dc, px + 4, py);
            std::snprintf(label, sizeof(label), "%.4g", y);
            int labelY = py - 7;
            if (labelY < 1)
                labelY = 1;
            if (labelY > h - 14)
                labelY = h - 14;
            TextOutA(dc, axisYVisible ? px - 7 : 7, labelY,
                     label, int(std::strlen(label)));
        });
    }
    SetTextAlign(dc, oldAlign);

    (void)layers;
    (void)rendering;
    SelectObject(dc, oldPen);
    SelectObject(dc, oldBrush);
    SelectObject(dc, oldFont);
    DeleteObject(gridPen);
    DeleteObject(axisPen);
    DeleteObject(tickPen);
}

struct Dib {
    HDC dc = nullptr;
    HBITMAP bitmap = nullptr;
    HGDIOBJ old = nullptr;
    void *bits = nullptr;
    int width = 0, height = 0;
    HDC screen = nullptr;
};

// Off-screen DIB that needs no screen DC: CreateCompatibleDC(nullptr) and
// CreateDIBSection(nullptr, ...) both work without an interactive display,
// which is what makes export usable from a headless or disconnected session.
bool createOffscreenDib(int w, int h, Dib &d) {
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    d.dc = CreateCompatibleDC(nullptr);
    if (!d.dc)
        return false;
    d.bitmap = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &d.bits, nullptr, 0);
    if (!d.bitmap || !d.bits) {
        if (d.bitmap) DeleteObject(d.bitmap);
        DeleteDC(d.dc);
        d = Dib{};
        return false;
    }
    d.old = SelectObject(d.dc, d.bitmap);
    d.width = w;
    d.height = h;
    return true;
}

bool createDib(HDC screen, int w, int h, Dib &d) {
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    d.dc = CreateCompatibleDC(screen);
    if (!d.dc)
        return false;
    d.bitmap = CreateDIBSection(d.dc, &bi, DIB_RGB_COLORS, &d.bits, nullptr, 0);
    if (!d.bitmap || !d.bits) {
        if (d.bitmap) DeleteObject(d.bitmap);
        DeleteDC(d.dc);
        d = Dib{};
        return false;
    }
    d.old = SelectObject(d.dc, d.bitmap);
    d.width = w;
    d.height = h;
    d.screen = screen;
    return true;
}

void destroyDib(Dib &d) {
    if (d.dc) {
        if (d.old) SelectObject(d.dc, d.old);
        DeleteDC(d.dc);
    }
    if (d.bitmap)
        DeleteObject(d.bitmap);
    d = Dib{};
}

// coverageAlpha: the layer's alpha is a measured coverage fraction (the
// supersampled export), so every value between 1 and 255 paints, weighted.
// Without it the alpha is the renderer's verdict (255 proven, 105 undecided)
// and the preview keeps its hide-the-undecided behaviour.
void compositeLayers(Dib &d, const GraphDoc &doc, const std::vector<Layer> &layers,
                     bool coverageAlpha = false, bool transparent = false) {
    auto *bits = static_cast<unsigned char *>(d.bits);
    const bool clipPolar = doc.polar;
    const PolarProjection proj = computeProjection(doc, d.width, d.height);
    struct VisLayer {
        const Layer *layer;
        unsigned char r, g, b;
        // Styled alpha mask (P3-2): empty when the layer uses the classic
        // 1 px solid full-opacity look, otherwise width/dash/opacity applied.
        std::vector<unsigned char> styled;
    };
    std::vector<VisLayer> visible;
    visible.reserve(layers.size());
    for (const Layer &layer : layers) {
        if (!layer.visible || layer.width != d.width || layer.height != d.height)
            continue;
        VisLayer vl{&layer,
                    static_cast<unsigned char>(GetRValue(layer.color)),
                    static_cast<unsigned char>(GetGValue(layer.color)),
                    static_cast<unsigned char>(GetBValue(layer.color)),
                    {}};
        const int lineWidth = std::clamp(layer.lineWidth, 1, 8);
        const int opacity = std::clamp(layer.opacity, 0, 100);
        if (lineWidth > 1 || layer.dashed || opacity < 100) {
            const int w = d.width, h = d.height;
            std::vector<unsigned char> mask(std::size_t(w) * std::size_t(h), 0);
            for (int y = 0; y < h; ++y) {
                for (int x = 0; x < w; ++x) {
                    const std::size_t i = std::size_t(y) * std::size_t(w) + std::size_t(x);
                    unsigned char a = layer.rgba[i * 4 + 3];
                    if (a == 0)
                        continue;
                    if (layer.dashed && ((x + y) % 10) >= 6)
                        continue;
                    mask[i] = a;
                }
            }
            if (lineWidth > 1) {
                // Dilate the mask so a wider stroke stays a stroke: a painted
                // pixel spreads to its neighbours within the radius.
                const int radius = lineWidth / 2;
                std::vector<unsigned char> wide(mask.size(), 0);
                for (int y = 0; y < h; ++y) {
                    for (int x = 0; x < w; ++x) {
                        const std::size_t i = std::size_t(y) * std::size_t(w) + std::size_t(x);
                        if (mask[i] == 0)
                            continue;
                        const int y0 = std::max(0, y - radius);
                        const int y1 = std::min(h - 1, y + radius);
                        const int x0 = std::max(0, x - radius);
                        const int x1 = std::min(w - 1, x + radius);
                        for (int yy = y0; yy <= y1; ++yy)
                            for (int xx = x0; xx <= x1; ++xx) {
                                const std::size_t j = std::size_t(yy) * std::size_t(w) + std::size_t(xx);
                                if (wide[j] < mask[i])
                                    wide[j] = mask[i];
                            }
                    }
                }
                mask.swap(wide);
            }
            if (opacity < 100) {
                for (unsigned char &a : mask)
                    a = static_cast<unsigned char>(
                        (unsigned(a) * unsigned(opacity) + 50u) / 100u);
            }
            vl.styled = std::move(mask);
        }
        visible.push_back(std::move(vl));
    }
    // One pass over the frame: per-pixel accumulators live on the stack, so
    // the old five full-frame int buffers (1.34 GB of scratch at 8192^2) are
    // gone.  The accumulation order is unchanged, so the result is identical.
    const bool average = coverageAlpha || doc.blendColors;
    for (int y = 0; y < d.height; ++y) {
        for (int x = 0; x < d.width; ++x) {
            if (clipPolar) {
                const double wx = proj.xmin + (double(x) + 0.5) /
                    double(d.width) * (proj.xmax - proj.xmin);
                const double wy = proj.ymax - (double(y) + 0.5) /
                    double(d.height) * (proj.ymax - proj.ymin);
                if (!polarPointAllowed(doc, wx, wy))
                    continue;
            }
            const std::size_t index =
                std::size_t(y) * std::size_t(d.width) + std::size_t(x);
            unsigned char *p = bits + index * 4;
            unsigned int cover = 0, sumR = 0, sumG = 0, sumB = 0;
            for (const VisLayer &vl : visible) {
                const unsigned char raw = vl.layer->rgba[index * 4 + 3];
                const unsigned char a = vl.styled.empty() ? raw : vl.styled[index];
                if (a == 0)
                    continue;
                // The preview hides undecided pixels; the check must look at
                // the verdict, not at the paint weight, because the styled
                // mask scales that weight by the relation's opacity.
                const bool undecided =
                    vl.layer->state.size() > index
                        ? vl.layer->state[index] == 2
                        : raw != 255;
                if (!coverageAlpha && !doc.uncertain && undecided)
                    continue;
                if (average) {
                    const unsigned int wgt = a;
                    cover += wgt;
                    sumR += unsigned(vl.r) * wgt;
                    sumG += unsigned(vl.g) * wgt;
                    sumB += unsigned(vl.b) * wgt;
                } else if (a == 255) {
                    p[0] = vl.b;
                    p[1] = vl.g;
                    p[2] = vl.r;
                    p[3] = 255;
                } else if (transparent) {
                    // Keep the verdict alpha instead of blending it into a
                    // background: an undecided pixel stays semi-transparent.
                    p[0] = vl.b;
                    p[1] = vl.g;
                    p[2] = vl.r;
                    p[3] = a;
                } else {
                    const unsigned int wgt = a;
                    const unsigned int inv = 255u - wgt;
                    p[0] = static_cast<unsigned char>(
                        (unsigned(vl.b) * wgt + unsigned(p[0]) * inv + 127u) / 255u);
                    p[1] = static_cast<unsigned char>(
                        (unsigned(vl.g) * wgt + unsigned(p[1]) * inv + 127u) / 255u);
                    p[2] = static_cast<unsigned char>(
                        (unsigned(vl.r) * wgt + unsigned(p[2]) * inv + 127u) / 255u);
                    p[3] = 255;
                }
            }
            if (average && cover) {
                const unsigned int w = std::min(cover, 255u);
                const unsigned char avgB =
                    static_cast<unsigned char>(sumB / cover);
                const unsigned char avgG =
                    static_cast<unsigned char>(sumG / cover);
                const unsigned char avgR =
                    static_cast<unsigned char>(sumR / cover);
                if (transparent) {
                    p[0] = avgB;
                    p[1] = avgG;
                    p[2] = avgR;
                    p[3] = static_cast<unsigned char>(w);
                } else {
                    // Opaque output blends the measured coverage onto the
                    // background instead of stamping the full stroke colour
                    // at alpha 255, which discarded antialiasing and the
                    // relation's opacity.
                    const unsigned int inv = 255u - w;
                    p[0] = static_cast<unsigned char>(
                        (unsigned(avgB) * w + unsigned(p[0]) * inv + 127u) / 255u);
                    p[1] = static_cast<unsigned char>(
                        (unsigned(avgG) * w + unsigned(p[1]) * inv + 127u) / 255u);
                    p[2] = static_cast<unsigned char>(
                        (unsigned(avgR) * w + unsigned(p[2]) * inv + 127u) / 255u);
                    p[3] = 255;
                }
            }
        }
    }
}

void drawRenderingHint(HDC dc, int w, int h, bool rendering) {
    if (!rendering)
        return;
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(110, 120, 135));
    const char *text = "Rendering...";
    TextOutA(dc, w - 120, 12, text, int(std::strlen(text)));
}

} // namespace

bool viewBoxForCanvas(const GraphDoc &doc, int width, int height,
                      double &xmin, double &xmax, double &ymin, double &ymax) {
    if (width <= 0 || height <= 0)
        return false;
    const PolarProjection p = computeProjection(doc, width, height);
    if (!(p.xmax > p.xmin) || !(p.ymax > p.ymin))
        return false;
    xmin = p.xmin;
    xmax = p.xmax;
    ymin = p.ymin;
    ymax = p.ymax;
    return true;
}

bool registerGraphCanvasClass(HINSTANCE instance) {
    WNDCLASSW wc{};
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = GraphCanvas::wndProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32515));
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kCanvasClass;
    return RegisterClassW(&wc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
}

bool GraphCanvas::create(HWND parent, HINSTANCE instance, GraphDoc *document) {
    doc = document;
    hwnd = CreateWindowExW(0, kCanvasClass, L"", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
                           0, 0, 100, 100, parent, nullptr, instance, this);
    return hwnd != nullptr;
}

void GraphCanvas::setLayers(std::vector<Layer> &&newLayers) {
    layers = std::move(newLayers);
    layersHidden_ = false;
    rendering = false;
    invalidate();
}

void GraphCanvas::hideLayers() {
    if (layersHidden_)
        return;
    layersHidden_ = true;
    invalidate();
}

void GraphCanvas::revealLayers() {
    if (!layersHidden_)
        return;
    layersHidden_ = false;
    invalidate();
}

void GraphCanvas::setRendering(bool value) {
    rendering = value;
    invalidate();
}

void GraphCanvas::invalidate() {
    if (hwnd)
        InvalidateRect(hwnd, nullptr, FALSE);
}

void GraphCanvas::notifyViewChanged() {
    // Synchronous: the parent bumps the render generation and hides the old
    // layers immediately, so a wheel zoom, drag, resize or view edit never
    // composites pixels from the previous coordinate frame under the new
    // axes while waiting for the debounce.
    if (hwnd && GetParent(hwnd))
        SendMessageW(GetParent(hwnd), kMsgViewChanged, 0, 0);
}

void GraphCanvas::zoomAt(int px, int py, double factor) {
    if (!doc)
        return;
    RECT rc{};
    GetClientRect(hwnd, &rc);
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    if (w <= 1 || h <= 1)
        return;
    if (doc->polar) {
        if (!zoomPolarScope(*doc, factor))
            return;
        doc->modified = true;
        invalidate();
        notifyViewChanged();
        return;
    }
    const double fx = std::clamp(double(px) / double(w), 0.0, 1.0);
    const double fy = std::clamp(1.0 - double(py) / double(h), 0.0, 1.0);
    const double x = doc->xmin + fx * (doc->xmax - doc->xmin);
    const double y = doc->ymin + fy * (doc->ymax - doc->ymin);
    const double nxmin = x + (doc->xmin - x) * factor;
    const double nxmax = x + (doc->xmax - x) * factor;
    const double nymin = y + (doc->ymin - y) * factor;
    const double nymax = y + (doc->ymax - y) * factor;
    if (!std::isfinite(nxmin) || !std::isfinite(nxmax) ||
        !std::isfinite(nymin) || !std::isfinite(nymax) ||
        !spanUsable(nxmin, nxmax) || !spanUsable(nymin, nymax))
        return;
    const double spanX = nxmax - nxmin;
    const double spanY = nymax - nymin;
    if (!(spanX > 1e-8) || !(spanY > 1e-8) ||
        spanX > 1e9 || spanY > 1e9)
        return;
    doc->xmin = nxmin; doc->xmax = nxmax;
    doc->ymin = nymin; doc->ymax = nymax;
    doc->modified = true;
    invalidate();
    notifyViewChanged();
}

void GraphCanvas::paint() {
    if (!doc)
        return;
    PAINTSTRUCT ps{};
    HDC screen = BeginPaint(hwnd, &ps);
    RECT rc{};
    GetClientRect(hwnd, &rc);
    const int w = rc.right - rc.left;
    const int h = rc.bottom - rc.top;
    if (w <= 0 || h <= 0) {
        EndPaint(hwnd, &ps);
        return;
    }
    Dib d;
    if (createDib(screen, w, h, d)) {
        fillBackground(static_cast<unsigned char *>(d.bits), w, h, doc->background);
        drawGraph(d.dc, w, h, *doc, layers, rendering);
        if (!layersHidden_)
            compositeLayers(d, *doc, layers);
        drawRenderingHint(d.dc, w, h, rendering);
        BitBlt(screen, 0, 0, w, h, d.dc, 0, 0, SRCCOPY);
        destroyDib(d);
    }
    EndPaint(hwnd, &ps);
}

LRESULT CALLBACK GraphCanvas::wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto *cs = reinterpret_cast<CREATESTRUCTW *>(lp);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }
    auto *self = reinterpret_cast<GraphCanvas *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (!self)
        return DefWindowProcW(hwnd, msg, wp, lp);
    return self->handle(msg, wp, lp);
}

LRESULT GraphCanvas::handle(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        paint();
        return 0;
    case WM_SIZE:
        if (layers.empty())
            invalidate();
        else
            notifyViewChanged();
        return 0;
    case WM_LBUTTONDOWN:
        if (doc) {
            dragging_ = true;
            dragStart_ = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            dragLastX_ = dragStart_.x;
            dragLastY_ = dragStart_.y;
            dragXmin_ = doc->xmin; dragXmax_ = doc->xmax;
            dragYmin_ = doc->ymin; dragYmax_ = doc->ymax;
            dragPolar_ = doc->polar;
            notifyViewChanged();
            SetCapture(hwnd);
        }
        return 0;
    case WM_MOUSEMOVE: {
        if (!dragging_ && doc && cursorHook) {
            RECT rc{};
            GetClientRect(hwnd, &rc);
            const int w = std::max(1, int(rc.right - rc.left));
            const int h = std::max(1, int(rc.bottom - rc.top));
            const double fx = double(GET_X_LPARAM(lp)) / double(w);
            const double fy = double(GET_Y_LPARAM(lp)) / double(h);
            const int px = GET_X_LPARAM(lp);
            const int py = GET_Y_LPARAM(lp);
            if (doc->polar) {
                // The plot maps r*cos(theta), r*sin(theta) into the fitted
                // Cartesian box, so the pointer's polar coordinates are the
                // polar coordinates of that Cartesian point -- not a linear
                // interpolation between the configured theta/r limits.
                const PolarProjection proj = computeProjection(*doc, w, h);
                const double wx = proj.xmin + fx * (proj.xmax - proj.xmin);
                const double wy = proj.ymax - fy * (proj.ymax - proj.ymin);
                double theta = std::atan2(wy, wx) * 180.0 / kPi;
                if (theta < 0.0)
                    theta += 360.0;
                cursorHook(theta, std::hypot(wx, wy), px, py, true);
            } else {
                cursorHook(doc->xmin + fx * (doc->xmax - doc->xmin),
                           doc->ymax - fy * (doc->ymax - doc->ymin), px, py, true);
            }
            if (!tracking_) {
                TRACKMOUSEEVENT tme{};
                tme.cbSize = sizeof(tme);
                tme.dwFlags = TME_LEAVE;
                tme.hwndTrack = hwnd;
                TrackMouseEvent(&tme);
                tracking_ = true;
            }
        }
        if (dragging_ && doc) {
            RECT rc{};
            GetClientRect(hwnd, &rc);
            const int w = std::max(1, int(rc.right - rc.left));
            const int h = std::max(1, int(rc.bottom - rc.top));
            const int dx = GET_X_LPARAM(lp) - dragStart_.x;
            const int dy = GET_Y_LPARAM(lp) - dragStart_.y;
            const double spanX = dragXmax_ - dragXmin_;
            const double spanY = dragYmax_ - dragYmin_;
            const double shiftX = -double(dx) * spanX / w;
            const double shiftY = double(dy) * spanY / h;
            if (dragPolar_) {
                const int pdx = GET_X_LPARAM(lp) - dragLastX_;
                const int pdy = GET_Y_LPARAM(lp) - dragLastY_;
                dragLastX_ = GET_X_LPARAM(lp);
                dragLastY_ = GET_Y_LPARAM(lp);
                if (gu::panPolarView(*doc, double(pdx) / double(w),
                                     double(pdy) / double(h))) {
                    doc->modified = true;
                    invalidate();
                    notifyViewChanged();
                }
                return 0;
            }
            doc->xmin = dragXmin_ + shiftX;
            doc->xmax = dragXmax_ + shiftX;
            doc->ymin = dragYmin_ + shiftY;
            doc->ymax = dragYmax_ + shiftY;
            doc->modified = true;
            invalidate();
            notifyViewChanged();
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        tracking_ = false;
        if (cursorHook)
            cursorHook(0.0, 0.0, 0, 0, false);
        return 0;
    case WM_LBUTTONUP:
        if (dragging_) {
            dragging_ = false;
            ReleaseCapture();
            notifyViewChanged();
        }
        return 0;
    case WM_MOUSEWHEEL:
        if (doc) {
            POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ScreenToClient(hwnd, &pt);
            zoomAt(pt.x, pt.y, GET_WHEEL_DELTA_WPARAM(wp) > 0 ? 0.8 : 1.25);
        }
        return 0;
    case WM_SETCURSOR:
        SetCursor(LoadCursorW(nullptr, MAKEINTRESOURCEW(dragging_ ? 32646 : 32515)));
        return TRUE;
    default:
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

bool renderGraphBgra(const GraphDoc &doc, const RenderSettings &settings,
                     std::vector<unsigned char> &bgra, RenderError *error,
                     RenderSummary *summary) {
    const int width = settings.width;
    const int height = settings.height;
    if (width <= 0 || height <= 0) {
        if (error) error->set(GQ_ERR_INVALID_ARGUMENT, "Invalid image size");
        return false;
    }
    std::vector<Layer> layers;
    double vxmin = doc.xmin, vxmax = doc.xmax;
    double vymin = doc.ymin, vymax = doc.ymax;
    if (settings.useViewBox) {
        viewBoxForCanvas(doc, width, height, vxmin, vxmax, vymin, vymax);
    } else {
        if (!(settings.xmax > settings.xmin) || !(settings.ymax > settings.ymin)) {
            if (error) error->set(GQ_ERR_INVALID_ARGUMENT, "Invalid export range");
            return false;
        }
        vxmin = settings.xmin;
        vxmax = settings.xmax;
        vymin = settings.ymin;
        vymax = settings.ymax;
    }
    RenderSummary totals;
    for (const RelationItem &rel : doc.relations) {
        if (!rel.visible || rel.expression.empty())
            continue;
        Layer layer;
        layer.width = width;
        layer.height = height;
        layer.color = rel.color;
        layer.lineWidth = rel.lineWidth;
        layer.dashed = rel.dashed;
        layer.opacity = rel.opacity;
        layer.visible = rel.visible;
        layer.rgba.assign(std::size_t(width) * std::size_t(height) * 4, 0);
        char err[512] = {};
        char type[64] = {};
        GqStats stats{};
        stats.struct_size = int(sizeof(stats));
        const bool ok = settings.cancelled
            ? gq_render_ex_cancel(rel.expression.c_str(), vxmin, vxmax, vymin, vymax,
                                  width, height, settings.timeoutMs, settings.maxDepth,
                                  settings.antialias, settings.cancelled,
                                  settings.cancelUser,
                                  layer.rgba.data(), int(layer.rgba.size()),
                                  err, int(sizeof(err)), type, int(sizeof(type)), &stats)
            : gq_render_ex(rel.expression.c_str(), vxmin, vxmax, vymin, vymax,
                           width, height, settings.timeoutMs, settings.maxDepth,
                           settings.antialias,
                           layer.rgba.data(), int(layer.rgba.size()),
                           err, int(sizeof(err)), type, int(sizeof(type)), &stats);
        if (!ok) {
            if (error) {
                const int code = gq_last_error();
                error->set(code != GQ_OK ? code : GQ_ERR_RENDER,
                           err[0] ? std::string(err) : std::string("Render failed"));
            }
            return false;
        }
        if (settings.cancelled && stats.stop_reason == GQ_STOP_CANCELLED) {
            if (error) error->set(GQ_ERR_RENDER, "Export cancelled");
            return false;
        }
        layers.push_back(std::move(layer));
        totals.width = width;
        totals.height = height;
        totals.antialias = stats.antialias;
        totals.pixels_true += stats.pixels_true;
        totals.pixels_partial += stats.pixels_partial;
        totals.pixels_uncertain += stats.pixels_uncertain;
        totals.eval_count += stats.eval_count;
        totals.ms += stats.time_ms;
        if (stats.max_depth_reached > totals.max_depth_reached)
            totals.max_depth_reached = stats.max_depth_reached;
        if (!stats.complete)
            totals.complete = false;
        if (stats.timed_out)
            totals.timed_out = true;
        // Worst outcome wins: one timed-out layer makes the whole file a
        // promise it cannot keep.
        if (stats.timed_out)
            totals.stop_reason = GQ_STOP_TIMEOUT;
        else if (totals.stop_reason == GQ_STOP_UNKNOWN ||
                 (totals.stop_reason == GQ_STOP_FRONTIER_EXHAUSTED &&
                  stats.stop_reason != GQ_STOP_FRONTIER_EXHAUSTED))
            totals.stop_reason = stats.stop_reason;
    }
    totals.stop_text = gq_stop_reason_name(totals.stop_reason);
    totals.complete = totals.pixels_uncertain == 0 && !totals.timed_out;
    if (summary)
        *summary = totals;
    Dib d;
    if (!createOffscreenDib(width, height, d)) {
        if (error) error->set(GQ_ERR_RENDER, "Could not allocate image buffer");
        return false;
    }
    if (settings.transparentBackground) {
        std::fill_n(static_cast<unsigned char *>(d.bits),
                    std::size_t(width) * std::size_t(height) * 4, 0u);
        GraphDoc plain = doc;
        plain.grid = false;
        plain.axes = false;
        plain.ticks = false;
        drawGraph(d.dc, width, height, plain, layers, false);
        compositeLayers(d, doc, layers, true, true);
    } else {
        fillBackground(static_cast<unsigned char *>(d.bits), width, height, doc.background);
        drawGraph(d.dc, width, height, doc, layers, false);
        // GDI leaves the alpha byte of a 32bpp DIB at 0 on the pixels it draws
        // (grid, axes, ticks).  The opaque export promises an opaque image,
        // so the background pass is made opaque before the layers blend in.
        unsigned char *bits = static_cast<unsigned char *>(d.bits);
        const std::size_t pixels = std::size_t(width) * std::size_t(height);
        for (std::size_t i = 0; i < pixels; ++i)
            bits[i * 4 + 3] = 255;
        compositeLayers(d, doc, layers, true);
    }
    bgra.resize(std::size_t(width) * std::size_t(height) * 4);
    std::memcpy(bgra.data(), d.bits, bgra.size());
    destroyDib(d);
    return true;
}

bool exportGraphPng(const GraphDoc &doc, const RenderSettings &settings,
                    const std::string &path, RenderError *error,
                    RenderSummary *summary) {
    const int width = settings.width;
    const int height = settings.height;
    std::vector<unsigned char> bgra;
    if (!renderGraphBgra(doc, settings, bgra, error, summary))
        return false;
    std::vector<unsigned char> rgba(std::size_t(width) * std::size_t(height) * 4);
    for (int i = 0; i < width * height; ++i) {
        rgba[std::size_t(i) * 4 + 0] = bgra[std::size_t(i) * 4 + 2];
        rgba[std::size_t(i) * 4 + 1] = bgra[std::size_t(i) * 4 + 1];
        rgba[std::size_t(i) * 4 + 2] = bgra[std::size_t(i) * 4 + 0];
        rgba[std::size_t(i) * 4 + 3] = bgra[std::size_t(i) * 4 + 3];
    }
    // Provenance: the file records what it is a picture of and how much the
    // renderer actually proved, so an exported image can be checked later
    // without the document it came from.
    std::string source;
    for (const RelationItem &rel : doc.relations) {
        if (!rel.visible || rel.expression.empty())
            continue;
        if (!source.empty())
            source += "; ";
        source += rel.expression;
    }
    if (source.empty())
        source = "(empty)";
    std::string range;
    {
        char buf[320];
        double vxmin = doc.xmin, vxmax = doc.xmax;
        double vymin = doc.ymin, vymax = doc.ymax;
        if (settings.useViewBox) {
            viewBoxForCanvas(doc, width, height, vxmin, vxmax, vymin, vymax);
        } else {
            vxmin = settings.xmin;
            vxmax = settings.xmax;
            vymin = settings.ymin;
            vymax = settings.ymax;
        }
        std::snprintf(buf, sizeof(buf), "[%.17g, %.17g] x [%.17g, %.17g]",
                      vxmin, vxmax, vymin, vymax);
        range = buf;
    }
    std::string sizeText;
    {
        char buf[64];
        std::snprintf(buf, sizeof(buf), "%dx%d", width, height);
        sizeText = buf;
    }
    std::string comment = "unknown";
    if (summary) {
        char buf[320];
        std::snprintf(buf, sizeof(buf),
                      "depth=%d aa=%d complete=%d timed_out=%d stop=%s true=%d "
                      "partial=%d uncertain=%d evals=%llu ms=%.1f",
                      summary->max_depth_reached, summary->antialias,
                      summary->complete ? 1 : 0, summary->timed_out ? 1 : 0,
                      gq_stop_reason_name(summary->stop_reason),
                      summary->pixels_true, summary->pixels_partial,
                      summary->pixels_uncertain, summary->eval_count,
                      summary->ms);
        comment = buf;
    }
    const char *keys[] = {"Software", "Source", "Range", "Size", "Comment"};
    const char *values[] = {"GrafeqReborn", source.c_str(), range.c_str(),
                            sizeText.c_str(), comment.c_str()};
    const int pngResult = gq_write_png_meta(path.c_str(), rgba.data(), width, height,
                                            keys, values, 5);
    if (pngResult != GQ_PNG_OK) {
        if (error)
            error->set(GQ_ERR_IO, std::string("Could not write PNG (") +
                                   gq_png_result_name(pngResult) + ")");
        return false;
    }
    return true;
}

bool renderGraphBgra(const GraphDoc &doc, int width, int height, int timeoutMs,
                     std::vector<unsigned char> &bgra, RenderError *error) {
    RenderSettings settings;
    settings.useViewBox = true;
    settings.width = width;
    settings.height = height;
    settings.timeoutMs = timeoutMs;
    return renderGraphBgra(doc, settings, bgra, error);
}

bool exportGraphPng(const GraphDoc &doc, const std::string &path,
                    int width, int height, int timeoutMs, RenderError *error) {
    RenderSettings settings;
    settings.useViewBox = true;
    settings.width = width;
    settings.height = height;
    settings.timeoutMs = timeoutMs;
    return exportGraphPng(doc, settings, path, error);
}
