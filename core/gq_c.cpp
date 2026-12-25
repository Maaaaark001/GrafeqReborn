#include "gq_c.h"
#include "gq.hpp"
#include "gpu_preview.h"

#include <algorithm>
#include <cstring>

namespace {

void copyText(const std::string &text, char *buf, int size) {
    if (!buf || size <= 0)
        return;
    const size_t n = std::min(text.size(), size_t(size - 1));
    std::memcpy(buf, text.data(), n);
    buf[n] = '\0';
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
    if (errbuf && errbuf_size > 0)
        errbuf[0] = '\0';
    if (typebuf && typebuf_size > 0)
        typebuf[0] = '\0';
    if (!relation) {
        copyText("missing relation", errbuf, errbuf_size);
        return 0;
    }
    gq::Relation rel;
    gq::ParseError err;
    if (!gq::parseRelation(relation, rel, err)) {
        copyText(err.message, errbuf, errbuf_size);
        return 0;
    }
    copyText(gq::relationTypeName(rel), typebuf, typebuf_size);
    return 1;
}

static int renderCommon(const char *relation,
              double xmin, double xmax, double ymin, double ymax,
              int width, int height, int timeout_ms, int max_depth,
              int antialias,
              unsigned char *rgba_out, int rgba_size,
              char *errbuf, int errbuf_size,
              char *typebuf, int typebuf_size,
              GqStats *stats) {
    if (errbuf && errbuf_size > 0)
        errbuf[0] = '\0';
    if (typebuf && typebuf_size > 0)
        typebuf[0] = '\0';
    if (stats)
        std::memset(stats, 0, sizeof(*stats));
    if (!relation) {
        copyText("missing relation", errbuf, errbuf_size);
        return 0;
    }
    gq::Relation rel;
    gq::ParseError err;
    if (!gq::parseRelation(relation, rel, err)) {
        copyText(err.message, errbuf, errbuf_size);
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
    gq::RenderResult res;
    if (!gq::renderRelation(rel, opts, res)) {
        copyText("rendering failed", errbuf, errbuf_size);
        return 0;
    }
    const size_t need = size_t(res.width) * size_t(res.height) * 4;
    if (!rgba_out || rgba_size < int(need)) {
        copyText("output buffer too small", errbuf, errbuf_size);
        return 0;
    }
    std::memcpy(rgba_out, res.rgba.data(), need);
    copyText(gq::relationTypeName(rel), typebuf, typebuf_size);
    if (stats) {
        stats->pixels_true = res.pixels_true;
        stats->pixels_uncertain = res.pixels_uncertain;
        stats->pixels_complete = res.pixels_complete;
        stats->pixels_partial = res.pixels_partial;
        stats->complete = res.complete ? 1 : 0;
        stats->timed_out = res.timed_out ? 1 : 0;
        stats->stop_reason = int(res.stop_reason);
        stats->max_depth_reached = res.max_depth_reached;
        stats->antialias = res.antialias_applied;
        stats->eval_count = res.eval_count;
        stats->time_ms = res.time_ms;
    }
    return 1;
}

static int renderProgressiveCommon(const char *relation,
                          double xmin, double xmax, double ymin, double ymax,
                          int width, int height, int timeout_ms,
                          double target_percent,
                          GqProgressCallback callback, void *user,
                          GqCancelCallback cancel_cb, void *cancel_user,
                          unsigned char *rgba_out, int rgba_size,
                          char *errbuf, int errbuf_size,
                          char *typebuf, int typebuf_size,
                          GqStats *stats) {
    if (errbuf && errbuf_size > 0)
        errbuf[0] = '\0';
    if (typebuf && typebuf_size > 0)
        typebuf[0] = '\0';
    if (stats)
        std::memset(stats, 0, sizeof(*stats));
    if (!relation) {
        copyText("missing relation", errbuf, errbuf_size);
        return 0;
    }
    gq::Relation rel;
    gq::ParseError err;
    if (!gq::parseRelation(relation, rel, err)) {
        copyText(err.message, errbuf, errbuf_size);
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
    if (cancel_cb) {
        opts.cancelled = [cancel_cb, cancel_user]() {
            return cancel_cb(cancel_user) != 0;
        };
    }
    const size_t need = size_t(width) * size_t(height) * 4;
    if (rgba_out && rgba_size < int(need)) {
        copyText("output buffer too small", errbuf, errbuf_size);
        return 0;
    }
    struct CallbackCtx {
        GqProgressCallback callback = nullptr;
        void *user = nullptr;
        unsigned char *rgba_out = nullptr;
        int rgba_size = 0;
        GqStats *stats = nullptr;
    } ctx;
    ctx.callback = callback;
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
        if (c->stats)
            *c->stats = st;
        if (!c->callback)
            return true;
        return c->callback(res.rgba.data(), res.width, res.height, &st, c->user) != 0;
    };
    gq::RenderResult res;
    if (!gq::renderRelationProgressive(rel, opts, target_percent, progress, &ctx, res)) {
        copyText("rendering failed", errbuf, errbuf_size);
        return 0;
    }
    if (rgba_out) {
        const size_t bytes = std::min(need, size_t(rgba_size));
        if (bytes > 0)
            std::memcpy(rgba_out, res.rgba.data(), bytes);
    }
    copyText(gq::relationTypeName(rel), typebuf, typebuf_size);
    if (stats) {
        stats->pixels_true = res.pixels_true;
        stats->pixels_uncertain = res.pixels_uncertain;
        stats->pixels_complete = res.pixels_complete;
        stats->pixels_partial = res.pixels_partial;
        stats->complete = res.complete ? 1 : 0;
        stats->timed_out = res.timed_out ? 1 : 0;
        stats->stop_reason = int(res.stop_reason);
        stats->max_depth_reached = res.max_depth_reached;
        stats->antialias = res.antialias_applied;
        stats->eval_count = res.eval_count;
        stats->time_ms = res.time_ms;
    }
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
                                   callback, user, nullptr, nullptr,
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
                                   callback, user, cancel_cb, cancel_user,
                                   rgba_out, rgba_size, errbuf, errbuf_size,
                                   typebuf, typebuf_size, stats);
}

const char *gq_version(void) {
    return "GrafeqReborn core 1.0";
}

int gq_gpu_preview(const char *relation,
                   double xmin, double xmax, double ymin, double ymax,
                   int width, int height,
                   unsigned char *state_out, int state_size,
                   char *errbuf, int errbuf_size,
                   GqGpuPreviewStats *stats) {
    if (errbuf && errbuf_size > 0)
        errbuf[0] = '\0';
    if (!relation || !state_out || width <= 0 || height <= 0 ||
        state_size < width * height) {
        copyText("invalid gpu preview buffer", errbuf, errbuf_size);
        return 0;
    }
    gq::Relation rel;
    gq::ParseError perr;
    if (!gq::parseRelation(relation, rel, perr)) {
        copyText(perr.message, errbuf, errbuf_size);
        return 0;
    }
    gq::GpuPreviewOptions opts;
    opts.xmin = xmin; opts.xmax = xmax; opts.ymin = ymin; opts.ymax = ymax;
    opts.width = width; opts.height = height;
    gq::GpuPreviewResult res;
    if (!gq::gpuPreview(rel, opts, res)) {
        copyText(res.error, errbuf, errbuf_size);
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
