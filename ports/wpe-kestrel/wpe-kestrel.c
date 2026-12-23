/* Kestrel's platform for WPE WebKit: see wpe-kestrel.h. */
#include "wpe-kestrel.h"
#include <stdio.h>
#include <gio/gio.h>
#include <glib-unix.h>
#include <stdlib.h>
#include <string.h>
#include <ui.h>

enum { CANVAS = WPE_KESTREL_CANVAS }; /* the page area in each toplevel's window */
#define DEFAULT_W 1024
#define DEFAULT_H 700

/* ---- the screen (one: Kestrel's display) ---- */
typedef struct { WPEScreen parent; } WPEScreenKestrel;
typedef struct { WPEScreenClass parent; } WPEScreenKestrelClass;
G_DEFINE_TYPE(WPEScreenKestrel, wpe_screen_kestrel, WPE_TYPE_SCREEN)
static void screen_invalidate(WPEScreen *s) { (void)s; }
static void wpe_screen_kestrel_init(WPEScreenKestrel *s) { (void)s; }
static void wpe_screen_kestrel_class_init(WPEScreenKestrelClass *c) { WPE_SCREEN_CLASS(c)->invalidate = screen_invalidate; }

/* ---- the keymap: Kestrel already turns keys into characters (QWERTZ and
 * every other layout), so WebKit only asks it for the modifier state ---- */
typedef struct { WPEKeymap parent; WPEModifiers mods; } WPEKeymapKestrel;
typedef struct { WPEKeymapClass parent; } WPEKeymapKestrelClass;
G_DEFINE_TYPE(WPEKeymapKestrel, wpe_keymap_kestrel, WPE_TYPE_KEYMAP)
static gboolean keymap_entries(WPEKeymap *k, guint keyval, WPEKeymapEntry **e, guint *n)
{
    (void)k;
    *e = g_new0(WPEKeymapEntry, 1);
    (*e)->keycode = keyval;
    *n = 1;
    return TRUE;
}
static gboolean keymap_translate(WPEKeymap *k, guint keycode, WPEModifiers m, int group, guint *keyval,
                                 int *eg, int *level, WPEModifiers *consumed)
{
    (void)k; (void)m; (void)group;
    if (keyval) *keyval = keycode;  /* keycodes are keysyms here */
    if (eg) *eg = 0;
    if (level) *level = 0;
    if (consumed) *consumed = 0;
    return TRUE;
}
static WPEModifiers keymap_mods(WPEKeymap *k) { return ((WPEKeymapKestrel *)k)->mods; }
static void wpe_keymap_kestrel_init(WPEKeymapKestrel *k) { (void)k; }
static void wpe_keymap_kestrel_class_init(WPEKeymapKestrelClass *c)
{
    WPEKeymapClass *kc = WPE_KEYMAP_CLASS(c);
    kc->get_entries_for_keyval = keymap_entries;
    kc->translate_keyboard_state = keymap_translate;
    kc->get_modifiers = keymap_mods;
}

/* ---- the display ---- */
struct _WPEDisplayKestrel {
    WPEDisplay parent;
    WPEScreen *screen;
    WPEKeymapKestrel *keymap;
    guint source;               /* ui_event_fd watch */
    int fd;
    WPEKestrelEventFunc func;   /* the program's own controls see events first */
    gpointer func_data;
    WPEToplevel *join;          /* new views join it (weak) */
};
/* registered as a display WebKit may pick by itself (wpe_display_get_default) */
G_DEFINE_FINAL_TYPE_WITH_CODE(WPEDisplayKestrel, wpe_display_kestrel, WPE_TYPE_DISPLAY,
    g_io_extension_point_register(WPE_DISPLAY_EXTENSION_POINT_NAME);
    g_io_extension_point_implement(WPE_DISPLAY_EXTENSION_POINT_NAME, g_define_type_id, "wpe-display-kestrel", 100))

/* ---- the toplevel: one Kestrel window ---- */
struct _WPEToplevelKestrel {
    WPEToplevel parent;
    int win;
    WPEView *view;              /* the view shown, which gets the input (weak) */
    int w, h;                   /* the window's client area */
    int top, bottom;            /* the program's room above and below the page */
};
G_DEFINE_FINAL_TYPE(WPEToplevelKestrel, wpe_toplevel_kestrel, WPE_TYPE_TOPLEVEL)

