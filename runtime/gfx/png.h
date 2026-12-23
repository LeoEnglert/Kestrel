/* Minimal PNG writer for screenshots: 8-bit RGB, filter 0, zlib stream made
 * of *stored* (uncompressed) deflate blocks. No zlib dependency. */
#ifndef KESTREL_GFX_PNG_H
#define KESTREL_GFX_PNG_H

#include "gfx/gfx.h"

/* CRC-32 (ISO-HDLC, as used by PNG/zlib). `crc` is the running value,
 * start with 0. */
u32 gfx_crc32(u32 crc, const void *data, usize len);
/* Adler-32 as used by zlib; start with 1. */
u32 gfx_adler32(u32 adler, const void *data, usize len);

/* Encode the whole framebuffer (alpha is dropped). Returns a malloc'd
 * buffer (free with free()) and its size in *out_len. */
u8 *gfx_png_encode(const gfx_fb *fb, usize *out_len);
/* Encode and write to `path`. Returns false (and logs) on I/O error. */
bool gfx_png_write(const gfx_fb *fb, const char *path);

#endif
