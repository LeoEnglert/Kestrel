/* Pixel-exact checks of the Windows 2000 classic bevels and frame controls. */
#include "ktest.h"
#include "gfx/theme.h"

#define W THEME_HIGHLIGHT
#define L THEME_LIGHT
#define S THEME_SHADOW
#define D THEME_DARK_SHADOW
#define F THEME_FACE
#define P(x, y) gfx_get_pixel(fb, (x), (y))

static gfx_fb *fresh(int w, int h) {
    gfx_fb *fb = gfx_fb_create(w, h);
    gfx_clear(fb, GFX_HEX(0x123456)); /* sentinel colour */
    return fb;
}

KTEST(theme_colors) {
    KCHECK_EQ(THEME_FACE, GFX_HEX(0xD4D0C8));
    KCHECK_EQ(THEME_DESKTOP, GFX_HEX(0x3A6EA5));
    KCHECK_EQ(THEME_ACTIVE_CAPTION_1, GFX_HEX(0x0A246A));
    KCHECK_EQ(THEME_ACTIVE_CAPTION_2, GFX_HEX(0xA6CAF0));
    KCHECK_EQ(THEME_INACTIVE_CAPTION_1, GFX_HEX(0x808080));
    KCHECK_EQ(THEME_INACTIVE_CAPTION_2, GFX_HEX(0xC0C0C0));
    KCHECK_EQ(THEME_SELECTION, GFX_HEX(0x0A246A));
}

KTEST(edge_window_raised) {
    gfx_fb *fb = fresh(10, 10);
    gfx_rect in = theme_draw_edge(fb, (gfx_rect){0, 0, 10, 10}, THEME_EDGE_WINDOW);
    KCHECK(gfx_rect_eq(in, (gfx_rect){2, 2, 6, 6}));
    KCHECK_EQ(P(0, 0), L); KCHECK_EQ(P(5, 0), L); KCHECK_EQ(P(0, 5), L);
    KCHECK_EQ(P(9, 0), D); KCHECK_EQ(P(0, 9), D); KCHECK_EQ(P(9, 9), D);
    KCHECK_EQ(P(5, 9), D); KCHECK_EQ(P(9, 5), D);
    KCHECK_EQ(P(1, 1), W); KCHECK_EQ(P(5, 1), W); KCHECK_EQ(P(1, 5), W);
    KCHECK_EQ(P(8, 1), S); KCHECK_EQ(P(1, 8), S); KCHECK_EQ(P(8, 8), S);
    KCHECK_EQ(P(2, 2), GFX_HEX(0x123456)); /* interior untouched */
    gfx_fb_destroy(fb);
}

KTEST(edge_button_and_pushed) {
    gfx_fb *fb = fresh(10, 10);
    theme_draw_edge(fb, (gfx_rect){0, 0, 10, 10}, THEME_EDGE_BUTTON);
    KCHECK_EQ(P(0, 0), W); KCHECK_EQ(P(9, 9), D); KCHECK_EQ(P(9, 0), D);
    KCHECK_EQ(P(1, 1), L); KCHECK_EQ(P(8, 8), S);
    theme_draw_edge(fb, (gfx_rect){0, 0, 10, 10}, THEME_EDGE_BUTTON_PUSHED);
    KCHECK_EQ(P(0, 0), D); KCHECK_EQ(P(1, 1), S);
    KCHECK_EQ(P(9, 9), W); KCHECK_EQ(P(8, 8), L);
    theme_draw_edge(fb, (gfx_rect){0, 0, 10, 10}, THEME_EDGE_SUNKEN);
    KCHECK_EQ(P(0, 0), S); KCHECK_EQ(P(1, 1), D);
    KCHECK_EQ(P(9, 9), W); KCHECK_EQ(P(8, 8), L);
    gfx_rect in = theme_draw_edge(fb, (gfx_rect){0, 0, 10, 10}, THEME_EDGE_THIN_SUNKEN);
    KCHECK(gfx_rect_eq(in, (gfx_rect){1, 1, 8, 8}));
    KCHECK_EQ(P(0, 0), S); KCHECK_EQ(P(9, 9), W);
    KCHECK_EQ(theme_edge_width(THEME_EDGE_THIN_RAISED), 1);
    KCHECK_EQ(theme_edge_width(THEME_EDGE_ETCHED), 2);
    gfx_fb_destroy(fb);
}

KTEST(window_frame_thickness) {
    gfx_fb *fb = fresh(20, 20);
    theme_draw_window_frame(fb, (gfx_rect){0, 0, 20, 20}, THEME_FRAME_SIZABLE);
    KCHECK_EQ(P(0, 0), L);
    KCHECK_EQ(P(1, 1), W);
    KCHECK_EQ(P(2, 2), F);
    KCHECK_EQ(P(3, 10), F);
    KCHECK_EQ(P(16, 10), F);
    KCHECK_EQ(P(4, 4), GFX_HEX(0x123456));
    gfx_clear(fb, GFX_HEX(0x123456));
    theme_draw_window_frame(fb, (gfx_rect){0, 0, 20, 20}, THEME_FRAME_DIALOG);
    KCHECK_EQ(P(2, 2), F);
    KCHECK_EQ(P(3, 3), GFX_HEX(0x123456));
    gfx_fb_destroy(fb);
}

