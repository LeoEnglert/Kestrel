/* Kestrel gfx: software framebuffer, clipped drawing primitives and
 * damage-rectangle tracking.
 *
 * Pixels are 32-bit ARGB (0xAARRGGBB) stored in host byte order, which on
 * x86-64 is the B,G,R,A byte layout used by X11 TrueColor and DRM XRGB8888.
 * All coordinates are absolute framebuffer pixels. Every drawing call is
 * clipped against the framebuffer bounds and the current clip rectangle
 * (top of the clip stack), so callers may pass arbitrary (even negative or
 * huge) coordinates.
 *
 * Sub-modules with their own public headers:
 *   gfx/font.h   proportional bitmap UI font, text measuring and drawing
 *   gfx/theme.h  Windows 2000 classic colors, bevels, caption buttons, ...
 *   gfx/png.h    minimal PNG writer (screenshots)
 */
#ifndef KESTREL_GFX_H
#define KESTREL_GFX_H

#include "core/core.h"

typedef u32 gfx_color;

#define GFX_RGB(r, g, b) ((gfx_color)(0xFF000000u | ((u32)(r) << 16) | ((u32)(g) << 8) | (u32)(b)))
#define GFX_HEX(h) ((gfx_color)(0xFF000000u | (u32)(h)))
#define GFX_A(c) (((c) >> 24) & 0xFF)
#define GFX_R(c) (((c) >> 16) & 0xFF)
#define GFX_G(c) (((c) >> 8) & 0xFF)
#define GFX_B(c) ((c) & 0xFF)

/* ---- rectangles -------------------------------------------------------- */
typedef struct { int x, y, w, h; } gfx_rect;

static inline gfx_rect gfx_rect_make(int x, int y, int w, int h) {
    return (gfx_rect){x, y, w, h};
}
static inline bool gfx_rect_empty(gfx_rect r) { return r.w <= 0 || r.h <= 0; }
static inline bool gfx_rect_contains(gfx_rect r, int x, int y) {
    return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}
/* Shrink (d > 0) or grow (d < 0) a rect on all four sides. */
static inline gfx_rect gfx_rect_inset(gfx_rect r, int d) {
    return (gfx_rect){r.x + d, r.y + d, r.w - 2 * d, r.h - 2 * d};
}
/* Intersection; returns an empty {0,0,0,0} rect if they do not overlap. */
gfx_rect gfx_rect_intersect(gfx_rect a, gfx_rect b);
/* Smallest rect containing both; empty inputs are ignored. */
gfx_rect gfx_rect_union(gfx_rect a, gfx_rect b);
bool gfx_rect_overlaps(gfx_rect a, gfx_rect b);
/* True if `inner` lies completely within `outer` (empty inner: true). */
bool gfx_rect_contains_rect(gfx_rect outer, gfx_rect inner);
static inline bool gfx_rect_eq(gfx_rect a, gfx_rect b) {
    return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h;
}

/* ---- framebuffer ------------------------------------------------------- */
#define GFX_CLIP_STACK_MAX 32

/* UI scaling (Settings > Display, 125..175%): everything draws in Kestrel's
 * own pixels (width x height); the pixels in memory are the screen's
 * (dw x dh, `scale` percent more). Every screen pixel stays a real 1x1
 * pixel: areas fill exact screen pixels, lines and frames stay one pixel
 * thin, letters are Kestrel's own redrawn for the size with one-pixel
 * strokes, small pictures (icons) keep their exact pixels. Nothing is
 * smoothed. At scale 100 both are the same. (200% and 300% are not drawn
 * this way: the screen makes every pixel an even 2x2 / 3x3 square.) */
typedef struct gfx_fb {
    u32 *pixels;               /* dw x dh, `stride` apart */
    int width, height;         /* Kestrel's pixels: what all drawing calls use */
    int stride;                /* in pixels (not bytes) */
    int scale;                 /* percent (100: none) */
    int dw, dh;                /* the pixels in memory */
    bool owns_pixels;
    int clip_depth;            /* index of the current clip in clip_stack */
    gfx_rect clip_stack[GFX_CLIP_STACK_MAX];
} gfx_fb;

/* Allocate a framebuffer (zero-filled = transparent black). */
gfx_fb *gfx_fb_create(int width, int height);
/* Wrap caller-owned memory (e.g. an XImage or a DRM dumb buffer). */
gfx_fb *gfx_fb_wrap(u32 *pixels, int width, int height, int stride);
/* A scaled framebuffer of width x height of Kestrel's pixels at `scale`
 * percent (its memory: the screen pixels they cover, plus one). */
gfx_fb *gfx_fb_create_scaled(int width, int height, int scale);
/* Wrap screen memory of dw x dh pixels shown at `scale` percent. */
gfx_fb *gfx_fb_wrap_scaled(u32 *pixels, int dw, int dh, int stride, int scale);
/* The scale of the screen: programs' canvases are made with it. */
void gfx_set_ui_scale(int scale);
int gfx_ui_scale(void);
gfx_fb *gfx_fb_create_ui(int width, int height);

/* ---- screen pixels (for code that keeps lines thin itself: the theme) -- */
/* Kestrel coordinate -> screen pixel (left/top edge of that pixel). */
static inline int gfx_dev(const gfx_fb *fb, int v) {
    if (fb->scale == 100) return v;
    i64 p = (i64)v * fb->scale;
    return (int)(p >= 0 ? p / 100 : -((-p + 99) / 100));
}
/* The screen pixels a rectangle covers (reaching the framebuffer's right or
 * bottom edge: up to its last screen pixel). */
