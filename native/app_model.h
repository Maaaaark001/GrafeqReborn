#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <string>
#include <utility>
#include <vector>

#include "gq_c.h"

constexpr UINT kMsgRenderDone = WM_APP + 10;
constexpr UINT kMsgViewChanged = WM_APP + 20;
constexpr UINT kMsgExportDone = WM_APP + 30;
constexpr UINT kMsgPrintDone = WM_APP + 31;
constexpr UINT kMsgCopyDone = WM_APP + 32;

struct RelationItem {
    std::string name;
    std::string expression;
    std::string type;
    std::string error;
    COLORREF color = RGB(229, 72, 77);
    // Per-relation styling (P3-2).  Defaults keep the classic look: a 1 px
    // solid stroke at full opacity.
    int lineWidth = 1;
    bool dashed = false;
    int opacity = 100;
    bool visible = true;
    bool valid = true;
};

struct GraphDoc {
    std::vector<RelationItem> relations;
    double xmin = -10.0, xmax = 10.0;
    double ymin = -8.0, ymax = 8.0;
    bool grid = true;
    bool polar = false;
    double polarRMin = 0.0;
    double polarRMax = 0.0; // 0 or negative means automatic (half the view)
    double polarThetaMin = 0.0; // degrees, 0 = +x, counter-clockwise
    double polarThetaMax = 360.0;
    // Translation of the polar projection, in fractions of the fitted
    // viewport.  This pans the picture; it never changes the r/theta scope.
    double polarPanX = 0.0;
    double polarPanY = 0.0;
    bool axes = true;
    bool ticks = true;
    bool uncertain = true;
    bool blendColors = false;
    // New documents use standard binding; a .gqs import or an older .gqjson
    // that says bindingNormal=false keeps the compatibility reading.
    bool bindingNormal = true;
    bool gpuPreview = true;
    COLORREF background = RGB(255, 255, 255);
    std::string path;
    bool modified = false;
};

struct Layer {
    int width = 0;
    int height = 0;
    // rgb is 0, alpha is the paint weight: 255 for a proven pixel, 105 for an
    // undecided one, and for an equality curve the measured edge coverage.
    std::vector<unsigned char> rgba;
    // The renderer's per-pixel verdict (0 false, 1 true, 2 undecided), when
    // the frame carried one.  The alpha above cannot stand in for it: a
    // proven curve edge pixel has partial coverage and would read as
    // uncertain.  Empty for a frame without a verdict channel.
    std::vector<unsigned char> state;
    COLORREF color = RGB(0, 0, 0);
    bool visible = true;
    // Per-relation styling copied from the relation (P3-2): stroke width in
    // pixels, dashed stroke and opacity percent.
    int lineWidth = 1;
    bool dashed = false;
    int opacity = 100;
};

struct RenderOutput {
    int generation = 0;
    int layerIndex = -1;
    bool preview = false;
    bool final = false;
    bool complete = false;
    bool timedOut = false;
    unsigned long long evalCount = 0;
    int width = 0;
    int height = 0;
    std::vector<Layer> layers;
    int truePixels = 0;
    int uncertainPixels = 0;
    int partialPixels = 0;
    // Why refinement stopped (GqStopReason): tells a leftover uncertain pixel
    // that genuinely straddles a boundary apart from one the renderer never
    // got to.
    int stopReason = 0;
    int maxDepthReached = 0;
    int antialias = 1;
    double ms = 0.0;
    std::string error;
    // Previous-frame reuse (P1-6): the expression this frame belongs to, the
    // view box it was rendered in and the leaves it ended on, so the next
    // frame of a contained view can start from them.
    std::string expression;
    double viewXMin = 0.0, viewXMax = 0.0, viewYMin = 0.0, viewYMax = 0.0;
    std::vector<GqPrevLeaf> leaves;
};

// A final notification carries authoritative counts and the stop reason but no
// pixels.  When it coalesces with the last progress frame for the same render,
// keep that frame's image instead of replacing it with an empty one; losing it
// leaves the canvas and status bar stuck on the previous refinement pass.
inline void coalesceRenderFrames(RenderOutput &older, RenderOutput &newer) {
    if (newer.layers.empty() && !older.layers.empty())
        newer.layers = std::move(older.layers);
}
