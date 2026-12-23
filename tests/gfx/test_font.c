/* Font coverage, metrics, UTF-8 decoding and text layout. */
#include "ktest.h"
#include "gfx/font.h"
#include "gfx/font_impl.h"

static const gfx_font *R(void) { return gfx_font_get(GFX_FONT_REGULAR); }
static const gfx_font *B(void) { return gfx_font_get(GFX_FONT_BOLD); }

KTEST(coverage_ascii_latin1_euro) {
    for (u32 c = 32; c <= 126; c++) {
        KCHECK(gfx_font_has_glyph(R(), c));
        KCHECK(gfx_font_has_glyph(B(), c));
    }
    for (u32 c = 0xA0; c <= 0xFF; c++) {
        if (!gfx_font_has_glyph(R(), c)) fprintf(stderr, "  missing U+%04X\n", c);
        KCHECK(gfx_font_has_glyph(R(), c));
        KCHECK(gfx_font_has_glyph(B(), c));
    }
    KCHECK(gfx_font_has_glyph(R(), 0x20AC)); /* € */
    KCHECK(!gfx_font_has_glyph(R(), 0x4E00));
    KCHECK_EQ(gfx_font_advance(R(), 0x4E00), gfx_font_advance(R(), 0xFFFD)); /* box */
}

KTEST(glyph_source_is_well_formed) {
    for (int i = 0; i < gfx_font_regular_count; i++) {
        const gfx_glyph_src *g = &gfx_font_regular_src[i];
        usize w = strlen(g->rows[0]);
        int n = 0;
        for (; g->rows[n]; n++) KCHECK_EQ(strlen(g->rows[n]), w);
        KCHECK(g->top + n <= GFX_FONT_HEIGHT);
    }
}

KTEST(metrics) {
    /* Advances include the 1-px gap; bold is one pixel wider per glyph. */
    KCHECK_EQ(gfx_font_advance(R(), 'i'), 2);
    KCHECK_EQ(gfx_font_advance(R(), 'l'), 2);
    KCHECK_EQ(gfx_font_advance(R(), ' '), 3);
    KCHECK_EQ(gfx_font_advance(R(), 'H'), 7);
    for (char c = '0'; c <= '9'; c++) KCHECK_EQ(gfx_font_advance(R(), (u32)c), 6); /* tabular digits */
    KCHECK_EQ(gfx_font_advance(B(), 'H'), 8);
    KCHECK_EQ(gfx_font_advance(B(), 'm'), 13);
    KCHECK_EQ(gfx_text_width(R(), ""), 0);
    KCHECK_EQ(gfx_text_width(R(), "Hi"), 7 + 2);
    KCHECK_EQ(gfx_text_width(R(), "ä"), gfx_font_advance(R(), 0xE4));
}

KTEST(cap_height_and_baseline) {
    /* Render 'H' and 'g' and inspect the ink rows. */
    gfx_fb *fb = gfx_fb_create(20, GFX_FONT_HEIGHT);
    gfx_draw_text(fb, R(), 0, 0, "H", GFX_HEX(0));
    int top = -1, bottom = -1;
    for (int y = 0; y < GFX_FONT_HEIGHT; y++)
        if (gfx_get_pixel(fb, 0, y)) { if (top < 0) top = y; bottom = y; }
    KCHECK_EQ(bottom - top + 1, 8);       /* cap height 8 */
    KCHECK_EQ(bottom + 1, GFX_FONT_ASCENT); /* sits on the baseline */
    gfx_fb_destroy(fb);
    fb = gfx_fb_create(20, GFX_FONT_HEIGHT);
    gfx_draw_text(fb, R(), 0, 0, "g", GFX_HEX(0));
    int lowest = 0;
    for (int y = 0; y < GFX_FONT_HEIGHT; y++)
        for (int x = 0; x < 20; x++)
            if (gfx_get_pixel(fb, x, y)) lowest = y;
    KCHECK_EQ(lowest, GFX_FONT_HEIGHT - 1); /* descender uses the last row */
    gfx_fb_destroy(fb);
}

KTEST(regular_glyphs_keep_right_gap) {
    /* Every glyph except '_' leaves its last column blank, so text never
     * touches. Checked by rendering each one. */
    for (u32 c = 33; c <= 0xFF; c++) {
        if (c == '_' || (c > 126 && c < 0xA1)) continue;
        int adv = gfx_font_advance(R(), c);
        gfx_fb *fb = gfx_fb_create(adv, GFX_FONT_HEIGHT);
        char s[4];
        int n = c < 0x80 ? (s[0] = (char)c, 1)
                         : (s[0] = (char)(0xC0 | c >> 6), s[1] = (char)(0x80 | (c & 0x3F)), 2);
        s[n] = 0;
        gfx_draw_text(fb, R(), 0, 0, s, GFX_HEX(0));
        int ink_last = 0, ink = 0;
        for (int y = 0; y < GFX_FONT_HEIGHT; y++) {
            ink_last += gfx_get_pixel(fb, adv - 1, y) != 0;
            for (int x = 0; x < adv; x++) ink += gfx_get_pixel(fb, x, y) != 0;
        }
        if (ink_last || !ink) fprintf(stderr, "  glyph U+%04X: ink %d, last column %d\n", c, ink, ink_last);
        KCHECK(ink_last == 0 && ink > 0);
        gfx_fb_destroy(fb);
    }
}

