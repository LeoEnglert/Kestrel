/* Windows 2000 classic theme rendering. */
#include "core/lang.h"
#include "gfx/theme.h"
#include <stddef.h>
#include <stdlib.h>

#include <string.h>

/* ---- edges ------------------------------------------------------------- */
typedef struct { gfx_color tl, br; } edge_pair;

/* One ring of an edge on screen pixels d (every line one screen pixel at any
 * scale). Top and left lines in tl; bottom and right in br. The bottom-left
 * and top-right corner pixels belong to br (as Win32 DrawEdge does). */
static void draw_ring(gfx_fb *fb, gfx_rect d, gfx_color tl, gfx_color br) {
    if (d.w <= 0 || d.h <= 0) return;
    gfx_dev_fill(fb, (gfx_rect){d.x, d.y, d.w - 1, 1}, tl);
    gfx_dev_fill(fb, (gfx_rect){d.x, d.y + 1, 1, d.h - 2}, tl);
    gfx_dev_fill(fb, (gfx_rect){d.x, d.y + d.h - 1, d.w, 1}, br);
    gfx_dev_fill(fb, (gfx_rect){d.x + d.w - 1, d.y, 1, d.h - 1}, br);
}

static int edge_pairs(theme_edge e, edge_pair out[2]) {
    switch (e) {
    case THEME_EDGE_WINDOW:
        out[0] = (edge_pair){THEME_LIGHT, THEME_DARK_SHADOW};
        out[1] = (edge_pair){THEME_HIGHLIGHT, THEME_SHADOW};
        return 2;
    case THEME_EDGE_BUTTON:
        out[0] = (edge_pair){THEME_HIGHLIGHT, THEME_DARK_SHADOW};
        out[1] = (edge_pair){THEME_LIGHT, THEME_SHADOW};
        return 2;
    case THEME_EDGE_BUTTON_PUSHED:
        out[0] = (edge_pair){THEME_DARK_SHADOW, THEME_HIGHLIGHT};
        out[1] = (edge_pair){THEME_SHADOW, THEME_LIGHT};
        return 2;
    case THEME_EDGE_SUNKEN:
        out[0] = (edge_pair){THEME_SHADOW, THEME_HIGHLIGHT};
        out[1] = (edge_pair){THEME_DARK_SHADOW, THEME_LIGHT};
        return 2;
    case THEME_EDGE_THIN_RAISED:
        out[0] = (edge_pair){THEME_HIGHLIGHT, THEME_SHADOW};
        return 1;
    case THEME_EDGE_THIN_SUNKEN:
        out[0] = (edge_pair){THEME_SHADOW, THEME_HIGHLIGHT};
        return 1;
    case THEME_EDGE_ETCHED:
        out[0] = (edge_pair){THEME_SHADOW, THEME_HIGHLIGHT};
        out[1] = (edge_pair){THEME_HIGHLIGHT, THEME_SHADOW};
        return 2;
    }
    return 0;
}

int theme_edge_width(theme_edge e) {
    edge_pair p[2];
    return edge_pairs(e, p);
}

/* the rings of an edge on screen pixels d; returns the screen pixels inside */
static gfx_rect edge_rings(gfx_fb *fb, gfx_rect d, theme_edge e) {
    edge_pair p[2];
    int n = edge_pairs(e, p);
    for (int i = 0; i < n; i++) {
        draw_ring(fb, d, p[i].tl, p[i].br);
        d = gfx_rect_inset(d, 1);
    }
    return d;
}

gfx_rect theme_draw_edge(gfx_fb *fb, gfx_rect r, theme_edge e) {
    edge_rings(fb, gfx_dev_rect(fb, r), e);
    return gfx_rect_inset(r, theme_edge_width(e));
}

gfx_rect theme_draw_edge_fill(gfx_fb *fb, gfx_rect r, theme_edge e, gfx_color fill) {
    gfx_rect in = edge_rings(fb, gfx_dev_rect(fb, r), e);
    gfx_dev_fill(fb, in, fill); /* up to the edge, also where the scale leaves a pixel over */
    return gfx_rect_inset(r, theme_edge_width(e));
}

void theme_draw_etched_hline(gfx_fb *fb, int x, int y, int w) {
    gfx_rect d = gfx_dev_rect(fb, (gfx_rect){x, y, w, 2});
    gfx_dev_fill(fb, (gfx_rect){d.x, d.y, d.w, 1}, THEME_SHADOW);
    gfx_dev_fill(fb, (gfx_rect){d.x, d.y + 1, d.w, 1}, THEME_HIGHLIGHT);
}

