/* Sprint-1 demo windows: "Welcome to Kestrel" (with a small text field that
 * shows keyboard input), "readme.txt - Notes" and the "About Kestrel" dialog.
 * They exercise the WM client API until the real widget toolkit (runtime/ui)
 * exists. */
#include "wm/wm_impl.h"


#include <stdlib.h>
#include <string.h>

/* ---- a minimal push button for demo clients -------------------------------- */
typedef struct {
    gfx_rect r;        /* client-relative */
    const char *label;
    bool held;         /* mouse captured by the button */
    bool down;         /* drawn pressed */
} demo_button;

static gfx_rect abs_rect(gfx_rect client, gfx_rect rel) {
    return (gfx_rect){client.x + rel.x, client.y + rel.y, rel.w, rel.h};
}

static void button_draw(const demo_button *b, gfx_fb *fb, gfx_rect client, unsigned extra) {
    theme_draw_button(fb, abs_rect(client, b->r), b->label, (b->down ? THEME_BTN_PRESSED : 0) | extra);
}

/* Returns true when the button was clicked (released while pressed). */
static bool button_event(demo_button *b, wm_window *w, const plat_event *ev) {
    bool inside = gfx_rect_contains(b->r, ev->x, ev->y);
    bool was = b->down;
    bool clicked = false;
    switch (ev->type) {
    case PLAT_EV_MOUSE_DOWN:
        if (ev->button == PLAT_BTN_LEFT && inside) b->held = b->down = true;
        break;
    case PLAT_EV_MOUSE_MOVE:
        if (b->held) b->down = inside;
        break;
    case PLAT_EV_MOUSE_UP:
        if (b->held && ev->button == PLAT_BTN_LEFT) {
            clicked = b->down;
            b->held = b->down = false;
        }
        break;
    default:
        break;
    }
    if (was != b->down) wm_window_invalidate(w, &b->r);
    return clicked;
}

/* ---- Welcome window ------------------------------------------------------- */
#define FIELD_MAX 96

typedef struct {
    demo_button close;
    char field[FIELD_MAX + 1]; /* UTF-8 typed by the user */
    gfx_rect field_r;          /* client-relative */
    int cw, ch;                /* client size at last layout */
} welcome_state;

static void welcome_layout(welcome_state *s, gfx_rect client) {
    s->cw = client.w;
    s->ch = client.h;
    s->close.r = (gfx_rect){client.w - THEME_BUTTON_W - 11, client.h - THEME_BUTTON_H - 11,
                            THEME_BUTTON_W, THEME_BUTTON_H};
    int lx = 12 + gfx_text_width(gfx_font_get(GFX_FONT_REGULAR), "Type here:") + 6;
    s->field_r = (gfx_rect){lx, s->close.r.y + 1, s->close.r.x - 12 - lx, 21};
}

static const char WELCOME_TEXT[] =
    "Kestrel is a desktop operating system built on the Linux kernel. All programs share one "
    "address space and run as native code, after the system has verified that they obey its "
    "isolation rules.\n\n"
    "Drag a window by its title bar, resize it at its borders, and use the title bar buttons or "
    "the taskbar to minimise, maximise, restore and close it. Alt+Tab switches windows and "
    "Ctrl+Esc opens the Start menu.\n\n"
    "Grüße! Deutsche Tastatur: ä ö ü Ä Ö Ü ß, AltGr für @ € { [ ] } \\ ~ | µ ² ³ und Tottasten "
    "wie ´ + e = é.";

static void welcome_paint(wm_window *w, gfx_fb *fb, gfx_rect c, void *user) {
    welcome_state *s = user;
    if (c.w != s->cw || c.h != s->ch) welcome_layout(s, c);
    const gfx_font *reg = gfx_font_get(GFX_FONT_REGULAR), *bold = gfx_font_get(GFX_FONT_BOLD);
    /* White header with logo and title. */
    gfx_fill_rect(fb, (gfx_rect){c.x, c.y, c.w, 56}, THEME_WINDOW);
    const gfx_fb *logo = wm_art(WM_ART_LOGO32);
    gfx_blit_blend(fb, c.x + 12, c.y + 12, logo, gfx_fb_bounds(logo));
    gfx_draw_text(fb, bold, c.x + 56, c.y + 13, "Welcome to Kestrel OS", THEME_TEXT);
    gfx_draw_text(fb, reg, c.x + 56, c.y + 29, "Sprint 4 preview", THEME_GRAY_TEXT);
    theme_draw_etched_hline(fb, c.x, c.y + 56, c.w);

    gfx_rect body = {c.x + 12, c.y + 68, c.w - 24, s->close.r.y - 68 - 8};
    gfx_push_clip(fb, body);
    gfx_draw_text_wrapped(fb, reg, body, WELCOME_TEXT, THEME_TEXT);
    gfx_pop_clip(fb);

    gfx_draw_text(fb, reg, c.x + 12, c.y + s->field_r.y + 4, "Type here:", THEME_TEXT);
    gfx_rect fr = abs_rect(c, s->field_r);
    gfx_rect in = theme_draw_edge(fb, fr, THEME_EDGE_SUNKEN);
    gfx_fill_rect(fb, in, THEME_WINDOW);
    gfx_push_clip(fb, in);
    /* Show the tail of the text if it is wider than the field. */
    int tw = gfx_text_width(reg, s->field);
    int tx = in.x + 2 - K_MAX(0, tw - (in.w - 6));
    int end = gfx_draw_text(fb, reg, tx, in.y + 2, s->field, THEME_TEXT);
    if (wm_window_is_active(w)) gfx_vline(fb, end, in.y + 2, GFX_FONT_HEIGHT, THEME_TEXT);
    gfx_pop_clip(fb);

    button_draw(&s->close, fb, c, wm_window_is_active(w) ? THEME_BTN_DEFAULT : 0);
}

