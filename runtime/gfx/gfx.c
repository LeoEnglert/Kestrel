/* Framebuffer, clip stack, primitives, pixel art and damage tracking. */
#include "gfx/gfx.h"

#include <stdlib.h>
#include <string.h>

/* ---- rectangles -------------------------------------------------------- */
gfx_rect gfx_rect_intersect(gfx_rect a, gfx_rect b) {
    int x0 = K_MAX(a.x, b.x), y0 = K_MAX(a.y, b.y);
    int x1 = K_MIN(a.x + a.w, b.x + b.w), y1 = K_MIN(a.y + a.h, b.y + b.h);
    if (x1 <= x0 || y1 <= y0) return (gfx_rect){0, 0, 0, 0};
    return (gfx_rect){x0, y0, x1 - x0, y1 - y0};
}

gfx_rect gfx_rect_union(gfx_rect a, gfx_rect b) {
    if (gfx_rect_empty(a)) return gfx_rect_empty(b) ? (gfx_rect){0, 0, 0, 0} : b;
    if (gfx_rect_empty(b)) return a;
    int x0 = K_MIN(a.x, b.x), y0 = K_MIN(a.y, b.y);
    int x1 = K_MAX(a.x + a.w, b.x + b.w), y1 = K_MAX(a.y + a.h, b.y + b.h);
    return (gfx_rect){x0, y0, x1 - x0, y1 - y0};
}

bool gfx_rect_overlaps(gfx_rect a, gfx_rect b) {
    return !gfx_rect_empty(gfx_rect_intersect(a, b));
}

bool gfx_rect_contains_rect(gfx_rect outer, gfx_rect inner) {
    if (gfx_rect_empty(inner)) return true;
    return inner.x >= outer.x && inner.y >= outer.y &&
           inner.x + inner.w <= outer.x + outer.w && inner.y + inner.h <= outer.y + outer.h;
}

/* ---- framebuffer ------------------------------------------------------- */
static int g_ui_scale = 100;

void gfx_set_ui_scale(int scale) { g_ui_scale = scale >= 100 && scale <= 300 ? scale : 100; }
int gfx_ui_scale(void) { return g_ui_scale; }

static gfx_fb *fb_init(u32 *pixels, int w, int h, int dw, int dh, int stride, int scale, bool owns) {
    K_ASSERT(w >= 0 && h >= 0 && dw >= 0 && dh >= 0 && stride >= dw);
    gfx_fb *fb = K_NEW(gfx_fb);
    fb->pixels = pixels;
    fb->width = w, fb->height = h;
    fb->dw = dw, fb->dh = dh;
    fb->stride = stride;
    fb->scale = scale;
    fb->owns_pixels = owns;
    gfx_reset_clip(fb);
    return fb;
}

gfx_fb *gfx_fb_create(int width, int height) {
    K_ASSERT(width >= 0 && height >= 0);
    u32 *px = k_xcalloc((usize)width * (usize)height, sizeof(u32));
    return fb_init(px, width, height, width, height, width, 100, true);
}

gfx_fb *gfx_fb_wrap(u32 *pixels, int width, int height, int stride) {
    return fb_init(pixels, width, height, width, height, stride, 100, false);
}

gfx_fb *gfx_fb_create_scaled(int width, int height, int scale) {
    if (scale == 100) return gfx_fb_create(width, height);
    K_ASSERT(width >= 0 && height >= 0);
    /* one screen pixel more than the scaled size: wherever it is placed on
     * the screen, it covers the screen pixels of its place */
    int dw = (int)((i64)width * scale / 100) + 1, dh = (int)((i64)height * scale / 100) + 1;
    u32 *px = k_xcalloc((usize)dw * (usize)dh, sizeof(u32));
    return fb_init(px, width, height, dw, dh, dw, scale, true);
}

gfx_fb *gfx_fb_wrap_scaled(u32 *pixels, int dw, int dh, int stride, int scale) {
    return fb_init(pixels, (int)((i64)dw * 100 / scale), (int)((i64)dh * 100 / scale), dw, dh, stride, scale, false);
}