void theme_draw_etched_vline(gfx_fb *fb, int x, int y, int h) {
    gfx_rect d = gfx_dev_rect(fb, (gfx_rect){x, y, 2, h});
    gfx_dev_fill(fb, (gfx_rect){d.x, d.y, 1, d.h}, THEME_SHADOW);
    gfx_dev_fill(fb, (gfx_rect){d.x + 1, d.y, 1, d.h}, THEME_HIGHLIGHT);
}

/* ---- window frame and caption ----------------------------------------- */
void theme_draw_window_frame(gfx_fb *fb, gfx_rect outer, int thickness) {
    gfx_rect band = edge_rings(fb, gfx_dev_rect(fb, outer), THEME_EDGE_WINDOW);
    /* the rest of the frame is face, up to where the inside begins on the screen */
    gfx_rect in = gfx_dev_rect(fb, gfx_rect_inset(outer, thickness));
    if (gfx_rect_empty(in)) { gfx_dev_fill(fb, band, THEME_FACE); return; }
    gfx_dev_fill(fb, (gfx_rect){band.x, band.y, band.w, in.y - band.y}, THEME_FACE);
    gfx_dev_fill(fb, (gfx_rect){band.x, in.y + in.h, band.w, band.y + band.h - in.y - in.h}, THEME_FACE);
    gfx_dev_fill(fb, (gfx_rect){band.x, in.y, in.x - band.x, in.h}, THEME_FACE);
    gfx_dev_fill(fb, (gfx_rect){in.x + in.w, in.y, band.x + band.w - in.x - in.w, in.h}, THEME_FACE);
}

void theme_draw_caption(gfx_fb *fb, gfx_rect cap, const char *title, const gfx_fb *icon,
                        bool active, int text_right) {
    gfx_fill_gradient(fb, cap,
                      active ? THEME_ACTIVE_CAPTION_1 : THEME_INACTIVE_CAPTION_1,
                      active ? THEME_ACTIVE_CAPTION_2 : THEME_INACTIVE_CAPTION_2, GFX_GRADIENT_H);
    int tx = cap.x + 3;
    if (icon) {
        gfx_blit_blend(fb, cap.x + 2, cap.y + 1, icon, gfx_fb_bounds(icon));
        tx = cap.x + 21;
    }
    if (title && *title) {
        gfx_push_clip(fb, cap);
        gfx_draw_text_ellipsis(fb, gfx_font_get(GFX_FONT_BOLD), tx, cap.y + 3, text_right - tx,
                               title, active ? THEME_CAPTION_TEXT : THEME_INACTIVE_CAPTION_TEXT);
        gfx_pop_clip(fb);
    }
}

/* Caption button glyphs ('#' = ink) with their offset inside a 16x14 button. */
typedef struct { int dx, dy; const char *rows[10]; } capglyph;

static const capglyph CAPGLYPHS[] = {
    [THEME_CAPBTN_CLOSE] = {4, 3, {"##....##", ".##..##.", "..####..", "...##...", "..####..",
                                   ".##..##.", "##....##", NULL}},
    [THEME_CAPBTN_MINIMIZE] = {4, 9, {"######", "######", NULL}},
    [THEME_CAPBTN_MAXIMIZE] = {3, 2, {"#########", "#########", "#.......#", "#.......#",
                                      "#.......#", "#.......#", "#.......#", "#.......#",
                                      "#########", NULL}},
    [THEME_CAPBTN_RESTORE] = {3, 2, {"..######", "..######", "..#....#", "######.#", "######.#",
                                     "#....###", "#....#..", "#....#..", "######..", NULL}},
    [THEME_CAPBTN_HELP] = {5, 2, {".####.", "##..##", "##..##", "...##.", "..##..", "..##..",
                                  "......", "..##..", "..##..", NULL}},
};

static bool capglyph_ink(const void *ud, int x, int y) {
    const capglyph *g = ud;
    return g->rows[y][x] == '#';
}

static void draw_capglyph(gfx_fb *fb, const capglyph *g, int x, int y, gfx_color c) {
    int h = 0, w = 0;
    while (g->rows[h]) h++;
    if (h) w = (int)strlen(g->rows[0]);
    gfx_draw_thin(fb, x, y, w, h, capglyph_ink, g, c); /* thin lines at any scale */
}