gfx_rect gfx_dev_rect(const gfx_fb *fb, gfx_rect r);
/* The current clip in screen pixels. */
gfx_rect gfx_dev_clip(const gfx_fb *fb);
/* Fill screen pixels (clipped). */
void gfx_dev_fill(gfx_fb *fb, gfx_rect d, gfx_color c);
/* Draw a picture given as ink tests with thin lines: every ink pixel becomes
 * a point at its scaled centre, neighbouring ink pixels are joined by
 * one-pixel lines (at whole scales: k x k blocks). For letters and small
 * marks (caption buttons, ticks). ink(ud, x, y) for 0 <= x < w. */
void gfx_draw_thin(gfx_fb *fb, int x, int y, int w, int h, bool (*ink)(const void *ud, int x, int y),
                   const void *ud, gfx_color c);
/* The same into rows of up to 64 bits (at most out_h); returns the width. */
int gfx_thin_bits(int w, int h, bool (*ink)(const void *ud, int x, int y), const void *ud, int scale,
                  u64 *out, int out_h);
void gfx_fb_destroy(gfx_fb *fb);
static inline gfx_rect gfx_fb_bounds(const gfx_fb *fb) {
    return (gfx_rect){0, 0, fb->width, fb->height};
}

/* ---- clip stack -------------------------------------------------------- */
/* Push `r` intersected with the current clip. Panics on overflow. */
void gfx_push_clip(gfx_fb *fb, gfx_rect r);
/* Pop one level. Panics on underflow (the base level cannot be popped). */
void gfx_pop_clip(gfx_fb *fb);
/* Current effective clip (already intersected with the fb bounds). */
static inline gfx_rect gfx_clip(const gfx_fb *fb) { return fb->clip_stack[fb->clip_depth]; }
/* Drop all pushed clips (back to the full framebuffer). */
void gfx_reset_clip(gfx_fb *fb);

/* ---- primitives (all clipped) ----------------------------------------- */
void gfx_put_pixel(gfx_fb *fb, int x, int y, gfx_color c);
/* Unclipped read; returns 0 outside the framebuffer. */
gfx_color gfx_get_pixel(const gfx_fb *fb, int x, int y);
void gfx_fill_rect(gfx_fb *fb, gfx_rect r, gfx_color c);
void gfx_clear(gfx_fb *fb, gfx_color c);               /* fills current clip */
void gfx_hline(gfx_fb *fb, int x, int y, int len, gfx_color c); /* [x, x+len) */
void gfx_vline(gfx_fb *fb, int x, int y, int len, gfx_color c); /* [y, y+len) */
/* A line between the two pixels (both included), one screen pixel thin. */
void gfx_line(gfx_fb *fb, int x0, int y0, int x1, int y1, gfx_color c);
/* 1-pixel rectangle outline inside r. */
void gfx_rect_outline(gfx_fb *fb, gfx_rect r, gfx_color c);
/* Two-colour 50% checkerboard (screen-aligned): pixels with even (x+y) get
 * c_even, odd ones c_odd. Used for Win2000 dithered faces and scrollbar tracks. */
void gfx_fill_checker(gfx_fb *fb, gfx_rect r, gfx_color c_even, gfx_color c_odd);
/* Dotted 1-pixel outline (every other pixel, screen-aligned) like Win32
 * DrawFocusRect. */
void gfx_dotted_rect(gfx_fb *fb, gfx_rect r, gfx_color c);

typedef enum { GFX_GRADIENT_H, GFX_GRADIENT_V } gfx_gradient_dir;
/* Linear gradient over the *whole* rect r (c0 at left/top, c1 at right/bottom);
 * only the clipped part is written, so partial redraws are seamless. */
void gfx_fill_gradient(gfx_fb *fb, gfx_rect r, gfx_color c0, gfx_color c1, gfx_gradient_dir dir);

/* Copy pixels of `src` rect `sr` to (dx, dy), opaque. */
void gfx_blit(gfx_fb *dst, int dx, int dy, const gfx_fb *src, gfx_rect sr);
/* Same, but source-over alpha blending using the source alpha channel
 * (0 = transparent, 255 = opaque). */
void gfx_blit_blend(gfx_fb *dst, int dx, int dy, const gfx_fb *src, gfx_rect sr);
/* Blend one colour over a pixel value (source-over, result alpha 255). */
gfx_color gfx_blend(gfx_color dst, gfx_color src);

/* ---- pixel art --------------------------------------------------------- */
/* Build an image from text rows. Each character is looked up in `palette`,
 * a space-separated list of "<char><RRGGBB>" entries, e.g.
 *   "K000000 WFFFFFF oC8642A"
 * Characters not in the palette are transparent. All rows must have the
 * same length (panics otherwise: art is compiled into the runtime). */
gfx_fb *gfx_image_from_art(const char *const *rows, int nrows, const char *palette);

/* ---- damage tracking --------------------------------------------------- */
#define GFX_DAMAGE_MAX 32

/* A small set of rectangles that need repainting/presenting. Rectangles are
 * merged when they overlap substantially; when the set is full everything
 * collapses into the bounding box. Not guaranteed disjoint. */
typedef struct {
    int count;
    gfx_rect rects[GFX_DAMAGE_MAX];
} gfx_damage;

void gfx_damage_clear(gfx_damage *d);
/* Add r (clipped to `bounds` if bounds is non-empty). Empty rects ignored. */
void gfx_damage_add(gfx_damage *d, gfx_rect r, gfx_rect bounds);
gfx_rect gfx_damage_bounds(const gfx_damage *d);
/* Total pixel area (counting overlaps twice). */
i64 gfx_damage_area(const gfx_damage *d);
static inline bool gfx_damage_empty(const gfx_damage *d) { return d->count == 0; }

#endif