/* ---- the view: the window's canvas ---- */
struct _WPEViewKestrel {
    WPEView parent;
    guint32 *row;               /* conversion buffer for ui_pixels */
    gsize row_cap;
    guint32 *frame;             /* the last frame (0xRRGGBB): a tab shown again draws at once */
    int fw, fh;
    WPEToplevelKestrel *tl;     /* the toplevel it is in (weak) */
    guint buttons;              /* WPE_MODIFIER_POINTER_BUTTON* held */
    double x, y;                /* last pointer position */
    gint64 last_click;
    guint last_button, clicks;
};
G_DEFINE_FINAL_TYPE(WPEViewKestrel, wpe_view_kestrel, WPE_TYPE_VIEW)

static int debug = -1; /* WPE_KESTREL_DEBUG: frames, sizes and titles on stderr */
#define DBG(...) do { if (debug < 0) debug = getenv("WPE_KESTREL_DEBUG") != NULL; if (debug) fprintf(stderr, "wpe-kestrel: " __VA_ARGS__); } while (0)
static GHashTable *windows;     /* Kestrel window + 1 → WPEToplevelKestrel (weak); windows count from 0 */

static guint32 now_ms(void) { return (guint32)(g_get_monotonic_time() / 1000); }

static WPEModifiers key_mods(WPEViewKestrel *v, int ui_mods)
{
    guint m = v->buttons;
    if (ui_mods & UI_MOD_SHIFT) m |= WPE_MODIFIER_KEYBOARD_SHIFT;
    if (ui_mods & UI_MOD_CTRL) m |= WPE_MODIFIER_KEYBOARD_CONTROL;
    if (ui_mods & UI_MOD_ALT) m |= WPE_MODIFIER_KEYBOARD_ALT;
    return (WPEModifiers)m;
}

static void send(WPEView *view, WPEEvent *e)
{
    wpe_view_event(view, e);
    wpe_event_unref(e);
}

static void key(WPEViewKestrel *v, guint keyval, WPEModifiers m)
{
    WPEView *view = WPE_VIEW(v);
    WPEKeymapKestrel *k = WPE_DISPLAY_KESTREL(wpe_view_get_display(view))->keymap;
    k->mods = m;
    /* Kestrel reports presses only: a press is a press and a release */
    send(view, wpe_event_keyboard_new(WPE_EVENT_KEYBOARD_KEY_DOWN, view, WPE_INPUT_SOURCE_KEYBOARD, now_ms(), m, keyval, keyval));
    send(view, wpe_event_keyboard_new(WPE_EVENT_KEYBOARD_KEY_UP, view, WPE_INPUT_SOURCE_KEYBOARD, now_ms(), m, keyval, keyval));
}

static void layout(WPEToplevelKestrel *t);
static gboolean close_view(WPEToplevel *t, WPEView *view, gpointer data) { (void)t; (void)data; wpe_view_closed(view); return FALSE; }

