#include "app_model.h"
#include "graph_canvas.h"
#include "gqs_export.h"
#include "gqs_import.h"
#include "mini_json.h"
#include "polar_scope.h"
#include "relation_utils.h"
#include "gq_c.h"
#include "payload.h"
#include "ui_theme.h"

#include "examples.hpp"

#include <commdlg.h>
#include <commctrl.h>
#include <shellapi.h>
#include <windowsx.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

enum : int {
    CMD_NEW = 1001, CMD_OPEN, CMD_SAVE, CMD_SAVEAS, CMD_EXPORT,
    CMD_IMPORTGQS, CMD_SAVEGQS, CMD_EXIT,
    CMD_ZOOMIN, CMD_ZOOMOUT, CMD_RESETVIEW, CMD_GRID, CMD_AXES, CMD_TICKS, CMD_UNCERTAIN,
    CMD_BG, CMD_PRINT, CMD_POLAR, CMD_POLARSCOPE, CMD_GPU, CMD_BINDING, CMD_ABOUT, CMD_PAGESETUP,
};

enum : int {
    IDC_REL_LIST = 2001, IDC_REL_EDIT, IDC_BTN_ADD, IDC_BTN_REMOVE, IDC_BTN_APPLY,
    IDC_CHK_VISIBLE, IDC_EXAMPLES, IDC_XMIN, IDC_XMAX, IDC_YMIN, IDC_YMAX,
    IDC_BTN_VIEW_APPLY, IDC_BTN_VIEW_RESET, IDC_CHK_GRID, IDC_CHK_AXES,
    IDC_CHK_TICKS, IDC_CHK_UNCERTAIN, IDC_QUALITY, IDC_STATUS,
};

enum : int {
    IDC_PS_RMIN = 3001, IDC_PS_RMAX, IDC_PS_TMIN, IDC_PS_TMAX,
};
enum : int { IDC_PG_MARGIN = 3101 };

constexpr wchar_t kPolarScopeClass[] = L"GrafEqRebornPolarScope";
constexpr wchar_t kPageSetupClass[] = L"GrafEqRebornPageSetup";

constexpr UINT_PTR kRenderTimer = 1;
constexpr wchar_t kMainClass[] = L"GrafEqRebornMain";
// Resource id of the application icon; mirrors IDI_APPICON in native/app.rc.
constexpr int kAppIconId = 101;
constexpr wchar_t kTitle[] = L"GrafeqReborn";

const COLORREF kPalette[] = {
    RGB(229, 72, 77), RGB(37, 99, 235), RGB(5, 150, 105), RGB(245, 158, 11),
    RGB(124, 58, 237), RGB(8, 145, 178), RGB(219, 39, 119), RGB(100, 116, 139),
};

struct AppState {
    HINSTANCE instance = nullptr;
    HWND hwnd = nullptr;
    HWND list = nullptr;
    HWND edit = nullptr;
    HWND status = nullptr;
    HWND quality = nullptr;
    HWND examples = nullptr;
    HWND xmin = nullptr, xmax = nullptr, ymin = nullptr, ymax = nullptr;
    HWND chkVisible = nullptr, chkGrid = nullptr, chkAxes = nullptr;
    HWND chkTicks = nullptr, chkUncertain = nullptr;
    HWND capRelations = nullptr, capExpression = nullptr, capExamples = nullptr;
    HWND capView = nullptr, capDisplay = nullptr, capQuality = nullptr;
    HWND lblXMin = nullptr, lblXMax = nullptr, lblYMin = nullptr, lblYMax = nullptr;
    int sidebarW = 0;
    int statusH = 0;
    bool compact = false;
    std::wstring statusText = L"Ready";
    std::wstring cursorText;   // live pointer readout, right side of the strip
    HBRUSH bgBrush = nullptr;    // sidebar surface, used by WM_CTLCOLOR*
    HBRUSH fieldBrush = nullptr; // edit / list surface
    HFONT font = nullptr;
    HACCEL accel = nullptr;
    GraphCanvas canvas;
    GraphDoc doc;
    int selected = 0;
    double qualityTarget = 99.9;
    double printMarginInches = 0.25;
    int exportTimeoutMs = 300000;
    // Interactive renders get a real budget; -1 meant "never stop" and a
    // hard relation could pin a core forever with the status stuck on
    // "Rendering...".  The progressive pass reports the timeout as a stop
    // reason instead of pretending it finished.
    int renderTimeoutMs = 4000;
    int generation = 0;
    std::atomic<int> liveGeneration{0};
    std::vector<int> layerUncertain;
    std::vector<int> layerTotal;
    std::vector<unsigned char> layerFinal;
    // GqStopReason of the last rigorous pass per layer, so the status bar can
    // say whether the leftovers are undecidable or merely unaffordable.
    std::vector<int> layerStop;
    std::vector<unsigned char> previewShowing;
    // A rigorous frame has been displayed for this layer: a late GPU preview
    // must not replace it.
    std::vector<unsigned char> rigorousShown;
    int pendingLayers = 0;
    bool exportInProgress = false;
    // The export and print jobs are joinable workers with cancellation flags.
    // Closing the window stops them instead of letting a detached thread write
    // half a PNG or talk to a printer after the process is already shutting down.
    std::thread exportThread;
    std::shared_ptr<std::atomic<bool>> exportCancel;
    std::thread printThread;
    std::shared_ptr<std::atomic<bool>> printCancel;
    HDC printDc = nullptr;
};

AppState g;

struct ExportDone {
    std::wstring path;
    std::string error;
    int errorCode = 0;
    RenderSummary summary;
    int requestedAA = 0;
};

struct PrintDone {
    std::vector<unsigned char> bgra;
    int imgW = 0;
    int imgH = 0;
    HDC dc = nullptr;
    int pageW = 0;
    int pageH = 0;
    int marginX = 0;
    int marginY = 0;
    std::string error;
    int errorCode = 0;
    RenderSummary summary;
    bool rendered = false;
};

std::wstring toWide(const std::string &s) {
    if (s.empty())
        return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
    std::wstring out(std::size_t(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), out.data(), n);
    return out;
}

std::string toUtf8(const std::wstring &s) {
    if (s.empty())
        return {};
    const int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), int(s.size()),
                                      nullptr, 0, nullptr, nullptr);
    std::string out(std::size_t(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.data(), int(s.size()), out.data(), n,
                        nullptr, nullptr);
    return out;
}

std::string windowText(HWND hwnd) {
    const int n = GetWindowTextLengthW(hwnd);
    std::wstring w(std::size_t(n + 1), L'\0');
    GetWindowTextW(hwnd, w.data(), n + 1);
    w.resize(std::size_t(n));
    return toUtf8(w);
}

void setWindowText(HWND hwnd, const std::string &text) {
    SetWindowTextW(hwnd, toWide(text).c_str());
}

std::string trim(std::string s) {
    std::size_t a = 0, b = s.size();
    while (a < b && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n'))
        ++a;
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' ||
                     s[b - 1] == '\r' || s[b - 1] == '\n'))
        --b;
    return s.substr(a, b - a);
}

std::filesystem::path pathFromUtf8(const std::string &s) {
    return std::filesystem::path(
        std::u8string(reinterpret_cast<const char8_t *>(s.data()), s.size()));
}