KTEST(utf8_decoding) {
    const char *s = "A\xC3\xA4\xE2\x82\xAC\xF0\x9F\x98\x80";
    const char *end = s + strlen(s), *p = s;
    KCHECK_EQ(gfx_utf8_next(&p, end), 'A');
    KCHECK_EQ(gfx_utf8_next(&p, end), 0xE4);
    KCHECK_EQ(gfx_utf8_next(&p, end), 0x20AC);
    KCHECK_EQ(gfx_utf8_next(&p, end), 0x1F600);
    KCHECK(p == end);
    KCHECK_EQ(gfx_utf8_next(&p, end), 0);
    const char *bad = "\xC3"; /* truncated */
    p = bad;
    KCHECK_EQ(gfx_utf8_next(&p, bad + 1), 0xFFFD);
    KCHECK(p == bad + 1);
    const char *overlong = "\xC0\xAF";
    p = overlong;
    KCHECK_EQ(gfx_utf8_next(&p, overlong + 2), 0xFFFD);
    const char *stray = "\x80Z";
    p = stray;
    KCHECK_EQ(gfx_utf8_next(&p, stray + 2), 0xFFFD);
    KCHECK_EQ(gfx_utf8_next(&p, stray + 2), 'Z');
}

KTEST(fit_and_ellipsis) {
    const char *s = "Grüße aus München";
    int full = gfx_text_width(R(), s);
    KCHECK_EQ(gfx_text_fit(R(), s, full), strlen(s));
    usize n = gfx_text_fit(R(), s, 20);
    KCHECK(gfx_text_width_n(R(), s, n) <= 20);
    KCHECK(gfx_text_width_n(R(), s, n + 1) > 20 || n == strlen(s));
    /* "Grü" must not be split inside the two-byte 'ü'. */
    usize k = gfx_text_fit(R(), s, gfx_text_width(R(), "Gr") + 1);
    KCHECK_EQ(k, 2);
    gfx_fb *fb = gfx_fb_create(200, GFX_FONT_HEIGHT);
    int end = gfx_draw_text_ellipsis(fb, R(), 0, 0, 40, s, GFX_HEX(0));
    KCHECK(end <= 40);
    KCHECK(end > 20);
    end = gfx_draw_text_ellipsis(fb, R(), 0, 0, 1000, s, GFX_HEX(0));
    KCHECK_EQ(end, full);
    gfx_fb_destroy(fb);
}

KTEST(word_wrap) {
    gfx_rect r = {0, 0, gfx_text_width(R(), "hello world") , 100};
    KCHECK_EQ(gfx_draw_text_wrapped(NULL, R(), r, "hello world", 0), GFX_FONT_HEIGHT);
    r.w -= 1;
    KCHECK_EQ(gfx_draw_text_wrapped(NULL, R(), r, "hello world", 0), 2 * GFX_FONT_HEIGHT);
    KCHECK_EQ(gfx_draw_text_wrapped(NULL, R(), r, "a\n\nb", 0), 3 * GFX_FONT_HEIGHT);
    r.w = 10; /* long word: hard break, must terminate */
    KCHECK(gfx_draw_text_wrapped(NULL, R(), r, "abcdefghijkl", 0) >= 2 * GFX_FONT_HEIGHT);
    KCHECK_EQ(gfx_draw_text_wrapped(NULL, R(), r, "", 0), 0);
}

KTEST(text_drawing_is_clipped) {
    gfx_fb *fb = gfx_fb_create(10, 10);
    gfx_draw_text(fb, B(), -5, -3, "Wörter €", GFX_HEX(0xFF0000));
    gfx_draw_text(fb, R(), 8, 8, "MMMM", GFX_HEX(0xFF0000));
    gfx_push_clip(fb, (gfx_rect){0, 0, 2, 2});
    gfx_draw_text(fb, R(), 0, 0, "HHHH", GFX_HEX(0x00FF00));
    gfx_pop_clip(fb);
    for (int y = 2; y < 10; y++)
        for (int x = 2; x < 10; x++) KCHECK(gfx_get_pixel(fb, x, y) != GFX_HEX(0x00FF00));
    gfx_fb_destroy(fb);
}

KTEST(console_font_is_fixed_width) {
    const gfx_font *m = gfx_font_get(GFX_FONT_MONO), *mb = gfx_font_get(GFX_FONT_MONO_BOLD);
    static const u32 cps[] = {' ', 'A', 'i', 'W', '@', 0xE4, 0xDF, 0x20AC, 0x2500, 0x2588, 0xFFFD};
    for (usize i = 0; i < K_ARRAY_LEN(cps); i++) {
        KCHECK_EQ(gfx_font_advance(m, cps[i]), GFX_FONT_MONO_W);
        KCHECK_EQ(gfx_font_advance(mb, cps[i]), GFX_FONT_MONO_W);
    }
    KCHECK(gfx_font_has_glyph(m, 0xE4));    /* ä */
    KCHECK(gfx_font_has_glyph(m, 0x20AC));  /* € */
    KCHECK(gfx_font_has_glyph(m, 0x2502));  /* │ */
    KCHECK_EQ(gfx_text_width(m, "Grüße"), 5 * GFX_FONT_MONO_W);
    KCHECK(gfx_font_height(m) >= GFX_FONT_HEIGHT);      /* 8x13 Courier, roomier lines */
    KCHECK_EQ(gfx_font_height(gfx_font_get(GFX_FONT_REGULAR)), GFX_FONT_HEIGHT);
    /* the UI fonts are unchanged and proportional */
    const gfx_font *r = gfx_font_get(GFX_FONT_REGULAR);
    KCHECK(gfx_font_advance(r, 'i') < gfx_font_advance(r, 'W'));
}

KTEST_MAIN()