static void on_event(WPEDisplayKestrel *k, const ui_event2 *ev)
{
    WPEToplevelKestrel *t = windows ? g_hash_table_lookup(windows, GINT_TO_POINTER(ev->win + 1)) : NULL;
    DBG("event %d win %d ctl %d (%d,%d) extra %d%s\n", ev->type, ev->win, ev->id, ev->x, ev->y, ev->extra,
        t && t->view ? "" : " - no view");
    if (k->func && k->func(ev, k->func_data)) return;
    if (!t) return;
    if (ev->type == UI_EV_RESIZE) {
        t->w = ev->x, t->h = ev->y;
        layout(t);
        return;
    }
    if (ev->type == UI_EV_CLOSE) { /* the program did not take it: every tab closes */
        wpe_toplevel_foreach_view(WPE_TOPLEVEL(t), close_view, NULL);
        return;
    }
    if (ev->id != CANVAS || !t->view) return;
    WPEView *view = t->view;
    WPEViewKestrel *v = WPE_VIEW_KESTREL(view);
    switch (ev->type) {
    case UI_EV_MOUSE_DOWN:
    case UI_EV_MOUSE_UP: {
        guint button = ev->extra & 0xFF, bit = button >= 1 && button <= 5 ? WPE_MODIFIER_POINTER_BUTTON1 << (button - 1) : 0;
        v->x = ev->x, v->y = ev->y;
        if (ev->type == UI_EV_MOUSE_DOWN) {
            gint64 t0 = g_get_monotonic_time();
            v->clicks = button == v->last_button && t0 - v->last_click < 500000 ? v->clicks % 3 + 1 : 1;
            v->last_click = t0, v->last_button = button;
        }
        WPEModifiers m = key_mods(v, ev->extra >> 8);  /* before the change, as X does */
        if (ev->type == UI_EV_MOUSE_DOWN) v->buttons |= bit; else v->buttons &= ~bit;
        send(view, wpe_event_pointer_button_new(ev->type == UI_EV_MOUSE_DOWN ? WPE_EVENT_POINTER_DOWN : WPE_EVENT_POINTER_UP,
                                                view, WPE_INPUT_SOURCE_MOUSE, now_ms(), m, button, ev->x, ev->y,
                                                ev->type == UI_EV_MOUSE_DOWN ? v->clicks : 0));
        break;
    }
    case UI_EV_MOUSE_MOVE: {
        double dx = ev->x - v->x, dy = ev->y - v->y;
        v->x = ev->x, v->y = ev->y;
        send(view, wpe_event_pointer_move_new(WPE_EVENT_POINTER_MOVE, view, WPE_INPUT_SOURCE_MOUSE, now_ms(),
                                              key_mods(v, ev->extra >> 8), ev->x, ev->y, dx, dy));
        break;
    }
    case UI_EV_WHEEL:
        /* steps; > 0 away from you = up, as WPE counts */
        send(view, wpe_event_scroll_new(view, WPE_INPUT_SOURCE_MOUSE, now_ms(), key_mods(v, 0), 0, ev->extra,
                                        FALSE, FALSE, ev->x, ev->y));
        break;
    case UI_EV_KEY: {
        guint ks = (guint)ev->x;
        WPEModifiers m = key_mods(v, ev->y);
        /* characters come as UI_EV_CHAR (with the layout applied); keys
         * here are the others and shortcuts with Ctrl or Alt */
        if (ks >= 0xff00 || (m & (WPE_MODIFIER_KEYBOARD_CONTROL | WPE_MODIFIER_KEYBOARD_ALT)))
            key(v, ks, m);
        break;
    }
    case UI_EV_CHAR:
        if (ev->x >= 0x20 && ev->x != 0x7f)
            key(v, wpe_unicode_to_keyval((guint32)ev->x), key_mods(v, 0));
        break;
    }
}

static gboolean on_fd(int fd, GIOCondition c, gpointer data)
{
    (void)fd; (void)c;
    ui_event2 ev;
    while (ui_next(&ev, 0) > 0) on_event(data, &ev);
    return G_SOURCE_CONTINUE;
}

int wasi_adopt(int handle) K_IMPORT("kestrel.wasi", "adopt");

/* ---- display ---- */
static gboolean display_connect(WPEDisplay *d, GError **error)
{
    WPEDisplayKestrel *k = WPE_DISPLAY_KESTREL(d);
    int h = ui_event_fd();
    k->fd = h < 0 ? h : wasi_adopt(h); /* a Kestrel handle: GLib polls WASI descriptors */
    if (k->fd < 0) {
        g_set_error_literal(error, WPE_DISPLAY_ERROR, WPE_DISPLAY_ERROR_CONNECTION_FAILED, "no Kestrel desktop (needs the ui permission)");
        return FALSE;
    }
    k->source = g_unix_fd_add(k->fd, G_IO_IN, on_fd, d);
    k->screen = g_object_new(wpe_screen_kestrel_get_type(), "id", 1, NULL);
    wpe_screen_set_size(k->screen, 1920, 1080);
    wpe_screen_set_scale(k->screen, 1);
    wpe_screen_set_refresh_rate(k->screen, 60000);
    k->keymap = g_object_new(wpe_keymap_kestrel_get_type(), NULL);
    return TRUE;
}