std::string readFileUtf8(const std::string &path) {
    std::ifstream f(pathFromUtf8(path), std::ios::binary);
    if (!f)
        return {};
    std::ostringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

bool writeFileUtf8(const std::string &path, const std::string &data) {
    std::ofstream f(pathFromUtf8(path), std::ios::binary);
    if (!f)
        return false;
    f.write(data.data(), std::streamsize(data.size()));
    return bool(f);
}

COLORREF parseColor(const std::string &s, COLORREF fallback) {
    unsigned r = 0, g = 0, b = 0;
    if (std::sscanf(s.c_str(), "#%02x%02x%02x", &r, &g, &b) == 3)
        return RGB(r, g, b);
    return fallback;
}

std::string colorHex(COLORREF c) {
    char buf[16];
    std::snprintf(buf, sizeof(buf), "#%02x%02x%02x",
                  unsigned(GetRValue(c)), unsigned(GetGValue(c)), unsigned(GetBValue(c)));
    return buf;
}

void setStatus(const std::wstring &text) {
    g.statusText = text;
    if (g.hwnd) {
        RECT cr;
        GetClientRect(g.hwnd, &cr);
        RECT strip{0, cr.bottom - g.statusH, cr.right, cr.bottom};
        InvalidateRect(g.hwnd, &strip, FALSE);
    }
}

void updateTitle() {
    std::string name = g.doc.path.empty() ? "Untitled" : g.doc.path;
    const std::size_t slash = name.find_last_of("\\/");
    if (slash != std::string::npos)
        name = name.substr(slash + 1);
    std::string title = name + (g.doc.modified ? " *" : "") + " - GrafeqReborn";
    SetWindowTextW(g.hwnd, toWide(title).c_str());
}

void syncList() {
    SendMessageW(g.list, LB_RESETCONTENT, 0, 0);
    for (std::size_t i = 0; i < g.doc.relations.size(); ++i) {
        const RelationItem &rel = g.doc.relations[i];
        std::string text = (rel.visible ? "[on] " : "[off] ") + rel.expression;
        SendMessageW(g.list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(toWide(text).c_str()));
        SendMessageW(g.list, LB_SETITEMDATA, WPARAM(i), LPARAM(i));
    }
    if (g.selected < 0 || g.selected >= int(g.doc.relations.size()))
        g.selected = g.doc.relations.empty() ? -1 : 0;
    SendMessageW(g.list, LB_SETCURSEL, WPARAM(g.selected), 0);
    if (g.selected >= 0) {
        const RelationItem &rel = g.doc.relations[std::size_t(g.selected)];
        setWindowText(g.edit, rel.expression);
        SendMessageW(g.chkVisible, BM_SETCHECK,
                     rel.visible ? BST_CHECKED : BST_UNCHECKED, 0);
    } else {
        setWindowText(g.edit, "");
    }
}

void updateViewControls() {
    wchar_t buf[64];
    if (g.doc.polar) {
        // Show the effective polar parameter range rather than the Cartesian
        // viewport.  A zero rmax means "automatic", and a wrapped theta
        // interval is presented as an increasing pair of angles.
        const double rmax = gu::polarRMax(g.doc);
        const double rmin = gu::polarRMin(g.doc, rmax);
        double thetaLo = 0.0, thetaHi = 360.0;
        double start = 0.0, span = 360.0;
        if (gu::polarThetaScope(g.doc, start, span)) {
            thetaLo = start;
            thetaHi = start + span;
        }
        std::swprintf(buf, 64, L"%.8g", rmin); SetWindowTextW(g.xmin, buf);
        std::swprintf(buf, 64, L"%.8g", rmax); SetWindowTextW(g.xmax, buf);
        std::swprintf(buf, 64, L"%.8g", thetaLo); SetWindowTextW(g.ymin, buf);
        std::swprintf(buf, 64, L"%.8g", thetaHi); SetWindowTextW(g.ymax, buf);
        SetWindowTextW(g.capView, L"Polar range (r, θ°)");
        SetWindowTextW(g.lblXMin, L"r min");
        SetWindowTextW(g.lblXMax, L"r max");
        SetWindowTextW(g.lblYMin, L"θ min");
        SetWindowTextW(g.lblYMax, L"θ max");
    } else {
        std::swprintf(buf, 64, L"%.8g", g.doc.xmin); SetWindowTextW(g.xmin, buf);
        std::swprintf(buf, 64, L"%.8g", g.doc.xmax); SetWindowTextW(g.xmax, buf);
        std::swprintf(buf, 64, L"%.8g", g.doc.ymin); SetWindowTextW(g.ymin, buf);
        std::swprintf(buf, 64, L"%.8g", g.doc.ymax); SetWindowTextW(g.ymax, buf);
        SetWindowTextW(g.capView, L"View range");
        SetWindowTextW(g.lblXMin, L"x min");
        SetWindowTextW(g.lblXMax, L"x max");
        SetWindowTextW(g.lblYMin, L"y min");
        SetWindowTextW(g.lblYMax, L"y max");
    }
    SendMessageW(g.chkGrid, BM_SETCHECK, g.doc.grid ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(g.chkAxes, BM_SETCHECK, g.doc.axes ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(g.chkTicks, BM_SETCHECK, g.doc.ticks ? BST_CHECKED : BST_UNCHECKED, 0);
    SendMessageW(g.chkUncertain, BM_SETCHECK,
                 g.doc.uncertain ? BST_CHECKED : BST_UNCHECKED, 0);
}

void checkMenuState() {
    HMENU menu = GetMenu(g.hwnd);
    if (!menu)
        return;
    CheckMenuItem(menu, CMD_GRID, MF_BYCOMMAND | (g.doc.grid ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(menu, CMD_POLAR, MF_BYCOMMAND | (g.doc.polar ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(menu, CMD_AXES, MF_BYCOMMAND | (g.doc.axes ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(menu, CMD_TICKS, MF_BYCOMMAND | (g.doc.ticks ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(menu, CMD_UNCERTAIN,
                  MF_BYCOMMAND | (g.doc.uncertain ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(menu, CMD_GPU,
                  MF_BYCOMMAND | (g.doc.gpuPreview ? MF_CHECKED : MF_UNCHECKED));
    CheckMenuItem(menu, CMD_BINDING,
                  MF_BYCOMMAND | (g.doc.bindingNormal ? MF_CHECKED : MF_UNCHECKED));
}

void updateAllControls() {
    syncList();
    updateViewControls();
    checkMenuState();
    updateTitle();
}

void scheduleRender();

struct ProgressJob {
    HWND hwnd = nullptr;
    int generation = 0;
    int layerIndex = 0;
    int width = 0, height = 0;
    double target = 99.9;
    int timeoutMs = 4000;
    RelationItem rel;
    GraphDoc doc;
};

struct GpuPreviewBatch {
    HWND hwnd = nullptr;
    int generation = 0;
    int width = 0, height = 0;
    double xmin = 0.0, xmax = 0.0, ymin = 0.0, ymax = 0.0;
    struct Item {
        int layerIndex = 0;
        std::string expression;
        COLORREF color = RGB(0, 0, 0);
    };
    std::vector<Item> items;
};

// ---- render job queue ----
// One serial worker owns every render.  The old code detached one thread per
// relation per view change: a drag could leave dozens of threads, each holding
// a full RGBA frame, and a thread could still be running after its window was
// destroyed.  Jobs now sit in a generation-stamped FIFO; a job whose
// generation is stale is dropped without running, and the worker is joined
// before the process tears down the interval-arithmetic state.
struct RenderTask {
    bool gpu = false;
    std::shared_ptr<ProgressJob> cpu;
    std::shared_ptr<GpuPreviewBatch> gpuBatch;
};

std::mutex taskMutex;
std::condition_variable taskCv;
std::deque<RenderTask> tasks;
std::thread worker;
bool workerStarted = false;
// Read from the render/cancel threads and written by the UI thread; an
// atomic avoids a data race on the shutdown flag.
std::atomic<bool> workerStop{false};

// GPU previews run on their own worker.  They used to sit in the same FIFO
// ahead of the rigorous jobs, so enabling the preview delayed the exact
// render by its whole duration and could never overlap it.
std::mutex previewMutex;
std::condition_variable previewCv;
std::deque<RenderTask> previewTasks;
std::thread previewWorker;
bool previewWorkerStarted = false;
std::atomic<bool> previewWorkerStop{false};

// Progress frames are coalesced per (generation, layer): only the newest
// frame is kept, and one posted notification drains the mailbox.  A 4K
// progressive render used to post a full RGBA copy per quadtree level per
// relation, all of which sat in the message queue.
struct FrameKey {
    int generation = 0;
    int layer = 0;
    bool preview = false;
    bool operator<(const FrameKey &o) const {
        if (generation != o.generation) return generation < o.generation;
        if (layer != o.layer) return layer < o.layer;
        return preview < o.preview;
    }
};
std::mutex frameMutex;
std::map<FrameKey, RenderOutput *> pendingFrames;
bool framePosted = false;

void queueFrame(HWND hwnd, RenderOutput *out) {
    {
        std::lock_guard<std::mutex> lk(frameMutex);
        FrameKey key{out->generation, out->layerIndex, out->preview};
        auto it = pendingFrames.find(key);
        if (it != pendingFrames.end()) {
            coalesceRenderFrames(*it->second, *out);
            delete it->second;
            it->second = out;
        } else {
            pendingFrames.emplace(key, out);
        }
        if (framePosted)
            return;
        framePosted = true;
    }
    if (!IsWindow(hwnd) || !PostMessageW(hwnd, kMsgRenderDone, 0, 0)) {
        std::lock_guard<std::mutex> lk(frameMutex);
        framePosted = false;
    }
}

void drainFrames();
void handleRenderOutput(RenderOutput *out);
void renderWorkerLoop();
void previewWorkerLoop();

void gpuPreviewThread(GpuPreviewBatch *batch) {
    for (const GpuPreviewBatch::Item &item : batch->items) {
        if (g.liveGeneration.load() != batch->generation)
            break;
        const size_t count = size_t(batch->width) * size_t(batch->height);
        std::vector<unsigned char> state(count, 0);
        char err[512] = {};
        GqGpuPreviewStats stats{};
        if (!gq_gpu_preview(item.expression.c_str(),
                            batch->xmin, batch->xmax, batch->ymin, batch->ymax,
                            batch->width, batch->height,
                            state.data(), int(state.size()),
                            err, int(sizeof(err)), &stats))
            continue;
        auto *out = new RenderOutput;
        out->generation = batch->generation;
        out->layerIndex = item.layerIndex;
        out->preview = true;
        out->width = batch->width;
        out->height = batch->height;
        out->truePixels = stats.pixels_true;
        out->uncertainPixels = stats.pixels_uncertain;
        out->ms = stats.total_ms;
        Layer layer;
        layer.width = batch->width;
        layer.height = batch->height;
        layer.color = item.color;
        layer.visible = true;
        layer.rgba.assign(count * 4, 0);
        for (size_t i = 0; i < count; ++i) {
            const unsigned char s = state[i];
            layer.rgba[i * 4 + 3] = s == 1 ? 255 : (s == 2 ? 105 : 0);
        }
        out->layers.push_back(std::move(layer));
        if (!IsWindow(batch->hwnd)) {
            delete out;
            break;
        }
        queueFrame(batch->hwnd, out);
    }
    // The batch is owned by the shared_ptr in RenderTask; the old detached
    // thread owned it and deleted it here, which would double-free now.
}

int progressiveCallback(const unsigned char *rgba, int width, int height,
                        const GqStats *stats, void *user) {
    auto *job = static_cast<ProgressJob *>(user);
    if (!job || !rgba || !stats)
        return 0;
    if (g.liveGeneration.load() != job->generation)
        return 0;
    auto *out = new RenderOutput;
    out->generation = job->generation;
    out->layerIndex = job->layerIndex;
    out->width = width;
    out->height = height;
    out->truePixels = stats->pixels_true;
    out->uncertainPixels = stats->pixels_uncertain;
    out->partialPixels = stats->pixels_partial;
    out->stopReason = stats->stop_reason;
    out->maxDepthReached = stats->max_depth_reached;
    out->antialias = stats->antialias;
    out->ms = stats->time_ms;
    out->complete = stats->complete != 0;
    out->timedOut = stats->timed_out != 0;
    out->evalCount = stats->eval_count;
    Layer layer;
    layer.width = width;
    layer.height = height;
    layer.color = job->rel.color;
    layer.visible = true;
    const std::size_t bytes = std::size_t(width) * std::size_t(height) * 4;
    layer.rgba.assign(rgba, rgba + bytes);
    out->layers.push_back(std::move(layer));
    if (!IsWindow(job->hwnd)) {
        delete out;
        return 0;
    }
    queueFrame(job->hwnd, out);
    return 1;
}

void postRenderFinal(ProgressJob *job, const GqStats &stats, const std::string &error) {
    auto *out = new RenderOutput;
    out->generation = job->generation;
    out->layerIndex = job->layerIndex;
    out->final = true;
    out->width = job->width;
    out->height = job->height;
    out->truePixels = stats.pixels_true;
    out->uncertainPixels = stats.pixels_uncertain;
    out->partialPixels = stats.pixels_partial;
    out->stopReason = stats.stop_reason;
    out->maxDepthReached = stats.max_depth_reached;
    out->antialias = stats.antialias;
    out->ms = stats.time_ms;
    out->complete = stats.complete != 0;
    out->timedOut = stats.timed_out != 0;
    out->evalCount = stats.eval_count;
    out->error = error;
    if (!IsWindow(job->hwnd))
        delete out;
    else
        queueFrame(job->hwnd, out);
}

void startRender() {
    if (!g.canvas.hwnd)
        return;
    RECT rc{};
    GetClientRect(g.canvas.hwnd, &rc);
    const int width = rc.right - rc.left;
    const int height = rc.bottom - rc.top;
    if (width < 2 || height < 2)
        return;
    const int gen = ++g.generation;
    g.liveGeneration.store(gen);
    g.canvas.setRendering(true);
    setStatus(L"Rendering...");

    std::vector<int> visible;
    for (int i = 0; i < int(g.doc.relations.size()); ++i) {
        const RelationItem &rel = g.doc.relations[std::size_t(i)];
        if (rel.visible && rel.valid && !rel.expression.empty())
            visible.push_back(i);
    }
    // Reuse the layer buffers across renders (pan, zoom, a new preview pass).
    // Reallocating and copying a full RGBA image per relation on every mouse
    // event was a large part of the pan/zoom stutter.
    bool reuse = g.canvas.layers.size() == visible.size();
    if (reuse) {
        for (std::size_t slot = 0; slot < visible.size(); ++slot) {
            const Layer &layer = g.canvas.layers[slot];
            if (layer.width != width || layer.height != height ||
                layer.rgba.size() != std::size_t(width) * std::size_t(height) * 4 ||
                layer.color != g.doc.relations[std::size_t(visible[slot])].color) {
                reuse = false;
                break;
            }
        }
    }
    if (reuse) {
        for (Layer &layer : g.canvas.layers)
            std::fill(layer.rgba.begin(), layer.rgba.end(), 0);
        g.canvas.invalidate();
    } else {
        std::vector<Layer> initial;
        initial.reserve(visible.size());
        for (int index : visible) {
            Layer layer;
            layer.width = width;
            layer.height = height;
            layer.color = g.doc.relations[std::size_t(index)].color;
            layer.visible = true;
            layer.rgba.assign(std::size_t(width) * std::size_t(height) * 4, 0);
            initial.push_back(std::move(layer));
        }
        g.canvas.setLayers(std::move(initial));
    }
    g.previewShowing.assign(g.canvas.layers.size(), 0);
    g.rigorousShown.assign(g.canvas.layers.size(), 0);
    g.canvas.setRendering(true);
    g.layerUncertain.assign(visible.size(), width * height);
    g.layerTotal.assign(visible.size(), width * height);
    g.layerFinal.assign(visible.size(), 0);
    g.layerStop.assign(visible.size(), 0);
    g.pendingLayers = int(visible.size());
    if (visible.empty()) {
        g.canvas.setRendering(false);
        setStatus(L"No visible relations");
        return;
    }
    {
        std::vector<RenderTask> batch;
        batch.reserve(visible.size());
        for (std::size_t slot = 0; slot < visible.size(); ++slot) {
            auto job = std::make_shared<ProgressJob>();
            job->hwnd = g.hwnd;
            job->generation = gen;
            job->layerIndex = int(slot);
            job->width = width;
            job->height = height;
            job->target = g.qualityTarget;
            job->timeoutMs = g.renderTimeoutMs;
            job->rel = g.doc.relations[std::size_t(visible[slot])];
            job->doc = g.doc;
            RenderTask task;
            task.cpu = std::move(job);
            batch.push_back(std::move(task));
        }
        {
            std::lock_guard<std::mutex> lk(taskMutex);
            for (auto &task : batch)
                tasks.push_back(std::move(task));
        }
        if (!workerStarted) {
            workerStarted = true;
            workerStop = false;
            worker = std::thread(renderWorkerLoop);
        }
        taskCv.notify_all();
    }
    if (g.doc.gpuPreview) {
        auto gpu = std::make_shared<GpuPreviewBatch>();
        gpu->hwnd = g.hwnd;
        gpu->generation = gen;
        gpu->width = width;
        gpu->height = height;
        viewBoxForCanvas(g.doc, width, height,
                         gpu->xmin, gpu->xmax, gpu->ymin, gpu->ymax);
        for (std::size_t slot = 0; slot < visible.size(); ++slot) {
            GpuPreviewBatch::Item item;
            item.layerIndex = int(slot);
            item.expression = g.doc.relations[std::size_t(visible[slot])].expression;
            item.color = g.doc.relations[std::size_t(visible[slot])].color;
            gpu->items.push_back(std::move(item));
        }
        RenderTask task;
        task.gpu = true;
        task.gpuBatch = std::move(gpu);
        {
            std::lock_guard<std::mutex> lk(previewMutex);
            // Previews for superseded renders are useless; drop them so the
            // fresh batch starts immediately.
            previewTasks.clear();
            previewTasks.push_back(std::move(task));
        }
        if (!previewWorkerStarted) {
            previewWorkerStarted = true;
            previewWorkerStop = false;
            previewWorker = std::thread(previewWorkerLoop);
        }
        previewCv.notify_all();
    }
}

void runCpuTask(ProgressJob &job) {
    if (g.liveGeneration.load() != job.generation)
        return;
    char err[512] = {};
    char type[64] = {};
    GqStats stats{};
    stats.struct_size = int(sizeof(stats));
    double vxmin = job.doc.xmin, vxmax = job.doc.xmax;
    double vymin = job.doc.ymin, vymax = job.doc.ymax;
    viewBoxForCanvas(job.doc, job.width, job.height,
                     vxmin, vxmax, vymin, vymax);
    const int ok = gq_render_progressive_cancel(
        job.rel.expression.c_str(), vxmin, vxmax,
        vymin, vymax, job.width, job.height,
        job.timeoutMs, job.target, progressiveCallback, &job,
        [](void *u) {
            auto *j = static_cast<ProgressJob *>(u);
            return (j && (g.liveGeneration.load() != j->generation ||
                          workerStop)) ? 1 : 0;
        },
        &job,
        nullptr, 0, err, int(sizeof(err)), type, int(sizeof(type)), &stats);
    std::string reason;
    if (!ok) {
        reason = err;
        const int code = gq_last_error();
        if (code != GQ_OK)
            reason += " [" + std::string(gq_strerror(code)) + "]";
    }
    postRenderFinal(&job, stats, reason);
}

void renderWorkerLoop() {
    for (;;) {
        RenderTask task;
        {
            std::unique_lock<std::mutex> lk(taskMutex);
            taskCv.wait(lk, [] { return workerStop || !tasks.empty(); });
            if (workerStop)
                return;
            if (tasks.empty())
                continue;
            task = std::move(tasks.front());
            tasks.pop_front();
        }
        if (workerStop)
            return;
        if (task.gpu) {
            if (task.gpuBatch)
                gpuPreviewThread(task.gpuBatch.get());
        } else if (task.cpu) {
            runCpuTask(*task.cpu);
        }
    }
}

void previewWorkerLoop() {
    for (;;) {
        RenderTask task;
        {
            std::unique_lock<std::mutex> lk(previewMutex);
            previewCv.wait(lk, [] { return previewWorkerStop || !previewTasks.empty(); });
            if (previewWorkerStop)
                return;
            task = std::move(previewTasks.front());
            previewTasks.pop_front();
        }
        if (previewWorkerStop)
            return;
        if (task.gpu && task.gpuBatch)
            gpuPreviewThread(task.gpuBatch.get());
    }
}

void drainFrames() {
    for (;;) {
        RenderOutput *out = nullptr;
        {
            std::lock_guard<std::mutex> lk(frameMutex);
            if (pendingFrames.empty()) {
                framePosted = false;
                break;
            }
            auto it = pendingFrames.begin();
            out = it->second;
            pendingFrames.erase(it);
        }
        if (out)
            handleRenderOutput(out);
    }
}

void stopRenderWorker() {
    {
        std::lock_guard<std::mutex> lk(previewMutex);
        previewWorkerStop = true;
        previewTasks.clear();
    }
    previewCv.notify_all();
    if (previewWorker.joinable())
        previewWorker.join();
    {
        std::lock_guard<std::mutex> lk(taskMutex);
        workerStop = true;
        tasks.clear();
    }
    taskCv.notify_all();
    if (worker.joinable())
        worker.join();
    std::lock_guard<std::mutex> lk(frameMutex);
    for (auto &kv : pendingFrames)
        delete kv.second;
    pendingFrames.clear();
    framePosted = false;
}

void scheduleRender() {
    if (!g.hwnd)
        return;
    // Any edit/view change supersedes the in-flight render immediately.
    // Cancelling only when the debounce timer fires leaves a window in which
    // a stale kMsgRenderDone can arrive after layers/relations were cleared.
    ++g.generation;
    g.liveGeneration.store(g.generation);
    g.pendingLayers = 0;
    g.canvas.setRendering(false);
    SetTimer(g.hwnd, kRenderTimer, 180, nullptr);
}

void applyRelationEdit() {
    if (g.selected < 0 || g.selected >= int(g.doc.relations.size()))
        return;
    const std::string raw = windowText(g.edit);
    std::string normalized, error, type;
    if (!gu::validateRelation(raw, &normalized, &error, &type)) {
        MessageBoxW(g.hwnd, (L"Invalid relation:\n" + toWide(error)).c_str(),
                    L"GrafeqReborn", MB_ICONERROR | MB_OK);
        return;
    }
    RelationItem &rel = g.doc.relations[std::size_t(g.selected)];
    rel.expression = normalized;
    rel.type = type;
    rel.error.clear();
    rel.valid = true;
    const int polarPref = gu::relationPolarPreference(normalized);
    if (polarPref >= 0) {
        g.doc.polar = polarPref == 1;
        checkMenuState();
    }
    g.doc.modified = true;
    syncList();
    updateTitle();
    scheduleRender();
}

void addRelation() {
    RelationItem rel;
    rel.expression = "y = sin(x)";
    rel.type = "explicit_x";
    rel.color = kPalette[g.doc.relations.size() % (sizeof(kPalette) / sizeof(kPalette[0]))];
    g.doc.relations.push_back(rel);
    g.selected = int(g.doc.relations.size()) - 1;
    g.doc.modified = true;
    syncList();
    updateTitle();
    SetFocus(g.edit);
    scheduleRender();
}

void removeRelation() {
    if (g.doc.relations.size() <= 1) {
        MessageBoxW(g.hwnd, L"At least one relation is required.", kTitle,
                    MB_ICONINFORMATION | MB_OK);
        return;
    }
    if (g.selected < 0)
        return;
    g.doc.relations.erase(g.doc.relations.begin() + g.selected);
    if (g.selected >= int(g.doc.relations.size()))
        g.selected = int(g.doc.relations.size()) - 1;
    g.doc.modified = true;
    syncList();
    updateTitle();
    scheduleRender();
}

void applyVisible() {
    if (g.selected < 0 || g.selected >= int(g.doc.relations.size()))
        return;
    g.doc.relations[std::size_t(g.selected)].visible =
        SendMessageW(g.chkVisible, BM_GETCHECK, 0, 0) == BST_CHECKED;
    g.doc.modified = true;
    syncList();
    updateTitle();
    scheduleRender();
}

bool getDouble(HWND edit, double &out) {
    std::string s = trim(windowText(edit));
    if (s.empty())
        return false;
    char *end = nullptr;
    out = std::strtod(s.c_str(), &end);
    return end && *end == '\0' && std::isfinite(out);
}

// A view whose span is only a few ULPs of its coordinates makes every
// arithmetic step a no-op (the grid and tick loops would never advance) and
// cannot produce a meaningful picture.  Require at least 16 distinct doubles
// across each axis.
bool viewSpanUsable(double lo, double hi) {
    if (!std::isfinite(lo) || !std::isfinite(hi) || !(hi > lo))
        return false;
    const double scale = std::max(std::fabs(lo), std::fabs(hi));
    if (scale == 0.0)
        return true;
    const double ulp = std::nextafter(scale, std::numeric_limits<double>::infinity()) - scale;
    return (hi - lo) >= 16.0 * ulp;
}

void applyViewControls() {
    double a, b, c, d;
    if (g.doc.polar) {
        if (!getDouble(g.xmin, a) || !getDouble(g.xmax, b) ||
            !getDouble(g.ymin, c) || !getDouble(g.ymax, d)) {
            MessageBoxW(g.hwnd,
                L"Polar range must be four finite numbers: rmin, rmax, "
                L"theta min and theta max (degrees).",
                kTitle, MB_ICONERROR | MB_OK);
            return;
        }
        const bool radialOk = a >= 0.0 && b >= 0.0 && (b == 0.0 || b > a);
        GraphDoc probe = g.doc;
        probe.polarThetaMin = c;
        probe.polarThetaMax = d;
        double start = 0.0, span = 0.0;
        const bool partial = gu::polarThetaScope(probe, start, span);
        const bool thetaOk = !partial || span > 1e-9;
        if (!radialOk || !thetaOk) {
            MessageBoxW(g.hwnd,
                L"Require rmin >= 0, rmax > rmin (0 means auto), and a "
                L"nonempty theta interval in degrees.",
                kTitle, MB_ICONERROR | MB_OK);
            return;
        }
        g.doc.polarRMin = a;
        g.doc.polarRMax = b;
        g.doc.polarThetaMin = c;
        g.doc.polarThetaMax = d;
        g.doc.modified = true;
        g.canvas.invalidate();
        updateViewControls();
        updateTitle();
        scheduleRender();
        return;
    }
    if (!getDouble(g.xmin, a) || !getDouble(g.xmax, b) ||
        !getDouble(g.ymin, c) || !getDouble(g.ymax, d) ||
        !viewSpanUsable(a, b) || !viewSpanUsable(c, d)) {
        MessageBoxW(g.hwnd, L"View range must be four numbers with xmax > xmin and ymax > ymin.",
                    kTitle, MB_ICONERROR | MB_OK);
        return;
    }
    g.doc.xmin = a; g.doc.xmax = b; g.doc.ymin = c; g.doc.ymax = d;
    g.doc.modified = true;
    g.canvas.invalidate();
    updateTitle();
    scheduleRender();
}

void resetView() {
    g.doc.xmin = -10.0; g.doc.xmax = 10.0;
    g.doc.ymin = -8.0; g.doc.ymax = 8.0;
    if (g.doc.polar) {
        g.doc.polarRMin = 0.0;
        g.doc.polarRMax = 0.0; // auto: default 0..10 for the -10..10 view
        g.doc.polarThetaMin = 0.0;
        g.doc.polarThetaMax = 360.0;
        g.doc.polarPanX = 0.0;
        g.doc.polarPanY = 0.0;
    }
    g.doc.modified = true;
    g.canvas.invalidate();
    updateViewControls();
    updateTitle();
    scheduleRender();
}

void zoomView(double factor) {
    if (g.doc.polar) {
        if (!gu::zoomPolarScope(g.doc, factor))
            return;
        g.doc.modified = true;
        g.canvas.invalidate();
        g.canvas.setRendering(true);
        updateViewControls();
        updateTitle();
        scheduleRender();
        return;
    }
    const double cx = (g.doc.xmin + g.doc.xmax) * 0.5;
    const double cy = (g.doc.ymin + g.doc.ymax) * 0.5;
    const double nxmin = cx + (g.doc.xmin - cx) * factor;
    const double nxmax = cx + (g.doc.xmax - cx) * factor;
    const double nymin = cy + (g.doc.ymin - cy) * factor;
    const double nymax = cy + (g.doc.ymax - cy) * factor;
    if (!viewSpanUsable(nxmin, nxmax) || !viewSpanUsable(nymin, nymax))
        return;
    g.doc.xmin = nxmin; g.doc.xmax = nxmax;
    g.doc.ymin = nymin; g.doc.ymax = nymax;
    g.doc.modified = true;
    g.canvas.invalidate();
    updateViewControls();
    updateTitle();
    scheduleRender();
}

void toggleDisplay(int cmd) {
    bool rebind = false;
    if (cmd == CMD_GRID) g.doc.grid = !g.doc.grid;
    else if (cmd == CMD_POLAR) g.doc.polar = !g.doc.polar;
    else if (cmd == CMD_AXES) g.doc.axes = !g.doc.axes;
    else if (cmd == CMD_TICKS) g.doc.ticks = !g.doc.ticks;
    else if (cmd == CMD_UNCERTAIN) g.doc.uncertain = !g.doc.uncertain;
    else if (cmd == CMD_GPU) g.doc.gpuPreview = !g.doc.gpuPreview;
    else if (cmd == CMD_BINDING) {
        g.doc.bindingNormal = !g.doc.bindingNormal;
        rebind = true;
    }
    if (rebind) {
        gq_set_binding_mode(g.doc.bindingNormal ? 1 : 0);
        for (RelationItem &rel : g.doc.relations) {
            std::string normalized, err, type;
            if (gu::validateRelation(rel.expression, &normalized, &err, &type)) {
                rel.expression = normalized;
                rel.type = type;
                rel.valid = true;
                rel.error.clear();
            } else {
                rel.valid = false;
                rel.error = err;
            }
        }
        syncList();
    }
    g.doc.modified = true;
    updateViewControls();
    checkMenuState();
    g.canvas.invalidate();
    updateTitle();
    if (rebind || cmd == CMD_POLAR)
        scheduleRender();
}

void chooseBackground() {
    CHOOSECOLORW cc{};
    static COLORREF custom[16] = {};
    cc.lStructSize = sizeof(cc);
    cc.hwndOwner = g.hwnd;
    cc.lpCustColors = custom;
    cc.rgbResult = g.doc.background;
    cc.Flags = CC_FULLOPEN | CC_RGBINIT;
    if (ChooseColorW(&cc)) {
        g.doc.background = cc.rgbResult;
        g.doc.modified = true;
        g.canvas.invalidate();
        updateTitle();
    }
}

struct PolarScopeDialog {
    GraphDoc *doc = nullptr;
    HWND rmin = nullptr, rmax = nullptr, tmin = nullptr, tmax = nullptr;
    bool done = false;
    bool accepted = false;
};

LRESULT CALLBACK polarScopeProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto *dlg = reinterpret_cast<PolarScopeDialog *>(
        GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
    case WM_NCCREATE: {
        auto *cs = reinterpret_cast<CREATESTRUCTW *>(lp);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }
    case WM_COMMAND: {
        if (!dlg)
            return 0;
        const int id = LOWORD(wp);
        if (id == IDOK) {
            auto read = [](HWND edit, double &out) {
                const std::string s = trim(windowText(edit));
                if (s.empty())
                    return false;
                char *end = nullptr;
                out = std::strtod(s.c_str(), &end);
                return end && *end == '\0' && std::isfinite(out);
            };
            double rmin, rmax, tmin, tmax;
            if (!read(dlg->rmin, rmin) || !read(dlg->rmax, rmax) ||
                !read(dlg->tmin, tmin) || !read(dlg->tmax, tmax)) {
                MessageBoxW(hwnd,
                    L"Enter four finite numbers: rmin >= 0, rmax >= 0 "
                    L"(0 = automatic disc), theta in degrees.",
                    kTitle, MB_ICONERROR | MB_OK);
                return 0;
            }
            if (rmin < 0.0 || rmax < 0.0 || (rmax > 0.0 && rmax < rmin)) {
                MessageBoxW(hwnd,
                    L"Require rmin >= 0, rmax >= 0, and rmax >= rmin when rmax > 0.",
                    kTitle, MB_ICONERROR | MB_OK);
                return 0;
            }
            dlg->doc->polarRMin = rmin;
            dlg->doc->polarRMax = rmax;
            dlg->doc->polarThetaMin = tmin;
            dlg->doc->polarThetaMax = tmax;
            dlg->accepted = true;
            DestroyWindow(hwnd);
        } else if (id == IDCANCEL) {
            DestroyWindow(hwnd);
        }
        return 0;
    }
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        if (dlg)
            dlg->done = true;
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

HBRUSH dialogBrush();

void choosePolarScope() {
    WNDCLASSW wc{};
    wc.lpfnWndProc = polarScopeProc;
    wc.hInstance = g.instance;
    wc.hCursor = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));
    wc.hbrBackground = dialogBrush();
    wc.lpszClassName = kPolarScopeClass;
    RegisterClassW(&wc);

    RECT rc{0, 0, ui::scalePx(380), ui::scalePx(224)};
    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    const DWORD exStyle = WS_EX_DLGMODALFRAME;
    AdjustWindowRectEx(&rc, style, FALSE, exStyle);
    PolarScopeDialog dlg;
    dlg.doc = &g.doc;
    HWND hwnd = CreateWindowExW(
        exStyle, kPolarScopeClass, L"Polar Scope", style, CW_USEDEFAULT,
        CW_USEDEFAULT, rc.right - rc.left, rc.bottom - rc.top, g.hwnd, nullptr,
        g.instance, &dlg);
    if (!hwnd)
        return;
    auto add = [&](const wchar_t *cls, const wchar_t *text, DWORD st, int id,
                   int x, int y, int w, int h) {
        HWND child = CreateWindowExW(0, cls, text, st | WS_CHILD | WS_VISIBLE,
                                     ui::scalePx(x), ui::scalePx(y), ui::scalePx(w),
                                     ui::scalePx(h), hwnd,
                                     reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                     g.instance, nullptr);
        SendMessageW(child, WM_SETFONT, WPARAM(g.font), TRUE);
        return child;
    };
    add(L"STATIC", L"r min (0 = origin)", 0, 0, 16, 18, 140, 20);
    dlg.rmin = add(L"EDIT", L"0", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, IDC_PS_RMIN, 170, 14, 180, 22);
    add(L"STATIC", L"r max (0 = automatic)", 0, 0, 16, 52, 140, 20);
    dlg.rmax = add(L"EDIT", L"0", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, IDC_PS_RMAX, 170, 48, 180, 22);
    add(L"STATIC", L"theta min (degrees)", 0, 0, 16, 86, 140, 20);
    dlg.tmin = add(L"EDIT", L"0", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, IDC_PS_TMIN, 170, 82, 180, 22);
    add(L"STATIC", L"theta max (degrees)", 0, 0, 16, 120, 140, 20);
    dlg.tmax = add(L"EDIT", L"360", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, IDC_PS_TMAX, 170, 116, 180, 22);
    add(L"STATIC", L"0 = +x axis, angles increase counter-clockwise; theta may wrap.", 0, 0, 16, 150, 340, 20);
    add(L"GqButton", L"OK", BS_DEFPUSHBUTTON | WS_TABSTOP, IDOK, 170, 180, 80, 26);
    add(L"GqButton", L"Cancel", BS_PUSHBUTTON | WS_TABSTOP, IDCANCEL, 260, 180, 80, 26);
    wchar_t buf[64];
    std::swprintf(buf, 64, L"%.8g", g.doc.polarRMin);
    SetWindowTextW(dlg.rmin, buf);
    std::swprintf(buf, 64, L"%.8g", g.doc.polarRMax);
    SetWindowTextW(dlg.rmax, buf);
    std::swprintf(buf, 64, L"%.8g", g.doc.polarThetaMin);
    SetWindowTextW(dlg.tmin, buf);
    std::swprintf(buf, 64, L"%.8g", g.doc.polarThetaMax);
    SetWindowTextW(dlg.tmax, buf);

    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
    EnableWindow(g.hwnd, FALSE);
    MSG msg{};
    while (!dlg.done) {
        const BOOL r = GetMessageW(&msg, nullptr, 0, 0);
        if (r <= 0) {
            if (r == 0)
                PostQuitMessage(0);
            break;
        }
        if (!IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    EnableWindow(g.hwnd, TRUE);
    SetForegroundWindow(g.hwnd);
    if (dlg.accepted) {
        g.doc.polar = true;
        g.doc.modified = true;
        checkMenuState();
        updateViewControls();
        g.canvas.invalidate();
        updateTitle();
        scheduleRender();
    }
}

struct PageSetupDialog {
    double margin = 0.25;
    bool accepted = false;
    bool done = false;
    HWND marginEdit = nullptr;
};

LRESULT CALLBACK pageSetupProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto *dlg = reinterpret_cast<PageSetupDialog *>(
        GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
    case WM_NCCREATE: {
        auto *cs = reinterpret_cast<CREATESTRUCTW *>(lp);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        return TRUE;
    }
    case WM_COMMAND: {
        if (!dlg)
            return 0;
        const int id = LOWORD(wp);
        if (id == IDOK) {
            wchar_t buf[64] = {};
            GetWindowTextW(dlg->marginEdit, buf, 64);
            wchar_t *end = nullptr;
            const double margin = std::wcstod(buf, &end);
            if (end == buf || !std::isfinite(margin) ||
                margin < 0.0 || margin > 4.0) {
                MessageBoxW(hwnd,
                    L"Margin must be a number from 0 to 4 inches.",
                    kTitle, MB_ICONERROR | MB_OK);
                return 0;
            }
            dlg->margin = margin;
            dlg->accepted = true;
            DestroyWindow(hwnd);
        } else if (id == IDCANCEL) {
            DestroyWindow(hwnd);
        }
        return 0;
    }
    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        if (dlg)
            dlg->done = true;
        return 0;
    default:
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

void choosePageSetup() {
    WNDCLASSW wc{};
    wc.lpfnWndProc = pageSetupProc;
    wc.hInstance = g.instance;
    wc.hCursor = LoadCursorW(nullptr, reinterpret_cast<LPCWSTR>(IDC_ARROW));
    wc.hbrBackground = dialogBrush();
    wc.lpszClassName = kPageSetupClass;
    RegisterClassW(&wc);

    RECT rc{0, 0, ui::scalePx(340), ui::scalePx(142)};
    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    const DWORD exStyle = WS_EX_DLGMODALFRAME;
    AdjustWindowRectEx(&rc, style, FALSE, exStyle);
    PageSetupDialog dlg;
    dlg.margin = g.printMarginInches;
    HWND hwnd = CreateWindowExW(
        exStyle, kPageSetupClass, L"Page Setup", style, CW_USEDEFAULT,
        CW_USEDEFAULT, rc.right - rc.left, rc.bottom - rc.top, g.hwnd, nullptr,
        g.instance, &dlg);
    if (!hwnd)
        return;
    auto add = [&](const wchar_t *cls, const wchar_t *text, DWORD st, int id,
                   int x, int y, int w, int h) {
        HWND child = CreateWindowExW(0, cls, text, st | WS_CHILD | WS_VISIBLE,
                                     ui::scalePx(x), ui::scalePx(y), ui::scalePx(w),
                                     ui::scalePx(h), hwnd,
                                     reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                     g.instance, nullptr);
        SendMessageW(child, WM_SETFONT, WPARAM(g.font), TRUE);
        return child;
    };
    add(L"STATIC", L"Printer margin (inches, 0..4)", 0, 0, 16, 20, 220, 20);
    dlg.marginEdit = add(L"EDIT", L"0.25", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL,
                         IDC_PG_MARGIN, 240, 16, 70, 22);
    add(L"STATIC", L"Applied when printing the graph view.", 0, 0, 16, 52, 300, 20);
    add(L"GqButton", L"OK", BS_DEFPUSHBUTTON | WS_TABSTOP, IDOK, 130, 92, 80, 26);
    add(L"GqButton", L"Cancel", BS_PUSHBUTTON | WS_TABSTOP, IDCANCEL, 220, 92, 80, 26);
    wchar_t buf[64];
    std::swprintf(buf, 64, L"%.4g", g.printMarginInches);
    SetWindowTextW(dlg.marginEdit, buf);

    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
    EnableWindow(g.hwnd, FALSE);
    MSG msg{};
    while (!dlg.done) {
        const BOOL r = GetMessageW(&msg, nullptr, 0, 0);
        if (r <= 0) {
            if (r == 0)
                PostQuitMessage(0);
            break;
        }
        if (!IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    EnableWindow(g.hwnd, TRUE);
    SetForegroundWindow(g.hwnd);
    if (dlg.accepted)
        g.printMarginInches = dlg.margin;
}

// Schema version written by saveJson and accepted by loadJson.  Bump it when a
// field changes meaning and add the matching `version >= N` gate in
// loadJson(): a document from a newer schema is refused instead of being read
// under the current field names, where the numbers would look plausible and be
// wrong.
constexpr int kDocumentVersion = 1;

bool saveJson(const std::string &path) {
    std::ostringstream out;
    // Round-trip every double exactly: the default 6 significant digits
    // collapsed a zoomed view such as 0.1000001..0.1000002 to a zero-width
    // range.  The classic locale keeps the decimal separator stable.
    out.imbue(std::locale::classic());
    out << std::setprecision(17);
    out << "{\n"
        << "    \"format\": \"gqjson\",\n"
        << "    \"version\": " << kDocumentVersion << ",\n"
        << "    \"view\": {\n"
        << "        \"xmin\": " << g.doc.xmin << ",\n"
        << "        \"xmax\": " << g.doc.xmax << ",\n"
        << "        \"ymin\": " << g.doc.ymin << ",\n"
        << "        \"ymax\": " << g.doc.ymax << "\n"
        << "    },\n"
        << "    \"display\": {\n"
        << "        \"grid\": " << (g.doc.grid ? "true" : "false") << ",\n"
        << "        \"polar\": " << (g.doc.polar ? "true" : "false") << ",\n"
        << "        \"polarRMin\": " << g.doc.polarRMin << ",\n"
        << "        \"polarRMax\": " << g.doc.polarRMax << ",\n"
        << "        \"polarThetaMin\": " << g.doc.polarThetaMin << ",\n"
        << "        \"polarThetaMax\": " << g.doc.polarThetaMax << ",\n"
        << "        \"polarPanX\": " << g.doc.polarPanX << ",\n"
        << "        \"polarPanY\": " << g.doc.polarPanY << ",\n"
        << "        \"axes\": " << (g.doc.axes ? "true" : "false") << ",\n"
        << "        \"ticks\": " << (g.doc.ticks ? "true" : "false") << ",\n"
        << "        \"uncertain\": " << (g.doc.uncertain ? "true" : "false") << ",\n"
        << "        \"blendColors\": " << (g.doc.blendColors ? "true" : "false") << ",\n"
        << "        \"bindingNormal\": " << (g.doc.bindingNormal ? "true" : "false") << ",\n"
        << "        \"gpuPreview\": " << (g.doc.gpuPreview ? "true" : "false") << ",\n"
        << "        \"background\": \"" << colorHex(g.doc.background) << "\"\n"
        << "    },\n"
        << "    \"relations\": [\n";
    for (std::size_t i = 0; i < g.doc.relations.size(); ++i) {
        const RelationItem &rel = g.doc.relations[i];
        out << "        {\n"
            << "            \"expression\": " << mj::quote(rel.expression) << ",\n"
            << "            \"color\": \"" << colorHex(rel.color) << "\",\n"
            << "            \"visible\": " << (rel.visible ? "true" : "false") << "\n"
            << "        }" << (i + 1 == g.doc.relations.size() ? "\n" : ",\n");
    }
    out << "    ]\n}\n";
    if (!writeFileUtf8(path, out.str()))
        return false;
    g.doc.path = path;
    g.doc.modified = false;
    updateTitle();
    return true;
}

bool loadJson(const std::string &path, std::string &error) {
    const std::string text = readFileUtf8(path);
    if (text.empty()) {
        error = "Cannot read file";
        return false;
    }
    mj::Value root;
    if (!mj::parse(text, root, &error))
        return false;
    // Gate on the schema before reading a single field.  A file written by a
    // newer build (or by another tool) must not be reinterpreted silently.
    // Early builds wrote `format: "grafeq-reborn"`; accept that spelling so
    // existing documents keep opening, and let the next save rewrite it.
    if (const mj::Value *fmt = root.find("format");
        fmt && fmt->isString() && fmt->string != "gqjson" &&
        fmt->string != "grafeq-reborn") {
        error = "Not a GrafEq Reborn document (format \"" + fmt->string + "\")";
        return false;
    }
    int version = 1;
    if (const mj::Value *v = root.find("version")) {
        if (!v->isNumber() || !std::isfinite(v->number) ||
            std::floor(v->number) != v->number) {
            error = "Invalid document version";
            return false;
        }
        if (v->number < 1 || v->number > kDocumentVersion) {
            char buf[32];
            std::snprintf(buf, sizeof buf, "%.17g", v->number);
            error = std::string("Unsupported document version ") + buf +
                    " (this build reads version 1)";
            return false;
        }
        version = static_cast<int>(v->number);
    }
    // Every field read below belongs to version 1.  A future field needs an
    // explicit `version >= 2` gate here, not a bare name lookup.
    (void)version;
    GraphDoc doc;
    if (const mj::Value *view = root.find("view"); view && view->isObject()) {
        auto readBound = [&](const char *name, double &target) {
            const mj::Value *v = view->find(name);
            if (!v)
                return true;
            if (!v->isNumber() || !std::isfinite(v->number))
                return false;
            target = v->number;
            return true;
        };
        if (!readBound("xmin", doc.xmin) || !readBound("xmax", doc.xmax) ||
            !readBound("ymin", doc.ymin) || !readBound("ymax", doc.ymax)) {
            error = "Invalid view bounds";
            return false;
        }
    }
    if (const mj::Value *disp = root.find("display"); disp && disp->isObject()) {
        if (const mj::Value *v = disp->find("grid"); v && v->isBool()) doc.grid = v->boolean;
        if (const mj::Value *v = disp->find("polar"); v && v->isBool()) doc.polar = v->boolean;
        if (const mj::Value *v = disp->find("polarRMin");
            v && v->isNumber() && std::isfinite(v->number) && v->number >= 0.0)
            doc.polarRMin = v->number;
        if (const mj::Value *v = disp->find("polarRMax");
            v && v->isNumber() && std::isfinite(v->number) && v->number >= 0.0)
            doc.polarRMax = v->number;
        if (const mj::Value *v = disp->find("polarThetaMin");
            v && v->isNumber() && std::isfinite(v->number))
            doc.polarThetaMin = v->number;
        if (const mj::Value *v = disp->find("polarThetaMax");
            v && v->isNumber() && std::isfinite(v->number))
            doc.polarThetaMax = v->number;
        if (const mj::Value *v = disp->find("polarPanX");
            v && v->isNumber() && std::isfinite(v->number))
            doc.polarPanX = std::clamp(v->number, -100.0, 100.0);
        if (const mj::Value *v = disp->find("polarPanY");
            v && v->isNumber() && std::isfinite(v->number))
            doc.polarPanY = std::clamp(v->number, -100.0, 100.0);
        if (const mj::Value *v = disp->find("axes"); v && v->isBool()) doc.axes = v->boolean;
        if (const mj::Value *v = disp->find("ticks"); v && v->isBool()) doc.ticks = v->boolean;
        if (const mj::Value *v = disp->find("uncertain"); v && v->isBool()) doc.uncertain = v->boolean;
        if (const mj::Value *v = disp->find("blendColors"); v && v->isBool()) doc.blendColors = v->boolean;
        if (const mj::Value *v = disp->find("bindingNormal"); v && v->isBool()) doc.bindingNormal = v->boolean;
        if (const mj::Value *v = disp->find("gpuPreview"); v && v->isBool()) doc.gpuPreview = v->boolean;
        if (const mj::Value *v = disp->find("background"); v && v->isString())
            doc.background = parseColor(v->string, doc.background);
    }
    if (!viewSpanUsable(doc.xmin, doc.xmax) ||
        !viewSpanUsable(doc.ymin, doc.ymax)) {
        error = "Invalid view bounds";
        return false;
    }
    const mj::Value *rels = root.find("relations");
    if (!rels || !rels->isArray() || rels->array.empty()) {
        error = "No relations found in file";
        return false;
    }
    // Only change the process-wide binding mode once the file is known to be
    // structurally valid; a failed load must not change how the current
    // document is parsed.
    const int oldBindingMode = gq_get_binding_mode();
    gq_set_binding_mode(doc.bindingNormal ? 1 : 0);
    {
        for (const mj::Value &rv : rels->array) {
            if (!rv.isObject())
                continue;
            RelationItem rel;
            if (const mj::Value *v = rv.find("expression"); v && v->isString())
                rel.expression = v->string;
            if (const mj::Value *v = rv.find("color"); v && v->isString())
                rel.color = parseColor(v->string, rel.color);
            if (const mj::Value *v = rv.find("visible"); v && v->isBool())
                rel.visible = v->boolean;
            rel.color = rel.color;
            std::string normalized, err, type;
            if (gu::validateRelation(rel.expression, &normalized, &err, &type)) {
                rel.expression = normalized;
                rel.type = type;
            } else {
                rel.valid = false;
                rel.error = err;
            }
            doc.relations.push_back(std::move(rel));
        }
    }
    if (doc.relations.empty()) {
        gq_set_binding_mode(oldBindingMode);
        error = "No relations found in file";
        return false;
    }
    doc.path = path;
    doc.modified = false;
    g.doc = std::move(doc);
    g.selected = 0;
    updateAllControls();
    g.canvas.layers.clear();
    g.canvas.invalidate();
    scheduleRender();
    return true;
}


/* Open a classic `.gqs` graph.  Expressions keep compatibility binding so the
   file reads the way its author wrote it; grid, axes and ticks are viewer
   preferences in the classic program, not per-file data, so the imported
   view starts without them. */
bool openGqs(const std::string &path, std::string &error) {
    GqsView view;
    const std::vector<GqsRelation> imported = importGqsFile(path, &error, &view);
    if (imported.empty())
        return false;
    GraphDoc doc;
    doc.grid = false;
    doc.axes = false;
    doc.ticks = false;
    if (view.present) {
        doc.xmin = view.xmin; doc.xmax = view.xmax;
        doc.ymin = view.ymin; doc.ymax = view.ymax;
        if (!viewSpanUsable(doc.xmin, doc.xmax) ||
            !viewSpanUsable(doc.ymin, doc.ymax)) {
            error = "Invalid view bounds in the .gqs file";
            return false;
        }
    }
    doc.blendColors = view.blendColors;
    doc.bindingNormal = false;
    gq_set_binding_mode(0);
    if (view.hasBackground)
        doc.background = RGB(view.backgroundRed, view.backgroundGreen,
                             view.backgroundBlue);
    for (std::size_t i = 0; i < imported.size(); ++i) {
        RelationItem rel;
        rel.name = imported[i].name;
        rel.expression = imported[i].expression;
        rel.color = imported[i].hasColor
            ? RGB(imported[i].red, imported[i].green, imported[i].blue)
            : kPalette[i % (sizeof(kPalette) / sizeof(kPalette[0]))];
        rel.visible = imported[i].active;
        std::string normalized, err, type;
        if (gu::validateRelation(rel.expression, &normalized, &err, &type)) {
            rel.expression = normalized;
            rel.type = type;
        } else {
            rel.valid = false;
            rel.error = err;
        }
        doc.relations.push_back(std::move(rel));
    }
    // An imported .gqs is never edited in place: saving asks for a .gqjson
    // name so the original file cannot be overwritten with another format.
    doc.path.clear();
    doc.modified = true;
    g.doc = std::move(doc);
    g.selected = 0;
    updateAllControls();
    g.canvas.layers.clear();
    g.canvas.invalidate();
    scheduleRender();
    return true;
}

/* Write the current graph as a classic `.gqs` file.  Shared by the File menu
   command and the headless --save-gqs flag. */
bool writeCurrentGqs(const std::string &path, std::string &error) {
    std::vector<GqsRelation> relations;
    relations.reserve(g.doc.relations.size());
    for (const RelationItem &rel : g.doc.relations) {
        GqsRelation out;
        out.name = rel.name;
        out.expression = rel.expression;
        out.active = rel.visible;
        out.hasColor = true;
        out.red = GetRValue(rel.color);
        out.green = GetGValue(rel.color);
        out.blue = GetBValue(rel.color);
        relations.push_back(std::move(out));
    }
    GqsView view;
    view.present = true;
    view.blendColors = g.doc.blendColors;
    view.xmin = g.doc.xmin;
    view.xmax = g.doc.xmax;
    view.ymin = g.doc.ymin;
    view.ymax = g.doc.ymax;
    view.hasBackground = true;
    view.backgroundRed = GetRValue(g.doc.background);
    view.backgroundGreen = GetGValue(g.doc.background);
    view.backgroundBlue = GetBValue(g.doc.background);
    return exportGqsFile(path, relations, view, &error);
}

std::string lowerExtension(const std::string &path) {
    const std::size_t dot = path.find_last_of('.');
    const std::size_t slash = path.find_last_of("/\\");
    if (dot == std::string::npos ||
        (slash != std::string::npos && dot < slash))
        return {};
    std::string ext = path.substr(dot);
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return char(std::tolower(c)); });
    return ext;
}

std::wstring fileDialog(bool save, const wchar_t *filter, const wchar_t *defExt,
                        const std::wstring &initial) {
    // Long paths: the classic dialog limit of MAX_PATH is too small for
    // deeply nested projects, so give the common dialog the extended buffer
    // it supports.
    std::vector<wchar_t> buffer(32768, L'\0');
    if (!initial.empty())
        wcsncpy(buffer.data(), initial.c_str(), buffer.size() - 1);
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g.hwnd;
    ofn.lpstrFilter = filter;
    ofn.lpstrFile = buffer.data();
    ofn.nMaxFile = static_cast<DWORD>(buffer.size());
    ofn.lpstrDefExt = defExt;
    ofn.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_HIDEREADONLY;
    if (save)
        ofn.Flags = OFN_PATHMUSTEXIST | OFN_OVERWRITEPROMPT | OFN_HIDEREADONLY;
    if (save ? GetSaveFileNameW(&ofn) : GetOpenFileNameW(&ofn))
        return std::wstring(buffer.data());
    return {};
}

void doSave(bool saveAs);

// Ask before replacing a document that has unsaved edits.  Returns false when
// the user cancels, or when a Save they asked for did not complete.
bool confirmDiscardChanges() {
    if (!g.doc.modified)
        return true;
    const int r = MessageBoxW(g.hwnd,
                              L"Save changes before continuing?", kTitle,
                              MB_ICONQUESTION | MB_YESNOCANCEL);
    if (r == IDCANCEL)
        return false;
    if (r == IDYES) {
        doSave(false);
        if (g.doc.modified)
            return false;
    }
    return true;
}

void doOpen() {
    const std::wstring path = fileDialog(false,
        L"GrafeqReborn (*.gqjson)\0*.gqjson\0GrafEq graph (*.gqs;*.gqf)\0*.gqs;*.gqf\0All Files (*.*)\0*.*\0",
        L"gqjson", {});
    if (path.empty())
        return;
    if (!confirmDiscardChanges())
        return;
    std::string error;
    const std::string p = toUtf8(path);
    const std::string ext = lowerExtension(p);
    const bool ok = (ext == ".gqs" || ext == ".gqf") ? openGqs(p, error)
                                                     : loadJson(p, error);
    if (!ok)
        MessageBoxW(g.hwnd, (L"Could not open file:\n" + toWide(error)).c_str(),
                    kTitle, MB_ICONERROR | MB_OK);
}

void doImportGqs() {
    const std::wstring path = fileDialog(false,
        L"GrafEq graph (*.gqs;*.gqf)\0*.gqs;*.gqf\0All Files (*.*)\0*.*\0",
        L"gqs", {});
    if (path.empty())
        return;
    if (!confirmDiscardChanges())
        return;
    std::string error;
    if (!openGqs(toUtf8(path), error))
        MessageBoxW(g.hwnd, (L"Could not import file:\n" + toWide(error)).c_str(),
                    kTitle, MB_ICONERROR | MB_OK);
}

void doSaveGqs() {
    std::wstring initial = L"graph.gqs";
    if (!g.doc.path.empty()) {
        std::filesystem::path src(pathFromUtf8(g.doc.path));
        initial = src.replace_extension(L".gqs").filename().wstring();
    }
    const std::wstring chosen = fileDialog(true,
        L"GrafEq graph (*.gqs)\0*.gqs\0All Files (*.*)\0*.*\0", L"gqs", initial);
    if (chosen.empty())
        return;
    std::string error;
    if (!writeCurrentGqs(toUtf8(chosen), error))
        MessageBoxW(g.hwnd, (L"Could not export .gqs:\n" + toWide(error)).c_str(),
                    kTitle, MB_ICONERROR | MB_OK);
}

void doSave(bool saveAs) {
    std::string path = g.doc.path;
    if (saveAs || path.empty()) {
        std::wstring initial = path.empty() ? L"graph.gqjson" : toWide(path);
        const std::wstring chosen = fileDialog(true,
            L"GrafeqReborn (*.gqjson)\0*.gqjson\0All Files (*.*)\0*.*\0",
            L"gqjson", initial);
        if (chosen.empty())
            return;
        path = toUtf8(chosen);
    }
    if (!saveJson(path))
        MessageBoxW(g.hwnd, L"Could not save graph.", kTitle, MB_ICONERROR | MB_OK);
}

// Start a fresh document: no path, standard binding, default view/display.
// Callers that build a specific document (New, an example) add their content
// after this, so nothing from the previously open file can leak through.
void resetDocument() {
    g.doc = GraphDoc{};
    gq_set_binding_mode(1);
    g.selected = 0;
    g.canvas.layers.clear();
}

// ---- Export options: range, size and precision -------------------------
struct ExportChoice {
    RenderSettings settings;
    bool accepted = false;
};

struct ExportDlgState {
    ExportChoice *choice = nullptr;
    HWND xmin = nullptr, xmax = nullptr, ymin = nullptr, ymax = nullptr;
    HWND width = nullptr, height = nullptr, depth = nullptr;
    HWND antialias = nullptr;
    HWND timeout = nullptr;
    HWND useView = nullptr;
    bool done = false;
};

enum {
    kIdExportXmin = 1001, kIdExportXmax, kIdExportYmin, kIdExportYmax,
    kIdExportWidth, kIdExportHeight, kIdExportDepth, kIdExportUseView,
    kIdExportAntialias, kIdExportTimeout,
};

// Dialog helpers take DIPs and scale once, so a dialog keeps its proportions
// on a 150% display instead of collapsing into a thumbnail.
HBRUSH dialogBrush() {
    static HBRUSH brush = nullptr;
    if (!brush)
        brush = CreateSolidBrush(ui::palette().windowBg);
    return brush;
}

HWND addLabel(HWND dlg, const wchar_t *text, int x, int y, int w, int h) {
    HWND c = CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE | SS_LEFT,
                             ui::scalePx(x), ui::scalePx(y), ui::scalePx(w),
                             ui::scalePx(h), dlg, nullptr, g.instance, nullptr);
    SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(g.font), TRUE);
    return c;
}

HWND addEdit(HWND dlg, int id, const wchar_t *text, int x, int y, int w) {
    HWND c = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", text,
                             WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL |
                                 ES_RIGHT,
                             ui::scalePx(x), ui::scalePx(y), ui::scalePx(w),
                             ui::scalePx(24), dlg,
                             reinterpret_cast<HMENU>(INT_PTR(id)), g.instance, nullptr);
    SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(g.font), TRUE);
    return c;
}

HWND addDialogButton(HWND dlg, int id, const wchar_t *text, int x, int y, int w,
                     bool primary) {
    HWND c = CreateWindowExW(0, L"GqButton", text,
                             WS_CHILD | WS_VISIBLE | WS_TABSTOP |
                                 (primary ? BS_DEFPUSHBUTTON : BS_PUSHBUTTON),
                             ui::scalePx(x), ui::scalePx(y), ui::scalePx(w),
                             ui::scalePx(30), dlg,
                             reinterpret_cast<HMENU>(INT_PTR(id)), g.instance, nullptr);
    SendMessageW(c, WM_SETFONT,
                 reinterpret_cast<WPARAM>(primary ? ui::fontSemibold() : g.font), TRUE);
    return c;
}

std::wstring formatDouble(double value) {
    wchar_t buf[64] = {};
    swprintf(buf, 64, L"%.10g", value);
    return buf;
}

LRESULT CALLBACK exportDlgProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto *st = reinterpret_cast<ExportDlgState *>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
    case WM_CREATE: {
        auto *cs = reinterpret_cast<CREATESTRUCTW *>(lp);
        st = static_cast<ExportDlgState *>(cs->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(st));
        const RenderSettings &s = st->choice->settings;
        addLabel(hwnd, L"X range", 16, 16, 70, 20);
        st->xmin = addEdit(hwnd, kIdExportXmin, formatDouble(s.xmin).c_str(), 96, 14, 116);
        st->xmax = addEdit(hwnd, kIdExportXmax, formatDouble(s.xmax).c_str(), 220, 14, 116);
        addLabel(hwnd, L"Y range", 16, 48, 70, 20);
        st->ymin = addEdit(hwnd, kIdExportYmin, formatDouble(s.ymin).c_str(), 96, 46, 116);
        st->ymax = addEdit(hwnd, kIdExportYmax, formatDouble(s.ymax).c_str(), 220, 46, 116);
        addLabel(hwnd, L"Size (px)", 16, 80, 70, 20);
        st->width = addEdit(hwnd, kIdExportWidth, std::to_wstring(s.width).c_str(), 96, 78, 84);
        addLabel(hwnd, L"x", 186, 80, 12, 20);
        st->height = addEdit(hwnd, kIdExportHeight, std::to_wstring(s.height).c_str(), 200, 78, 84);
        addLabel(hwnd, L"Precision", 16, 112, 70, 20);
        st->depth = addEdit(hwnd, kIdExportDepth, std::to_wstring(s.maxDepth).c_str(), 96, 110, 84);
        addLabel(hwnd, L"depth 4-28 (16 = default)", 200, 112, 180, 20);
        // Antialiasing: the export renders at a multiple of the output size
        // and averages the sub-samples, so curves get measured coverage
        // instead of a binary verdict per pixel.
        addLabel(hwnd, L"Antialias", 16, 144, 70, 20);
        st->antialias = CreateWindowExW(0, L"COMBOBOX", L"",
                                        WS_CHILD | WS_VISIBLE | WS_TABSTOP |
                                            WS_VSCROLL | CBS_DROPDOWNLIST,
                                        ui::scalePx(96), ui::scalePx(142),
                                        ui::scalePx(84), ui::scalePx(120), hwnd,
                                        reinterpret_cast<HMENU>(INT_PTR(kIdExportAntialias)),
                                        g.instance, nullptr);
        SendMessageW(st->antialias, WM_SETFONT, reinterpret_cast<WPARAM>(g.font), TRUE);
        {
            static const wchar_t *labels[] = {L"1x (none)", L"2x (default)", L"3x", L"4x"};
            for (const wchar_t *label : labels)
                SendMessageW(st->antialias, CB_ADDSTRING, 0,
                             reinterpret_cast<LPARAM>(label));
            const int idx = s.antialias < 1 ? 0 : (s.antialias > 4 ? 3 : s.antialias - 1);
            SendMessageW(st->antialias, CB_SETCURSEL, WPARAM(idx), 0);
        }
        addLabel(hwnd, L"sub-samples per pixel", 188, 144, 180, 20);
        addLabel(hwnd, L"Time limit (s)", 16, 176, 70, 20);
        st->timeout = addEdit(hwnd, kIdExportTimeout,
                              std::to_wstring(s.timeoutMs < 0 ? 0 : s.timeoutMs / 1000).c_str(),
                              96, 174, 84);
        addLabel(hwnd, L"0 = no limit (exact, but slow)", 188, 176, 180, 20);
        st->useView = CreateWindowExW(0, L"BUTTON", L"Use current view range",
                                      WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                      ui::scalePx(16), ui::scalePx(210), ui::scalePx(240),
                                      ui::scalePx(24), hwnd,
                                      reinterpret_cast<HMENU>(INT_PTR(kIdExportUseView)),
                                      g.instance, nullptr);
        SendMessageW(st->useView, WM_SETFONT, reinterpret_cast<WPARAM>(g.font), TRUE);
        SendMessageW(st->useView, BM_SETCHECK, s.useViewBox ? BST_CHECKED : BST_UNCHECKED, 0);
        addDialogButton(hwnd, IDCANCEL, L"Cancel", 160, 250, 100, false);
        addDialogButton(hwnd, IDOK, L"Export", 268, 250, 100, true);
        return 0;
    }
    case WM_COMMAND:
        if (!st) break;
        if (LOWORD(wp) == IDOK) {
            wchar_t buf[64] = {};
            auto readDouble = [&](HWND edit, double &out) {
                GetWindowTextW(edit, buf, 64);
                wchar_t *end = nullptr;
                const double v = wcstod(buf, &end);
                if (end == buf || *end != L'\0') return false;
                out = v;
                return true;
            };
            auto readInt = [&](HWND edit, int &out) {
                GetWindowTextW(edit, buf, 64);
                wchar_t *end = nullptr;
                const long v = wcstol(buf, &end, 10);
                if (end == buf || *end != L'\0') return false;
                out = int(v);
                return true;
            };
            RenderSettings s = st->choice->settings;
            s.useViewBox = SendMessageW(st->useView, BM_GETCHECK, 0, 0) == BST_CHECKED;
            if (!s.useViewBox &&
                (!readDouble(st->xmin, s.xmin) || !readDouble(st->xmax, s.xmax) ||
                 !readDouble(st->ymin, s.ymin) || !readDouble(st->ymax, s.ymax))) {
                MessageBoxW(hwnd, L"Ranges must be numbers.", L"Export PNG", MB_ICONWARNING | MB_OK);
                return 0;
            }
            if (!s.useViewBox && (!(s.xmax > s.xmin) || !(s.ymax > s.ymin))) {
                MessageBoxW(hwnd, L"Each range needs min < max.", L"Export PNG",
                            MB_ICONWARNING | MB_OK);
                return 0;
            }
            if (!readInt(st->width, s.width) || !readInt(st->height, s.height) ||
                s.width < 64 || s.width > 8192 || s.height < 64 || s.height > 8192) {
                MessageBoxW(hwnd, L"Size must be 64-8192 pixels.", L"Export PNG",
                            MB_ICONWARNING | MB_OK);
                return 0;
            }
            if (!readInt(st->depth, s.maxDepth) || s.maxDepth < 4 || s.maxDepth > 28) {
                MessageBoxW(hwnd, L"Precision must be a depth between 4 and 28.", L"Export PNG",
                            MB_ICONWARNING | MB_OK);
                return 0;
            }
            const LRESULT aaIdx = SendMessageW(st->antialias, CB_GETCURSEL, 0, 0);
            s.antialias = aaIdx < 0 ? 2 : int(aaIdx) + 1;
            int secs = 300;
            if (!readInt(st->timeout, secs) || secs < 0 || secs > 86400) {
                MessageBoxW(hwnd, L"Time limit must be 0-86400 seconds (0 = none).",
                            L"Export PNG", MB_ICONWARNING | MB_OK);
                return 0;
            }
            s.timeoutMs = secs == 0 ? -1 : secs * 1000;
            st->choice->settings = s;
            st->choice->accepted = true;
            st->done = true;
            return 0;
        }
        if (LOWORD(wp) == IDCANCEL) {
            st->done = true;
            return 0;
        }
        break;
    case WM_ERASEBKGND: {
        RECT rc{};
        GetClientRect(hwnd, &rc);
        FillRect(reinterpret_cast<HDC>(wp), &rc, dialogBrush());
        return 1;
    }
    case WM_CTLCOLORSTATIC:
        SetTextColor(reinterpret_cast<HDC>(wp), ui::palette().textMuted);
        SetBkColor(reinterpret_cast<HDC>(wp), ui::palette().windowBg);
        return reinterpret_cast<LRESULT>(dialogBrush());
    case WM_CLOSE:
        if (st) st->done = true;
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

bool showExportDialog(ExportChoice &choice) {
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = exportDlgProc;
        wc.hInstance = g.instance;
        wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        wc.lpszClassName = L"GqExportDlg";
        wc.hbrBackground = nullptr;
        RegisterClassExW(&wc);
        registered = true;
    }
    ExportDlgState st;
    st.choice = &choice;
    RECT pr{};
    GetWindowRect(g.hwnd, &pr);
    HWND dlg = CreateWindowExW(WS_EX_DLGMODALFRAME, L"GqExportDlg", L"Export PNG",
                               WS_POPUP | WS_CAPTION | WS_SYSMENU,
                               pr.left + ui::scalePx(60), pr.top + ui::scalePx(60),
                               ui::scalePx(404), ui::scalePx(326), g.hwnd, nullptr,
                               g.instance, &st);
    if (!dlg)
        return false;
    EnableWindow(g.hwnd, FALSE);
    ShowWindow(dlg, SW_SHOW);
    SetFocus(st.xmin);
    MSG msg{};
    while (!st.done && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(dlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    EnableWindow(g.hwnd, TRUE);
    SetActiveWindow(g.hwnd);
    if (IsWindow(dlg))
        DestroyWindow(dlg);
    return choice.accepted;
}

void doExport() {
    if (g.exportInProgress) {
        setStatus(L"An export is already running...");
        return;
    }
    RECT rc{};
    GetClientRect(g.canvas.hwnd, &rc);
    ExportChoice choice;
    choice.settings.useViewBox = true;
    choice.settings.xmin = g.doc.xmin;
    choice.settings.xmax = g.doc.xmax;
    choice.settings.ymin = g.doc.ymin;
    choice.settings.ymax = g.doc.ymax;
    choice.settings.width = std::clamp(std::max(800, int(rc.right - rc.left) * 2), 64, 8192);
    choice.settings.height = std::clamp(std::max(600, int(rc.bottom - rc.top) * 2), 64, 8192);
    choice.settings.timeoutMs = g.exportTimeoutMs;
    choice.settings.maxDepth = 16;
    if (!showExportDialog(choice))
        return;
    std::wstring initial = L"graph.png";
    if (!g.doc.path.empty()) {
        const std::size_t slash = g.doc.path.find_last_of("\\/");
        std::string stem = slash == std::string::npos ? g.doc.path : g.doc.path.substr(slash + 1);
        const std::size_t dot = stem.find_last_of('.');
        if (dot != std::string::npos)
            stem = stem.substr(0, dot);
        initial = toWide(stem + ".png");
    }
    const std::wstring chosen = fileDialog(true,
        L"PNG image (*.png)\0*.png\0All Files (*.*)\0*.*\0", L"png", initial);
    if (chosen.empty())
        return;
    struct ExportJob {
        HWND hwnd = nullptr;
        std::string path;
        GraphDoc doc;
        RenderSettings settings;
    };
    auto *job = new ExportJob;
    job->hwnd = g.hwnd;
    job->path = toUtf8(chosen);
    job->doc = g.doc;
    job->settings = choice.settings;
    if (g.exportThread.joinable())
        g.exportThread.join(); // the previous export already reported back
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    g.exportCancel = cancel;
    job->settings.cancelled = [](void *user) -> int {
        return reinterpret_cast<std::atomic<bool> *>(user)->load() ? 1 : 0;
    };
    job->settings.cancelUser = cancel.get();
    g.exportInProgress = true;
    setStatus(L"Exporting PNG " + std::to_wstring(choice.settings.width) + L"x" +
              std::to_wstring(choice.settings.height) + L" (depth " +
              std::to_wstring(choice.settings.maxDepth) + L", AA " +
              std::to_wstring(choice.settings.antialias) + L"x, background)...");
    g.exportThread = std::thread([job, cancel] {
        auto *result = new ExportDone;
        result->path = toWide(job->path);
        result->requestedAA = job->settings.antialias;
        RenderError error;
        const bool ok = exportGraphPng(job->doc, job->settings, job->path, &error,
                                       &result->summary);
        if (!ok) {
            result->error = error.empty() ? std::string() : error.message;
            result->errorCode = error.code;
        }
        if (!IsWindow(job->hwnd) ||
            !PostMessageW(job->hwnd, kMsgExportDone, ok ? 1 : 0,
                          reinterpret_cast<LPARAM>(result)))
            delete result;
        delete job;
    });
}

void doPrint() {
    PRINTDLGW pd{};
    pd.lStructSize = sizeof(pd);
    pd.hwndOwner = g.hwnd;
    pd.Flags = PD_RETURNDC | PD_NOPAGENUMS | PD_NOSELECTION;
    if (!PrintDlgW(&pd))
        return;
    HDC dc = pd.hDC;
    if (!dc) {
        MessageBoxW(g.hwnd, L"Could not open the printer.", kTitle,
                    MB_ICONERROR | MB_OK);
        return;
    }
    const int pageW = GetDeviceCaps(dc, HORZRES);
    const int pageH = GetDeviceCaps(dc, VERTRES);
    const int dpiX = std::max(1, int(GetDeviceCaps(dc, LOGPIXELSX)));
    const int dpiY = std::max(1, int(GetDeviceCaps(dc, LOGPIXELSY)));
    const int marginX = int(std::lround(dpiX * g.printMarginInches));
    const int marginY = int(std::lround(dpiY * g.printMarginInches));
    // Render at the printable area's aspect ratio, not a fixed 4:3: an A4
    // portrait page would otherwise stretch the graph horizontally.
    const int areaW = std::max(1, pageW - 2 * marginX);
    const int areaH = std::max(1, pageH - 2 * marginY);
    const double aspect = double(areaW) / double(areaH);
    int imgW = 0;
    int imgH = 0;
    const int longSide = 2000;
    if (aspect >= 1.0) {
        imgW = longSide;
        imgH = std::max(1, int(std::lround(longSide / aspect)));
    } else {
        imgH = longSide;
        imgW = std::max(1, int(std::lround(longSide * aspect)));
    }
    if (pd.hDevMode)
        GlobalFree(pd.hDevMode);
    if (pd.hDevNames)
        GlobalFree(pd.hDevNames);

    if (g.printThread.joinable())
        g.printThread.join(); // the previous job already reported back
    auto cancel = std::make_shared<std::atomic<bool>>(false);
    g.printCancel = cancel;
    g.printDc = dc;

    struct PrintJob {
        HWND hwnd = nullptr;
        GraphDoc doc;
        RenderSettings settings;
        HDC dc = nullptr;
        int pageW = 0;
        int pageH = 0;
        int marginX = 0;
        int marginY = 0;
    };
    auto *job = new PrintJob;
    job->hwnd = g.hwnd;
    job->doc = g.doc;
    job->dc = dc;
    job->pageW = pageW;
    job->pageH = pageH;
    job->marginX = marginX;
    job->marginY = marginY;
    job->settings.useViewBox = true;
    job->settings.width = imgW;
    job->settings.height = imgH;
    job->settings.timeoutMs = g.exportTimeoutMs;
    job->settings.maxDepth = 12;
    job->settings.antialias = 2;
    job->settings.cancelled = [](void *user) -> int {
        return reinterpret_cast<std::atomic<bool> *>(user)->load() ? 1 : 0;
    };
    job->settings.cancelUser = cancel.get();

    setStatus(L"Printing...");
    g.printThread = std::thread([job, cancel] {
        auto *result = new PrintDone;
        result->dc = job->dc;
        result->imgW = job->settings.width;
        result->imgH = job->settings.height;
        result->pageW = job->pageW;
        result->pageH = job->pageH;
        result->marginX = job->marginX;
        result->marginY = job->marginY;
        RenderError error;
        result->rendered = renderGraphBgra(job->doc, job->settings, result->bgra,
                                           &error, &result->summary);
        if (!result->rendered) {
            result->error = error.empty() ? std::string("render cancelled") : error.message;
            result->errorCode = error.code;
        }
        if (!IsWindow(job->hwnd) ||
            !PostMessageW(job->hwnd, kMsgPrintDone, 0,
                          reinterpret_cast<LPARAM>(result)))
            delete result;
        delete job;
    });
}

void doNew() {
    if (!confirmDiscardChanges())
        return;
    resetDocument();
    RelationItem rel;
    rel.expression = "y = sin(x)";
    rel.type = "explicit_x";
    rel.color = kPalette[0];
    g.doc.relations.push_back(rel);
    g.doc.ymin = -8.0; g.doc.ymax = 8.0;
    updateAllControls();
    g.canvas.invalidate();
    scheduleRender();
}

void doAbout() {
    MessageBoxW(g.hwnd,
        L"GrafeqReborn\n\n"
        L"A native Win32/GDI relation grapher.  Equations and inequalities are "
        L"plotted with rigorous interval arithmetic (FLINT/Arb) and successive "
        L"refinement, so a pixel is drawn only when it is mathematically "
        L"certified.\n\n"
        L"The interface is Win32/GDI only; no Qt or other UI framework is "
        L"required.  An optional D3D11 compute-shader preview accelerates the "
        L"first display; it is approximate and never replaces the rigorous CPU "
        L"result.\n\n"
        L"See README.md for build instructions and docs/ARCHITECTURE.md for "
        L"the design notes.",
        L"About GrafeqReborn", MB_ICONINFORMATION | MB_OK);
}

// ---- window chrome -------------------------------------------------------
// Child windows are clipped out of the parent's paint, so this draws only the
// gaps: the sidebar surface, the hairline between panel and graph, the status
// strip, and a soft frame around each field.
void fillSolid(HDC dc, RECT r, COLORREF color) {
    HBRUSH brush = CreateSolidBrush(color);
    FillRect(dc, &r, brush);
    DeleteObject(brush);
}

RECT childRectInParent(HWND child) {
    RECT r{0, 0, 0, 0};
    if (!child)
        return r;
    GetWindowRect(child, &r);
    POINT a{r.left, r.top};
    POINT b{r.right, r.bottom};
    ScreenToClient(g.hwnd, &a);
    ScreenToClient(g.hwnd, &b);
    r = RECT{a.x, a.y, b.x, b.y};
    return r;
}

void frameField(HDC dc, HWND child) {
    RECT r = childRectInParent(child);
    if (r.right - r.left < 2)
        return;
    const int pad = ui::scalePx(4);
    InflateRect(&r, pad, pad);
    const ui::Palette &p = ui::palette();
    ui::fillRounded(dc, r, ui::scalePx(9), p.surface, 255, p.border, 255);
}

void paintChrome(HDC dc, int w, int h) {
    const ui::Palette &p = ui::palette();
    RECT all{0, 0, w, h};
    fillSolid(dc, all, p.windowBg);

    const int stripH = g.statusH;
    if (stripH > 0 && h > stripH) {
        RECT strip{0, h - stripH, w, h};
        fillSolid(dc, strip, p.surface);
        RECT line{0, h - stripH, w, h - stripH + 1};
        fillSolid(dc, line, p.border);
        RECT text{ui::scalePx(16), h - stripH, w - ui::scalePx(16), h};
        ui::drawTextLine(dc, g.statusText, text, ui::fontBody(), p.textMuted, DT_LEFT);
        if (!g.cursorText.empty())
            ui::drawTextLine(dc, g.cursorText, text, ui::fontMono(), p.text, DT_RIGHT);
    }

    frameField(dc, g.list);
    frameField(dc, g.edit);
    frameField(dc, g.xmin);
    frameField(dc, g.xmax);
    frameField(dc, g.ymin);
    frameField(dc, g.ymax);

    if (g.sidebarW > 0 && g.sidebarW < w) {
        RECT sep{g.sidebarW, 0, g.sidebarW + 1, std::max(0, h - stripH)};
        fillSolid(dc, sep, p.border);
    }
}

// Sidebar layout in device pixels: every metric is derived from a
// 96-dpi design in `ui::scalePx`, so the panel keeps its proportions on a
// scaled display instead of shrinking to illegible type.
void layoutControls(int w, int h) {
    g.compact = h < ui::scalePx(620) || w < ui::scalePx(560);
    const int pad = ui::scalePx(g.compact ? 12 : 16);
    const int gap = ui::scalePx(g.compact ? 6 : 8);
    const int ctlH = ui::scalePx(g.compact ? 24 : 30);
    const int capH = ui::scalePx(g.compact ? 14 : 16);
    const int capGap = ui::scalePx(g.compact ? 4 : 5);
    const int section = ui::scalePx(g.compact ? 10 : 14);
    const int chkH = ui::scalePx(g.compact ? 22 : 26);
    const int sidebarW = std::min(w / 2, ui::scalePx(304));
    const int statusH = ui::scalePx(28);
    g.sidebarW = sidebarW;
    g.statusH = statusH;
    const int cw = std::max(ui::scalePx(140), sidebarW - pad * 2);
    const int avail = std::max(1, h - statusH);
    int y = pad;

    MoveWindow(g.capRelations, pad, y, cw, capH, TRUE);
    y += capH + capGap;
    const int listTop = y;
    // Everything under the relation list has a fixed height; the list takes
    // whatever is left, down to a minimum before it starts squeezing the
    // controls below it.
    const int below = section + ctlH                                    // Add / Remove / Visible
        + section + capH + capGap + ctlH                                // expression caption + edit
        + section + capH + capGap + ctlH                                // examples
        + section + capH + capGap + ctlH + gap + ctlH + gap + ctlH      // range rows + buttons
        + section + capH + capGap + chkH + gap + chkH                   // display toggles
        + section + capH + capGap + ctlH                                // quality
        + pad;
    const int listMin = ui::scalePx(g.compact ? 48 : 80);
    int listH = std::max(listMin, avail - listTop - below);
    if (g.list)
        MoveWindow(g.list, pad, listTop, cw, listH, TRUE);
    y = listTop + listH + section;

    const int third = (cw - gap * 2) / 3;
    MoveWindow(GetDlgItem(g.hwnd, IDC_BTN_ADD), pad, y, third, ctlH, TRUE);
    MoveWindow(GetDlgItem(g.hwnd, IDC_BTN_REMOVE), pad + third + gap, y, third, ctlH, TRUE);
    MoveWindow(g.chkVisible, pad + (third + gap) * 2, y, third, ctlH, TRUE);
    y += ctlH + section;

    MoveWindow(g.capExpression, pad, y, cw, capH, TRUE);
    y += capH + capGap;
    const int applyW = ui::scalePx(60);
    MoveWindow(g.edit, pad + 2, y + 2, cw - applyW - gap - 4, ctlH - 4, TRUE);
    MoveWindow(GetDlgItem(g.hwnd, IDC_BTN_APPLY), pad + cw - applyW, y, applyW, ctlH, TRUE);
    y += ctlH + section;

    MoveWindow(g.capExamples, pad, y, cw, capH, TRUE);
    y += capH + capGap;
    MoveWindow(g.examples, pad, y, cw, ctlH, TRUE);
    y += ctlH + section;

    MoveWindow(g.capView, pad, y, cw, capH, TRUE);
    y += capH + capGap;
    const int lw = ui::scalePx(34);
    const int ew = std::max(ui::scalePx(52), (cw - gap - (lw + gap) * 2) / 2);
    const int col2 = pad + lw + gap + ew + gap;
    MoveWindow(g.lblXMin, pad, y, lw, ctlH, TRUE);
    MoveWindow(g.xmin, pad + lw + gap + 2, y + 2, ew - 4, ctlH - 4, TRUE);
    MoveWindow(g.lblXMax, col2, y, lw, ctlH, TRUE);
    MoveWindow(g.xmax, col2 + lw + gap + 2, y + 2, ew - 4, ctlH - 4, TRUE);
    y += ctlH + gap;
    MoveWindow(g.lblYMin, pad, y, lw, ctlH, TRUE);
    MoveWindow(g.ymin, pad + lw + gap + 2, y + 2, ew - 4, ctlH - 4, TRUE);
    MoveWindow(g.lblYMax, col2, y, lw, ctlH, TRUE);
    MoveWindow(g.ymax, col2 + lw + gap + 2, y + 2, ew - 4, ctlH - 4, TRUE);
    y += ctlH + gap;
    const int half = (cw - gap) / 2;
    MoveWindow(GetDlgItem(g.hwnd, IDC_BTN_VIEW_APPLY), pad, y, half, ctlH, TRUE);
    MoveWindow(GetDlgItem(g.hwnd, IDC_BTN_VIEW_RESET), pad + half + gap, y, half, ctlH, TRUE);
    y += ctlH + section;

    MoveWindow(g.capDisplay, pad, y, cw, capH, TRUE);
    y += capH + capGap;
    MoveWindow(g.chkGrid, pad, y, half, chkH, TRUE);
    MoveWindow(g.chkAxes, pad + half + gap, y, half, chkH, TRUE);
    y += chkH + gap;
    MoveWindow(g.chkTicks, pad, y, half, chkH, TRUE);
    MoveWindow(g.chkUncertain, pad + half + gap, y, half, chkH, TRUE);
    y += chkH + section;

    MoveWindow(g.capQuality, pad, y, cw, capH, TRUE);
    y += capH + capGap;
    MoveWindow(g.quality, pad, y, cw, ctlH, TRUE);

    if (g.status)
        MoveWindow(g.status, -ui::scalePx(4000), 0, ui::scalePx(10), ui::scalePx(10), TRUE);
    if (g.canvas.hwnd)
        MoveWindow(g.canvas.hwnd, sidebarW + 1, 0, std::max(1, w - sidebarW - 1), avail, TRUE);
}

LRESULT CALLBACK editShortcutProc(HWND, UINT, WPARAM, LPARAM, UINT_PTR,
                                  DWORD_PTR);

void createControls(HWND hwnd) {
    HINSTANCE inst = g.instance;
    auto add = [&](const wchar_t *cls, const wchar_t *text, DWORD style, int id) {
        return CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style,
                               0, 0, 10, 10, hwnd,
                               reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                               inst, nullptr);
    };
    g.capRelations = CreateWindowExW(0, L"STATIC", L"Relations", WS_CHILD | WS_VISIBLE,
                    10, 8, 200, 18, hwnd, nullptr, inst, nullptr);
    g.list = CreateWindowExW(0, L"LISTBOX", L"",
                             WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_TABSTOP |
                                 LBS_OWNERDRAWFIXED | LBS_HASSTRINGS | LBS_NOTIFY |
                                 LBS_NOINTEGRALHEIGHT,
                             10, 28, 290, 180, hwnd,
                             reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_REL_LIST)),
                             inst, nullptr);
    SendMessageW(g.list, LB_SETITEMHEIGHT, 0, ui::scalePx(ui::metrics().rowH));
    add(L"GqButton", L"Add", BS_PUSHBUTTON | WS_TABSTOP, IDC_BTN_ADD);
    add(L"GqButton", L"Remove", BS_PUSHBUTTON | WS_TABSTOP, IDC_BTN_REMOVE);
    add(L"GqButton", L"Apply", BS_PUSHBUTTON | WS_TABSTOP, IDC_BTN_APPLY);
    g.chkVisible = add(L"GqButton", L"Visible", BS_AUTOCHECKBOX | WS_TABSTOP, IDC_CHK_VISIBLE);
    g.capExpression = CreateWindowExW(0, L"STATIC", L"Expression", WS_CHILD | WS_VISIBLE,
                    10, 246, 200, 16, hwnd, nullptr, inst, nullptr);
    g.edit = add(L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP, IDC_REL_EDIT);
    g.capExamples = CreateWindowExW(0, L"STATIC", L"Examples", WS_CHILD | WS_VISIBLE,
                    10, 296, 200, 16, hwnd, nullptr, inst, nullptr);
    g.examples = add(L"GqCombo", L"", WS_TABSTOP, IDC_EXAMPLES);
    SendMessageW(g.examples, CB_ADDSTRING, 0,
                 reinterpret_cast<LPARAM>(L"Load an example..."));
    for (const BuiltinExample &ex : kBuiltinExamples)
        SendMessageW(g.examples, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(toWide(ex.name).c_str()));
    SendMessageW(g.examples, CB_SETCURSEL, 0, 0);
    g.capView = CreateWindowExW(0, L"STATIC", L"View range", WS_CHILD | WS_VISIBLE,
                    10, 342, 200, 16, hwnd, nullptr, inst, nullptr);
    g.lblXMin = CreateWindowExW(0, L"STATIC", L"x min", WS_CHILD | WS_VISIBLE, 10, 366, 40, 18, hwnd, nullptr, inst, nullptr);
    g.xmin = add(L"EDIT", L"-10", ES_AUTOHSCROLL | WS_TABSTOP | ES_RIGHT, IDC_XMIN);
    g.lblXMax = CreateWindowExW(0, L"STATIC", L"x max", WS_CHILD | WS_VISIBLE, 136, 366, 40, 18, hwnd, nullptr, inst, nullptr);
    g.xmax = add(L"EDIT", L"10", ES_AUTOHSCROLL | WS_TABSTOP | ES_RIGHT, IDC_XMAX);
    g.lblYMin = CreateWindowExW(0, L"STATIC", L"y min", WS_CHILD | WS_VISIBLE, 10, 394, 40, 18, hwnd, nullptr, inst, nullptr);
    g.ymin = add(L"EDIT", L"-10", ES_AUTOHSCROLL | WS_TABSTOP | ES_RIGHT, IDC_YMIN);
    g.lblYMax = CreateWindowExW(0, L"STATIC", L"y max", WS_CHILD | WS_VISIBLE, 136, 394, 40, 18, hwnd, nullptr, inst, nullptr);
    g.ymax = add(L"EDIT", L"10", ES_AUTOHSCROLL | WS_TABSTOP | ES_RIGHT, IDC_YMAX);
    add(L"GqButton", L"Apply view", BS_PUSHBUTTON | WS_TABSTOP, IDC_BTN_VIEW_APPLY);
    add(L"GqButton", L"Reset view", BS_PUSHBUTTON | WS_TABSTOP, IDC_BTN_VIEW_RESET);
    g.chkGrid = add(L"GqButton", L"Grid", BS_AUTOCHECKBOX | WS_TABSTOP, IDC_CHK_GRID);
    g.chkAxes = add(L"GqButton", L"Axes", BS_AUTOCHECKBOX | WS_TABSTOP, IDC_CHK_AXES);
    g.chkTicks = add(L"GqButton", L"Ticks", BS_AUTOCHECKBOX | WS_TABSTOP, IDC_CHK_TICKS);
    g.capDisplay = CreateWindowExW(0, L"STATIC", L"Display", WS_CHILD | WS_VISIBLE,
                    10, 540, 200, 16, hwnd, nullptr, inst, nullptr);
    g.chkUncertain = add(L"GqButton", L"Uncertain pixels", BS_AUTOCHECKBOX | WS_TABSTOP, IDC_CHK_UNCERTAIN);
    g.capQuality = CreateWindowExW(0, L"STATIC", L"Quality", WS_CHILD | WS_VISIBLE,
                    10, 506, 200, 16, hwnd, nullptr, inst, nullptr);
    g.quality = add(L"GqCombo", L"", WS_TABSTOP, IDC_QUALITY);
    SendMessageW(g.quality, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Draft (stop at 90%)"));
    SendMessageW(g.quality, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Normal (99.9%)"));
    SendMessageW(g.quality, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"High (99.999%)"));
    SendMessageW(g.quality, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Complete (100%)"));
    SendMessageW(g.quality, CB_SETCURSEL, 1, 0);
    g.status = CreateWindowExW(0, L"STATIC", L"Ready", WS_CHILD | WS_VISIBLE,
                               10, 800, 800, 20, hwnd,
                               reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_STATUS)),
                               inst, nullptr);
    if (!registerGraphCanvasClass(inst))
        return;
    g.canvas.create(hwnd, inst, &g.doc);
    g.canvas.cursorHook = [](double x, double y, bool inside) {
        std::wstring text;
        if (inside) {
            wchar_t buf[96] = {};
            if (g.doc.polar)
                swprintf(buf, 96, L"\u03b8 = %.6g\u00b0    r = %.6g", x, y);
            else
                swprintf(buf, 96, L"x = %.6g    y = %.6g", x, y);
            text = buf;
        }
        if (text == g.cursorText || !g.hwnd)
            return;
        g.cursorText = text;

        RECT cr{};
        GetClientRect(g.hwnd, &cr);
        RECT strip{0, cr.bottom - g.statusH, cr.right, cr.bottom};
        InvalidateRect(g.hwnd, &strip, FALSE);
    };
    EnumChildWindows(hwnd, [](HWND child, LPARAM lp) -> BOOL {
        SendMessageW(child, WM_SETFONT, WPARAM(lp), TRUE);
        return TRUE;
    }, reinterpret_cast<LPARAM>(g.font));
    SendMessageW(g.list, LB_SETITEMHEIGHT, 0, ui::scalePx(ui::metrics().rowH));
    SetWindowSubclass(g.edit, editShortcutProc, 1, 0);
    SetWindowSubclass(g.list, editShortcutProc, 2, 0);
    ui::setPrimary(GetDlgItem(hwnd, IDC_BTN_APPLY), true);
    SendMessageW(GetDlgItem(hwnd, IDC_BTN_APPLY), WM_SETFONT,
                 WPARAM(ui::fontSemibold()), TRUE);
    for (HWND caption : {g.capRelations, g.capExpression, g.capExamples, g.capView,
                         g.capDisplay, g.capQuality, g.lblXMin, g.lblXMax, g.lblYMin,
                         g.lblYMax})
        if (caption)
            SendMessageW(caption, WM_SETFONT, WPARAM(ui::fontCaption()), TRUE);
}

void createMenu(HWND hwnd) {
    HMENU bar = CreateMenu();
    HMENU file = CreatePopupMenu();
    AppendMenuW(file, MF_STRING, CMD_NEW, L"&New Graph\tCtrl+N");
    AppendMenuW(file, MF_STRING, CMD_OPEN, L"&Open...\tCtrl+O");
    AppendMenuW(file, MF_STRING, CMD_IMPORTGQS, L"&Import GrafEq .gqs...");
    AppendMenuW(file, MF_STRING, CMD_SAVE, L"&Save\tCtrl+S");
    AppendMenuW(file, MF_STRING, CMD_SAVEAS, L"Save &As...");
    AppendMenuW(file, MF_STRING, CMD_SAVEGQS, L"E&xport GrafEq .gqs...");
    AppendMenuW(file, MF_STRING, CMD_EXPORT, L"&Export PNG...\tCtrl+E");
    AppendMenuW(file, MF_STRING, CMD_PAGESETUP, L"Page Set&up...");
    AppendMenuW(file, MF_STRING, CMD_PRINT, L"&Print...\tCtrl+P");
    AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(file, MF_STRING, CMD_EXIT, L"E&xit");
    AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(file), L"&File");

    HMENU view = CreatePopupMenu();
    AppendMenuW(view, MF_STRING, CMD_ZOOMIN, L"Zoom &In\t+");
    AppendMenuW(view, MF_STRING, CMD_ZOOMOUT, L"Zoom &Out\t-");
    AppendMenuW(view, MF_STRING, CMD_RESETVIEW, L"&Reset View");
    AppendMenuW(view, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(view, MF_STRING, CMD_GRID, L"&Grid");
    AppendMenuW(view, MF_STRING, CMD_POLAR, L"&Polar View (r/theta scope)");
    AppendMenuW(view, MF_STRING, CMD_POLARSCOPE, L"Polar &Scope...");
    AppendMenuW(view, MF_STRING, CMD_AXES, L"&Axes");
    AppendMenuW(view, MF_STRING, CMD_TICKS, L"&Ticks");
    AppendMenuW(view, MF_STRING, CMD_UNCERTAIN, L"&Uncertain Pixels");
    AppendMenuW(view, MF_STRING, CMD_GPU, L"&GPU Preview (D3D11, approximate)");
    AppendMenuW(view, MF_STRING, CMD_BINDING,
                L"Function Bi&nding (compat / normal)");
    AppendMenuW(view, MF_STRING, CMD_BG, L"&Background...");
    AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(view), L"&View");

    HMENU help = CreatePopupMenu();
    AppendMenuW(help, MF_STRING, CMD_ABOUT, L"&About GrafeqReborn...");
    AppendMenuW(bar, MF_POPUP, reinterpret_cast<UINT_PTR>(help), L"&Help");
    SetMenu(hwnd, bar);
}

void updateRenderStatus() {
    long long total = 0, uncertain = 0;
    const std::size_t count = std::min(g.layerUncertain.size(),
                                       g.layerTotal.size());
    for (std::size_t i = 0; i < count; ++i) {
        total += g.layerTotal[i];
        uncertain += g.layerUncertain[i];
    }
    bool showingApprox = false;
    for (unsigned char p : g.previewShowing)
        if (p) { showingApprox = true; break; }
    const double coverage = total > 0
        ? 100.0 * double(total - uncertain) / double(total) : 100.0;
    // Say *why* the leftovers remain.  "99.9 % resolved" alone cannot tell a
    // curve pixel (undecidable at this resolution) from a pass that simply ran
    // out of budget.  Severity rank, not enum order: a layer that ran out of
    // time is far more actionable than one that merely reached its target or
    // exhausted its frontier with sub-pixel leftovers.
    auto stopSeverity = [](int r) -> int {
        switch (r) {
        // "cancelled" means a newer render replaced this one, not a property
        // of the image, so it never explains a leftover.
        case GQ_STOP_CANCELLED: return 0;
        case GQ_STOP_TIMEOUT: return 5;
        case GQ_STOP_DEPTH_CAP: return 4;
        case GQ_STOP_LEAF_LIMIT: return 3;
        case GQ_STOP_TARGET_REACHED: return 2;
        case GQ_STOP_FRONTIER_EXHAUSTED: return 1;
        default: return 0;
        }
    };
    std::wstring reasonText;
    if (g.pendingLayers == 0 && uncertain > 0) {
        int worst = 0;
        for (int s : g.layerStop)
            if (stopSeverity(s) > stopSeverity(worst))
                worst = s;
        if (worst > 0) {
            // Plain-language limits.  "Frontier exhausted" and "depth cap"
            // describe the implementation, not what the user should do.
            const wchar_t *why = L"detail limit reached";
            switch (worst) {
            case GQ_STOP_TIMEOUT: why = L"time limit reached"; break;
            case GQ_STOP_DEPTH_CAP: why = L"detail limit reached"; break;
            case GQ_STOP_LEAF_LIMIT: why = L"pixel limit reached"; break;
            case GQ_STOP_TARGET_REACHED: why = L"target reached"; break;
            case GQ_STOP_FRONTIER_EXHAUSTED: why = L"detail limit reached"; break;
            default: break;
            }
            reasonText = L" · stopped: " + std::wstring(why);
        }
    }
    wchar_t buf[512];
    if (showingApprox) {
        // The canvas is showing the point-sampled GPU preview; say so, and
        // keep the percentage next to it the rigorous interval figure.
        std::swprintf(buf, 512,
                      L"%d relation(s) · approximate preview · rigorous %.3f%% resolved · %lld uncertain layer-pixels%ls%ls",
                      int(g.canvas.layers.size()), coverage, uncertain,
                      g.pendingLayers > 0 ? L" · rendering..." : L"",
                      reasonText.c_str());
    } else {
        std::swprintf(buf, 512,
                      L"%d relation(s) · %ls%.3f%% resolved · %lld uncertain layer-pixels%ls%ls",
                      int(g.canvas.layers.size()),
                      uncertain > 0 ? L"not fully proven · " : L"",
                      coverage, uncertain,
                      g.pendingLayers > 0 ? L" · rendering..." : L"",
                      reasonText.c_str());
    }
    setStatus(buf);
}

void handleRenderOutput(RenderOutput *out) {
        if (out->generation != g.generation) {
            delete out;
            return;
        }
        if (out->preview) {
            const std::size_t slot = std::size_t(out->layerIndex);
            if (out->layerIndex >= 0 &&
                slot < g.canvas.layers.size() &&
                slot < g.layerFinal.size() &&
                slot < g.previewShowing.size() &&
                slot < g.rigorousShown.size() &&
                !g.layerFinal[slot] && !g.rigorousShown[slot] &&
                !out->layers.empty()) {
                // The preview is point-sampled, not a proof.  Show it while
                // the rigorous render is still coarse, but keep its count out
                // of the status line's resolved figure.
                g.canvas.layers[slot] = std::move(out->layers[0]);
                g.previewShowing[slot] = 1;
                g.canvas.invalidate();
                updateRenderStatus();
            }
            delete out;
            return;
        }
        if (!out->error.empty()) {
            setStatus(L"Render error: " + toWide(out->error));
            if (out->final && g.pendingLayers > 0)
                --g.pendingLayers;
            if (g.pendingLayers == 0)
                g.canvas.setRendering(false);
            delete out;
            return;
        } else {
            if (out->layerIndex >= 0 && out->layerIndex < int(g.canvas.layers.size())) {
                const std::size_t slot = std::size_t(out->layerIndex);
                const long long totalPixels = 1LL * out->width * out->height;
                const bool informative =
                    out->truePixels > 0 || out->partialPixels > 0 ||
                    (totalPixels > 0 && out->uncertainPixels < totalPixels);
                // The rigorous frame replaces the preview as soon as it has
                // something to show; the image and the status line then
                // advance together, pass by pass.  A rigorous pass that
                // resolved nothing yet would only blank the preview, so keep
                // the preview up while the counts keep moving.
                const bool keepPreview =
                    slot < g.previewShowing.size() && g.previewShowing[slot] &&
                    !informative;
                const bool applyImage = !out->layers.empty() && !keepPreview;
                if (applyImage) {
                    g.canvas.layers[slot] = std::move(out->layers[0]);
                    if (slot < g.previewShowing.size())
                        g.previewShowing[slot] = 0;
                    if (slot < g.rigorousShown.size())
                        g.rigorousShown[slot] = 1;
                    g.canvas.invalidate();
                }
                // A final frame is authoritative even when it is only a marker
                // after the last image has already been displayed.  Updating
                // the counts here keeps the status line in step with it.
                if ((out->final || applyImage) && slot < g.layerUncertain.size())
                    g.layerUncertain[slot] = out->uncertainPixels;
                if ((out->final || applyImage) && slot < g.layerTotal.size())
                    g.layerTotal[slot] = out->width * out->height;
            }
            if (out->final && out->layerIndex >= 0 &&
                out->layerIndex < int(g.layerFinal.size()))
                g.layerFinal[std::size_t(out->layerIndex)] = 1;
            if (out->final && out->layerIndex >= 0 &&
                out->layerIndex < int(g.layerStop.size()))
                g.layerStop[std::size_t(out->layerIndex)] = out->stopReason;
            if (out->final && g.pendingLayers > 0)
                --g.pendingLayers;
            if (g.pendingLayers == 0)
                g.canvas.setRendering(false);
            updateRenderStatus();
        }
        delete out;
}

// Small keyboard affordances for the two text controls: Enter applies the
// expression, Delete removes the selected relation.  Without this the edit
// control beeped on Enter and Delete did nothing in the list box.
LRESULT CALLBACK editShortcutProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp,
                                  UINT_PTR id, DWORD_PTR) {
    if (msg == WM_KEYDOWN) {
        if (hwnd == g.edit && wp == VK_RETURN) {
            PostMessageW(g.hwnd, WM_COMMAND,
                         MAKEWPARAM(IDC_BTN_APPLY, BN_CLICKED), 0);
            return 0;
        }
        if (hwnd == g.list && (wp == VK_DELETE || wp == VK_BACK)) {
            PostMessageW(g.hwnd, WM_COMMAND,
                         MAKEWPARAM(IDC_BTN_REMOVE, BN_CLICKED), 0);
            return 0;
        }
    }
    if (msg == WM_NCDESTROY)
        RemoveWindowSubclass(hwnd, editShortcutProc, id);
    return DefSubclassProc(hwnd, msg, wp, lp);
}

LRESULT CALLBACK wndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE:
        g.hwnd = hwnd;
        g.instance = reinterpret_cast<HINSTANCE>(GetWindowLongPtrW(hwnd, GWLP_HINSTANCE));
        ui::init(hwnd);
        if (!ui::registerControls(g.instance))
            MessageBoxW(hwnd, L"Could not register the themed control classes.",
                        L"GrafeqReborn", MB_ICONERROR);
        g.font = ui::fontBody();
        g.bgBrush = CreateSolidBrush(ui::palette().windowBg);
        g.fieldBrush = CreateSolidBrush(ui::palette().surface);
        createMenu(hwnd);
        createControls(hwnd);
        {
            RelationItem rel;
            rel.expression = "y = sin(x)";
            rel.type = "explicit_x";
            rel.color = kPalette[0];
            g.doc.relations.push_back(rel);
            g.doc.ymin = -8.0; g.doc.ymax = 8.0;
        }
        updateAllControls();
        {
            RECT cr{};
            GetClientRect(hwnd, &cr);
            layoutControls(cr.right, cr.bottom);
        }
        return 0;
    case WM_SIZE:
        if (wp != SIZE_MINIMIZED)
            layoutControls(LOWORD(lp), HIWORD(lp));
        return 0;
    case WM_DPICHANGED: {
        // PerMonitorV2: the window moved to a monitor with a different
        // scale.  ui::init() re-creates the fonts at the new DPI; every
        // child is re-fonted and laid out in DIPs, and Windows' suggested
        // rectangle keeps the window the same physical size.
        ui::init(hwnd);
        g.font = ui::fontBody();
        EnumChildWindows(
            hwnd,
            [](HWND child, LPARAM font) -> BOOL {
                SendMessageW(child, WM_SETFONT, WPARAM(font), TRUE);
                return TRUE;
            },
            reinterpret_cast<LPARAM>(g.font));
        const RECT *suggested = reinterpret_cast<const RECT *>(lp);
        if (suggested)
            SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                         suggested->right - suggested->left,
                         suggested->bottom - suggested->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_GETMINMAXINFO: {
        // The sidebar is a fixed column of controls; below this size the
        // compact layout no longer fits and the last section would be
        // clipped, so stop the user from shrinking past it.
        auto *mmi = reinterpret_cast<MINMAXINFO *>(lp);
        RECT r{0, 0, ui::scalePx(624), ui::scalePx(502)};
        AdjustWindowRectEx(&r, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, TRUE, 0);
        mmi->ptMinTrackSize.x = r.right - r.left;
        mmi->ptMinTrackSize.y = r.bottom - r.top;
        return 0;
    }
    case WM_TIMER:
        if (wp == kRenderTimer) {
            KillTimer(hwnd, kRenderTimer);
            startRender();
        }
        return 0;
    case kMsgExportDone: {
        auto *result = reinterpret_cast<ExportDone *>(lp);
        if (g.exportThread.joinable())
            g.exportThread.join();
        g.exportCancel.reset();
        g.exportInProgress = false;
        if (!result)
            return 0;
        if (result->error.empty() && result->errorCode == 0) {
            const RenderSummary &s = result->summary;
            wchar_t line[512];
            wchar_t tail[96] = L"";
            // A timeout or a resolution cap is not a clean finish, even when
            // every pixel happened to resolve: say so on the status line.
            if (s.stop_reason != GQ_STOP_FRONTIER_EXHAUSTED &&
                s.stop_reason != GQ_STOP_TARGET_REACHED)
                std::swprintf(tail, 96, L" \u00b7 stopped: %hs", s.stop_text.c_str());
            wchar_t aaText[96];
            if (result->requestedAA > 0 && result->requestedAA != s.antialias)
                std::swprintf(aaText, 96,
                              L"%dx AA (requested %dx; memory budget)", s.antialias,
                              result->requestedAA);
            else
                std::swprintf(aaText, 96, L"%dx AA", s.antialias);
            std::swprintf(line, 512,
                          L"Exported %dx%d, %ls, depth %d, %llu evals, %.0f ms%s",
                          s.width, s.height, aaText, s.max_depth_reached,
                          s.eval_count, s.ms, tail);
            setStatus(line);
            if (s.pixels_uncertain > 0) {
                std::swprintf(line, 512,
                              L"%d of %d pixels stayed undecided (a boundary runs "
                              L"through them at this resolution).\n"
                              L"%d pixels carry a measured edge coverage.\n\n"
                              L"Stopped because: %hs.",
                              s.pixels_uncertain, s.width * s.height,
                              s.pixels_partial, s.stop_text.c_str());
                MessageBoxW(hwnd, line, L"Export finished",
                            MB_ICONINFORMATION | MB_OK);
            }
        } else {
            setStatus(L"Export failed");
            std::wstring detail = toWide(result->error);
            if (result->errorCode != 0)
                detail += L" [" + toWide(gq_strerror(result->errorCode)) + L"]";
            MessageBoxW(hwnd, (L"Could not export PNG:\n" + detail).c_str(),
                        kTitle, MB_ICONERROR | MB_OK);
        }
        delete result;
        return 0;
    }
    case kMsgPrintDone: {
        auto *result = reinterpret_cast<PrintDone *>(lp);
        if (g.printThread.joinable())
            g.printThread.join();
        g.printCancel.reset();
        g.printDc = nullptr;
        if (!result)
            return 0;
        bool printed = false;
        std::string error = result->error;
        if (result->errorCode != 0)
            error += " [" + std::string(gq_strerror(result->errorCode)) + "]";
        if (result->rendered && result->dc) {
            HDC dc = result->dc;
            DOCINFOW di{};
            di.cbSize = sizeof(di);
            di.lpszDocName = L"GrafeqReborn Graph";
            if (StartDocW(dc, &di) > 0) {
                if (StartPage(dc) > 0) {
                    BITMAPINFO bi{};
                    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                    bi.bmiHeader.biWidth = result->imgW;
                    bi.bmiHeader.biHeight = -result->imgH;
                    bi.bmiHeader.biPlanes = 1;
                    bi.bmiHeader.biBitCount = 32;
                    bi.bmiHeader.biCompression = BI_RGB;
                    const double scale = std::min(
                        double(std::max(1, result->pageW - 2 * result->marginX)) /
                            result->imgW,
                        double(std::max(1, result->pageH - 2 * result->marginY)) /
                            result->imgH);
                    const int dstW = std::max(1, int(result->imgW * scale));
                    const int dstH = std::max(1, int(result->imgH * scale));
                    const int dstX = (result->pageW - dstW) / 2;
                    const int dstY = (result->pageH - dstH) / 2;
                    StretchDIBits(dc, dstX, dstY, dstW, dstH, 0, 0,
                                  result->imgW, result->imgH,
                                  result->bgra.data(), &bi, DIB_RGB_COLORS,
                                  SRCCOPY);
                    printed = EndPage(dc) > 0;
                }
                EndDoc(dc);
            } else {
                error = "StartDoc failed";
            }
        }
        if (result->dc)
            DeleteDC(result->dc);
        if (!printed) {
            setStatus(L"Printing failed: " +
                      toWide(error.empty() ? "unknown error" : error));
        } else {
            setStatus(L"Sent graph to printer");
            if (result->summary.stop_reason != GQ_STOP_FRONTIER_EXHAUSTED &&
                result->summary.stop_reason != GQ_STOP_TARGET_REACHED) {
                wchar_t line[512];
                std::swprintf(line, 512,
                              L"The print was sent before the proof finished (%hs).\n"
                              L"%d pixels stayed undecided at this resolution.",
                              result->summary.stop_text.c_str(),
                              result->summary.pixels_uncertain);
                MessageBoxW(hwnd, line, L"Print",
                            MB_ICONINFORMATION | MB_OK);
            }
        }
        delete result;
        return 0;
    }
    case kMsgRenderDone: {
        // The notification carries no frame: frames are coalesced in the
        // mailbox, and one drain delivers every pending (generation, layer).
        auto *out = reinterpret_cast<RenderOutput *>(lp);
        if (out) {
            handleRenderOutput(out);
            return 0;
        }
        drainFrames();
        return 0;
    }
    case kMsgViewChanged:
        // scheduleRender bumps the generation synchronously, so a wheel
        // zoom, drag, resize or view edit cannot leave a stale result that
        // arrives after GraphCanvas cleared its layer vector.
        updateViewControls();
        updateTitle();
        scheduleRender();
        return 0;
    case WM_COMMAND: {
        const int id = LOWORD(wp);
        const int code = HIWORD(wp);
        switch (id) {
        case CMD_NEW: doNew(); return 0;
        case CMD_OPEN: doOpen(); return 0;
        case CMD_IMPORTGQS: doImportGqs(); return 0;
        case CMD_SAVEGQS: doSaveGqs(); return 0;
        case CMD_SAVE: doSave(false); return 0;
        case CMD_SAVEAS: doSave(true); return 0;
        case CMD_EXPORT: doExport(); return 0;
        case CMD_PRINT: doPrint(); return 0;
        case CMD_PAGESETUP: choosePageSetup(); return 0;
        case CMD_EXIT: PostMessageW(hwnd, WM_CLOSE, 0, 0); return 0;
        case CMD_ZOOMIN: zoomView(0.8); return 0;
        case CMD_ZOOMOUT: zoomView(1.25); return 0;
        case CMD_RESETVIEW: resetView(); return 0;
        case CMD_GRID: case CMD_AXES: case CMD_TICKS: case CMD_UNCERTAIN:
        case CMD_POLAR: case CMD_GPU: case CMD_BINDING:
            toggleDisplay(id); return 0;
        case CMD_POLARSCOPE: choosePolarScope(); return 0;
        case CMD_BG: chooseBackground(); return 0;
        case CMD_ABOUT: doAbout(); return 0;
        case IDC_REL_LIST:
            if (code == LBN_SELCHANGE) {
                const int sel = int(SendMessageW(g.list, LB_GETCURSEL, 0, 0));
                if (sel >= 0 && sel < int(g.doc.relations.size())) {
                    g.selected = sel;
                    const RelationItem &rel = g.doc.relations[std::size_t(sel)];
                    setWindowText(g.edit, rel.expression);
                    SendMessageW(g.chkVisible, BM_SETCHECK,
                                 rel.visible ? BST_CHECKED : BST_UNCHECKED, 0);
                }
            }
            return 0;
        case IDC_BTN_ADD: addRelation(); return 0;
        case IDC_BTN_REMOVE: removeRelation(); return 0;
        case IDC_BTN_APPLY: applyRelationEdit(); return 0;
        case IDC_CHK_VISIBLE: applyVisible(); return 0;
        case IDC_BTN_VIEW_APPLY: applyViewControls(); return 0;
        case IDC_BTN_VIEW_RESET: resetView(); return 0;
        case IDC_CHK_GRID: case IDC_CHK_AXES: case IDC_CHK_TICKS: case IDC_CHK_UNCERTAIN: {
            g.doc.grid = SendMessageW(g.chkGrid, BM_GETCHECK, 0, 0) == BST_CHECKED;
            g.doc.axes = SendMessageW(g.chkAxes, BM_GETCHECK, 0, 0) == BST_CHECKED;
            g.doc.ticks = SendMessageW(g.chkTicks, BM_GETCHECK, 0, 0) == BST_CHECKED;
            g.doc.uncertain = SendMessageW(g.chkUncertain, BM_GETCHECK, 0, 0) == BST_CHECKED;
            checkMenuState();
            g.doc.modified = true;
            g.canvas.invalidate();
            updateTitle();
            return 0;
        }
        case IDC_EXAMPLES:
            if (code == CBN_SELCHANGE) {
                const int idx = int(SendMessageW(g.examples, CB_GETCURSEL, 0, 0));
                if (idx > 0 && idx <= int(sizeof(kBuiltinExamples) / sizeof(kBuiltinExamples[0]))) {
                    if (!confirmDiscardChanges()) {
                        SendMessageW(g.examples, CB_SETCURSEL, 0, 0);
                        return 0;
                    }
                    const BuiltinExample &ex = kBuiltinExamples[idx - 1];
                    resetDocument();
                    RelationItem rel;
                    rel.expression = ex.relation;
                    rel.color = kPalette[0];
                    std::string normalized, err, type;
                    if (gu::validateRelation(rel.expression, &normalized, &err, &type)) {
                        rel.expression = normalized;
                        rel.type = type;
                    }
                    g.doc.relations.push_back(rel);
                    g.doc.xmin = ex.xmin; g.doc.xmax = ex.xmax;
                    g.doc.ymin = ex.ymin; g.doc.ymax = ex.ymax;
                    const int polarPref = gu::relationPolarPreference(rel.expression);
                    if (polarPref >= 0) {
                        g.doc.polar = polarPref == 1;
                        if (g.doc.polar) {
                            g.doc.polarRMin = 0.0;
                            g.doc.polarRMax = 0.0;
                            g.doc.polarThetaMin = 0.0;
                            g.doc.polarThetaMax = 360.0;
                            g.doc.polarPanX = 0.0;
                            g.doc.polarPanY = 0.0;
                            if (std::string(ex.name) == "Polar sector") {
                                // The rose reaches the pole; cutting r < 0.5
                                // would punch a hole through the petals.  The
                                // theta wedge still shows just the upper half.
                                g.doc.polarRMin = 0.0;
                                g.doc.polarRMax = 3.0;
                                g.doc.polarThetaMin = 0.0;
                                g.doc.polarThetaMax = 180.0;
                            }
                        }
                    }
                    g.doc.modified = true;
                    SendMessageW(g.examples, CB_SETCURSEL, 0, 0);
                    updateAllControls();
                    g.canvas.invalidate();
                    scheduleRender();
                }
            }
            return 0;
        case IDC_QUALITY:
            if (code == CBN_SELCHANGE) {
                const int idx = int(SendMessageW(g.quality, CB_GETCURSEL, 0, 0));
                g.qualityTarget = idx == 0 ? 90.0 : idx == 2 ? 99.999 : idx == 3 ? 100.0 : 99.9;
                // Draft and Normal keep the 4 s interactive budget so a hard
                // relation cannot pin a core forever.  High and Complete are
                // an explicit opt-in: they run until the target is reached or
                // the view changes (the render is cancellable).
                g.renderTimeoutMs = idx >= 2 ? -1 : 4000;
                scheduleRender();
            }
            return 0;
        default: break;
        }
        break;
    }
    case WM_DRAWITEM: {
        auto *dis = reinterpret_cast<DRAWITEMSTRUCT *>(lp);
        if (dis->CtlID == IDC_REL_LIST) {
            const int idx = int(dis->itemID);
            const ui::Palette &p = ui::palette();
            const bool selected = (dis->itemState & ODS_SELECTED) != 0;
            HBRUSH bg = CreateSolidBrush(selected ? p.accentSoft : p.surface);
            FillRect(dis->hDC, &dis->rcItem, bg);
            DeleteObject(bg);
            if (selected) {
                // Accent bar on the leading edge marks the row that the
                // Expression field is currently editing.
                RECT bar = dis->rcItem;
                bar.right = bar.left + ui::scalePx(3);
                bar.top += ui::scalePx(5);
                bar.bottom -= ui::scalePx(5);
                ui::fillRounded(dis->hDC, bar, ui::scalePx(2), p.accent, 255, p.accent, 255);
            }
            if (idx >= 0 && idx < int(g.doc.relations.size())) {
                const RelationItem &rel = g.doc.relations[std::size_t(idx)];
                // Rounded swatch in the relation's own colour; a hidden
                // relation keeps the hue but loses its weight, so the list
                // shows which curves are on without reading the text.
                RECT sw = dis->rcItem;
                const int side = ui::scalePx(12);
                sw.left += ui::scalePx(selected ? 12 : 9);
                sw.right = sw.left + side;
                sw.top += ((sw.bottom - sw.top) - side) / 2;
                sw.bottom = sw.top + side;
                ui::fillRounded(dis->hDC, sw, ui::scalePx(3), rel.color,
                                rel.visible ? 255 : 80, rel.color,
                                rel.visible ? 255 : 150);
                RECT tr = dis->rcItem;
                tr.left = sw.right + ui::scalePx(9);
                tr.right -= ui::scalePx(6);
                ui::drawTextLine(dis->hDC, toWide(rel.expression), tr, ui::fontBody(),
                                 rel.visible ? p.text : p.textDisabled,
                                 DT_LEFT | DT_END_ELLIPSIS);
            }
            return TRUE;
        }
        break;
    }
    case WM_MEASUREITEM: {
        auto *mis = reinterpret_cast<MEASUREITEMSTRUCT *>(lp);
        if (mis->CtlID == IDC_REL_LIST) {
            mis->itemHeight = UINT(ui::scalePx(ui::metrics().rowH));
            return TRUE;
        }
        break;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT cr;
        GetClientRect(hwnd, &cr);
        if (cr.right > 0 && cr.bottom > 0) {
            HDC mem = CreateCompatibleDC(dc);
            HBITMAP bmp = CreateCompatibleBitmap(dc, cr.right, cr.bottom);
            HGDIOBJ old = SelectObject(mem, bmp);
            paintChrome(mem, cr.right, cr.bottom);
            const int rw = ps.rcPaint.right - ps.rcPaint.left;
            const int rh = ps.rcPaint.bottom - ps.rcPaint.top;
            if (rw > 0 && rh > 0)
                BitBlt(dc, ps.rcPaint.left, ps.rcPaint.top, rw, rh, mem,
                       ps.rcPaint.left, ps.rcPaint.top, SRCCOPY);
            SelectObject(mem, old);
            DeleteObject(bmp);
            DeleteDC(mem);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_CTLCOLORSTATIC:
        SetBkMode(reinterpret_cast<HDC>(wp), TRANSPARENT);
        SetTextColor(reinterpret_cast<HDC>(wp), ui::palette().textMuted);
        return reinterpret_cast<LRESULT>(g.bgBrush);
    case WM_CTLCOLOREDIT:
        SetBkMode(reinterpret_cast<HDC>(wp), TRANSPARENT);
        SetTextColor(reinterpret_cast<HDC>(wp), ui::palette().text);
        return reinterpret_cast<LRESULT>(g.fieldBrush);
    case WM_CTLCOLORLISTBOX:
        SetBkColor(reinterpret_cast<HDC>(wp), ui::palette().surface);
        SetTextColor(reinterpret_cast<HDC>(wp), ui::palette().text);
        return reinterpret_cast<LRESULT>(g.fieldBrush);
    case WM_CLOSE:
        if (g.doc.modified) {
            const int r = MessageBoxW(hwnd, L"Save changes before closing?", kTitle,
                                      MB_ICONQUESTION | MB_YESNOCANCEL);
            if (r == IDCANCEL)
                return 0;
            if (r == IDYES) {
                doSave(false);
                if (g.doc.modified)
                    return 0;
            }
        }
        DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY:
        // Cancel the in-flight render first (the worker polls this through
        // the cancel hook), then join it so no worker can touch Arb state or
        // post to a destroyed window after this point.
        ++g.generation;
        g.liveGeneration.store(g.generation);
        stopRenderWorker();
        if (g.exportCancel)
            g.exportCancel->store(true);
        if (g.exportThread.joinable())
            g.exportThread.join();
        if (g.printCancel)
            g.printCancel->store(true);
        if (g.printThread.joinable())
            g.printThread.join();
        if (g.printDc) {
            DeleteDC(g.printDc);
            g.printDc = nullptr;
        }
        if (g.bgBrush) {
            DeleteObject(g.bgBrush);
            g.bgBrush = nullptr;
        }
        if (g.fieldBrush) {
            DeleteObject(g.fieldBrush);
            g.fieldBrush = nullptr;
        }
        g.font = nullptr;
        ui::shutdown();
        PostQuitMessage(0);
        return 0;
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

// Per-monitor v2 awareness keeps the sidebar crisp when the window moves to a
// display with a different scale factor; the older system-DPI flag is the
// fallback for Windows versions that lack the API.
void enableDpiAwareness() {
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32) {
        typedef BOOL(WINAPI * SetContextFn)(HANDLE);
        void *raw = reinterpret_cast<void *>(GetProcAddress(user32, "SetProcessDpiAwarenessContext"));
        auto setContext = reinterpret_cast<SetContextFn>(raw);
        if (setContext && setContext(reinterpret_cast<HANDLE>(-4))) // PER_MONITOR_AWARE_V2
            return;
    }
    SetProcessDPIAware();
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    // The single-file build unpacks libflint-24.dll before anything can call
    // into it; the delay-load import keeps the loader from asking earlier.
    payload::prepare();
    enableDpiAwareness();
    g.instance = instance;
    std::wstring openPath;
    std::wstring exportPath;
    std::wstring exportReportPath;
    std::wstring gqsSavePath;
    std::wstring jsonSavePath;
    int exportWidth = 1600;
    int exportHeight = 1200;
    int exportDepth = 16;
    int exportAA = 2;
    bool exportRangeSet = false;
    bool exportOptionSet = false;
    bool printView = false;
    double exportXmin = 0.0, exportXmax = 0.0, exportYmin = 0.0, exportYmax = 0.0;
    int argc = 0;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (argv) {
        for (int i = 1; i < argc; ++i) {
            const std::wstring arg = argv[i];
            if (arg == L"--open" && i + 1 < argc)
                openPath = argv[++i];
            else if (arg == L"--export" && i + 1 < argc)
                exportPath = argv[++i];
            else if (arg == L"--width" && i + 1 < argc)
                exportWidth = std::clamp(_wtoi(argv[++i]), 64, 8192);
            else if (arg == L"--height" && i + 1 < argc)
                exportHeight = std::clamp(_wtoi(argv[++i]), 64, 8192);
            else if (arg == L"--export-depth" && i + 1 < argc) {
                exportDepth = std::clamp(_wtoi(argv[++i]), 4, 28);
                exportOptionSet = true;
            }
            else if (arg == L"--export-aa" && i + 1 < argc) {
                exportAA = std::clamp(_wtoi(argv[++i]), 1, 4);
                exportOptionSet = true;
            }
            else if (arg == L"--export-timeout" && i + 1 < argc) {
                g.exportTimeoutMs = std::max(0, _wtoi(argv[++i]));
                exportOptionSet = true;
            }
            else if (arg == L"--export-report" && i + 1 < argc) {
                exportReportPath = argv[++i];
                exportOptionSet = true;
            }
            else if (arg == L"--save-gqs" && i + 1 < argc)
                gqsSavePath = argv[++i];
            else if (arg == L"--save-json" && i + 1 < argc)
                jsonSavePath = argv[++i];
            else if (arg == L"--print-view")
                printView = true;
            else if (arg == L"--export-range") {
                if (i + 4 >= argc) {
                    std::fprintf(stderr,
                                 "error: --export-range needs xmin xmax ymin ymax\n");
                    return 2;
                }
                exportXmin = _wtof(argv[++i]);
                exportXmax = _wtof(argv[++i]);
                exportYmin = _wtof(argv[++i]);
                exportYmax = _wtof(argv[++i]);
                exportRangeSet = true;
                exportOptionSet = true;
            }
            else if (!arg.empty() && arg[0] != L'-' && openPath.empty())
                openPath = arg;
        }
        LocalFree(argv);
    }
    // Export options on their own would silently open a window and wait
    // forever; refuse instead of looking hung.
    if (exportOptionSet && exportPath.empty() && !printView) {
        std::fprintf(stderr,
                     "error: an export option was given without --export <png>\n"
                     "usage: GrafeqReborn.exe [file.gqjson|file.gqs] --export out.png "
                     "[--export-range xmin xmax ymin ymax] [--width w] [--height h] "
                     "[--export-depth d] [--export-aa n] [--export-timeout ms] "
                     "[--export-report path] | --save-gqs out.gqs | "
                     "--save-json out.gqjson | --print-view\n");
        return 2;
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = wndProc;
    wc.hInstance = instance;
    // Large and small icon both come from the resource so the title bar, the
    // taskbar and Alt-Tab agree, and each size is the one Windows asked for
    // instead of a resampled large bitmap.
    wc.hIcon = reinterpret_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(kAppIconId),
                                                 IMAGE_ICON, 0, 0, LR_DEFAULTSIZE));
    wc.hIconSm = reinterpret_cast<HICON>(LoadImageW(
        instance, MAKEINTRESOURCEW(kAppIconId), IMAGE_ICON,
        GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0));
    if (!wc.hIcon)
        wc.hIcon = LoadIconW(nullptr, MAKEINTRESOURCEW(32512));
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = kMainClass;
    RegisterClassExW(&wc);

    // Open at a comfortable size for the current display instead of a fixed
    // 1280x860 that looks cramped on a 150% monitor.
    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    const int workW = std::max(960, int(work.right - work.left));
    const int workH = std::max(640, int(work.bottom - work.top));
    const int winW = std::min(workW - 48, std::max(1240, workW * 86 / 100));
    const int winH = std::min(workH - 48, std::max(840, workH * 86 / 100));
    const int winX = work.left + (workW - winW) / 2;
    const int winY = work.top + (workH - winH) / 2;
    HWND hwnd = CreateWindowExW(0, kMainClass, kTitle,
                                WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN,
                                winX, winY, winW, winH,
                                nullptr, nullptr, instance, nullptr);
    if (!hwnd)
        return 1;
    ACCEL accels[] = {
        {FCONTROL | FVIRTKEY, 'N', CMD_NEW},
        {FCONTROL | FVIRTKEY, 'O', CMD_OPEN},
        {FCONTROL | FVIRTKEY, 'S', CMD_SAVE},
        {FCONTROL | FSHIFT | FVIRTKEY, 'S', CMD_SAVEAS},
        {FCONTROL | FVIRTKEY, 'E', CMD_EXPORT},
        {FCONTROL | FVIRTKEY, 'P', CMD_PRINT},
        {FVIRTKEY, VK_ADD, CMD_ZOOMIN},
        {FVIRTKEY, VK_SUBTRACT, CMD_ZOOMOUT},
    };
    g.accel = CreateAcceleratorTableW(accels, int(sizeof(accels) / sizeof(accels[0])));
    const bool headless =
        !exportPath.empty() || !gqsSavePath.empty() || !jsonSavePath.empty() ||
        printView;
    ShowWindow(hwnd, headless ? SW_HIDE : show);
    UpdateWindow(hwnd);
    // New documents use standard binding; loadJson() overrides this from the
    // file's bindingNormal flag.
    gq_set_binding_mode(1);
    if (!openPath.empty()) {
        std::string error;
        const std::string openExt = lowerExtension(toUtf8(openPath));
        const bool ok = (openExt == ".gqs" || openExt == ".gqf")
                            ? openGqs(toUtf8(openPath), error)
                            : loadJson(toUtf8(openPath), error);
        if (!ok) {
            // A headless run has no window to show the reason in, so the
            // diagnostic goes to stderr and the exit code stays 1.
            std::fprintf(stderr, "could not open %s: %s\n",
                         toUtf8(openPath).c_str(), error.c_str());
            if (headless) {
                DestroyWindow(hwnd);
                return 1;
            }
            MessageBoxW(hwnd, (L"Could not open file:\n" + toWide(error)).c_str(),
                        kTitle, MB_ICONERROR | MB_OK);
        }
    }
    if (printView) {
        // Print the view the document asks for, so a headless
        // render can be produced at exactly the box the file describes.
        std::printf("%.17g %.17g %.17g %.17g\n", g.doc.xmin, g.doc.xmax,
                    g.doc.ymin, g.doc.ymax);
        DestroyWindow(hwnd);
        return 0;
    }
    if (!jsonSavePath.empty()) {
        // Headless round trip: lets the test suite and scripts read a
        // document, save it again and compare what came out.
        const bool ok = saveJson(toUtf8(jsonSavePath));
        if (!ok)
            std::fprintf(stderr, "could not write json: %s\n",
                         toUtf8(jsonSavePath).c_str());
        DestroyWindow(hwnd);
        return ok ? 0 : 1;
    }
    if (!gqsSavePath.empty()) {
        std::string error;
        const bool ok = writeCurrentGqs(toUtf8(gqsSavePath), error);
        if (!ok)
            std::fprintf(stderr, "could not export gqs: %s\n", error.c_str());
        DestroyWindow(hwnd);
        return ok ? 0 : 1;
    }
    if (headless) {
        RenderSettings settings;
        settings.useViewBox = !exportRangeSet;
        settings.xmin = exportXmin;
        settings.xmax = exportXmax;
        settings.ymin = exportYmin;
        settings.ymax = exportYmax;
        settings.width = exportWidth;
        settings.height = exportHeight;
        settings.timeoutMs = g.exportTimeoutMs;
        settings.maxDepth = exportDepth;
        settings.antialias = exportAA;
        RenderSummary summary;
        RenderError error;
        const bool ok = exportGraphPng(g.doc, settings, toUtf8(exportPath), &error,
                                       &summary);
        // A machine-readable report so a build can be checked without opening
        // the PNG: every export states how exact it is, and why it stopped.
        // The window is a GUI subsystem program, so stdout only exists when the
        // caller redirected it; --export-report always lands in a file.
        std::string report;
        if (!ok) {
            const char *reason = gq_strerror(error.code);
            std::fprintf(stderr, "could not export png: %s: %s\n", reason,
                         error.message.c_str());
            report = std::string("error ") + reason + ": " + error.message + "\n";
        } else {
            char line[512];
            std::snprintf(line, sizeof(line),
                          "png %dx%d aa=%d depth=%d true=%d partial=%d uncertain=%d "
                          "stop=%s evals=%llu %.0f ms\n",
                          summary.width, summary.height, summary.antialias,
                          summary.max_depth_reached, summary.pixels_true,
                          summary.pixels_partial, summary.pixels_uncertain,
                          summary.stop_text.c_str(), summary.eval_count,
                          summary.ms);
            report = line;
            std::fputs(line, stdout);
        }
        if (!exportReportPath.empty() &&
            !writeFileUtf8(toUtf8(exportReportPath), report))
            std::fprintf(stderr, "could not write the export report\n");
        DestroyWindow(hwnd);
        return ok ? 0 : 1;
    }
    scheduleRender();

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (g.accel && TranslateAcceleratorW(hwnd, g.accel, &msg))
            continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (g.accel)
        DestroyAcceleratorTable(g.accel);
    if (g.font)
        DeleteObject(g.font);
    return int(msg.wParam);
}
