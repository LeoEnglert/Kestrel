/* Windows 2000 "classic" look: system colours, 3D edges and the standard
 * frame controls (caption buttons, push buttons, scroll arrows), drawn
 * pixel-exactly with gfx primitives. Metrics follow Win2000 at 96 dpi. */
#ifndef KESTREL_GFX_THEME_H
#define KESTREL_GFX_THEME_H

#include "gfx/gfx.h"
#include "gfx/font.h"

/* ---- system colours ---------------------------------------------------- */
/* The scheme in use (Display > Appearance, KST-166): every colour below
 * reads from it. theme_set_scheme / theme_reset_scheme change it. */
typedef struct {
    gfx_color face;
    gfx_color highlight;
    gfx_color light;
    gfx_color shadow;
    gfx_color dark_shadow;
    gfx_color desktop;
    gfx_color active_caption_1;
    gfx_color active_caption_2;
    gfx_color inactive_caption_1;
    gfx_color inactive_caption_2;
    gfx_color caption_text;
    gfx_color inactive_caption_text;
    gfx_color selection;
    gfx_color selection_text;
    gfx_color window;
    gfx_color text;
    gfx_color gray_text;
    gfx_color frame;
    gfx_color info_bk;
} theme_scheme;
extern theme_scheme g_theme;
#define THEME_SCHEME_DEFAULT { GFX_HEX(0xD4D0C8), GFX_HEX(0xFFFFFF), GFX_HEX(0xD4D0C8), GFX_HEX(0x808080), GFX_HEX(0x404040), GFX_HEX(0x3A6EA5), GFX_HEX(0x0A246A), GFX_HEX(0xA6CAF0), GFX_HEX(0x808080), GFX_HEX(0xC0C0C0), GFX_HEX(0xFFFFFF), GFX_HEX(0xD4D0C8), GFX_HEX(0x0A246A), GFX_HEX(0xFFFFFF), GFX_HEX(0xFFFFFF), GFX_HEX(0x000000), GFX_HEX(0x808080), GFX_HEX(0x000000), GFX_HEX(0xFFFFE1) }
#define THEME_FACE (g_theme.face)
#define THEME_HIGHLIGHT (g_theme.highlight)
#define THEME_LIGHT (g_theme.light)
#define THEME_SHADOW (g_theme.shadow)
#define THEME_DARK_SHADOW (g_theme.dark_shadow)
#define THEME_DESKTOP (g_theme.desktop)
#define THEME_ACTIVE_CAPTION_1 (g_theme.active_caption_1)
#define THEME_ACTIVE_CAPTION_2 (g_theme.active_caption_2)
#define THEME_INACTIVE_CAPTION_1 (g_theme.inactive_caption_1)
#define THEME_INACTIVE_CAPTION_2 (g_theme.inactive_caption_2)
#define THEME_CAPTION_TEXT (g_theme.caption_text)
#define THEME_INACTIVE_CAPTION_TEXT (g_theme.inactive_caption_text)
#define THEME_SELECTION (g_theme.selection)
#define THEME_SELECTION_TEXT (g_theme.selection_text)
#define THEME_WINDOW (g_theme.window)
#define THEME_TEXT (g_theme.text)
#define THEME_GRAY_TEXT (g_theme.gray_text)
#define THEME_FRAME (g_theme.frame)
#define THEME_INFO_BK (g_theme.info_bk)

/* "face=D4D0C8 desktop=3A6EA5 ..." (names as in theme_scheme); unknown
 * names are ignored. Returns how many were set. */
int theme_set_scheme(const char *spec);
void theme_reset_scheme(void);

/* ---- metrics ----------------------------------------------------------- */
#define THEME_CAPTION_H       18 /* gradient strip height */
#define THEME_CAPTION_BTN_W   16
#define THEME_CAPTION_BTN_H   14
#define THEME_FRAME_SIZABLE    4 /* SM_CXFRAME */
#define THEME_FRAME_DIALOG     3 /* SM_CXDLGFRAME */
#define THEME_BUTTON_W        75 /* standard push button */
#define THEME_BUTTON_H        23
#define THEME_SCROLLBAR_W     16

