#ifndef GQ_C_H
#define GQ_C_H

#ifdef __cplusplus
extern "C" {
#endif

/* ABI contract:
   - Every `char *` in this API is UTF-8, including file paths.
   - GqStats is versioned by its first field.  Set
     `stats.struct_size = sizeof(GqStats)` before the first call; the library
     writes only the fields that fit, so a caller compiled against an older
     header keeps working.  A zero struct_size means "current size".
   - gq_abi_version() reports the layout this binary was built with.
   - Calls are independent unless stated otherwise; the only process-wide
     state is the binding mode (gq_set_binding_mode) and the GPU cache. */
/* 3: added the GqError codes and gq_last_error().  Purely additive: no
   existing signature changed, so a version-2 caller keeps working. */
#define GQ_ABI_VERSION 3
int gq_abi_version(void);

typedef struct GqStats {
    int struct_size;      /* sizeof(GqStats) */
    int pixels_true;
    int pixels_uncertain;
    int pixels_complete;
    int pixels_partial;   /* antialiased edge pixels: 0 < coverage < 1 */
    int complete;
    int timed_out;
    int stop_reason;      /* GqStopReason: why refinement stopped */
    int max_depth_reached;/* deepest quadtree level actually used */
    int antialias;        /* supersampling factor that was applied */
    unsigned long long eval_count;
    double time_ms;
} GqStats;

/* Why refinement stopped.  A render that reports pixels_uncertain > 0 can
   stop for very different reasons, and the difference matters to a user:
   GQ_STOP_LEAF_LIMIT means the leftovers are pixels that genuinely straddle
   a boundary (a curve passing through them), while GQ_STOP_TIMEOUT or
   GQ_STOP_DEPTH_CAP mean the renderer simply ran out of budget and a finer
   pass would still help. */
enum GqStopReason {
    GQ_STOP_UNKNOWN = 0,
    GQ_STOP_TARGET_REACHED,
    GQ_STOP_FRONTIER_EXHAUSTED,
    GQ_STOP_LEAF_LIMIT,
    GQ_STOP_DEPTH_CAP,
    GQ_STOP_TIMEOUT,
    GQ_STOP_CANCELLED,
};
const char *gq_stop_reason_name(int reason);

/* Progressive callback.  rgba has the same format as gq_render.  Return 0 to
   cancel refinement; return nonzero to continue. */
typedef int (*GqProgressCallback)(const unsigned char *rgba,
                                  int width, int height,
                                  const GqStats *stats, void *user);
/* Progressive callback that also receives the renderer's verdict mask:
   width*height bytes, 0 = proven false, 1 = proven true, 2 = undecided.
   The rgba alpha is a paint weight (measured coverage for an equality curve,
   a flat 105 for an undecided pixel), so it cannot be read back as the
   verdict; this mask can.  Same return convention as GqProgressCallback. */
typedef int (*GqProgressStateCallback)(const unsigned char *rgba,
                                       const unsigned char *state,
                                       int width, int height,
                                       const GqStats *stats, void *user);
/* Cooperative cancellation callback for progressive rendering; return
   nonzero when the caller no longer needs this render. */
typedef int (*GqCancelCallback)(void *user);

/* A leaf of an earlier preview frame, for previous-frame reuse (P1-6).
   verdict: 0 = proven false, 1 = proven true, 2 = still undecided.  The
   leaves of one frame partition its view; clipping them to a view contained
   in that one partitions the new view too. */
typedef struct GqPrevLeaf {
    double x0, x1, y0, y1;
    int verdict;
} GqPrevLeaf;

/* Parse a relation. Returns 1 on success, 0 on failure.  The type string is
   "implicit", "explicit_x", "explicit_y", or "parametric". */
int gq_parse(const char *relation,
             char *errbuf, int errbuf_size,
             char *typebuf, int typebuf_size);

/* Select function-application binding: 0 = compatibility (sin(x)^2 = sin(x^2)),
   1 = normal mathematics ((sin x)^2).  Affects subsequent parses; the mode is
   snapshotted when a parse starts, so changing it mid-render cannot mix the
   two readings inside one expression. */
void gq_set_binding_mode(int normal);
int gq_get_binding_mode(void);

/* Parse and render.  rgba_out must hold width*height*4 bytes.  RGB is zero
   and alpha is 0 (false), 105 (undecided), or 255 (true). */
int gq_render(const char *relation,
              double xmin, double xmax, double ymin, double ymax,
              int width, int height, int timeout_ms,
              unsigned char *rgba_out, int rgba_size,
              char *errbuf, int errbuf_size,
              char *typebuf, int typebuf_size,
              GqStats *stats);

/* Same as gq_render, but with an explicit refinement depth (precision).
   max_depth <= 0 keeps the default of 16; deeper refinement resolves finer
   structure at the cost of more interval evaluations. */
int gq_render_depth(const char *relation,
                    double xmin, double xmax, double ymin, double ymax,
                    int width, int height, int timeout_ms, int max_depth,
                    unsigned char *rgba_out, int rgba_size,
                    char *errbuf, int errbuf_size,
                    char *typebuf, int typebuf_size,
                    GqStats *stats);

/* Same as gq_render_depth, plus supersampling: antialias 1 = one sample per
   output pixel, 2..4 = render at width*antialias and box filter down, so an
   edge pixel carries a measured coverage fraction (alpha) instead of a
   binary verdict.  This is the export path: exact colour, no preview
   dithering of undecided pixels. */
int gq_render_ex(const char *relation,
                 double xmin, double xmax, double ymin, double ymax,
                 int width, int height, int timeout_ms, int max_depth,
                 int antialias,
                 unsigned char *rgba_out, int rgba_size,
                 char *errbuf, int errbuf_size,
                 char *typebuf, int typebuf_size,
                 GqStats *stats);

/* Same as gq_render_ex, but polls cancel_cb during refinement.  A cancelled
   render still returns 1, reports StopReason::Cancelled in *stats and leaves
   a partial image in the output buffer; callers must not treat it as a
   complete render. */
int gq_render_ex_cancel(const char *relation,
                        double xmin, double xmax, double ymin, double ymax,
                        int width, int height, int timeout_ms, int max_depth,
                        int antialias,
                        GqCancelCallback cancel_cb, void *cancel_user,
                        unsigned char *rgba_out, int rgba_size,
                        char *errbuf, int errbuf_size,
                        char *typebuf, int typebuf_size,
                        GqStats *stats);

/* Progressive render: the callback receives a complete full-canvas image
   after every refinement pass (coarse mosaic first, then finer).  Rendering
   stops when target_percent of pixels are resolved or no further refinement
   is possible.  timeout_ms < 0 means no time limit.  Export should use
   gq_render() instead, so the final file is rendered in one pass. */
int gq_render_progressive(const char *relation,
                          double xmin, double xmax, double ymin, double ymax,
                          int width, int height, int timeout_ms,
                          double target_percent,
                          GqProgressCallback callback, void *user,
                          unsigned char *rgba_out, int rgba_size,
                          char *errbuf, int errbuf_size,
                          char *typebuf, int typebuf_size,
                          GqStats *stats);

/* Same as gq_render_progressive, but polls cancel_cb during refinement so
   GUI jobs abandoned by a view change stop promptly. */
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
                                 GqStats *stats);

