/* PNG writer: signature, IHDR, one IDAT with stored deflate blocks, IEND. */
#include "gfx/png.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

u32 gfx_crc32(u32 crc, const void *data, usize len) {
    static u32 table[256]; /* filled once on first use; read-only afterwards */
    static bool init;
    if (!init) {
        for (u32 n = 0; n < 256; n++) {
            u32 c = n;
            for (int k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[n] = c;
        }
        init = true;
    }
    const u8 *p = data;
    crc = ~crc;
    for (usize i = 0; i < len; i++) crc = table[(crc ^ p[i]) & 0xFF] ^ (crc >> 8);
    return ~crc;
}

u32 gfx_adler32(u32 adler, const void *data, usize len) {
    const u8 *p = data;
    u32 a = adler & 0xFFFF, b = adler >> 16;
    for (usize i = 0; i < len; i++) {
        a = (a + p[i]) % 65521u;
        b = (b + a) % 65521u;
    }
    return b << 16 | a;
}

typedef struct { u8 *buf; usize len, cap; } bytes;

static void put(bytes *b, const void *data, usize n) {
    if (b->len + n > b->cap) {
        while (b->len + n > b->cap) b->cap = b->cap ? b->cap * 2 : 4096;
        b->buf = k_xrealloc(b->buf, b->cap);
    }
    memcpy(b->buf + b->len, data, n);
    b->len += n;
}
static void put_u8(bytes *b, u8 v) { put(b, &v, 1); }
static void put_be32(bytes *b, u32 v) {
    u8 x[4] = {(u8)(v >> 24), (u8)(v >> 16), (u8)(v >> 8), (u8)v};
    put(b, x, 4);
}

static void put_chunk(bytes *out, const char type[4], const u8 *data, usize n) {
    put_be32(out, (u32)n);
    usize start = out->len;
    put(out, type, 4);
    if (n) put(out, data, n);
    put_be32(out, gfx_crc32(0, out->buf + start, n + 4));
}

u8 *gfx_png_encode(const gfx_fb *fb, usize *out_len) {
    int w = fb->dw, h = fb->dh; /* the pixels as they are (UI scaling: the screen's real size) */
    usize row = (usize)w * 3 + 1;
    usize raw_len = row * (usize)h;
    u8 *raw = k_xmalloc(raw_len ? raw_len : 1);
    for (int y = 0; y < h; y++) {
        u8 *r = raw + (usize)y * row;
        *r++ = 0; /* filter: none */
        const u32 *src = fb->pixels + (usize)y * (usize)fb->stride;
        for (int x = 0; x < w; x++) {
            *r++ = (u8)GFX_R(src[x]);
            *r++ = (u8)GFX_G(src[x]);
            *r++ = (u8)GFX_B(src[x]);
        }
    }

    bytes z = {0};
    put_u8(&z, 0x78); /* CMF: deflate, 32K window */
    put_u8(&z, 0x01); /* FLG: no dict, fastest; (0x7801 % 31 == 0) */
    usize off = 0;
    do {
        usize n = K_MIN(raw_len - off, (usize)65535);
        bool final = off + n == raw_len;
        put_u8(&z, final ? 1 : 0); /* BFINAL + BTYPE=00 (stored) */
        u8 lens[4] = {(u8)n, (u8)(n >> 8), (u8)~n, (u8)(~n >> 8)};
        put(&z, lens, 4);
        put(&z, raw + off, n);
        off += n;
    } while (off < raw_len);
    put_be32(&z, gfx_adler32(1, raw, raw_len));
    free(raw);

    bytes out = {0};
    static const u8 sig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    put(&out, sig, 8);
    u8 ihdr[13];
    ihdr[0] = (u8)(w >> 24); ihdr[1] = (u8)(w >> 16); ihdr[2] = (u8)(w >> 8); ihdr[3] = (u8)w;
    ihdr[4] = (u8)(h >> 24); ihdr[5] = (u8)(h >> 16); ihdr[6] = (u8)(h >> 8); ihdr[7] = (u8)h;
    ihdr[8] = 8;  /* bit depth */
    ihdr[9] = 2;  /* colour type: truecolour */
    ihdr[10] = 0; /* compression */
    ihdr[11] = 0; /* filter */
    ihdr[12] = 0; /* interlace */
    put_chunk(&out, "IHDR", ihdr, sizeof ihdr);
    put_chunk(&out, "IDAT", z.buf, z.len);
    put_chunk(&out, "IEND", NULL, 0);
    free(z.buf);
    *out_len = out.len;
    return out.buf;
}

bool gfx_png_write(const gfx_fb *fb, const char *path) {
    usize n;
    u8 *data = gfx_png_encode(fb, &n);
    FILE *f = fopen(path, "wb");
    bool ok = f && fwrite(data, 1, n, f) == n;
    if (f && fclose(f) != 0) ok = false;
    if (!ok) K_ERROR("gfx", "cannot write %s: %s", path, strerror(errno));
    free(data);
    return ok;
}