gfx_fb *gfx_fb_create_ui(int width, int height) { return gfx_fb_create_scaled(width, height, g_ui_scale); }

void gfx_fb_destroy(gfx_fb *fb) {
    if (!fb) return;
    if (fb->owns_pixels) free(fb->pixels);
    free(fb);
}

/* ---- clip stack -------------------------------------------------------- */
void gfx_reset_clip(gfx_fb *fb) {
    fb->clip_depth = 0;
    fb->clip_stack[0] = gfx_fb_bounds(fb);
}

void gfx_push_clip(gfx_fb *fb, gfx_rect r) {
    if (fb->clip_depth + 1 >= GFX_CLIP_STACK_MAX) k_panic("gfx clip stack overflow");
    gfx_rect c = gfx_rect_intersect(gfx_clip(fb), r);
    fb->clip_stack[++fb->clip_depth] = c;
}

void gfx_pop_clip(gfx_fb *fb) {
    if (fb->clip_depth <= 0) k_panic("gfx clip stack underflow");
    fb->clip_depth--;
}

/* ---- screen pixels ----------------------------------------------------- */
static int dev_end_x(const gfx_fb *fb, int x1) { int d = gfx_dev(fb, x1); return x1 >= fb->width ? K_MAX(d, fb->dw) : d; }
static int dev_end_y(const gfx_fb *fb, int y1) { int d = gfx_dev(fb, y1); return y1 >= fb->height ? K_MAX(d, fb->dh) : d; }

gfx_rect gfx_dev_rect(const gfx_fb *fb, gfx_rect r) {
    if (fb->scale == 100) return r;
    if (gfx_rect_empty(r)) return (gfx_rect){0, 0, 0, 0};
    int x0 = gfx_dev(fb, r.x), y0 = gfx_dev(fb, r.y);
    return (gfx_rect){x0, y0, dev_end_x(fb, r.x + r.w) - x0, dev_end_y(fb, r.y + r.h) - y0};
}

gfx_rect gfx_dev_clip(const gfx_fb *fb) {
    return gfx_rect_intersect(gfx_dev_rect(fb, gfx_clip(fb)), (gfx_rect){0, 0, fb->dw, fb->dh});
}

static inline u32 *px_at(gfx_fb *fb, int x, int y) {
    return fb->pixels + (usize)y * (usize)fb->stride + (usize)x;
}

void gfx_dev_fill(gfx_fb *fb, gfx_rect d, gfx_color c) {
    gfx_rect cr = gfx_rect_intersect(d, gfx_dev_clip(fb));
    if (gfx_rect_empty(cr)) return;
    for (int y = cr.y; y < cr.y + cr.h; y++) {
        u32 *p = px_at(fb, cr.x, y);
        for (int i = 0; i < cr.w; i++) p[i] = c;
    }
}

/* ---- primitives -------------------------------------------------------- */
void gfx_put_pixel(gfx_fb *fb, int x, int y, gfx_color c) {
    if (!gfx_rect_contains(gfx_clip(fb), x, y)) return;
    if (fb->scale == 100) { *px_at(fb, x, y) = c; return; }
    gfx_dev_fill(fb, gfx_dev_rect(fb, (gfx_rect){x, y, 1, 1}), c);
}

gfx_color gfx_get_pixel(const gfx_fb *fb, int x, int y) {
    if (x < 0 || y < 0 || x >= fb->width || y >= fb->height) return 0;
    int dx = gfx_dev(fb, x), dy = gfx_dev(fb, y);
    if (dx >= fb->dw || dy >= fb->dh) return 0;
    return fb->pixels[(usize)dy * (usize)fb->stride + (usize)dx];
}

void gfx_fill_rect(gfx_fb *fb, gfx_rect r, gfx_color c) {
    gfx_rect cr = gfx_rect_intersect(r, gfx_clip(fb));
    if (gfx_rect_empty(cr)) return;
    gfx_dev_fill(fb, gfx_dev_rect(fb, cr), c);
}

void gfx_clear(gfx_fb *fb, gfx_color c) { gfx_fill_rect(fb, gfx_clip(fb), c); }