void theme_draw_caption_button(gfx_fb *fb, gfx_rect r, theme_capbtn kind, bool pressed,
                               bool disabled) {
    gfx_fill_rect(fb, r, THEME_FACE);
    theme_draw_edge(fb, r, pressed ? THEME_EDGE_BUTTON_PUSHED : THEME_EDGE_BUTTON);
    const capglyph *g = &CAPGLYPHS[kind];
    int x = r.x + g->dx + (r.w - THEME_CAPTION_BTN_W) / 2 + (pressed ? 1 : 0);
    int y = r.y + g->dy + (r.h - THEME_CAPTION_BTN_H) / 2 + (pressed ? 1 : 0);
    if (disabled) {
        draw_capglyph(fb, g, x + 1, y + 1, THEME_HIGHLIGHT);
        draw_capglyph(fb, g, x, y, THEME_SHADOW);
    } else {
        draw_capglyph(fb, g, x, y, THEME_TEXT);
    }
}

/* ---- push buttons ------------------------------------------------------ */
gfx_rect theme_draw_button_frame(gfx_fb *fb, gfx_rect r, unsigned flags) {
    gfx_rect in, d = gfx_dev_rect(fb, r); /* frames on screen pixels: one pixel per line */
    if (flags & THEME_BTN_CHECKED) {
        gfx_rect di = edge_rings(fb, d, THEME_EDGE_BUTTON_PUSHED);
        gfx_dev_fill(fb, di, THEME_FACE);
        if (!(flags & THEME_BTN_PRESSED)) gfx_fill_checker(fb, gfx_rect_inset(r, 2), THEME_HIGHLIGHT, THEME_FACE);
        in = gfx_rect_inset(r, 2);
        in.x++;
        in.y++;
    } else if (flags & THEME_BTN_PRESSED) {
        /* Win2000 pressed push button: black frame + shadow frame, flat face. */
        draw_ring(fb, d, THEME_FRAME, THEME_FRAME);
        draw_ring(fb, gfx_rect_inset(d, 1), THEME_SHADOW, THEME_SHADOW);
        gfx_dev_fill(fb, gfx_rect_inset(d, 2), THEME_FACE);
        in = gfx_rect_inset(r, 2);
        in.x++;
        in.y++;
    } else {
        int extra = 0;
        if (flags & THEME_BTN_DEFAULT) {
            draw_ring(fb, d, THEME_FRAME, THEME_FRAME);
            d = gfx_rect_inset(d, 1);
            extra = 1;
        }
        gfx_dev_fill(fb, edge_rings(fb, d, THEME_EDGE_BUTTON), THEME_FACE);
        in = gfx_rect_inset(r, 2 + extra);
    }
    return in;
}

void theme_draw_text_disabled(gfx_fb *fb, const gfx_font *f, int x, int y, const char *s) {
    gfx_draw_text(fb, f, x + 1, y + 1, s, THEME_HIGHLIGHT);
    gfx_draw_text(fb, f, x, y, s, THEME_SHADOW);
}

void theme_draw_button(gfx_fb *fb, gfx_rect r, const char *label, unsigned flags) {
    label = k_tr(label); /* the user's language (KST-56) */
    gfx_rect in = theme_draw_button_frame(fb, r, flags);
    const gfx_font *f = gfx_font_get((flags & THEME_BTN_BOLD) ? GFX_FONT_BOLD : GFX_FONT_REGULAR);
    /* Centre on the original rect; the pressed shift is in `in`. */
    int shift = (flags & (THEME_BTN_PRESSED | THEME_BTN_CHECKED)) ? 1 : 0;
    int tw = gfx_text_width(f, label) - 1; /* ignore trailing gap */
    int tx = r.x + (r.w - tw) / 2 + shift;
    int ty = r.y + (r.h - GFX_FONT_HEIGHT) / 2 + shift;
    gfx_push_clip(fb, in);
    if (flags & THEME_BTN_DISABLED) theme_draw_text_disabled(fb, f, tx, ty, label);
    else gfx_draw_text(fb, f, tx, ty, label, THEME_TEXT);
    gfx_pop_clip(fb);
    if ((flags & THEME_BTN_FOCUSED) && r.w > 8 && r.h > 8)
        gfx_dotted_rect(fb, gfx_rect_inset(r, 4), THEME_TEXT);
}