static WPEView *display_create_view(WPEDisplay *d)
{
    WPEDisplayKestrel *k = WPE_DISPLAY_KESTREL(d);
    WPEView *view = g_object_new(WPE_TYPE_VIEW_KESTREL, "display", d, NULL);
    if (k->join) {
        wpe_view_set_toplevel(view, k->join);
    } else {
        WPEToplevel *t = wpe_toplevel_kestrel_new(d);
        wpe_view_set_toplevel(view, t);
        g_object_unref(t);
    }
    return view;
}
WPEDisplay *wpe_display_kestrel_new(void) { return g_object_new(WPE_TYPE_DISPLAY_KESTREL, NULL); }

void wpe_display_kestrel_set_event_func(WPEDisplay *display, WPEKestrelEventFunc func, gpointer data)
{
    WPEDisplayKestrel *k = WPE_DISPLAY_KESTREL(display);
    k->func = func, k->func_data = data;
}

void wpe_display_kestrel_set_toplevel(WPEDisplay *display, WPEToplevel *toplevel)
{
    WPEDisplayKestrel *k = WPE_DISPLAY_KESTREL(display);
    if (k->join) g_object_remove_weak_pointer(G_OBJECT(k->join), (gpointer *)&k->join);
    k->join = toplevel;
    if (k->join) g_object_add_weak_pointer(G_OBJECT(k->join), (gpointer *)&k->join);
}

static gpointer display_egl(WPEDisplay *d, GError **error)
{
    (void)d;
    g_set_error_literal(error, WPE_EGL_ERROR, WPE_EGL_ERROR_NOT_AVAILABLE, "Kestrel draws on the CPU (no EGL)");
    return NULL;
}

static WPEKeymap *display_keymap(WPEDisplay *d, GError **e) { (void)e; return WPE_KEYMAP(WPE_DISPLAY_KESTREL(d)->keymap); }
static guint display_n_screens(WPEDisplay *d) { (void)d; return 1; }
static WPEScreen *display_screen(WPEDisplay *d, guint i) { return i ? NULL : WPE_DISPLAY_KESTREL(d)->screen; }

static void display_dispose(GObject *o)
{
    WPEDisplayKestrel *k = WPE_DISPLAY_KESTREL(o);
    if (k->source) g_source_remove(k->source), k->source = 0;
    g_clear_object(&k->screen);
    g_clear_object(&k->keymap);
    G_OBJECT_CLASS(wpe_display_kestrel_parent_class)->dispose(o);
}

static void wpe_display_kestrel_init(WPEDisplayKestrel *k) { k->fd = -1; }
static void wpe_display_kestrel_class_init(WPEDisplayKestrelClass *c)
{
    G_OBJECT_CLASS(c)->dispose = display_dispose;
    WPEDisplayClass *dc = WPE_DISPLAY_CLASS(c);
    dc->connect = display_connect;
    dc->create_view = display_create_view;
    dc->get_egl_display = display_egl;
    dc->get_keymap = display_keymap;
    dc->get_n_screens = display_n_screens;
    dc->get_screen = display_screen;
}

/* ---- toplevel ---- */
static void toplevel_constructed(GObject *o)
{
    G_OBJECT_CLASS(wpe_toplevel_kestrel_parent_class)->constructed(o);
    WPEToplevelKestrel *t = WPE_TOPLEVEL_KESTREL(o);
    t->win = ui_window("", DEFAULT_W, DEFAULT_H, UI_CLIENT_SIZE | UI_MAXIMIZED); /* the window's size comes with UI_EV_RESIZE */
    t->w = DEFAULT_W, t->h = DEFAULT_H;
    if (t->win >= 0) {
        ui_canvas(t->win, CANVAS, 0, 0, DEFAULT_W, DEFAULT_H);
        ui_anchor(t->win, CANVAS, UI_ANCHOR_LEFT | UI_ANCHOR_TOP | UI_ANCHOR_RIGHT | UI_ANCHOR_BOTTOM);
        ui_set_value(t->win, CANVAS, UI_CANVAS_KEYS | UI_CANVAS_MODS);
        if (!windows) windows = g_hash_table_new(NULL, NULL);
        g_hash_table_insert(windows, GINT_TO_POINTER(t->win + 1), t);
    }
    wpe_toplevel_resized(WPE_TOPLEVEL(t), DEFAULT_W, DEFAULT_H);
    wpe_toplevel_state_changed(WPE_TOPLEVEL(t), WPE_TOPLEVEL_STATE_ACTIVE);
}