/* lines stay one screen pixel thin at any scale */
void gfx_hline(gfx_fb *fb, int x, int y, int len, gfx_color c) {
    if (fb->scale == 100) { gfx_fill_rect(fb, (gfx_rect){x, y, len, 1}, c); return; }
    if (len <= 0 || !gfx_rect_overlaps((gfx_rect){x, y, len, 1}, gfx_clip(fb))) return;
    gfx_rect d = gfx_dev_rect(fb, (gfx_rect){x, y, len, 1});
    d.h = 1;
    gfx_dev_fill(fb, d, c);
}

void gfx_vline(gfx_fb *fb, int x, int y, int len, gfx_color c) {
    if (fb->scale == 100) { gfx_fill_rect(fb, (gfx_rect){x, y, 1, len}, c); return; }
    if (len <= 0 || !gfx_rect_overlaps((gfx_rect){x, y, 1, len}, gfx_clip(fb))) return;
    gfx_rect d = gfx_dev_rect(fb, (gfx_rect){x, y, 1, len});
    d.w = 1;
    gfx_dev_fill(fb, d, c);
}

void gfx_rect_outline(gfx_fb *fb, gfx_rect r, gfx_color c) {
    if (gfx_rect_empty(r)) return;
    gfx_rect d = gfx_dev_rect(fb, r); /* on the edges of the screen pixels r covers */
    gfx_dev_fill(fb, (gfx_rect){d.x, d.y, d.w, 1}, c);
    gfx_dev_fill(fb, (gfx_rect){d.x, d.y + d.h - 1, d.w, 1}, c);
    gfx_dev_fill(fb, (gfx_rect){d.x, d.y, 1, d.h}, c);
    gfx_dev_fill(fb, (gfx_rect){d.x + d.w - 1, d.y, 1, d.h}, c);
}

void gfx_fill_checker(gfx_fb *fb, gfx_rect r, gfx_color c_even, gfx_color c_odd) {
    gfx_rect cr = gfx_rect_intersect(gfx_dev_rect(fb, gfx_rect_intersect(r, gfx_clip(fb))), gfx_dev_clip(fb));
    for (int y = cr.y; y < cr.y + cr.h; y++) {
        u32 *p = px_at(fb, cr.x, y);
        for (int i = 0; i < cr.w; i++) p[i] = ((cr.x + i + y) & 1) ? c_odd : c_even;
    }
}

void gfx_dotted_rect(gfx_fb *fb, gfx_rect r, gfx_color c) {
    if (gfx_rect_empty(r)) return;
    gfx_rect d = gfx_dev_rect(fb, r), cl = gfx_dev_clip(fb);
#define DOT(px, py) do { if (gfx_rect_contains(cl, (px), (py))) *px_at(fb, (px), (py)) = c; } while (0)
    for (int x = d.x; x < d.x + d.w; x++) {
        if (((x + d.y) & 1) == 0) DOT(x, d.y);
        int yb = d.y + d.h - 1;
        if (((x + yb) & 1) == 0) DOT(x, yb);
    }
    for (int y = d.y + 1; y < d.y + d.h - 1; y++) {
        if (((d.x + y) & 1) == 0) DOT(d.x, y);
        int xr = d.x + d.w - 1;
        if (((xr + y) & 1) == 0) DOT(xr, y);
    }
#undef DOT
}

static inline u32 lerp_channel(u32 a, u32 b, int num, int den) {
    /* (a*(den-num) + b*num) / den, rounded; all terms non-negative. */
    return (u32)(((i64)a * (den - num) + (i64)b * num + den / 2) / den);
}

static gfx_color lerp_color(gfx_color c0, gfx_color c1, int num, int den) {
    if (den <= 0) return c0;
    u32 r = lerp_channel(GFX_R(c0), GFX_R(c1), num, den);
    u32 g = lerp_channel(GFX_G(c0), GFX_G(c1), num, den);
    u32 b = lerp_channel(GFX_B(c0), GFX_B(c1), num, den);
    return GFX_RGB(r, g, b);
}

