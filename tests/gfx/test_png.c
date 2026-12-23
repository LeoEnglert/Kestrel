/* PNG writer: checksums, chunk structure, and a stored-deflate round trip. */
#include "ktest.h"
#include "gfx/png.h"

#include <unistd.h>

static u32 be32(const u8 *p) { return (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3]; }

KTEST(checksums_known_vectors) {
    KCHECK_EQ(gfx_crc32(0, "123456789", 9), 0xCBF43926u);
    KCHECK_EQ(gfx_crc32(0, "", 0), 0);
    KCHECK_EQ(gfx_adler32(1, "Wikipedia", 9), 0x11E60398u);
    /* Incremental use gives the same result. */
    KCHECK_EQ(gfx_crc32(gfx_crc32(0, "1234", 4), "56789", 5), 0xCBF43926u);
}

/* Parse the PNG, verify every chunk CRC, inflate the stored blocks and
 * compare the pixels with the framebuffer. */
static void roundtrip(int w, int h) {
    gfx_fb *fb = gfx_fb_create(w, h);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) fb->pixels[y * w + x] = GFX_RGB(x * 7, y * 13, (x ^ y) & 0xFF);
    usize len;
    u8 *png = gfx_png_encode(fb, &len);
    static const u8 sig[8] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    KCHECK(len > 8 && !memcmp(png, sig, 8));
    usize off = 8;
    u8 *idat = NULL;
    usize idat_len = 0;
    int chunks = 0;
    bool saw_end = false;
    while (off + 12 <= len) {
        u32 n = be32(png + off);
        const u8 *type = png + off + 4;
        KCHECK(off + 12 + n <= len);
        KCHECK_EQ(be32(png + off + 8 + n), gfx_crc32(0, type, n + 4));
        if (!memcmp(type, "IHDR", 4)) {
            KCHECK_EQ(chunks, 0);
            KCHECK_EQ(be32(type + 4), (u32)w);
            KCHECK_EQ(be32(type + 8), (u32)h);
            KCHECK_EQ(type[12], 8); /* depth */
            KCHECK_EQ(type[13], 2); /* RGB */
        } else if (!memcmp(type, "IDAT", 4)) {
            idat = realloc(idat, idat_len + n);
            memcpy(idat + idat_len, type + 4, n);
            idat_len += n;
        } else if (!memcmp(type, "IEND", 4)) {
            saw_end = true;
        }
        chunks++;
        off += 12 + n;
    }
    KCHECK(saw_end);
    KCHECK_EQ(off, len);
    /* zlib: header, stored blocks, adler32 */
    KCHECK(idat_len >= 2 + 5 + 4);
    KCHECK_EQ((idat[0] << 8 | idat[1]) % 31, 0);
    usize raw_len = (usize)h * ((usize)w * 3 + 1), got = 0, p = 2;
    u8 *raw = malloc(raw_len + 1);
    bool final = false;
    while (!final && p + 5 <= idat_len) {
        final = idat[p] & 1;
        KCHECK_EQ(idat[p] >> 1, 0); /* BTYPE 00 */
        u16 n = (u16)(idat[p + 1] | idat[p + 2] << 8), nn = (u16)(idat[p + 3] | idat[p + 4] << 8);
        KCHECK_EQ((u16)~n, nn);
        p += 5;
        if (got + n > raw_len || p + n > idat_len) { KCHECK(0); break; }
        memcpy(raw + got, idat + p, n);
        got += n;
        p += n;
    }
    KCHECK(final);
    KCHECK_EQ(got, raw_len);
    KCHECK_EQ(be32(idat + p), gfx_adler32(1, raw, raw_len));
    for (int y = 0; y < h && got == raw_len; y++) {
        const u8 *r = raw + (usize)y * ((usize)w * 3 + 1);
        KCHECK_EQ(r[0], 0);
        for (int x = 0; x < w; x++) {
            gfx_color c = fb->pixels[y * w + x];
            if (r[1 + 3 * x] != GFX_R(c) || r[2 + 3 * x] != GFX_G(c) || r[3 + 3 * x] != GFX_B(c)) {
                KCHECK(!"pixel mismatch");
                y = h;
                break;
            }
        }
    }
    free(raw);
    free(idat);
    free(png);
    gfx_fb_destroy(fb);
}

KTEST(roundtrip_small) { roundtrip(3, 2); }
KTEST(roundtrip_multiblock) { roundtrip(300, 100); } /* > 65535 raw bytes */
KTEST(roundtrip_empty_rows) { roundtrip(1, 1); }

KTEST(write_file) {
    gfx_fb *fb = gfx_fb_create(4, 4);
    char path[] = "/tmp/kestrel-png-test-XXXXXX";
    int fd = mkstemp(path);
    KCHECK(fd >= 0);
    close(fd);
    KCHECK(gfx_png_write(fb, path));
    FILE *f = fopen(path, "rb");
    u8 hdr[8] = {0};
    KCHECK(f && fread(hdr, 1, 8, f) == 8);
    if (f) fclose(f);
    KCHECK_EQ(hdr[1], 'P');
    unlink(path);
    KCHECK(!gfx_png_write(fb, "/nonexistent-dir/x.png"));
    gfx_fb_destroy(fb);
}

KTEST_MAIN()