static void toplevel_dispose(GObject *o)
{
    WPEToplevelKestrel *t = WPE_TOPLEVEL_KESTREL(o);
    if (t->win >= 0) {
        g_hash_table_remove(windows, GINT_TO_POINTER(t->win + 1));
        ui_close(t->win);
        t->win = -1;
    }
    G_OBJECT_CLASS(wpe_toplevel_kestrel_parent_class)->dispose(o);
}

static void toplevel_set_title(WPEToplevel *tl, const char *title)
{
    WPEToplevelKestrel *t = WPE_TOPLEVEL_KESTREL(tl);
    DBG("title '%s'\n", title ? title : "");
    if (t->win >= 0) ui_set_title(t->win, title ? title : "");
}

static guint toplevel_max_views(WPEToplevel *t) { (void)t; return 100; }

/* the page area below the program's controls; every tab has its size */
static gboolean resize_view(WPEToplevel *tl, WPEView *view, gpointer data)
{
    (void)data;
    WPEToplevelKestrel *t = WPE_TOPLEVEL_KESTREL(tl);
    wpe_view_resized(view, t->w, MAX(1, t->h - t->top - t->bottom));
    return FALSE;
}

static void layout(WPEToplevelKestrel *t)
{
    int ph = MAX(1, t->h - t->top - t->bottom);
    if (t->win >= 0) ui_place(t->win, CANVAS, 0, t->top, t->w, ph);
    wpe_toplevel_resized(WPE_TOPLEVEL(t), t->w, ph);
    wpe_toplevel_foreach_view(WPE_TOPLEVEL(t), resize_view, NULL);
}

WPEToplevel *wpe_toplevel_kestrel_new(WPEDisplay *display)
{
    return g_object_new(WPE_TYPE_TOPLEVEL_KESTREL, "display", display, NULL);
}

int wpe_toplevel_kestrel_get_window(WPEToplevel *toplevel)
{
    return WPE_IS_TOPLEVEL_KESTREL(toplevel) ? WPE_TOPLEVEL_KESTREL(toplevel)->win : -1;
}

void wpe_toplevel_kestrel_set_margins(WPEToplevel *toplevel, int top, int bottom)
{
    WPEToplevelKestrel *t = WPE_TOPLEVEL_KESTREL(toplevel);
    t->top = MAX(0, top), t->bottom = MAX(0, bottom);
    layout(t);
}

static void show_frame(WPEViewKestrel *v);

void wpe_toplevel_kestrel_show_view(WPEToplevel *toplevel, WPEView *view)
{
    WPEToplevelKestrel *t = WPE_TOPLEVEL_KESTREL(toplevel);
    if (t->view == view || wpe_view_get_toplevel(view) != toplevel) return;
    if (t->view) {
        wpe_view_focus_out(t->view);
        wpe_view_set_visible(t->view, FALSE);
    }
    t->view = view;
    wpe_view_set_visible(view, TRUE);
    wpe_view_focus_in(view);
    show_frame(WPE_VIEW_KESTREL(view));
}

void wpe_toplevel_kestrel_focus_page(WPEToplevel *toplevel)
{
    WPEToplevelKestrel *t = WPE_TOPLEVEL_KESTREL(toplevel);
    if (t->win >= 0) ui_set_value(t->win, CANVAS, UI_CANVAS_KEYS | UI_CANVAS_MODS);
}
static WPEScreen *toplevel_screen(WPEToplevel *t) { return WPE_DISPLAY_KESTREL(wpe_toplevel_get_display(t))->screen; }

static void wpe_toplevel_kestrel_init(WPEToplevelKestrel *t) { t->win = -1; }
static void wpe_toplevel_kestrel_class_init(WPEToplevelKestrelClass *c)
{
    G_OBJECT_CLASS(c)->constructed = toplevel_constructed;
    G_OBJECT_CLASS(c)->dispose = toplevel_dispose;
    WPEToplevelClass *tc = WPE_TOPLEVEL_CLASS(c);
    tc->set_title = toplevel_set_title;
    tc->get_max_views = toplevel_max_views;
    tc->get_screen = toplevel_screen;
}