void gfx_fill_gradient(gfx_fb *fb, gfx_rect r, gfx_color c0, gfx_color c1, gfx_gradient_dir dir) {
    gfx_rect whole = gfx_dev_rect(fb, r);
    gfx_rect cr = gfx_rect_intersect(gfx_dev_rect(fb, gfx_rect_intersect(r, gfx_clip(fb))), gfx_dev_clip(fb));
    if (gfx_rect_empty(cr)) return;
    if (dir == GFX_GRADIENT_H) {
        int den = whole.w > 1 ? whole.w - 1 : 1;
        for (int x = cr.x; x < cr.x + cr.w; x++) {
            gfx_color c = lerp_color(c0, c1, x - whole.x, den);
            for (int y = cr.y; y < cr.y + cr.h; y++) *px_at(fb, x, y) = c;
        }
    } else {
        int den = whole.h > 1 ? whole.h - 1 : 1;
        for (int y = cr.y; y < cr.y + cr.h; y++) {
            gfx_color c = lerp_color(c0, c1, y - whole.y, den);
            u32 *p = px_at(fb, cr.x, y);
            for (int i = 0; i < cr.w; i++) p[i] = c;
        }
    }
}

gfx_color gfx_blend(gfx_color dst, gfx_color src) {
    u32 a = GFX_A(src);
    if (a == 255) return src | 0xFF000000u;
    if (a == 0) return dst | 0xFF000000u;
    u32 ia = 255 - a;
    u32 r = (GFX_R(src) * a + GFX_R(dst) * ia + 127) / 255;
    u32 g = (GFX_G(src) * a + GFX_G(dst) * ia + 127) / 255;
    u32 b = (GFX_B(src) * a + GFX_B(dst) * ia + 127) / 255;
    return GFX_RGB(r, g, b);
}

/* Copy (or blend) part of one framebuffer into another, both of any scale:
 *  - the same scale: screen pixels are copied as they are
 *  - a picture (scale 100) onto a scaled one: small pictures (icons, up to
 *    64 px) are enlarged by a whole number and centred in their place, big
 *    ones (photos, paintings) fill their place pixel by pixel; never smoothed */
static void blit_any(gfx_fb *dst, int dx, int dy, const gfx_fb *src, gfx_rect sr, bool blend) {
    gfx_rect have = gfx_rect_intersect(sr, gfx_fb_bounds(src));
    if (gfx_rect_empty(have)) return;
    dx += have.x - sr.x, dy += have.y - sr.y; /* the part of sr that exists keeps its place */
    sr = have;
    gfx_rect place = gfx_dev_rect(dst, (gfx_rect){dx, dy, sr.w, sr.h});
    gfx_rect cl = gfx_dev_clip(dst);
    int sx0, sy0, k_num, k_den;
    if (src->scale == dst->scale) {
        gfx_rect s = gfx_dev_rect(src, sr);
        sx0 = s.x, sy0 = s.y, k_num = k_den = 1;
    } else if (src->scale == 100 && K_MAX(sr.w, sr.h) <= 64) {
        int k = K_MAX(1, dst->scale / 100);
        k_num = 1, k_den = k;
        place = (gfx_rect){place.x + (place.w - sr.w * k) / 2, place.y + (place.h - sr.h * k) / 2, sr.w * k, sr.h * k};
        sx0 = sr.x, sy0 = sr.y;
    } else { /* fill the place */
        sx0 = sr.x, sy0 = sr.y, k_num = 0, k_den = 0;
    }
    gfx_rect d = gfx_rect_intersect(place, cl);
    if (k_num == 1 && k_den == 1 && !blend) { /* the same scale, opaque: whole rows at once */
        int x0 = K_MAX(d.x, place.x - sx0), x1 = K_MIN(d.x + d.w, place.x - sx0 + src->dw);
        for (int y = d.y; y < d.y + d.h && x1 > x0; y++) {
            int sy = sy0 + (y - place.y);
            if (sy < 0 || sy >= src->dh) continue;
            memcpy(px_at(dst, x0, y), src->pixels + (usize)sy * (usize)src->stride + (sx0 + (x0 - place.x)), (usize)(x1 - x0) * 4);
        }
        return;
    }
    for (int y = d.y; y < d.y + d.h; y++) {
        int sy = k_den == 0 ? sy0 + (int)((i64)(y - place.y) * sr.h / K_MAX(1, place.h)) : sy0 + (y - place.y) * k_num / k_den;
        if (sy < 0 || sy >= src->dh) continue;
        u32 *o = px_at(dst, d.x, y);
        const u32 *row = src->pixels + (usize)sy * (usize)src->stride;
        for (int x = d.x; x < d.x + d.w; x++, o++) {
            int sx = k_den == 0 ? sx0 + (int)((i64)(x - place.x) * sr.w / K_MAX(1, place.w)) : sx0 + (x - place.x) * k_num / k_den;
            if (sx < 0 || sx >= src->dw) continue;
            *o = blend ? gfx_blend(*o, row[sx]) : row[sx];
        }
    }
}

