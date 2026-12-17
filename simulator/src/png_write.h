// Minimal PNG writer (8-bit RGB, uncompressed deflate blocks). No dependencies; files are larger than zlib's.
#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// rgb: width * height * 3 bytes, rows top to bottom. Returns 0 on success.
int png_write_rgb(const char *path, const uint8_t *rgb, uint32_t width, uint32_t height);

#ifdef __cplusplus
}
#endif
