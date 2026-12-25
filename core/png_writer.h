#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Write an 8-bit RGBA PNG.  `path` is UTF-8 on every platform (on Windows
   it is converted to UTF-16 before opening).  Returns 1 on success, 0 on
   failure. */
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

#ifdef __cplusplus
}
#endif
