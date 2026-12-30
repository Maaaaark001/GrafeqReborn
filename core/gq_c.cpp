#include "gq_c.h"
#include "gq.hpp"
#include "gpu_preview.h"

#include <algorithm>
#include <cstddef>
#include <cstring>

namespace {

void copyText(const std::string &text, char *buf, int size) {
    if (!buf || size <= 0)
        return;
    const size_t n = std::min(text.size(), size_t(size - 1));
    std::memcpy(buf, text.data(), n);
    buf[n] = '\0';
}

// Reason for the last failure on this thread; gq_last_error() reads it.
// Thread-local because a caller may render on several threads at once.
thread_local int gLastError = GQ_OK;

void fail(int code, const std::string &text, char *buf, int size) {
    gLastError = code;
    copyText(text, buf, size);
}

} // namespace

extern "C" {

void gq_set_binding_mode(int normal) {
    gq::setBindingMode(normal ? gq::BindingMode::Normal
                              : gq::BindingMode::Compat);
}

int gq_get_binding_mode(void) {
    return gq::getBindingMode() == gq::BindingMode::Normal ? 1 : 0;
}

int gq_parse(const char *relation,
             char *errbuf, int errbuf_size,
             char *typebuf, int typebuf_size) {
    gLastError = GQ_OK;
    if (errbuf && errbuf_size > 0)
        errbuf[0] = '\0';
    if (typebuf && typebuf_size > 0)
        typebuf[0] = '\0';
    if (!relation) {
        fail(GQ_ERR_INVALID_ARGUMENT, "missing relation", errbuf, errbuf_size);
        return 0;
    }
    gq::Relation rel;
    gq::ParseError err;
    if (!gq::parseRelation(relation, rel, err)) {
        fail(GQ_ERR_PARSE, err.message, errbuf, errbuf_size);
        return 0;
    }
    copyText(gq::relationTypeName(rel), typebuf, typebuf_size);
    return 1;
}

static void storeStats(GqStats *stats, const gq::RenderResult &res) {
    if (!stats)
        return;
    const int callerSize = stats->struct_size;
    const int cap = (callerSize <= 0 || callerSize > int(sizeof(GqStats)))
                        ? int(sizeof(GqStats))
                        : callerSize;
    auto fits = [cap](std::size_t off, std::size_t len) {
        return off + len <= std::size_t(cap);
    };
#define GQ_SET(field, value)                                                   \
    do {                                                                       \
        if (fits(offsetof(GqStats, field), sizeof(stats->field)))              \
            stats->field = (value);                                            \
    } while (0)
    GQ_SET(struct_size, int(sizeof(GqStats)));
    GQ_SET(pixels_true, res.pixels_true);
    GQ_SET(pixels_uncertain, res.pixels_uncertain);
    GQ_SET(pixels_complete, res.pixels_complete);
    GQ_SET(pixels_partial, res.pixels_partial);
    GQ_SET(complete, res.complete ? 1 : 0);
    GQ_SET(timed_out, res.timed_out ? 1 : 0);
    GQ_SET(stop_reason, int(res.stop_reason));
    GQ_SET(max_depth_reached, res.max_depth_reached);
    GQ_SET(antialias, res.antialias_applied);
    GQ_SET(eval_count, res.eval_count);
    GQ_SET(time_ms, res.time_ms);
#undef GQ_SET
}

// Clear only the bytes the caller says it allocated.  A caller built against
// an older header may pass a smaller GqStats; memset(sizeof(GqStats)) would
// write past its object.  struct_size is field zero in every ABI version.
static void clearStats(GqStats *stats) {
    if (!stats)
        return;
    const int callerSize = stats->struct_size;
    const int cap = (callerSize <= 0 || callerSize > int(sizeof(GqStats)))
                        ? int(sizeof(GqStats))
                        : callerSize;
    std::memset(stats, 0, size_t(cap));
    stats->struct_size = callerSize;
}

int gq_abi_version(void) {
    return GQ_ABI_VERSION;
}

int gq_last_error(void) {
    return gLastError;
}

const char *gq_strerror(int code) {
    switch (code) {
    case GQ_OK: return "no error";
    case GQ_ERR_INVALID_ARGUMENT: return "invalid argument";
    case GQ_ERR_PARSE: return "relation could not be parsed";
    case GQ_ERR_RENDER: return "rendering failed";
    case GQ_ERR_OUTPUT_TOO_SMALL: return "output buffer too small";
    case GQ_ERR_UNSUPPORTED: return "feature not available on this machine";
    case GQ_ERR_IO: return "could not access the file";
    }
    return "unknown error";
}

static int renderCommon(const char *relation,
              double xmin, double xmax, double ymin, double ymax,
              int width, int height, int timeout_ms, int max_depth,
              int antialias,
              unsigned char *rgba_out, int rgba_size,
              char *errbuf, int errbuf_size,
              char *typebuf, int typebuf_size,
              GqStats *stats,
              GqCancelCallback cancel_cb = nullptr,
              void *cancel_user = nullptr) {
    gLastError = GQ_OK;
    if (errbuf && errbuf_size > 0)
        errbuf[0] = '\0';
    if (typebuf && typebuf_size > 0)
        typebuf[0] = '\0';
    clearStats(stats);
    if (!relation) {
        fail(GQ_ERR_INVALID_ARGUMENT, "missing relation", errbuf, errbuf_size);
        return 0;
    }
    gq::Relation rel;
    gq::ParseError err;
    if (!gq::parseRelation(relation, rel, err)) {
        fail(GQ_ERR_PARSE, err.message, errbuf, errbuf_size);
        return 0;
    }
    gq::RenderOptions opts;
    opts.xmin = xmin;
    opts.xmax = xmax;
    opts.ymin = ymin;
    opts.ymax = ymax;
    opts.width = width;
    opts.height = height;
    opts.timeout_ms = timeout_ms;
    opts.max_depth = max_depth > 0 ? max_depth : 16;
    // The C API is the export path: measured coverage, not the preview's
    // flat tint on undecided pixels.
    opts.antialias = antialias < 1 ? 1 : antialias;
    opts.preview_antialias = false;
    if (cancel_cb) {
        opts.cancelled = [cancel_cb, cancel_user]() {
            return cancel_cb(cancel_user) != 0;
        };
    }
    gq::RenderResult res;
    if (!gq::renderRelation(rel, opts, res)) {
        fail(GQ_ERR_RENDER, "rendering failed", errbuf, errbuf_size);
        return 0;
    }
    const size_t need = size_t(res.width) * size_t(res.height) * 4;
    if (!rgba_out || rgba_size < int(need)) {
        fail(GQ_ERR_OUTPUT_TOO_SMALL, "output buffer too small", errbuf, errbuf_size);
        return 0;
    }
    std::memcpy(rgba_out, res.rgba.data(), need);
    copyText(gq::relationTypeName(rel), typebuf, typebuf_size);
    storeStats(stats, res);
    return 1;
}

static int renderProgressiveCommon(const char *relation,
                          double xmin, double xmax, double ymin, double ymax,
                          int width, int height, int timeout_ms,
                          double target_percent,
                          GqProgressCallback callback, void *user,
                          GqProgressStateCallback state_callback,
                          GqCancelCallback cancel_cb, void *cancel_user,
                          unsigned char *rgba_out, int rgba_size,
                          char *errbuf, int errbuf_size,
                          char *typebuf, int typebuf_size,
                          GqStats *stats,
                          const GqPrevLeaf *prev_leaves = nullptr,
                          int prev_count = 0,
                          double prev_xmin = 0.0, double prev_xmax = 0.0,
                          double prev_ymin = 0.0, double prev_ymax = 0.0,
                          GqPrevLeaf *out_leaves = nullptr,
                          int out_capacity = 0,
                          int *out_count = nullptr) {
    gLastError = GQ_OK;
    if (errbuf && errbuf_size > 0)
        errbuf[0] = '\0';
    if (typebuf && typebuf_size > 0)
        typebuf[0] = '\0';
    clearStats(stats);
    if (!relation) {
        fail(GQ_ERR_INVALID_ARGUMENT, "missing relation", errbuf, errbuf_size);
        return 0;
    }
    gq::Relation rel;
    gq::ParseError err;
    if (!gq::parseRelation(relation, rel, err)) {
        fail(GQ_ERR_PARSE, err.message, errbuf, errbuf_size);
        return 0;
    }
    gq::RenderOptions opts;
    opts.xmin = xmin;
    opts.xmax = xmax;
    opts.ymin = ymin;
    opts.ymax = ymax;
    opts.width = width;
    opts.height = height;
    opts.timeout_ms = timeout_ms;
    opts.max_depth = 16;
    std::vector<gq::PrevLeaf> prev;
    if (prev_leaves && prev_count > 0) {
        prev.reserve(size_t(prev_count));
        for (int i = 0; i < prev_count; ++i) {
            const GqPrevLeaf &p = prev_leaves[i];
            prev.push_back(gq::PrevLeaf{
                gq::Box{p.x0, p.x1, p.y0, p.y1},
                static_cast<unsigned char>(p.verdict & 0xff)});
        }
        opts.previous_leaves = &prev;
        opts.previous_view =
            gq::Box{prev_xmin, prev_xmax, prev_ymin, prev_ymax};
    }
    opts.keep_leaves = out_leaves != nullptr && out_capacity > 0;
    // A state-aware caller needs the verdict mask, not only the paint
    // weights in rgba, on every frame.
    if (state_callback)
        opts.keep_state = true;
    if (cancel_cb) {
        opts.cancelled = [cancel_cb, cancel_user]() {
            return cancel_cb(cancel_user) != 0;
        };
    }
    const size_t need = size_t(width) * size_t(height) * 4;
    if (rgba_out && rgba_size < int(need)) {
        fail(GQ_ERR_OUTPUT_TOO_SMALL, "output buffer too small", errbuf, errbuf_size);
        return 0;
    }
    struct CallbackCtx {
        GqProgressCallback callback = nullptr;
        GqProgressStateCallback state_callback = nullptr;
        void *user = nullptr;
        unsigned char *rgba_out = nullptr;
        int rgba_size = 0;
        GqStats *stats = nullptr;
    } ctx;
    ctx.callback = callback;
    ctx.state_callback = state_callback;
    ctx.user = user;
    ctx.rgba_out = rgba_out;
    ctx.rgba_size = rgba_size;
    ctx.stats = stats;
    auto progress = [](const gq::RenderResult &res, void *user) -> bool {
        auto *c = static_cast<CallbackCtx *>(user);
        const size_t bytes = size_t(res.width) * size_t(res.height) * 4;
        if (c->rgba_out && c->rgba_size >= int(bytes))
            std::memcpy(c->rgba_out, res.rgba.data(), bytes);
        GqStats st{};
        st.struct_size = int(sizeof(GqStats));
        st.pixels_true = res.pixels_true;
        st.pixels_uncertain = res.pixels_uncertain;
        st.pixels_complete = res.pixels_complete;
        st.pixels_partial = res.pixels_partial;
        st.complete = res.complete ? 1 : 0;
        st.timed_out = res.timed_out ? 1 : 0;
        st.stop_reason = int(res.stop_reason);
        st.max_depth_reached = res.max_depth_reached;
        st.antialias = res.antialias_applied;
        st.eval_count = res.eval_count;
        st.time_ms = res.time_ms;
        storeStats(c->stats, res);
        if (c->state_callback) {
            const size_t n = size_t(res.width) * size_t(res.height);
            // A frame whose verdict mask is missing is still delivered, with
            // every pixel marked undecided: a caller that reads the mask must
            // not mistake an absent channel for "all false".
            static thread_local std::vector<unsigned char> missing;
            const unsigned char *mask = res.state.data();
            if (res.state.size() != n) {
                missing.assign(n, 2);
                mask = missing.data();
            }
            return c->state_callback(res.rgba.data(), mask, res.width,
                                     res.height, &st, c->user) != 0;
        }
        if (!c->callback)
            return true;
        return c->callback(res.rgba.data(), res.width, res.height, &st, c->user) != 0;
    };
    gq::RenderResult res;
    if (!gq::renderRelationProgressive(rel, opts, target_percent, progress, &ctx, res)) {
        fail(GQ_ERR_RENDER, "rendering failed", errbuf, errbuf_size);
        return 0;
    }
    if (rgba_out) {
        const size_t bytes = std::min(need, size_t(rgba_size));
        if (bytes > 0)
            std::memcpy(rgba_out, res.rgba.data(), bytes);
    }
    copyText(gq::relationTypeName(rel), typebuf, typebuf_size);
    if (out_count)
        *out_count = int(res.leaves.size());
    if (out_leaves && out_capacity > 0) {
        const int n = std::min(int(res.leaves.size()), out_capacity);
        for (int i = 0; i < n; ++i) {
            const gq::PrevLeaf &L = res.leaves[size_t(i)];
            out_leaves[i].x0 = L.box.x0;
            out_leaves[i].x1 = L.box.x1;
            out_leaves[i].y0 = L.box.y0;
            out_leaves[i].y1 = L.box.y1;
            out_leaves[i].verdict = L.verdict;
        }
    }
    storeStats(stats, res);
    return 1;
}

int gq_render(const char *relation,
              double xmin, double xmax, double ymin, double ymax,
              int width, int height, int timeout_ms,
              unsigned char *rgba_out, int rgba_size,
              char *errbuf, int errbuf_size,
              char *typebuf, int typebuf_size,
              GqStats *stats) {
    return renderCommon(relation, xmin, xmax, ymin, ymax, width, height,
                        timeout_ms, 16, 1, rgba_out, rgba_size, errbuf,
                        errbuf_size, typebuf, typebuf_size, stats);
}

int gq_render_depth(const char *relation,
                    double xmin, double xmax, double ymin, double ymax,
                    int width, int height, int timeout_ms, int max_depth,
                    unsigned char *rgba_out, int rgba_size,
                    char *errbuf, int errbuf_size,
                    char *typebuf, int typebuf_size,
                    GqStats *stats) {
    return renderCommon(relation, xmin, xmax, ymin, ymax, width, height,
                        timeout_ms, max_depth, 1, rgba_out, rgba_size, errbuf,
                        errbuf_size, typebuf, typebuf_size, stats);
}

int gq_render_ex(const char *relation,
                 double xmin, double xmax, double ymin, double ymax,
                 int width, int height, int timeout_ms, int max_depth,
                 int antialias,
                 unsigned char *rgba_out, int rgba_size,
                 char *errbuf, int errbuf_size,
                 char *typebuf, int typebuf_size,
                 GqStats *stats) {
    return renderCommon(relation, xmin, xmax, ymin, ymax, width, height,
                        timeout_ms, max_depth, antialias, rgba_out,
                        rgba_size, errbuf, errbuf_size, typebuf, typebuf_size,
                        stats);
}

int gq_render_ex_cancel(const char *relation,
                        double xmin, double xmax, double ymin, double ymax,
                        int width, int height, int timeout_ms, int max_depth,
                        int antialias,
                        GqCancelCallback cancel_cb, void *cancel_user,
                        unsigned char *rgba_out, int rgba_size,
                        char *errbuf, int errbuf_size,
                        char *typebuf, int typebuf_size,
                        GqStats *stats) {
    return renderCommon(relation, xmin, xmax, ymin, ymax, width, height,
                        timeout_ms, max_depth, antialias, rgba_out,
                        rgba_size, errbuf, errbuf_size, typebuf, typebuf_size,
                        stats, cancel_cb, cancel_user);
}

const char *gq_stop_reason_name(int reason) {
    return gq::stopReasonName(gq::StopReason(reason));
}

int gq_render_progressive(const char *relation,
                          double xmin, double xmax, double ymin, double ymax,
                          int width, int height, int timeout_ms,
                          double target_percent,
                          GqProgressCallback callback, void *user,
                          unsigned char *rgba_out, int rgba_size,
                          char *errbuf, int errbuf_size,
                          char *typebuf, int typebuf_size,
                          GqStats *stats) {
    return renderProgressiveCommon(relation, xmin, xmax, ymin, ymax,
                                   width, height, timeout_ms, target_percent,
                                   callback, user, nullptr, nullptr, nullptr,
                                   rgba_out, rgba_size, errbuf, errbuf_size,
                                   typebuf, typebuf_size, stats);
}

int gq_render_progressive_cancel(const char *relation,
                                 double xmin, double xmax,
                                 double ymin, double ymax,
                                 int width, int height, int timeout_ms,
                                 double target_percent,
                                 GqProgressCallback callback, void *user,
                                 GqCancelCallback cancel_cb,
                                 void *cancel_user,
                                 unsigned char *rgba_out, int rgba_size,
                                 char *errbuf, int errbuf_size,
                                 char *typebuf, int typebuf_size,
                                 GqStats *stats) {
    return renderProgressiveCommon(relation, xmin, xmax, ymin, ymax,
                                   width, height, timeout_ms, target_percent,
                                   callback, user, nullptr, cancel_cb,
                                   cancel_user,
                                   rgba_out, rgba_size, errbuf, errbuf_size,
                                   typebuf, typebuf_size, stats);
}

const char *gq_version(void) {
    return "GrafeqReborn core 1.0";
}

int gq_render_progressive_seeded(const char *relation,
                                 double xmin, double xmax,
                                 double ymin, double ymax,
                                 int width, int height, int timeout_ms,
                                 double target_percent,
                                 GqProgressCallback callback, void *user,
                                 GqCancelCallback cancel_cb,
                                 void *cancel_user,
                                 const GqPrevLeaf *prev_leaves, int prev_count,
                                 double prev_xmin, double prev_xmax,
                                 double prev_ymin, double prev_ymax,
                                 GqPrevLeaf *out_leaves, int out_capacity,
                                 int *out_count,
                                 unsigned char *rgba_out, int rgba_size,
                                 char *errbuf, int errbuf_size,
                                 char *typebuf, int typebuf_size,
                                 GqStats *stats) {
    return renderProgressiveCommon(relation, xmin, xmax, ymin, ymax, width,
                                   height, timeout_ms, target_percent, callback,
                                   user, nullptr, cancel_cb, cancel_user,
                                   rgba_out,
                                   rgba_size, errbuf, errbuf_size, typebuf,
                                   typebuf_size, stats, prev_leaves, prev_count,
                                   prev_xmin, prev_xmax, prev_ymin, prev_ymax,
                                   out_leaves, out_capacity, out_count);
}

int gq_render_progressive_state_seeded(const char *relation,
                                       double xmin, double xmax,
                                       double ymin, double ymax,
                                       int width, int height, int timeout_ms,
                                       double target_percent,
                                       GqProgressStateCallback callback,
                                       void *user,
                                       GqCancelCallback cancel_cb,
                                       void *cancel_user,
                                       const GqPrevLeaf *prev_leaves,
                                       int prev_count,
                                       double prev_xmin, double prev_xmax,
                                       double prev_ymin, double prev_ymax,
                                       GqPrevLeaf *out_leaves,
                                       int out_capacity, int *out_count,
                                       unsigned char *rgba_out, int rgba_size,
                                       char *errbuf, int errbuf_size,
                                       char *typebuf, int typebuf_size,
                                       GqStats *stats) {
    return renderProgressiveCommon(relation, xmin, xmax, ymin, ymax, width,
                                   height, timeout_ms, target_percent, nullptr,
                                   user, callback, cancel_cb, cancel_user,
                                   rgba_out, rgba_size, errbuf, errbuf_size,
                                   typebuf, typebuf_size, stats, prev_leaves,
                                   prev_count, prev_xmin, prev_xmax, prev_ymin,
                                   prev_ymax, out_leaves, out_capacity,
                                   out_count);
}

int gq_gpu_preview(const char *relation,
                   double xmin, double xmax, double ymin, double ymax,
                   int width, int height,
                   unsigned char *state_out, int state_size,
                   char *errbuf, int errbuf_size,
                   GqGpuPreviewStats *stats) {
    gLastError = GQ_OK;
    if (errbuf && errbuf_size > 0)
        errbuf[0] = '\0';
    if (!relation || !state_out || width <= 0 || height <= 0 ||
        state_size < width * height) {
        fail(GQ_ERR_INVALID_ARGUMENT, "invalid gpu preview buffer", errbuf, errbuf_size);
        return 0;
    }
    gq::Relation rel;
    gq::ParseError perr;
    if (!gq::parseRelation(relation, rel, perr)) {
        fail(GQ_ERR_PARSE, perr.message, errbuf, errbuf_size);
        return 0;
    }
    gq::GpuPreviewOptions opts;
    opts.xmin = xmin; opts.xmax = xmax; opts.ymin = ymin; opts.ymax = ymax;
    opts.width = width; opts.height = height;
    gq::GpuPreviewResult res;
    if (!gq::gpuPreview(rel, opts, res)) {
        fail(GQ_ERR_UNSUPPORTED, res.error, errbuf, errbuf_size);
        return 0;
    }
    std::memcpy(state_out, res.state.data(), res.state.size());
    if (stats) {
        stats->width = res.width;
        stats->height = res.height;
        stats->pixels_true = res.pixels_true;
        stats->pixels_uncertain = res.pixels_uncertain;
        stats->compile_ms = res.compile_ms;
        stats->total_ms = res.total_ms;
        copyText(res.device, stats->device, int(sizeof(stats->device)));
    }
    return 1;
}

} // extern "C"
