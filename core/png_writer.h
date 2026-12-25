#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Write an 8-bit RGBA PNG.  `path` is UTF-8 on every platform (on Windows
   it is converted to UTF-16 before opening).  Returns 1 on success, 0 on
   failure.  The image is written to a temporary path next to the target and
   renamed into place, so a failed or interrupted write never leaves a
   truncated file and never destroys the previous image there. */
int gq_write_png(const char *path, const unsigned char *rgba, int width, int height);

/* Why gq_write_png failed.  The 0/1 contract is unchanged; callers that want
   to tell the user what happened use gq_write_png_ex and gq_png_result_name. */
enum GqPngResult {
    GQ_PNG_OK = 0,
    GQ_PNG_INVALID_ARGUMENT,
    GQ_PNG_COMPRESSION_FAILED,
    GQ_PNG_OPEN_FAILED,
    GQ_PNG_WRITE_FAILED,
};
int gq_write_png_ex(const char *path, const unsigned char *rgba, int width,
                    int height);
const char *gq_png_result_name(int result);

/* Same, plus provenance: `count` UTF-8 key/value pairs are written as PNG
   tEXt chunks (keyword, NUL, text), so an exported image carries the relation,
   range, sampling and proof statistics that produced it.  Keywords must be
   1..79 bytes and values non-empty; anything else is skipped.  Readers that
   do not understand the chunks ignore them. */
int gq_write_png_meta(const char *path, const unsigned char *rgba, int width,
                      int height, const char *const *keys,
                      const char *const *values, int count);

#ifdef __cplusplus
}
#endif