/* ---- arrows and scroll bars ------------------------------------------- */
void theme_draw_triangle(gfx_fb *fb, int x, int y, theme_arrow dir, gfx_color c) {
    /* Up/down: 7 wide, 4 tall. Left/right: 4 wide, 7 tall. (x, y) = top-left.
     * Made for its size on the screen: straight, even sides at any scale. */
    bool vert = dir == THEME_ARROW_UP || dir == THEME_ARROW_DOWN;
    gfx_rect d = gfx_dev_rect(fb, (gfx_rect){x, y, vert ? 7 : 4, vert ? 4 : 7});
    int across = vert ? d.w : d.h, base = across % 2 ? across : across - 1, n = (base + 1) / 2;
    int a0 = (vert ? d.x : d.y) + (across - base) / 2, b0 = (vert ? d.y + (d.h - n) / 2 : d.x + (d.w - n) / 2);
    for (int i = 0; i < n; i++) {
        int len = dir == THEME_ARROW_UP || dir == THEME_ARROW_LEFT ? 2 * i + 1 : base - 2 * i;
        int from = a0 + (base - len) / 2;
        if (vert) gfx_dev_fill(fb, (gfx_rect){from, b0 + i, len, 1}, c);
        else gfx_dev_fill(fb, (gfx_rect){b0 + i, from, 1, len}, c);
    }
}

void theme_draw_scroll_arrow(gfx_fb *fb, gfx_rect r, theme_arrow dir, bool pressed) {
    gfx_fill_rect(fb, r, THEME_FACE);
    if (pressed) gfx_rect_outline(fb, r, THEME_SHADOW);
    else theme_draw_edge(fb, r, THEME_EDGE_BUTTON);
    bool vert = dir == THEME_ARROW_UP || dir == THEME_ARROW_DOWN;
    int gw = vert ? 7 : 4, gh = vert ? 4 : 7;
    int x = r.x + (r.w - gw) / 2 + (pressed ? 1 : 0);
    int y = r.y + (r.h - gh) / 2 + (pressed ? 1 : 0);
    theme_draw_triangle(fb, x, y, dir, THEME_TEXT);
}

void theme_draw_vscrollbar(gfx_fb *fb, gfx_rect r, int pos, int page, int range) {
    int bw = r.w;
    int bh = K_MIN(bw, r.h / 2);
    theme_draw_scroll_arrow(fb, (gfx_rect){r.x, r.y, bw, bh}, THEME_ARROW_UP, false);
    theme_draw_scroll_arrow(fb, (gfx_rect){r.x, r.y + r.h - bh, bw, bh}, THEME_ARROW_DOWN, false);
    gfx_rect track = {r.x, r.y + bh, bw, r.h - 2 * bh};
    gfx_fill_checker(fb, track, THEME_HIGHLIGHT, THEME_FACE);
    if (range <= 0 || page >= range || track.h < 8) return;
    int th = K_MAX(8, (int)((i64)track.h * page / range));
    int ty = track.y + (int)((i64)(track.h - th) * K_CLAMP(pos, 0, range - page) / (range - page));
    gfx_rect thumb = {track.x, ty, bw, th};
    theme_draw_edge_fill(fb, thumb, THEME_EDGE_BUTTON, THEME_FACE);
}

/* ---- the colour scheme (KST-166) ---------------------------------------- */
theme_scheme g_theme = THEME_SCHEME_DEFAULT;

void theme_reset_scheme(void) { g_theme = (theme_scheme)THEME_SCHEME_DEFAULT; }

static const struct { const char *name; size_t off; } SCHEME_FIELDS[] = {
#define F(n) { #n, offsetof(theme_scheme, n) }
    F(face), F(highlight), F(light), F(shadow), F(dark_shadow), F(desktop), F(active_caption_1),
    F(active_caption_2), F(inactive_caption_1), F(inactive_caption_2), F(caption_text),
    F(inactive_caption_text), F(selection), F(selection_text), F(window), F(text), F(gray_text), F(frame),
    F(info_bk),
#undef F
};

int theme_set_scheme(const char *spec)
{
    int n = 0;
    while (spec && *spec) {
        while (*spec == ' ' || *spec == ';' || *spec == '\n') spec++;
        const char *eq = strchr(spec, '=');
        if (!eq) break;
        size_t kl = (size_t)(eq - spec);
        char *end;
        unsigned long v = strtoul(eq + 1, &end, 16);
        for (size_t i = 0; i < sizeof SCHEME_FIELDS / sizeof SCHEME_FIELDS[0]; i++)
            if (strlen(SCHEME_FIELDS[i].name) == kl && !strncmp(SCHEME_FIELDS[i].name, spec, kl)) {
                *(gfx_color *)((char *)&g_theme + SCHEME_FIELDS[i].off) = GFX_HEX(v & 0xFFFFFF);
                n++;
            }
        spec = end;
    }
    return n;
}
