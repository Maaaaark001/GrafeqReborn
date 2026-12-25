#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Write an 8-bit RGBA PNG.  `path` is UTF-8 on every platform (on Windows
   it is converted to UTF-16 before opening).  Returns 1 on success, 0 on
   failure. */
int gq_write_png(const char *path, const unsigned char *rgba, int width, int height);

#ifdef __cplusplus
}
#endif
