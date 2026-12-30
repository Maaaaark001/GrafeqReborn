#pragma once

#include "app_model.h"
#include "gq_c.h"

#include <functional>

class GraphCanvas {
public:
    HWND hwnd = nullptr;
    GraphDoc *doc = nullptr;
    std::vector<Layer> layers;
    bool rendering = false;
    // Reports the data coordinates under the pointer (inside = false when it
    // leaves), so the status strip can show a live readout.  The pixel column
    // and row are passed too, so the caller can look up the proof verdict of
    // that canvas pixel in the rendered layers.
    std::function<void(double x, double y, int px, int py, bool inside)> cursorHook;

    bool create(HWND parent, HINSTANCE instance, GraphDoc *document);
    void setLayers(std::vector<Layer> &&newLayers);
    // Hide previously rendered pixels immediately when the document view or
    // relation set changes, while retaining the buffers for startRender() to
    // reuse.  The old layers belong to the old coordinate frame and must not
    // be composited under the new axes during the render debounce.
    void hideLayers();
    void revealLayers();
    void setRendering(bool value);
    void invalidate();
    static LRESULT CALLBACK wndProc(HWND, UINT, WPARAM, LPARAM);

private:
    bool layersHidden_ = false;
    bool dragging_ = false;
    bool tracking_ = false;
    bool dragPolar_ = false;
    POINT dragStart_{};
    double dragXmin_ = 0, dragXmax_ = 0, dragYmin_ = 0, dragYmax_ = 0;
    int dragLastX_ = 0, dragLastY_ = 0;

    LRESULT handle(UINT, WPARAM, LPARAM);
    void paint();
    void zoomAt(int px, int py, double factor);
    void notifyViewChanged();
};

bool registerGraphCanvasClass(HINSTANCE instance);
// Why a render or export failed: `code` is a GqError value, so a caller can
// branch on the reason (gq_strerror() names it) instead of matching text;
// `message` is the sentence the renderer produced.
struct RenderError {
    int code = 0;
    std::string message;
    bool empty() const { return code == 0 && message.empty(); }
    void set(int value, std::string text) {
        code = value;
        message = std::move(text);
    }
};
// Explicit export/render settings: world box, pixel size, time budget and
// refinement depth (precision).  useViewBox keeps the document's current view
// (including the polar wedge fitting) instead of xmin..ymax verbatim.
struct RenderSettings {
    bool useViewBox = true;
    double xmin = -10.0, xmax = 10.0, ymin = -10.0, ymax = 10.0;
    int width = 1600;
    int height = 1200;
    int timeoutMs = 300000;
    int maxDepth = 16;
    // Supersampling factor for the exported image: 1 = one sample per output
    // pixel, 2..4 = render larger and box filter down, so an edge pixel gets a
    // measured coverage fraction (antialiased curve) instead of a binary
    // verdict.  The export engine is separate from the preview engine on
    // purpose: the preview trades exactness for latency, the export does not.
    int antialias = 2;
    // Leave the background (and the grid/axes/ticks) transparent in the
    // exported image: only the relation pixels carry alpha, so the PNG is
    // RGBA and can be dropped onto another page.
    bool transparentBackground = false;
    // Optional cancellation polled during a render (gq_render_ex_cancel).
    // The GUI export worker sets this so closing the window stops the render
    // instead of writing a half-finished PNG.
    GqCancelCallback cancelled = nullptr;
    void *cancelUser = nullptr;
};

// What an export actually achieved.  An exported PNG is only as trustworthy
// as these numbers: pixels_uncertain counts output pixels whose coverage the
// renderer could not decide (a boundary runs through them) and stop_reason
// says whether the render finished or merely ran out of budget.
struct RenderSummary {
    int width = 0;
    int height = 0;
    int antialias = 1;
    int pixels_true = 0;
    int pixels_partial = 0;
    int pixels_uncertain = 0;
    int max_depth_reached = 0;
    int stop_reason = 0;
    double ms = 0.0;
    unsigned long long eval_count = 0;
    std::string stop_text;
    bool complete = false;
    bool timed_out = false;
};

bool exportGraphPng(const GraphDoc &doc, const RenderSettings &settings,
                    const std::string &path, RenderError *error,
                    RenderSummary *summary = nullptr);
bool renderGraphBgra(const GraphDoc &doc, const RenderSettings &settings,
                     std::vector<unsigned char> &bgra, RenderError *error,
                     RenderSummary *summary = nullptr);
bool exportGraphPng(const GraphDoc &doc, const std::string &path,
                    int width, int height, int timeoutMs, RenderError *error);
bool renderGraphBgra(const GraphDoc &doc, int width, int height, int timeoutMs,
                     std::vector<unsigned char> &bgra, RenderError *error);
// World-coordinate box that the renderer must use for a canvas of this size.
// Cartesian views return doc.xmin..ymax directly; Polar views return the
// x/y box induced by fitting the current r/theta wedge into the canvas.
bool viewBoxForCanvas(const GraphDoc &doc, int width, int height,
                      double &xmin, double &xmax, double &ymin, double &ymax);
