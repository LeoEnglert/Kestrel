/* UI scaling (Settings > Display, 125..175%): every screen pixel stays a
 * real 1x1 pixel. Areas fill exact screen pixels without gaps, lines and
 * frames stay one pixel thin, letters have one-pixel strokes, icons keep
 * their pixels, nothing is smoothed. */
#include "ktest.h"
#include "gfx/font.h"
#include "gfx/gfx.h"
#include "gfx/theme.h"

static u32 at(const gfx_fb *fb, int x, int y) { return fb->pixels[y * fb->stride + x] & 0xFFFFFF; }

static int longest_run_x(const gfx_fb *fb, int y, u32 c)
{
    int best = 0, run = 0;
    for (int x = 0; x < fb->dw; x++) {
        run = at(fb, x, y) == c ? run + 1 : 0;
        best = K_MAX(best, run);
    }
    return best;
}

KTEST(areas_cover_the_screen_without_gaps)
{
    for (int scale = 100; scale <= 200; scale += 25) {
        gfx_fb *fb = gfx_fb_create_scaled(200, 100, scale);
        for (int x = 0; x < 200; x++) gfx_fill_rect(fb, (gfx_rect){x, 0, 1, 100}, GFX_HEX(x % 2 ? 0x0000FF : 0x00FF00));
        int blank = 0;
        for (int y = 0; y < fb->dh; y++)
            for (int x = 0; x < fb->dw; x++) blank += at(fb, x, y) == 0;
        KCHECK_EQ(blank, 0);
        gfx_fb_destroy(fb);
    }
}

KTEST(lines_stay_one_screen_pixel_thin)
{
    gfx_fb *fb = gfx_fb_create_scaled(100, 100, 150);
    for (int y = 0; y < 100; y += 2) gfx_hline(fb, 0, y, 100, GFX_HEX(0xFFFFFF));
    int thick = 0;
    for (int y = 1; y < fb->dh; y++) thick += at(fb, 10, y) == 0xFFFFFF && at(fb, 10, y - 1) == 0xFFFFFF;
    KCHECK_EQ(thick, 0);
    gfx_fb_destroy(fb);
}

KTEST(frames_are_one_screen_pixel_per_line_without_gaps)
{
    for (int x0 = 10; x0 <= 11; x0++) { /* even and odd places: 1.5 pixels each */
        gfx_fb *fb = gfx_fb_create_scaled(100, 60, 150);
        gfx_fill_rect(fb, gfx_fb_bounds(fb), GFX_HEX(0x123456));
        theme_draw_edge_fill(fb, (gfx_rect){x0, 10, 40, 21}, THEME_EDGE_SUNKEN, GFX_HEX(0xFFFFFF));
        int dx = gfx_dev(fb, x0), my = gfx_dev(fb, 20);
        KCHECK_EQ(at(fb, dx, my), THEME_SHADOW & 0xFFFFFF);
        KCHECK_EQ(at(fb, dx + 1, my), THEME_DARK_SHADOW & 0xFFFFFF);
        KCHECK_EQ(at(fb, dx + 2, my), 0xFFFFFFu);
        gfx_fb_destroy(fb);
    }
}

KTEST(letters_have_one_pixel_strokes_and_two_colours)
{
    gfx_fb *fb = gfx_fb_create_scaled(200, 30, 150);
    gfx_fill_rect(fb, gfx_fb_bounds(fb), GFX_HEX(0xFFFFFF));
    gfx_draw_text(fb, gfx_font_get(GFX_FONT_REGULAR), 2, 2, "llll iiii", GFX_HEX(0x000000));
    int wide = 0, ink = 0, other = 0;
    for (int y = 0; y < fb->dh; y++) ink += longest_run_x(fb, y, 0) > 0;
    for (int y = gfx_dev(fb, 2) + 6; y < gfx_dev(fb, 2) + 14; y++) wide += longest_run_x(fb, y, 0) > 1;
    for (int i = 0; i < fb->dw * fb->dh; i++) other += (fb->pixels[i] & 0xFFFFFF) != 0 && (fb->pixels[i] & 0xFFFFFF) != 0xFFFFFF;
    KCHECK(ink > 10);
    KCHECK_EQ(wide, 0);
    KCHECK_EQ(other, 0);
    gfx_fb_destroy(fb);
}

KTEST(icons_keep_their_pixels)
{
    gfx_fb *icon = gfx_fb_create(16, 16), *fb = gfx_fb_create_scaled(40, 40, 150);
    for (int i = 0; i < 16 * 16; i++) icon->pixels[i] = ((i % 16 + i / 16) % 2) ? 0xFF000000u : 0xFFFFFFFFu;
    gfx_blit(fb, 4, 4, icon, gfx_fb_bounds(icon));
    int dx = gfx_dev(fb, 4) + (24 - 16) / 2, dy = gfx_dev(fb, 4) + (24 - 16) / 2, diff = 0;
    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 16; x++) diff += at(fb, dx + x, dy + y) != (icon->pixels[y * 16 + x] & 0xFFFFFF);
    KCHECK_EQ(diff, 0);
    gfx_fb_destroy(icon), gfx_fb_destroy(fb);
}

KTEST_MAIN()