void gfx_blit(gfx_fb *dst, int dx, int dy, const gfx_fb *src, gfx_rect sr) { blit_any(dst, dx, dy, src, sr, false); }

void gfx_blit_blend(gfx_fb *dst, int dx, int dy, const gfx_fb *src, gfx_rect sr) { blit_any(dst, dx, dy, src, sr, true); }

/* ---- thin drawing (letters and marks at 125..175%) ---------------------- */
/* the screen pixel of the centre of picture pixel v at `scale` */
static inline int thin_pos(int v, int scale) { return (int)(((i64)2 * v + 1) * scale / 200); }

typedef void (*plot_fn)(void *ud, int x, int y);

static void thin_line(int x0, int y0, int x1, int y1, plot_fn plot, void *ud) {
    int dx = abs(x1 - x0), dy = -abs(y1 - y0), sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, e = dx + dy;
    for (;;) {
        plot(ud, x0, y0);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * e;
        if (e2 >= dy) e += dy, x0 += sx;
        if (e2 <= dx) e += dx, y0 += sy;
    }
}

static void thin_render(int w, int h, bool (*ink)(const void *, int, int), const void *ud, int scale,
                        plot_fn plot, void *pud) {
    if (scale % 100 == 0) { /* whole numbers: every pixel a k x k square */
        int k = scale / 100;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++)
                if (ink(ud, x, y))
                    for (int j = 0; j < k; j++)
                        for (int i = 0; i < k; i++) plot(pud, x * k + i, y * k + j);
        return;
    }
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            if (!ink(ud, x, y)) continue;
            int px = thin_pos(x, scale), py = thin_pos(y, scale);
            plot(pud, px, py);
            static const int N[4][2] = {{1, 0}, {0, 1}, {1, 1}, {-1, 1}};
            for (int n = 0; n < 4; n++) {
                int qx = x + N[n][0], qy = y + N[n][1];
                if (qx < 0 || qx >= w || qy >= h || !ink(ud, qx, qy)) continue;
                /* a diagonal step that an orthogonal pair already joins */
                if (N[n][0] && N[n][1] && (ink(ud, qx, y) || ink(ud, x, qy))) continue;
                thin_line(px, py, thin_pos(qx, scale), thin_pos(qy, scale), plot, pud);
            }
        }
}

typedef struct { gfx_fb *fb; int ox, oy; gfx_rect clip; gfx_color c; } fb_plot;

static void plot_fb(void *ud, int x, int y) {
    fb_plot *p = ud;
    x += p->ox, y += p->oy;
    if (gfx_rect_contains(p->clip, x, y)) *px_at(p->fb, x, y) = p->c;
}

void gfx_draw_thin(gfx_fb *fb, int x, int y, int w, int h, bool (*ink)(const void *ud, int x, int y),
                   const void *ud, gfx_color c) {
    fb_plot p = {fb, gfx_dev(fb, x), gfx_dev(fb, y), gfx_dev_clip(fb), c};
    thin_render(w, h, ink, ud, fb->scale, plot_fb, &p);
}

void gfx_line(gfx_fb *fb, int x0, int y0, int x1, int y1, gfx_color c) {
    fb_plot p = {fb, 0, 0, gfx_dev_clip(fb), c};
    if (fb->scale == 100) { thin_line(x0, y0, x1, y1, plot_fb, &p); return; }
    /* between the centres of the end pixels, one screen pixel thin */
    thin_line(thin_pos(x0, fb->scale), thin_pos(y0, fb->scale), thin_pos(x1, fb->scale), thin_pos(y1, fb->scale), plot_fb, &p);
}