KTEST(caption_buttons) {
    gfx_fb *fb = fresh(16, 14);
    gfx_rect r = {0, 0, 16, 14};
    theme_draw_caption_button(fb, r, THEME_CAPBTN_CLOSE, false, false);
    KCHECK_EQ(P(0, 0), W);
    KCHECK_EQ(P(15, 13), D);
    KCHECK_EQ(P(4, 3), THEME_TEXT);  /* top-left of the X */
    KCHECK_EQ(P(5, 3), THEME_TEXT);
    KCHECK_EQ(P(6, 3), F);
    KCHECK_EQ(P(7, 6), THEME_TEXT);  /* centre */
    KCHECK_EQ(P(11, 9), THEME_TEXT); /* bottom-right */
    theme_draw_caption_button(fb, r, THEME_CAPBTN_CLOSE, true, false);
    KCHECK_EQ(P(0, 0), D);
    KCHECK_EQ(P(4, 3), F);           /* glyph moved one pixel down-right */
    KCHECK_EQ(P(5, 4), THEME_TEXT);
    theme_draw_caption_button(fb, r, THEME_CAPBTN_MINIMIZE, false, false);
    KCHECK_EQ(P(4, 9), THEME_TEXT);
    KCHECK_EQ(P(9, 10), THEME_TEXT);
    KCHECK_EQ(P(10, 10), F);
    theme_draw_caption_button(fb, r, THEME_CAPBTN_MAXIMIZE, false, false);
    KCHECK_EQ(P(3, 2), THEME_TEXT);
    KCHECK_EQ(P(11, 3), THEME_TEXT); /* 2-px thick top */
    KCHECK_EQ(P(4, 4), F);
    theme_draw_caption_button(fb, r, THEME_CAPBTN_CLOSE, false, true);
    KCHECK_EQ(P(4, 3), S);
    KCHECK_EQ(P(12, 10), W); /* embossed highlight below-right */
    gfx_fb_destroy(fb);
}

KTEST(push_buttons) {
    gfx_fb *fb = fresh(75, 23);
    gfx_rect r = {0, 0, 75, 23};
    theme_draw_button(fb, r, "OK", 0);
    KCHECK_EQ(P(0, 0), W);
    KCHECK_EQ(P(74, 22), D);
    KCHECK_EQ(P(73, 21), S);
    theme_draw_button(fb, r, "OK", THEME_BTN_DEFAULT | THEME_BTN_FOCUSED);
    KCHECK_EQ(P(0, 0), THEME_FRAME);
    KCHECK_EQ(P(1, 1), W);
    KCHECK_EQ(P(74, 22), THEME_FRAME);
    KCHECK_EQ(P(4, 4), THEME_TEXT); /* dotted focus rectangle */
    KCHECK_EQ(P(5, 4), F);
    theme_draw_button(fb, r, "OK", THEME_BTN_PRESSED);
    KCHECK_EQ(P(0, 0), THEME_FRAME);
    KCHECK_EQ(P(1, 1), S);
    KCHECK_EQ(P(73, 21), S);
    KCHECK_EQ(P(2, 2), F);
    /* Label pixels exist and are black. */
    int ink = 0;
    for (int y = 0; y < 23; y++)
        for (int x = 0; x < 75; x++) ink += P(x, y) == THEME_TEXT;
    KCHECK(ink > 2 * 23 + 2 * 75 && ink < 2 * 23 + 2 * 75 + 60);
    theme_draw_button(fb, r, "OK", THEME_BTN_CHECKED);
    KCHECK_EQ(P(2, 2), W); /* dithered face */
    KCHECK_EQ(P(3, 2), F);
    gfx_fb_destroy(fb);
}

KTEST(caption_gradient_and_text) {
    gfx_fb *fb = fresh(200, 18);
    theme_draw_caption(fb, (gfx_rect){0, 0, 200, 18}, "Hello", NULL, true, 180);
    KCHECK_EQ(P(0, 0), THEME_ACTIVE_CAPTION_1);
    KCHECK_EQ(P(199, 17), THEME_ACTIVE_CAPTION_2);
    int white = 0;
    for (int y = 0; y < 18; y++)
        for (int x = 0; x < 60; x++) white += P(x, y) == THEME_CAPTION_TEXT;
    KCHECK(white > 20);
    theme_draw_caption(fb, (gfx_rect){0, 0, 200, 18}, "Hello", NULL, false, 180);
    KCHECK_EQ(P(0, 0), THEME_INACTIVE_CAPTION_1);
    KCHECK_EQ(P(199, 0), THEME_INACTIVE_CAPTION_2);
    gfx_fb_destroy(fb);
}

KTEST(scrollbar_and_triangles) {
    gfx_fb *fb = fresh(16, 100);
    theme_draw_vscrollbar(fb, (gfx_rect){0, 0, 16, 100}, 0, 10, 40);
    KCHECK_EQ(P(0, 0), W);           /* up arrow button */
    KCHECK_EQ(P(7, 6), THEME_TEXT);  /* apex of the up triangle */
    KCHECK_EQ(P(0, 16), W);          /* thumb at the top of the track */
    KCHECK_EQ(P(0, 60), P(1, 61));   /* checkered track */
    KCHECK(P(0, 60) != P(1, 60));
    gfx_fb_destroy(fb);
}

KTEST_MAIN()
