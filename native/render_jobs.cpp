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
#include "utf8_io.h"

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
#include <cstring>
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

#include "app_state.h"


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
        layer.lineWidth = item.lineWidth;
        layer.dashed = item.dashed;
        layer.opacity = item.opacity;
        layer.visible = true;
        layer.rgba.assign(count * 4, 0);
        for (size_t i = 0; i < count; ++i) {
            const unsigned char s = state[i];
            layer.rgba[i * 4 + 3] = s == 1 ? 255 : (s == 2 ? 105 : 0);
        }
        layer.state = std::move(state);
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

int progressiveCallback(const unsigned char *rgba, const unsigned char *state,
                        int width, int height,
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
    layer.lineWidth = job->rel.lineWidth;
    layer.dashed = job->rel.dashed;
    layer.opacity = job->rel.opacity;
    layer.visible = true;
    const std::size_t bytes = std::size_t(width) * std::size_t(height) * 4;
    layer.rgba.assign(rgba, rgba + bytes);
    // The verdict mask travels with the frame so the status readout reports
    // what the renderer proved, not what the paint weight happens to be.
    if (state)
        layer.state.assign(state, state + std::size_t(width) * std::size_t(height));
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
    out->expression = job->rel.expression;
    out->viewXMin = job->viewXMin;
    out->viewXMax = job->viewXMax;
    out->viewYMin = job->viewYMin;
    out->viewYMax = job->viewYMax;
    out->leaves = std::move(job->leaves);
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

    // The view box the CPU workers will render in, needed to decide whether a
    // cached frame of the same expression contains it (P1-6).
    double curXMin = g.doc.xmin, curXMax = g.doc.xmax;
    double curYMin = g.doc.ymin, curYMax = g.doc.ymax;
    viewBoxForCanvas(g.doc, width, height, curXMin, curXMax, curYMin, curYMax);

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
            const RelationItem &rel =
                g.doc.relations[std::size_t(visible[slot])];
            if (layer.width != width || layer.height != height ||
                layer.rgba.size() != std::size_t(width) * std::size_t(height) * 4 ||
                layer.color != rel.color || layer.lineWidth != rel.lineWidth ||
                layer.dashed != rel.dashed || layer.opacity != rel.opacity) {
                reuse = false;
                break;
            }
        }
    }
    if (reuse) {
        for (std::size_t slot = 0; slot < g.canvas.layers.size(); ++slot) {
            Layer &layer = g.canvas.layers[slot];
            std::fill(layer.rgba.begin(), layer.rgba.end(), 0);
            if (slot < visible.size()) {
                const RelationItem &rel =
                    g.doc.relations[std::size_t(visible[slot])];
                layer.lineWidth = rel.lineWidth;
                layer.dashed = rel.dashed;
                layer.opacity = rel.opacity;
            }
        }
        g.canvas.revealLayers();
    } else {
        std::vector<Layer> initial;
        initial.reserve(visible.size());
        for (int index : visible) {
            const RelationItem &rel = g.doc.relations[std::size_t(index)];
            Layer layer;
            layer.width = width;
            layer.height = height;
            layer.color = rel.color;
            layer.lineWidth = rel.lineWidth;
            layer.dashed = rel.dashed;
            layer.opacity = rel.opacity;
            layer.visible = true;
            layer.rgba.assign(std::size_t(width) * std::size_t(height) * 4, 0);
            initial.push_back(std::move(layer));
        }
        g.canvas.setLayers(std::move(initial));
    }
    g.previewShowing.assign(g.canvas.layers.size(), 0);
    g.rigorousShown.assign(g.canvas.layers.size(), 0);
    g.layerRelations = visible;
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
            const auto cit = g.leafCache.find(job->rel.expression);
            if (cit != g.leafCache.end() && cit->second.leaves &&
                !cit->second.leaves->empty() &&
                cit->second.xmin <= curXMin && curXMax <= cit->second.xmax &&
                cit->second.ymin <= curYMin && curYMax <= cit->second.ymax) {
                job->seed = cit->second.leaves;
                job->seedXMin = cit->second.xmin;
                job->seedXMax = cit->second.xmax;
                job->seedYMin = cit->second.ymin;
                job->seedYMax = cit->second.ymax;
            }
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
            const RelationItem &rel = g.doc.relations[std::size_t(visible[slot])];
            item.expression = rel.expression;
            item.color = rel.color;
            item.lineWidth = rel.lineWidth;
            item.dashed = rel.dashed;
            item.opacity = rel.opacity;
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
    job.viewXMin = vxmin;
    job.viewXMax = vxmax;
    job.viewYMin = vymin;
    job.viewYMax = vymax;
    // Previous-frame reuse (P1-6): start from the leaves of an earlier frame
    // of this expression when the new view lies inside the old one.  A first
    // frame, a view outside it or a curve render falls back to the root.
    const GqPrevLeaf *seed = nullptr;
    int seedCount = 0;
    if (job.seed && !job.seed->empty()) {
        seed = job.seed->data();
        seedCount = int(job.seed->size());
    }
    constexpr int kMaxLeaves = 65536;
    job.leaves.assign(std::size_t(kMaxLeaves), GqPrevLeaf{});
    int outCount = 0;
    const int ok = gq_render_progressive_state_seeded(
        job.rel.expression.c_str(), vxmin, vxmax,
        vymin, vymax, job.width, job.height,
        job.timeoutMs, job.target, progressiveCallback, &job,
        [](void *u) {
            auto *j = static_cast<ProgressJob *>(u);
            return (j && (g.liveGeneration.load() != j->generation ||
                          workerStop)) ? 1 : 0;
        },
        &job,
        seed, seedCount,
        job.seedXMin, job.seedXMax, job.seedYMin, job.seedYMax,
        job.leaves.data(), kMaxLeaves, &outCount,
        nullptr, 0, err, int(sizeof(err)), type, int(sizeof(type)), &stats);
    if (ok && outCount > 0 && outCount <= kMaxLeaves)
        job.leaves.resize(std::size_t(outCount));
    else
        job.leaves.clear();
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
    // The previous frame is in the old coordinate frame (or belongs to old
    // relations).  Hide it synchronously; the debounce below delays the new
    // render, and compositing the old pixels under the new axes would show a
    // visibly wrong image.
    g.canvas.hideLayers();
    SetTimer(g.hwnd, kRenderTimer, 180, nullptr);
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
            if (out->final && !out->leaves.empty() &&
                !out->expression.empty()) {
                // Previous-frame reuse (P1-6): publish this frame's leaves for
                // the next render of a contained view.  The vector is
                // immutable from here on, so workers may read it freely.
                AppState::LeafCache entry;
                entry.xmin = out->viewXMin;
                entry.xmax = out->viewXMax;
                entry.ymin = out->viewYMin;
                entry.ymax = out->viewYMax;
                entry.leaves = std::make_shared<const std::vector<GqPrevLeaf>>(
                    std::move(out->leaves));
                g.leafCache[out->expression] = std::move(entry);
                // Keep the cache bounded: a long editing session must not
                // accumulate leaves for every expression ever typed.
                while (g.leafCache.size() > 64)
                    g.leafCache.erase(g.leafCache.begin());
            }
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