/* ---- view ---- */
static void view_leave(WPEViewKestrel *v)
{
    if (!v->tl) return;
    if (v->tl->view == WPE_VIEW(v)) v->tl->view = NULL;
    g_object_remove_weak_pointer(G_OBJECT(v->tl), (gpointer *)&v->tl);
    v->tl = NULL;
}

static void view_toplevel_changed(WPEView *view, GParamSpec *p, gpointer data)
{
    (void)p; (void)data;
    WPEViewKestrel *v = WPE_VIEW_KESTREL(view);
    WPEToplevel *tl = wpe_view_get_toplevel(view);
    view_leave(v);
    if (!tl) { wpe_view_unmap(view); return; }
    WPEToplevelKestrel *t = WPE_TOPLEVEL_KESTREL(tl);
    v->tl = t;
    g_object_add_weak_pointer(G_OBJECT(t), (gpointer *)&v->tl);
    int w, h;
    wpe_toplevel_get_size(tl, &w, &h);
    DBG("view on toplevel %dx%d\n", w, h);
    if (w && h) wpe_view_resized(view, w, h);
    wpe_view_map(view);
    if (!t->view) {
        t->view = view;
        wpe_view_focus_in(view);
    } else {
        wpe_view_set_visible(view, FALSE); /* a tab in the background until shown */
    }
}

typedef struct { WPEView *view; WPEBuffer *buffer; } done_t;
static gboolean frame_done(gpointer p)
{
    done_t *d = p;
    wpe_view_buffer_rendered(d->view, d->buffer);
    wpe_view_buffer_released(d->view, d->buffer);
    g_object_unref(d->buffer);
    g_object_unref(d->view);
    g_free(d);
    return G_SOURCE_REMOVE;
}

/* a rectangle of the view's frame onto its window's canvas */
static void draw(WPEViewKestrel *v, WPERectangle r)
{
    int win = v->tl ? v->tl->win : -1;
    if (win < 0 || v->tl->view != WPE_VIEW(v) || !v->frame) return;
    gsize need = (gsize)r.width * r.height;
    if (need > v->row_cap) {
        g_free(v->row);
        v->row = g_new(guint32, need);
        v->row_cap = need;
    }
    for (int y = 0; y < r.height; y++)
        memcpy(v->row + (gsize)y * r.width, v->frame + (gsize)(r.y + y) * v->fw + r.x, (gsize)r.width * 4);
    int rc = ui_pixels(win, CANVAS, r.x, r.y, r.width, r.height, v->row);
    if (rc) DBG("  ui_pixels: %d\n", rc);
}

static void show_frame(WPEViewKestrel *v)
{
    if (v->frame) draw(v, (WPERectangle){0, 0, v->fw, v->fh});
    else if (v->tl && v->tl->win >= 0) ui_fill(v->tl->win, CANVAS, 0, 0, v->tl->w, v->tl->h, 0xFFFFFF);
}

/* ARGB words → the view's frame (0xRRGGBB), then onto the canvas if shown */
static void blit(WPEViewKestrel *v, const guint8 *data, guint stride, int bw, int bh, WPERectangle r)
{
    if (v->fw != bw || v->fh != bh) {
        g_free(v->frame);
        v->frame = g_new0(guint32, (gsize)bw * bh);
        v->fw = bw, v->fh = bh;
        r = (WPERectangle){0, 0, bw, bh};
    }
    if (r.x < 0) r.width += r.x, r.x = 0;
    if (r.y < 0) r.height += r.y, r.y = 0;
    if (r.x + r.width > bw) r.width = bw - r.x;
    if (r.y + r.height > bh) r.height = bh - r.y;
    if (r.width <= 0 || r.height <= 0) return;
    for (int y = 0; y < r.height; y++) {
        const guint32 *src = (const guint32 *)(data + (gsize)(r.y + y) * stride) + r.x;
        guint32 *dst = v->frame + (gsize)(r.y + y) * bw + r.x;
        for (int x = 0; x < r.width; x++) dst[x] = src[x] & 0xFFFFFF;
    }
    draw(v, r);
}