/* Same as gq_render_progressive_seeded, but every frame also carries the
   per-pixel verdict mask (see GqProgressStateCallback).  Purely additive: an
   existing caller of gq_render_progressive_seeded keeps working. */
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
                                       GqStats *stats);

/* Progressive render seeded with the leaves of an earlier frame (P1-6).
   prev_leaves (prev_count entries, partitioning prev_xmin..prev_ymax) let a
   view contained in the previous one skip work already proven.  When
   out_leaves is non-null, up to out_capacity leaves of this frame are
   written to it and their true count to out_count. */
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
                                 GqStats *stats);

/* Non-rigorous Direct3D 11 preview mask: state_out is width*height bytes,
   0=false, 1=true, 2=uncertain.  Intended for immediate preview only; never
   use for export or validation. */
typedef struct GqGpuPreviewStats {
    int width;
    int height;
    int pixels_true;
    int pixels_uncertain;
    double compile_ms;
    double total_ms;
    char device[160];
} GqGpuPreviewStats;

int gq_gpu_preview(const char *relation,
                   double xmin, double xmax, double ymin, double ymax,
                   int width, int height,
                   unsigned char *state_out, int state_size,
                   char *errbuf, int errbuf_size,
                   GqGpuPreviewStats *stats);

/* Error codes.  A call that fails returns 0 and leaves a human-readable
   sentence in `errbuf`; gq_last_error() reports the machine-readable reason
   so a caller can branch on the kind of failure instead of matching text.
   The value is per-thread and every successful call resets it to GQ_OK. */
enum GqError {
    GQ_OK = 0,
    GQ_ERR_INVALID_ARGUMENT,  /* missing relation, bad pointer, bad size */
    GQ_ERR_PARSE,             /* the expression did not parse */
    GQ_ERR_RENDER,            /* the renderer failed or was cancelled */
    GQ_ERR_OUTPUT_TOO_SMALL,  /* rgba_out cannot hold width*height*4 */
    GQ_ERR_UNSUPPORTED,       /* the requested feature is unavailable here */
    GQ_ERR_IO,                /* a file could not be read or written */
};
int gq_last_error(void);
const char *gq_strerror(int code);

const char *gq_version(void);

#ifdef __cplusplus
}
#endif

#endif
