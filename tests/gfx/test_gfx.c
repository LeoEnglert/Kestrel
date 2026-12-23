/* Framebuffer, clipping, primitives, blits, gradients and damage tracking. */
#include "ktest.h"
#include "gfx/gfx.h"

#define RED GFX_HEX(0xFF0000)
#define BLUE GFX_HEX(0x0000FF)

static int count_color(const gfx_fb *fb, gfx_color c) {
    int n = 0;
    for (int y = 0; y < fb->height; y++)
        for (int x = 0; x < fb->width; x++) n += gfx_get_pixel(fb, x, y) == c;
    return n;
}

KTEST(rect_ops) {
    gfx_rect a = {0, 0, 10, 10}, b = {5, 5, 10, 10};
    gfx_rect i = gfx_rect_intersect(a, b);
    KCHECK(gfx_rect_eq(i, (gfx_rect){5, 5, 5, 5}));
    KCHECK(gfx_rect_empty(gfx_rect_intersect(a, (gfx_rect){10, 0, 5, 5}))); /* touching edges */
    KCHECK(gfx_rect_eq(gfx_rect_union(a, b), (gfx_rect){0, 0, 15, 15}));
    KCHECK(gfx_rect_eq(gfx_rect_union((gfx_rect){0, 0, 0, 0}, b), b));
    KCHECK(gfx_rect_contains(a, 9, 9));
    KCHECK(!gfx_rect_contains(a, 10, 9));
    KCHECK(gfx_rect_contains_rect(a, (gfx_rect){2, 2, 8, 8}));
    KCHECK(!gfx_rect_contains_rect(a, (gfx_rect){2, 2, 9, 8}));
    KCHECK(gfx_rect_empty((gfx_rect){3, 3, -1, 4}));
}

KTEST(fill_is_clipped_to_fb) {
    gfx_fb *fb = gfx_fb_create(8, 6);
    gfx_fill_rect(fb, (gfx_rect){-100, -100, 1000, 1000}, RED);
    KCHECK_EQ(count_color(fb, RED), 48);
    gfx_fill_rect(fb, (gfx_rect){6, 4, 100, 100}, BLUE);
    KCHECK_EQ(count_color(fb, BLUE), 4);
    gfx_fill_rect(fb, (gfx_rect){8, 0, 5, 5}, 0); /* fully outside: no-op */
    gfx_fill_rect(fb, (gfx_rect){-5, 0, 5, 5}, 0);
    gfx_fill_rect(fb, (gfx_rect){0, 0, 0, 5}, 0);
    KCHECK_EQ(count_color(fb, RED) + count_color(fb, BLUE), 48);
    gfx_fb_destroy(fb);
}

KTEST(clip_stack_nesting) {
    gfx_fb *fb = gfx_fb_create(20, 20);
    gfx_push_clip(fb, (gfx_rect){2, 2, 10, 10});
    gfx_push_clip(fb, (gfx_rect){8, 8, 10, 10}); /* intersects to 8..11 */
    KCHECK(gfx_rect_eq(gfx_clip(fb), (gfx_rect){8, 8, 4, 4}));
    gfx_clear(fb, RED);
    KCHECK_EQ(count_color(fb, RED), 16);
    KCHECK_EQ(gfx_get_pixel(fb, 7, 8), 0);
    KCHECK_EQ(gfx_get_pixel(fb, 11, 11), RED);
    KCHECK_EQ(gfx_get_pixel(fb, 12, 11), 0);
    gfx_push_clip(fb, (gfx_rect){0, 0, 3, 3}); /* disjoint -> empty clip */
    KCHECK(gfx_rect_empty(gfx_clip(fb)));
    gfx_fill_rect(fb, (gfx_rect){0, 0, 20, 20}, BLUE);
    gfx_put_pixel(fb, 0, 0, BLUE);
    KCHECK_EQ(count_color(fb, BLUE), 0);
    gfx_pop_clip(fb);
    gfx_pop_clip(fb);
    KCHECK(gfx_rect_eq(gfx_clip(fb), (gfx_rect){2, 2, 10, 10}));
    gfx_pop_clip(fb);
    KCHECK(gfx_rect_eq(gfx_clip(fb), gfx_fb_bounds(fb)));
    gfx_push_clip(fb, (gfx_rect){-5, -5, 100, 100}); /* clamps to the fb */
    KCHECK(gfx_rect_eq(gfx_clip(fb), gfx_fb_bounds(fb)));
    gfx_reset_clip(fb);
    KCHECK_EQ(fb->clip_depth, 0);
    gfx_fb_destroy(fb);
}

