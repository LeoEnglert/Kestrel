/* Kestrel UI font: a proportional 1-bit bitmap font in the spirit of the
 * classic 8 pt dialog fonts at 96 dpi (cell height 13 px, ascent 11, cap
 * height 8, x-height 6, descent 2). The glyphs are original pixel art drawn
 * for Kestrel (see font_data.c). Regular and bold styles; Unicode coverage is
 * ASCII 32..126 plus a Latin-1 subset (ä ö ü Ä Ö Ü ß é © ° and friends);
 * missing characters render as a box.
 *
 * Text is UTF-8. Invalid sequences decode as U+FFFD (drawn as the box).
 * The `y` coordinate of drawing calls is the *top* of the 13-pixel cell;
 * the baseline is at y + GFX_FONT_ASCENT. */
#ifndef KESTREL_GFX_FONT_H
#define KESTREL_GFX_FONT_H

#include "gfx/gfx.h"

#define GFX_FONT_HEIGHT 13 /* line height in pixels */
#define GFX_FONT_ASCENT 11 /* top of cell to baseline */

/* MONO / MONO_BOLD: a fixed-width Courier for the terminal and Notes,
 * rendered from Bitstream's Courier 10 Pitch (see font_mono_data.c). Its line
 * is gfx_font_height() pixels high; every character is GFX_FONT_MONO_W wide. */
typedef enum { GFX_FONT_REGULAR = 0, GFX_FONT_BOLD = 1, GFX_FONT_MONO = 2, GFX_FONT_MONO_BOLD = 3 } gfx_font_style;
#define GFX_FONT_MONO_W 8

typedef struct gfx_font gfx_font;

/* Make the letters for UI scaling ahead (else on first use). */
void gfx_font_prepare_scale(int scale);

/* Built-in fonts (lazily initialised, immutable, never freed). */
const gfx_font *gfx_font_get(gfx_font_style style);

/* Line height and baseline (top of the line to it) of a font: the UI fonts
 * have GFX_FONT_HEIGHT / GFX_FONT_ASCENT. */
int gfx_font_height(const gfx_font *f);
int gfx_font_ascent(const gfx_font *f);
/* Advance width of one code point (box width if missing). */
int gfx_font_advance(const gfx_font *f, u32 codepoint);
/* True if the font has a real glyph for the code point. */
bool gfx_font_has_glyph(const gfx_font *f, u32 codepoint);

/* Width in pixels of `len` bytes of UTF-8 text (no trailing spacing trim:
 * this is the pen advance, which includes each glyph's 1-px right gap). */
int gfx_text_width_n(const gfx_font *f, const char *s, usize len);
int gfx_text_width(const gfx_font *f, const char *s);
/* Number of bytes of `s` that fit into max_w pixels (never splits a UTF-8
 * sequence). */
usize gfx_text_fit(const gfx_font *f, const char *s, int max_w);

/* Draw text; returns the pen x after the last glyph. */
int gfx_draw_text_n(gfx_fb *fb, const gfx_font *f, int x, int y, const char *s, usize len,
                    gfx_color c);
int gfx_draw_text(gfx_fb *fb, const gfx_font *f, int x, int y, const char *s, gfx_color c);
/* Draw text truncated with "..." so it fits into max_w (like Win32
 * DT_END_ELLIPSIS). Returns the pen x after drawing. */
int gfx_draw_text_ellipsis(gfx_fb *fb, const gfx_font *f, int x, int y, int max_w,
                           const char *s, gfx_color c);
/* Word-wrapped text inside r (top-left aligned, '\n' forces a break).
 * If fb is NULL nothing is drawn. Returns the height used (lines * 13). */
int gfx_draw_text_wrapped(gfx_fb *fb, const gfx_font *f, gfx_rect r, const char *s,
                          gfx_color c);

/* Decode one UTF-8 code point at *s (advancing *s, never past end).
 * Returns 0xFFFD for malformed input. */
u32 gfx_utf8_next(const char **s, const char *end);

#endif