static void field_backspace(char *s) {
    usize n = strlen(s);
    while (n > 0 && ((unsigned char)s[n - 1] & 0xC0) == 0x80) n--; /* continuation bytes */
    if (n > 0) n--;
    s[n] = 0;
}

static bool welcome_event(wm_window *w, const plat_event *ev, void *user) {
    welcome_state *s = user;
    switch (ev->type) {
    case PLAT_EV_TEXT:
        if (strlen(s->field) + strlen(ev->text) <= FIELD_MAX) strcat(s->field, ev->text);
        wm_window_invalidate(w, &s->field_r);
        return true;
    case PLAT_EV_KEY_DOWN:
        if (ev->keysym == KSYM_BACKSPACE) {
            field_backspace(s->field);
            wm_window_invalidate(w, &s->field_r);
            return true;
        }
        if (ev->keysym == KSYM_RETURN || ev->keysym == KSYM_KP_ENTER) {
            wm_window_close(w);
            return true;
        }
        return false;
    default:
        if (button_event(&s->close, w, ev)) wm_window_close(w);
        return true;
    }
}

static void free_user(wm_window *w, void *user) {
    (void)w;
    free(user);
}

/* ---- About dialog ---------------------------------------------------------- */
typedef struct {
    demo_button ok;
} about_state;

static void about_paint(wm_window *w, gfx_fb *fb, gfx_rect c, void *user) {
    about_state *s = user;
    const gfx_font *reg = gfx_font_get(GFX_FONT_REGULAR), *bold = gfx_font_get(GFX_FONT_BOLD);
    const gfx_fb *logo = wm_art(WM_ART_LOGO32);
    gfx_blit_blend(fb, c.x + 14, c.y + 14, logo, gfx_fb_bounds(logo));
    int x = c.x + 62, y = c.y + 14;
    gfx_draw_text(fb, bold, x, y, "Kestrel OS", THEME_TEXT);
    gfx_draw_text(fb, reg, x, y + 16, "Version 0.2 (Sprint 4)", THEME_TEXT);
    gfx_draw_text(fb, reg, x, y + 32, "Copyright © 2026 The Kestrel Authors", THEME_TEXT);
    gfx_draw_text_wrapped(fb, reg, (gfx_rect){x, y + 56, c.x + c.w - 14 - x, 40},
                          "A single-address-space desktop operating system with verified "
                          "native applications.", THEME_TEXT);
    theme_draw_etched_hline(fb, c.x + 14, c.y + s->ok.r.y - 12, c.w - 28);
    bool active = wm_window_is_active(w);
    button_draw(&s->ok, fb, c, THEME_BTN_DEFAULT | (active ? THEME_BTN_FOCUSED : 0));
}

static bool about_event(wm_window *w, const plat_event *ev, void *user) {
    about_state *s = user;
    if (ev->type == PLAT_EV_KEY_DOWN) {
        if (ev->keysym == KSYM_RETURN || ev->keysym == KSYM_KP_ENTER ||
            ev->keysym == KSYM_ESCAPE || ev->keysym == ' ') {
            wm_window_close(w);
            return true;
        }
        return false;
    }
    if (ev->type == PLAT_EV_TEXT) return false;
    if (button_event(&s->ok, w, ev)) wm_window_close(w);
    return true;
}

/* ---- populate ------------------------------------------------------------- */
void wm_demo_populate(wm *m) {
    gfx_rect wa = wm_work_area(m);

    welcome_state *ws = K_NEW(welcome_state);
    ws->close.label = "Close";
    wm_window *ww = wm_window_create(m, &(wm_window_desc){
                            .title = "Welcome to Kestrel",
                            .rect = {wa.x + 36, wa.y + 28, 478, 352},
                            .style = WM_STYLE_MAIN,
                            .icon = wm_art(WM_ART_LOGO16),
                            .paint = welcome_paint,
                            .event = welcome_event,
                            .destroy = free_user,
                            .user = ws,
                        });
    welcome_layout(ws, wm_window_client_rect(ww));


    about_state *as = K_NEW(about_state);
    int aw = 384, ah = 212;
    gfx_rect ar = {wa.x + wa.w - aw - 120, wa.y + wa.h - ah - 70, aw, ah};
    int cw = aw - 2 * THEME_FRAME_DIALOG, chh = ah - 2 * THEME_FRAME_DIALOG - THEME_CAPTION_H - 1;
    as->ok = (demo_button){{cw - THEME_BUTTON_W - 12, chh - THEME_BUTTON_H - 12, THEME_BUTTON_W,
                            THEME_BUTTON_H},
                           "OK", false, false};
    wm_window_create(m, &(wm_window_desc){
                            .title = "About Kestrel",
                            .rect = ar,
                            .style = WM_STYLE_DIALOG | WM_STYLE_NO_TASKBAR,
                            .paint = about_paint,
                            .event = about_event,
                            .destroy = free_user,
                            .user = as,
                        });
}