KTEST(lines_and_outline) {
    gfx_fb *fb = gfx_fb_create(10, 10);
    gfx_hline(fb, -3, 0, 6, RED); /* x -3..2 -> 0..2 visible */
    KCHECK_EQ(count_color(fb, RED), 3);
    gfx_vline(fb, 9, 8, 50, BLUE); /* y 8..9 */
    KCHECK_EQ(count_color(fb, BLUE), 2);
    gfx_clear(fb, 0);
    gfx_rect_outline(fb, (gfx_rect){1, 1, 4, 3}, RED);
    KCHECK_EQ(count_color(fb, RED), 10); /* 4+4+1+1 */
    KCHECK_EQ(gfx_get_pixel(fb, 2, 2), 0);
    gfx_clear(fb, 0);
    gfx_rect_outline(fb, (gfx_rect){0, 0, 1, 1}, RED);
    KCHECK_EQ(count_color(fb, RED), 1);
    gfx_fb_destroy(fb);
}

KTEST(get_pixel_out_of_range) {
    gfx_fb *fb = gfx_fb_create(2, 2);
    KCHECK_EQ(gfx_get_pixel(fb, -1, 0), 0);
    KCHECK_EQ(gfx_get_pixel(fb, 2, 0), 0);
    KCHECK_EQ(gfx_get_pixel(fb, 0, 2), 0);
    gfx_put_pixel(fb, 5, 5, RED); /* ignored */
    gfx_fb_destroy(fb);
}

KTEST(gradient_endpoints_and_partial_redraw) {
    gfx_fb *fb = gfx_fb_create(100, 4);
    gfx_rect r = {0, 0, 100, 4};
    gfx_fill_gradient(fb, r, GFX_HEX(0x0A246A), GFX_HEX(0xA6CAF0), GFX_GRADIENT_H);
    KCHECK_EQ(gfx_get_pixel(fb, 0, 0), GFX_HEX(0x0A246A));
    KCHECK_EQ(gfx_get_pixel(fb, 99, 3), GFX_HEX(0xA6CAF0));
    gfx_color mid = gfx_get_pixel(fb, 50, 1);
    /* A clipped redraw must produce the same pixels as the full one. */
    gfx_fb *fb2 = gfx_fb_create(100, 4);
    gfx_push_clip(fb2, (gfx_rect){40, 0, 20, 4});
    gfx_fill_gradient(fb2, r, GFX_HEX(0x0A246A), GFX_HEX(0xA6CAF0), GFX_GRADIENT_H);
    KCHECK_EQ(gfx_get_pixel(fb2, 50, 1), mid);
    KCHECK_EQ(gfx_get_pixel(fb2, 39, 1), 0);
    gfx_fill_gradient(fb2, (gfx_rect){0, 0, 1, 4}, RED, BLUE, GFX_GRADIENT_V);
    gfx_pop_clip(fb2);
    gfx_fill_gradient(fb2, (gfx_rect){0, 0, 1, 4}, RED, BLUE, GFX_GRADIENT_V);
    KCHECK_EQ(gfx_get_pixel(fb2, 0, 0), RED);
    KCHECK_EQ(gfx_get_pixel(fb2, 0, 3), BLUE);
    gfx_fb_destroy(fb);
    gfx_fb_destroy(fb2);
}

KTEST(checker_and_dotted) {
    gfx_fb *fb = gfx_fb_create(4, 4);
    gfx_fill_checker(fb, gfx_fb_bounds(fb), RED, BLUE);
    KCHECK_EQ(gfx_get_pixel(fb, 0, 0), RED);
    KCHECK_EQ(gfx_get_pixel(fb, 1, 0), BLUE);
    KCHECK_EQ(gfx_get_pixel(fb, 1, 1), RED);
    KCHECK_EQ(count_color(fb, RED), 8);
    gfx_clear(fb, 0);
    gfx_dotted_rect(fb, gfx_fb_bounds(fb), RED);
    KCHECK_EQ(gfx_get_pixel(fb, 0, 0), RED);
    KCHECK_EQ(gfx_get_pixel(fb, 1, 0), 0);
    KCHECK_EQ(gfx_get_pixel(fb, 2, 0), RED);
    KCHECK_EQ(gfx_get_pixel(fb, 1, 1), 0); /* interior untouched */
    gfx_fb_destroy(fb);
}

KTEST(blit_clipping) {
    gfx_fb *src = gfx_fb_create(4, 4);
    for (int i = 0; i < 16; i++) src->pixels[i] = GFX_HEX((u32)i + 1);
    gfx_fb *dst = gfx_fb_create(6, 6);
    gfx_blit(dst, -2, -2, src, gfx_fb_bounds(src)); /* only the bottom-right 2x2 */
    KCHECK_EQ(gfx_get_pixel(dst, 0, 0), GFX_HEX(11)); /* src (2,2) */
    KCHECK_EQ(gfx_get_pixel(dst, 1, 1), GFX_HEX(16));
    KCHECK_EQ(gfx_get_pixel(dst, 2, 0), 0);
    gfx_clear(dst, 0);
    gfx_blit(dst, 4, 4, src, (gfx_rect){-1, -1, 3, 3}); /* src rect partly outside */
    KCHECK_EQ(gfx_get_pixel(dst, 5, 5), GFX_HEX(1));  /* src (0,0) lands at 4+1 */
    KCHECK_EQ(gfx_get_pixel(dst, 4, 4), 0);
    gfx_clear(dst, 0);
    gfx_push_clip(dst, (gfx_rect){1, 1, 1, 1});
    gfx_blit(dst, 0, 0, src, gfx_fb_bounds(src));
    gfx_pop_clip(dst);
    KCHECK_EQ(count_color(dst, 0), 35);
    KCHECK_EQ(gfx_get_pixel(dst, 1, 1), GFX_HEX(6));
    gfx_fb_destroy(src);
    gfx_fb_destroy(dst);
}

