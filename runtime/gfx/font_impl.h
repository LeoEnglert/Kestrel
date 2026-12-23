/* Internal: glyph source format shared by font.c and font_data.c. */
#ifndef KESTREL_GFX_FONT_IMPL_H
#define KESTREL_GFX_FONT_IMPL_H

#include "gfx/font.h"

#define GFX_GLYPH_MAX_ROWS 20
#define GFX_GLYPH_MAX_W 15

/* One hand-drawn glyph: `rows` are strings of '#' (ink) and '.' (paper),
 * starting at cell row `top` (0 = top of the 13-px cell, baseline below row
 * 10). The string length is the advance width, which includes the glyph's
 * right-side gap. NULL-terminated. */
typedef struct {
    u32 cp;
    int top;
    const char *rows[GFX_GLYPH_MAX_ROWS + 1];
} gfx_glyph_src;

extern const gfx_glyph_src gfx_font_regular_src[];
extern const int gfx_font_regular_count;
/* Bold is derived from regular by horizontal emboldening (each ink pixel is
 * also set one pixel to its right, advance + 1); glyphs whose counters would
 * fill in are hand-drawn here instead. */
extern const gfx_glyph_src gfx_font_bold_src[];
extern const int gfx_font_bold_count;

/* Console font (font_mono_data.c, generated). */
extern const gfx_glyph_src gfx_font_mono_src[];
extern const int gfx_font_mono_count;
extern const gfx_glyph_src gfx_font_mono_bold_src[];
extern const int gfx_font_mono_bold_count;
extern const int gfx_font_mono_height, gfx_font_mono_ascent;

#endif