/* ---- edges (cf. Win32 DrawEdge) ---------------------------------------- */
typedef enum {
    THEME_EDGE_WINDOW,        /* EDGE_RAISED: light/dkshadow outer, white/shadow inner */
    THEME_EDGE_BUTTON,        /* push button / caption button: white/dkshadow outer, light/shadow inner */
    THEME_EDGE_BUTTON_PUSHED, /* checked button (taskbar): dkshadow/white outer, shadow/light inner */
    THEME_EDGE_SUNKEN,        /* EDGE_SUNKEN (edit fields): shadow/white outer, dkshadow/light inner */
    THEME_EDGE_THIN_RAISED,   /* BDR_RAISEDINNER: white/shadow, 1 px */
    THEME_EDGE_THIN_SUNKEN,   /* BDR_SUNKENOUTER: shadow/white, 1 px (taskbar tray) */
    THEME_EDGE_ETCHED,        /* EDGE_ETCHED: group boxes and separators */
} theme_edge;

/* Width in pixels of an edge style (1 or 2). */
int theme_edge_width(theme_edge e);
/* Draw only the border of r. Returns the interior rect. */
gfx_rect theme_draw_edge(gfx_fb *fb, gfx_rect r, theme_edge e);
/* The same, and the inside filled: on a UI-scaled screen up to the edge's
 * last screen pixel (use this when the inside gets a colour of its own). */
gfx_rect theme_draw_edge_fill(gfx_fb *fb, gfx_rect r, theme_edge e, gfx_color fill);
/* Etched separator lines (shadow above/left of highlight), 2 px thick. */
void theme_draw_etched_hline(gfx_fb *fb, int x, int y, int w);
void theme_draw_etched_vline(gfx_fb *fb, int x, int y, int h);

/* ---- window parts ------------------------------------------------------ */
/* Outer window frame of thickness 3 (dialog) or 4 (sizable): 2-px raised
 * edge plus face-coloured padding. Only the frame ring is painted. */
void theme_draw_window_frame(gfx_fb *fb, gfx_rect outer, int thickness);
/* Caption gradient strip with optional 16x16 icon and bold title text,
 * truncated with "..." to end at text_right (exclusive, absolute x). */
void theme_draw_caption(gfx_fb *fb, gfx_rect cap, const char *title, const gfx_fb *icon,
                        bool active, int text_right);

typedef enum {
    THEME_CAPBTN_CLOSE,
    THEME_CAPBTN_MINIMIZE,
    THEME_CAPBTN_MAXIMIZE,
    THEME_CAPBTN_RESTORE,
    THEME_CAPBTN_HELP,
} theme_capbtn;
/* A 16x14 caption button (r.w/r.h may differ; glyph is centred). */
void theme_draw_caption_button(gfx_fb *fb, gfx_rect r, theme_capbtn kind, bool pressed,
                               bool disabled);

/* ---- push buttons ------------------------------------------------------ */
enum {
    THEME_BTN_PRESSED  = 1 << 0, /* mouse held down on it */
    THEME_BTN_DEFAULT  = 1 << 1, /* default button: extra black frame */
    THEME_BTN_FOCUSED  = 1 << 2, /* dotted focus rectangle */
    THEME_BTN_DISABLED = 1 << 3, /* embossed grey label */
    THEME_BTN_CHECKED  = 1 << 4, /* latched down with dithered face (taskbar) */
    THEME_BTN_BOLD     = 1 << 5, /* bold label */
};
/* Standard push button with a centred label. */
void theme_draw_button(gfx_fb *fb, gfx_rect r, const char *label, unsigned flags);
/* Just the button background and edges (for custom content such as the
 * taskbar buttons). Returns the content rect (already shifted by one pixel
 * right/down when pressed/checked). */
gfx_rect theme_draw_button_frame(gfx_fb *fb, gfx_rect r, unsigned flags);

/* Text in the "disabled" embossed style (white offset by 1,1 under grey). */
void theme_draw_text_disabled(gfx_fb *fb, const gfx_font *f, int x, int y, const char *s);

/* ---- scroll bars ------------------------------------------------------- */
typedef enum { THEME_ARROW_UP, THEME_ARROW_DOWN, THEME_ARROW_LEFT, THEME_ARROW_RIGHT } theme_arrow;
void theme_draw_scroll_arrow(gfx_fb *fb, gfx_rect r, theme_arrow dir, bool pressed);
/* Complete vertical scrollbar: arrows, dithered track and thumb.
 * pos/page/range are in arbitrary units (thumb size = page/range). */
void theme_draw_vscrollbar(gfx_fb *fb, gfx_rect r, int pos, int page, int range);

/* Small (4x7 / 7x4) black triangle glyph, e.g. for menus and arrows. */
void theme_draw_triangle(gfx_fb *fb, int x, int y, theme_arrow dir, gfx_color c);

#endif