KTEST(alpha_blend) {
    KCHECK_EQ(gfx_blend(RED, 0x00FFFFFFu), RED);           /* transparent */
    KCHECK_EQ(gfx_blend(RED, BLUE), BLUE);                 /* opaque */
    gfx_color half = gfx_blend(GFX_HEX(0x000000), 0x80FFFFFFu);
    KCHECK_EQ(GFX_R(half), 128);
    KCHECK_EQ(GFX_A(half), 255);
    gfx_fb *src = gfx_fb_create(2, 1);
    src->pixels[0] = 0;
    src->pixels[1] = BLUE;
    gfx_fb *dst = gfx_fb_create(2, 1);
    gfx_clear(dst, RED);
    gfx_blit_blend(dst, 0, 0, src, gfx_fb_bounds(src));
    KCHECK_EQ(gfx_get_pixel(dst, 0, 0), RED);
    KCHECK_EQ(gfx_get_pixel(dst, 1, 0), BLUE);
    gfx_fb_destroy(src);
    gfx_fb_destroy(dst);
}

KTEST(pixel_art) {
    static const char *const rows[] = {"K.W", "WWK"};
    gfx_fb *img = gfx_image_from_art(rows, 2, "K000000 WFFFFFF");
    KCHECK_EQ(img->width, 3);
    KCHECK_EQ(img->height, 2);
    KCHECK_EQ(gfx_get_pixel(img, 0, 0), GFX_HEX(0x000000));
    KCHECK_EQ(gfx_get_pixel(img, 1, 0), 0); /* transparent */
    KCHECK_EQ(gfx_get_pixel(img, 2, 0), GFX_HEX(0xFFFFFF));
    gfx_fb_destroy(img);
}

KTEST(damage_merging) {
    gfx_damage d;
    gfx_damage_clear(&d);
    gfx_rect screen = {0, 0, 100, 100};
    gfx_damage_add(&d, (gfx_rect){10, 10, 10, 10}, screen);
    gfx_damage_add(&d, (gfx_rect){12, 12, 2, 2}, screen); /* contained: no new rect */
    KCHECK_EQ(d.count, 1);
    gfx_damage_add(&d, (gfx_rect){20, 10, 10, 10}, screen); /* adjacent: merged */
    KCHECK_EQ(d.count, 1);
    KCHECK(gfx_rect_eq(d.rects[0], (gfx_rect){10, 10, 20, 10}));
    gfx_damage_add(&d, (gfx_rect){80, 80, 5, 5}, screen); /* far away: separate */
    KCHECK_EQ(d.count, 2);
    gfx_damage_add(&d, (gfx_rect){90, 90, 50, 50}, screen); /* clipped to screen */
    KCHECK(gfx_rect_contains_rect(screen, gfx_damage_bounds(&d)));
    gfx_damage_add(&d, (gfx_rect){0, 0, 0, 0}, screen);
    gfx_damage_add(&d, (gfx_rect){200, 200, 5, 5}, screen);
    int before = d.count;
    KCHECK(before <= 3);
    gfx_damage_clear(&d);
    KCHECK(gfx_damage_empty(&d));
}

KTEST(damage_overflow_collapses) {
    gfx_damage d;
    gfx_damage_clear(&d);
    for (int i = 0; i < GFX_DAMAGE_MAX * 2; i++)
        gfx_damage_add(&d, (gfx_rect){(i % 16) * 60, (i / 16) * 60, 2, 2}, (gfx_rect){0, 0, 0, 0});
    KCHECK(d.count <= GFX_DAMAGE_MAX);
    gfx_rect b = gfx_damage_bounds(&d);
    KCHECK(gfx_rect_contains(b, 0, 0));
    KCHECK(gfx_rect_contains(b, 15 * 60, 3 * 60)); /* nothing lost */
}

KTEST(wrapped_fb_stride) {
    u32 mem[4 * 3] = {0};
    gfx_fb *fb = gfx_fb_wrap(mem, 3, 3, 4); /* stride wider than width */
    gfx_clear(fb, RED);
    KCHECK_EQ(mem[3], 0); /* padding column untouched */
    KCHECK_EQ(mem[4], RED);
    gfx_fb_destroy(fb);   /* does not free mem */
    KCHECK_EQ(mem[0], RED);
}

KTEST_MAIN()
