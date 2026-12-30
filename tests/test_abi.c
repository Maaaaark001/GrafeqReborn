#include "gq_c.h"

#include <stdio.h>
#include <string.h>

/* Unpacks the embedded runtime DLLs when built with GQ_FLINT_STATIC=OFF. */
int gq_payload_prepare(void);

static int checks = 0;
static int passed = 0;

/* Captures the last frame of a progressive state-aware render. */
struct StateCapture {
    int width, height;
    int truePixels, falsePixels, uncertainPixels;
    int trueWithPartialAlpha;
    int frames;
};

static int onStateFrame(const unsigned char *rgba, const unsigned char *state,
                        int width, int height, const GqStats *stats,
                        void *user) {
    (void)stats;
    struct StateCapture *c = (struct StateCapture *)user;
    int t = 0, f = 0, u = 0, partial = 0;
    int n = width * height;
    for (int i = 0; i < n; ++i) {
        if (state[i] == 1) {
            ++t;
            if (rgba[i * 4 + 3] != 255)
                ++partial;
        } else if (state[i] == 2) {
            ++u;
        } else {
            ++f;
        }
    }
    c->width = width;
    c->height = height;
    c->truePixels = t;
    c->falsePixels = f;
    c->uncertainPixels = u;
    c->trueWithPartialAlpha = partial;
    ++c->frames;
    return 1;
}

static void check(int cond, const char *name) {
    ++checks;
    if (cond) {
        ++passed;
        printf("ok    %s\n", name);
    } else {
        printf("FAIL  %s\n", name);
    }
}

int main(void) {
    gq_payload_prepare();
    check(gq_abi_version() == GQ_ABI_VERSION, "abi version matches header");

    unsigned char buf[4 * 4 * 4];
    char err[256] = {0};
    char type[64] = {0};
    GqStats stats;
    memset(&stats, 0, sizeof stats);
    stats.struct_size = (int)sizeof stats;

    /* A buffer that cannot hold width*height*4 must be rejected cleanly. */
    int ok = gq_render("y=x", -1, 1, -1, 1, 4, 4, 1000, buf, 16,
                       err, (int)sizeof err, type, (int)sizeof type, &stats);
    check(!ok, "undersized buffer rejected");
    check(err[0] != 0, "error text filled in");
    check(gq_last_error() == GQ_ERR_OUTPUT_TOO_SMALL,
          "error code: output too small");

    /* struct_size == 0 means "current size". */
    GqStats s2;
    memset(&s2, 0, sizeof s2);
    ok = gq_render("y=x", -1, 1, -1, 1, 4, 4, 1000, buf, (int)sizeof buf,
                   err, (int)sizeof err, type, (int)sizeof type, &s2);
    check(ok, "zero struct_size accepted");
    check(gq_last_error() == GQ_OK, "success resets the error code");
    check(s2.struct_size == (int)sizeof(GqStats), "struct_size reported");
    check(s2.complete != 0, "tiny render completes");

    /* An older caller with a smaller struct must still be served. */
    struct { int struct_size; int pixels_true; } small;
    small.struct_size = (int)sizeof small;
    small.pixels_true = -1;
    ok = gq_render("y=x", -1, 1, -1, 1, 4, 4, 1000, buf, (int)sizeof buf,
                   err, (int)sizeof err, type, (int)sizeof type,
                   (GqStats *)&small);
    check(ok && small.pixels_true >= 0, "prefix struct accepted");

    /* Binding mode round-trips. */
    gq_set_binding_mode(1);
    check(gq_get_binding_mode() == 1, "binding mode set to normal");
    gq_set_binding_mode(0);
    check(gq_get_binding_mode() == 0, "binding mode back to compat");

    /* Null relation fails without touching the output. */
    ok = gq_render(NULL, -1, 1, -1, 1, 4, 4, 1000, buf, (int)sizeof buf,
                   err, (int)sizeof err, type, (int)sizeof type, &stats);
    check(!ok, "null relation rejected");
    check(gq_last_error() == GQ_ERR_INVALID_ARGUMENT,
          "error code: invalid argument");

    /* A relation that does not parse reports GQ_ERR_PARSE, and the codes have
       printable names. */
    ok = gq_render("y=", -1, 1, -1, 1, 4, 4, 1000, buf, (int)sizeof buf,
                   err, (int)sizeof err, type, (int)sizeof type, &stats);
    check(!ok, "bad expression rejected");
    check(gq_last_error() == GQ_ERR_PARSE, "error code: parse");
    check(gq_strerror(GQ_ERR_PARSE) != NULL && gq_strerror(GQ_ERR_PARSE)[0] != 0,
          "error codes have names");
    check(gq_strerror(12345) != NULL, "unknown code has a name");

    /* The state-aware progressive API carries the renderer's verdict mask.
       An equality curve stores edge coverage in the alpha channel, so a
       proven curve pixel can have alpha < 255; the mask must still say 1. */
    struct StateCapture cap;
    memset(&cap, 0, sizeof cap);
    memset(&stats, 0, sizeof stats);
    stats.struct_size = (int)sizeof stats;
    gq_set_binding_mode(1);
    ok = gq_render_progressive_state_seeded(
        "y=sin(x)", -3, 3, -2, 2, 160, 120, 4000, 99.9, onStateFrame, &cap,
        NULL, NULL, NULL, 0, 0, 0, 0, 0, NULL, 0, NULL,
        NULL, 0, err, (int)sizeof err, type, (int)sizeof type, &stats);
    check(ok, "state-aware progressive render succeeds");
    check(cap.frames > 0 && cap.width == 160 && cap.height == 120,
          "state callback receives the frame");
    check(cap.truePixels + cap.falsePixels + cap.uncertainPixels == 160 * 120,
          "state mask covers every pixel");
    check(cap.truePixels > 0 && cap.falsePixels > 0,
          "state mask separates true from false pixels");
    check(cap.trueWithPartialAlpha > 0,
          "proven curve pixels with partial coverage still report true");

    printf("%d/%d abi checks passed\n", passed, checks);
    return passed == checks ? 0 : 1;
}