static gboolean view_render_buffer(WPEView *view, WPEBuffer *buffer, const WPERectangle *damage, guint n, GError **error)
{
    WPEViewKestrel *v = WPE_VIEW_KESTREL(view);
    if (debug > 0 && WPE_IS_BUFFER_SHM(buffer)) {
        gsize sz;
        const guint32 *px = g_bytes_get_data(wpe_buffer_shm_get_data(WPE_BUFFER_SHM(buffer)), &sz);
        guint32 sum = 0;
        for (gsize i = 0; i < sz / 4; i++) sum = sum * 31 + px[i];
        DBG("%u ms: frame %dx%d, %u damage rects (first %d,%d %dx%d), checksum %08x, buffer %p\n", now_ms(), wpe_buffer_get_width(buffer),
            wpe_buffer_get_height(buffer), n, n ? damage[0].x : 0, n ? damage[0].y : 0, n ? damage[0].width : 0,
            n ? damage[0].height : 0, sum, (void *)px);
    }
    if (!WPE_IS_BUFFER_SHM(buffer)) {
        g_set_error_literal(error, WPE_VIEW_ERROR, WPE_VIEW_ERROR_RENDER_FAILED, "Kestrel takes frames in memory only");
        return FALSE;
    }
    int win = v->tl ? v->tl->win : -1;
    {
        WPEBufferSHM *shm = WPE_BUFFER_SHM(buffer);
        gsize size;
        const guint8 *data = g_bytes_get_data(wpe_buffer_shm_get_data(shm), &size);
        int bw = wpe_buffer_get_width(buffer), bh = wpe_buffer_get_height(buffer);
        guint stride = wpe_buffer_shm_get_stride(shm);
        DBG("  stride %u size %zu, pixels %08x %08x %08x, damage %d,%d %dx%d, window %d\n", stride, (size_t)size,
            ((const guint32 *)data)[0], ((const guint32 *)(data + (gsize)(bh / 2) * stride))[bw / 2],
            ((const guint32 *)(data + (gsize)40 * stride))[40], n ? damage[0].x : -1, n ? damage[0].y : -1,
            n ? damage[0].width : -1, n ? damage[0].height : -1, win);
        if (!n) blit(v, data, stride, bw, bh, (WPERectangle){0, 0, bw, bh});
        for (guint i = 0; i < n; i++) blit(v, data, stride, bw, bh, damage[i]);
    }
    done_t *d = g_new(done_t, 1);
    d->view = g_object_ref(view);
    d->buffer = g_object_ref(buffer);
    g_idle_add(frame_done, d);
    return TRUE;
}

static void view_dispose(GObject *o)
{
    view_leave(WPE_VIEW_KESTREL(o));
    G_OBJECT_CLASS(wpe_view_kestrel_parent_class)->dispose(o);
}

static void view_finalize(GObject *o)
{
    g_free(WPE_VIEW_KESTREL(o)->row);
    g_free(WPE_VIEW_KESTREL(o)->frame);
    G_OBJECT_CLASS(wpe_view_kestrel_parent_class)->finalize(o);
}

static void view_constructed(GObject *o)
{
    G_OBJECT_CLASS(wpe_view_kestrel_parent_class)->constructed(o);
    g_signal_connect(o, "notify::toplevel", G_CALLBACK(view_toplevel_changed), NULL);
}

static void wpe_view_kestrel_init(WPEViewKestrel *v) { (void)v; }
static void wpe_view_kestrel_class_init(WPEViewKestrelClass *c)
{
    G_OBJECT_CLASS(c)->constructed = view_constructed;
    G_OBJECT_CLASS(c)->dispose = view_dispose;
    G_OBJECT_CLASS(c)->finalize = view_finalize;
    WPE_VIEW_CLASS(c)->render_buffer = view_render_buffer;
}

int wpe_view_kestrel_get_window(WPEView *view)
{
    WPEToplevel *tl = wpe_view_get_toplevel(view);
    return tl && WPE_IS_TOPLEVEL_KESTREL(tl) ? WPE_TOPLEVEL_KESTREL(tl)->win : -1;
}