typedef struct { u64 *out; int out_h, max_x; } bits_plot;

static void plot_bits(void *ud, int x, int y) {
    bits_plot *p = ud;
    if (x < 0 || x >= 64 || y < 0 || y >= p->out_h) return;
    p->out[y] |= (u64)1 << x;
    if (x + 1 > p->max_x) p->max_x = x + 1;
}

int gfx_thin_bits(int w, int h, bool (*ink)(const void *ud, int x, int y), const void *ud, int scale,
                  u64 *out, int out_h) {
    bits_plot p = {out, out_h, 0};
    memset(out, 0, sizeof *out * (usize)out_h);
    thin_render(w, h, ink, ud, scale, plot_bits, &p);
    return p.max_x;
}

/* ---- pixel art --------------------------------------------------------- */
static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

gfx_fb *gfx_image_from_art(const char *const *rows, int nrows, const char *palette) {
    gfx_color map[256] = {0};
    bool have[256] = {0};
    for (const char *p = palette; *p;) {
        if (*p == ' ') { p++; continue; }
        unsigned char key = (unsigned char)*p++;
        u32 v = 0;
        for (int i = 0; i < 6; i++) {
            int h = hexval(p[i]);
            if (h < 0) k_panic("bad art palette entry near '%s'", p - 1);
            v = v << 4 | (u32)h;
        }
        p += 6;
        map[key] = GFX_HEX(v);
        have[key] = true;
    }
    K_ASSERT(nrows > 0);
    int w = (int)strlen(rows[0]);
    gfx_fb *img = gfx_fb_create(w, nrows);
    for (int y = 0; y < nrows; y++) {
        if ((int)strlen(rows[y]) != w) k_panic("art row %d has wrong length", y);
        for (int x = 0; x < w; x++) {
            unsigned char ch = (unsigned char)rows[y][x];
            img->pixels[y * w + x] = have[ch] ? map[ch] : 0;
        }
    }
    return img;
}

/* ---- damage ------------------------------------------------------------ */
void gfx_damage_clear(gfx_damage *d) { d->count = 0; }

static i64 area(gfx_rect r) { return gfx_rect_empty(r) ? 0 : (i64)r.w * r.h; }

void gfx_damage_add(gfx_damage *d, gfx_rect r, gfx_rect bounds) {
    if (!gfx_rect_empty(bounds)) r = gfx_rect_intersect(r, bounds);
    if (gfx_rect_empty(r)) return;
    /* Repeatedly merge with any existing rect where the union is not much
     * bigger than the parts (cheap and keeps the list short). */
    bool merged = true;
    while (merged) {
        merged = false;
        for (int i = 0; i < d->count; i++) {
            gfx_rect e = d->rects[i];
            if (gfx_rect_contains_rect(e, r)) return;
            gfx_rect u = gfx_rect_union(e, r);
            bool touch = gfx_rect_overlaps(gfx_rect_inset(e, -1), r);
            if (gfx_rect_contains_rect(r, e) ||
                (touch && area(u) <= area(e) + area(r) + area(u) / 8)) {
                r = u;
                d->rects[i] = d->rects[--d->count];
                merged = true;
                break;
            }
        }
    }
    if (d->count == GFX_DAMAGE_MAX) {
        gfx_rect b = gfx_damage_bounds(d);
        d->count = 1;
        d->rects[0] = gfx_rect_union(b, r);
        return;
    }
    d->rects[d->count++] = r;
}

gfx_rect gfx_damage_bounds(const gfx_damage *d) {
    gfx_rect b = {0, 0, 0, 0};
    for (int i = 0; i < d->count; i++) b = gfx_rect_union(b, d->rects[i]);
    return b;
}

i64 gfx_damage_area(const gfx_damage *d) {
    i64 a = 0;
    for (int i = 0; i < d->count; i++) a += area(d->rects[i]);
    return a;
}
