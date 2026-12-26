#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <string>
#include <utility>
#include <vector>

constexpr UINT kMsgRenderDone = WM_APP + 10;
constexpr UINT kMsgViewChanged = WM_APP + 20;
constexpr UINT kMsgExportDone = WM_APP + 30;
constexpr UINT kMsgPrintDone = WM_APP + 31;

struct RelationItem {
    std::string name;
    std::string expression;
    std::string type;
    std::string error;
    COLORREF color = RGB(229, 72, 77);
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
    std::vector<unsigned char> rgba; // RGB=0, A=0/105/255 mask
    COLORREF color = RGB(0, 0, 0);
    bool visible = true;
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
};

// A final notification carries authoritative counts and the stop reason but no
// pixels.  When it coalesces with the last progress frame for the same render,
// keep that frame's image instead of replacing it with an empty one; losing it
// leaves the canvas and status bar stuck on the previous refinement pass.
inline void coalesceRenderFrames(RenderOutput &older, RenderOutput &newer) {
    if (newer.layers.empty() && !older.layers.empty())
        newer.layers = std::move(older.layers);
}
