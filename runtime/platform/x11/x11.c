/* Hosted X11 backend. libX11 is loaded at run time with dlopen; the few Xlib
 * types and prototypes we need are declared here, matching the x86-64 (LP64)
 * ABI of libX11.so.6 (checked with static asserts below).
 *
 * Output: a 32bpp ZPixmap XImage whose pixel buffer *is* the Kestrel
 * framebuffer; damaged rects are sent with XPutImage.
 * Input: X keycodes are converted to evdev scancodes (keycode - 8, true for
 * the evdev/libinput X drivers used by all current Xorg/Xwayland servers) and
 * translated by Kestrel's own keymap (platform/keymap.h). The host pointer is
 * hidden; the window manager draws its own cursor. */
#include "platform/platform_impl.h"

#include <dlfcn.h>
#include <poll.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

/* ---- minimal Xlib declarations ------------------------------------------ */
typedef struct _XDisplay Display;
typedef struct _XVisual Visual;
typedef struct _XGC *GC;
typedef unsigned long XID, Window, Drawable, Pixmap, Cursor, Atom, Time, KeySym;
typedef int Bool;
typedef int Status;

typedef struct _XImage {
    int width, height, xoffset, format;
    char *data;
    int byte_order, bitmap_unit, bitmap_bit_order, bitmap_pad;
    int depth, bytes_per_line, bits_per_pixel;
    unsigned long red_mask, green_mask, blue_mask;
    char *obdata;
    struct {
        void *create_image;
        int (*destroy_image)(struct _XImage *);
        void *get_pixel, *put_pixel, *sub_image, *add_pixel;
    } f;
} XImage;

typedef struct {
    int type;
    unsigned long serial;
    Bool send_event;
    Display *display;
    Window window, root, subwindow;
    Time time;
    int x, y, x_root, y_root;
    unsigned int state;
    unsigned int detail; /* keycode (KeyPress) / button (ButtonPress) / is_hint (Motion) */
    Bool same_screen;
} XInputEvent; /* common prefix of XKeyEvent, XButtonEvent, XMotionEvent */

typedef struct {
    int type;
    unsigned long serial;
    Bool send_event;
    Display *display;
    Window window;
    int x, y, width, height, count;
} XExposeEvent;

typedef struct {
    int type;
    unsigned long serial;
    Bool send_event;
    Display *display;
    Window window;
    Atom message_type;
    int format;
    union { char b[20]; short s[10]; long l[5]; } data;
} XClientMessageEvent;

typedef union {
    int type;
    XInputEvent input;
    XExposeEvent expose;
    XClientMessageEvent client;
    long pad[24];
} XEvent;

typedef struct {
    long flags;
    int x, y, width, height;
    int min_width, min_height, max_width, max_height;
    int width_inc, height_inc;
    struct { int x, y; } min_aspect, max_aspect;
    int base_width, base_height, win_gravity;
} XSizeHints;

typedef struct {
    unsigned long pixel;
    unsigned short red, green, blue;
    char flags, pad;
} XColor;

_Static_assert(sizeof(XEvent) == 192, "XEvent size");
_Static_assert(offsetof(XInputEvent, time) == 56, "XKeyEvent.time");
_Static_assert(offsetof(XInputEvent, x) == 64, "XKeyEvent.x");
_Static_assert(offsetof(XInputEvent, state) == 80, "XKeyEvent.state");
_Static_assert(offsetof(XInputEvent, detail) == 84, "XKeyEvent.keycode");
_Static_assert(offsetof(XExposeEvent, x) == 40 && offsetof(XExposeEvent, count) == 56, "Expose");
_Static_assert(offsetof(XClientMessageEvent, message_type) == 40, "ClientMessage.type");
_Static_assert(offsetof(XClientMessageEvent, data) == 56, "ClientMessage.data");
_Static_assert(offsetof(XImage, data) == 16 && offsetof(XImage, bits_per_pixel) == 48, "XImage");
_Static_assert(offsetof(XImage, red_mask) == 56 && offsetof(XImage, f) == 88, "XImage masks");
_Static_assert(sizeof(XSizeHints) == 80, "XSizeHints");
_Static_assert(sizeof(XColor) == 16, "XColor");

enum {
    KeyPress = 2, KeyRelease = 3, ButtonPress = 4, ButtonRelease = 5, MotionNotify = 6,
    EnterNotify = 7, LeaveNotify = 8, FocusIn = 9, FocusOut = 10, Expose = 12,
    ClientMessage = 33,
};
#define KeyPressMask (1L << 0)
#define KeyReleaseMask (1L << 1)
#define ButtonPressMask (1L << 2)
#define ButtonReleaseMask (1L << 3)
#define EnterWindowMask (1L << 4)
#define LeaveWindowMask (1L << 5)
#define PointerMotionMask (1L << 6)
#define ExposureMask (1L << 15)
#define FocusChangeMask (1L << 21)
#define ZPixmap 2
#define LSBFirst 0
#define LockMask (1u << 1)
#define Mod2Mask (1u << 4) /* Num Lock on practically every keymap */
#define PMinSize (1L << 4)
#define PMaxSize (1L << 5)

/* Function table filled by dlsym. */
#define X11_FUNCS(F)                                                                        \
    F(Display *, XOpenDisplay, (const char *))                                             \
    F(int, XCloseDisplay, (Display *))                                                     \
    F(int, XDefaultScreen, (Display *))                                                    \
    F(Window, XRootWindow, (Display *, int))                                               \
    F(Visual *, XDefaultVisual, (Display *, int))                                          \
    F(int, XDefaultDepth, (Display *, int))                                                \
    F(int, XDisplayWidth, (Display *, int))                                                \
    F(int, XDisplayHeight, (Display *, int))                                               \
    F(Window, XCreateSimpleWindow, (Display *, Window, int, int, unsigned, unsigned,      \
                                    unsigned, unsigned long, unsigned long))               \
    F(int, XDestroyWindow, (Display *, Window))                                            \
    F(int, XStoreName, (Display *, Window, const char *))                                  \
    F(int, XSelectInput, (Display *, Window, long))                                        \
    F(Atom, XInternAtom, (Display *, const char *, Bool))                                  \
    F(Status, XSetWMProtocols, (Display *, Window, Atom *, int))                           \
    F(void, XSetWMNormalHints, (Display *, Window, XSizeHints *))                          \
    F(int, XChangeProperty, (Display *, Window, Atom, Atom, int, int, const unsigned char *, int)) \
    F(int, XMapWindow, (Display *, Window))                                                \
    F(GC, XCreateGC, (Display *, Drawable, unsigned long, void *))                         \
    F(int, XFreeGC, (Display *, GC))                                                       \
    F(XImage *, XCreateImage, (Display *, Visual *, unsigned, int, int, char *, unsigned,  \
                               unsigned, int, int))                                        \
    F(int, XPutImage, (Display *, Drawable, GC, XImage *, int, int, int, int, unsigned,    \
                       unsigned))                                                          \
    F(int, XNextEvent, (Display *, XEvent *))                                              \
    F(int, XPending, (Display *))                                                          \
    F(int, XConnectionNumber, (Display *))                                                 \
    F(int, XFlush, (Display *))                                                            \
    F(Pixmap, XCreateBitmapFromData, (Display *, Drawable, const char *, unsigned,         \
                                      unsigned))                                           \
    F(Cursor, XCreatePixmapCursor, (Display *, Pixmap, Pixmap, XColor *, XColor *,         \
                                    unsigned, unsigned))                                   \
    F(int, XDefineCursor, (Display *, Window, Cursor))                                     \
    F(int, XFreePixmap, (Display *, Pixmap))                                               \
    F(int, XFreeCursor, (Display *, Cursor))                                               \
    F(Bool, XQueryPointer, (Display *, Window, Window *, Window *, int *, int *, int *,     \
                            int *, unsigned *))                                            \
    F(Bool, XkbSetDetectableAutoRepeat, (Display *, Bool, Bool *))

typedef struct {
    void *lib;
#define DECL(ret, name, args) ret(*name) args;
    X11_FUNCS(DECL)
#undef DECL
} x11_api;

typedef struct {
    x11_api x;
    Display *dpy;
    Window win;
    GC gc;
    XImage *img;
    u32 *pixels;
    Cursor blank_cursor;
    Atom wm_delete;
    bool detectable_repeat;
    u8 key_down[256]; /* X keycodes currently held (for repeat detection) */
} x11_state;

static bool load_api(x11_api *x) {
    x->lib = dlopen("libX11.so.6", RTLD_NOW | RTLD_LOCAL);
    if (!x->lib) {
        K_ERROR("x11", "cannot load libX11.so.6: %s", dlerror());
        return false;
    }
#define LOAD(ret, name, args)                                       \
    *(void **)&x->name = dlsym(x->lib, #name);                      \
    if (!x->name) {                                                 \
        K_ERROR("x11", "libX11 lacks %s", #name);                   \
        dlclose(x->lib);                                            \
        return false;                                               \
    }
    X11_FUNCS(LOAD)
#undef LOAD
    return true;
}

static void sync_locks(plat_display *d, unsigned state) {
    plat_keymap_set_locks(d->keymap, (state & LockMask) != 0, (state & Mod2Mask) != 0);
}

static bool x11_open(plat_display *d, plat_config *cfg) {
    x11_state *s = K_NEW(x11_state);
    if (!load_api(&s->x)) {
        free(s);
        return false;
    }
    x11_api *x = &s->x;
    s->dpy = x->XOpenDisplay(NULL);
    if (!s->dpy) {
        K_ERROR("x11", "cannot open X display (is DISPLAY set?)");
        dlclose(x->lib);
        free(s);
        return false;
    }
    int scr = x->XDefaultScreen(s->dpy);
    Window root = x->XRootWindow(s->dpy, scr);
    int depth = x->XDefaultDepth(s->dpy, scr);
    if (depth != 24 && depth != 32) {
        K_ERROR("x11", "unsupported X visual depth %d (need TrueColor 24/32)", depth);
        goto fail;
    }
    if (cfg->fullscreen) {
        cfg->width = x->XDisplayWidth(s->dpy, scr);
        cfg->height = x->XDisplayHeight(s->dpy, scr);
    } else if (!cfg->exact_size) {
        /* Leave room for the host's panels and window decorations. */
        int maxw = x->XDisplayWidth(s->dpy, scr) - 32, maxh = x->XDisplayHeight(s->dpy, scr) - 72;
        if (cfg->width > maxw || cfg->height > maxh) {
            K_WARN("x11", "host screen too small for %dx%d, using %dx%d (override with --size)",
                   cfg->width, cfg->height, K_MIN(cfg->width, maxw), K_MIN(cfg->height, maxh));
            cfg->width = K_MAX(K_MIN(cfg->width, maxw), 320);
            cfg->height = K_MAX(K_MIN(cfg->height, maxh), 240);
        }
    }
    usize npx = (usize)cfg->width * (usize)cfg->height;
    /* malloc'd because XDestroyImage would free() it; we detach it first. */
    s->pixels = k_xcalloc(npx, sizeof(u32));
    s->img = x->XCreateImage(s->dpy, x->XDefaultVisual(s->dpy, scr), (unsigned)depth, ZPixmap, 0,
                             (char *)s->pixels, (unsigned)cfg->width, (unsigned)cfg->height, 32,
                             cfg->width * 4);
    if (!s->img || s->img->bits_per_pixel != 32 || s->img->red_mask != 0xFF0000 ||
        s->img->green_mask != 0xFF00 || s->img->blue_mask != 0xFF) {
        K_ERROR("x11", "default visual is not 32bpp xRGB8888");
        goto fail;
    }
    s->img->byte_order = LSBFirst; /* our pixels are host (little-endian) u32 */

    s->win = x->XCreateSimpleWindow(s->dpy, root, 0, 0, (unsigned)cfg->width,
                                    (unsigned)cfg->height, 0, 0, 0x3A6EA5);
    x->XStoreName(s->dpy, s->win, cfg->title);
    x->XSelectInput(s->dpy, s->win,
                    KeyPressMask | KeyReleaseMask | ButtonPressMask | ButtonReleaseMask |
                        PointerMotionMask | EnterWindowMask | LeaveWindowMask | ExposureMask |
                        FocusChangeMask);
    s->wm_delete = x->XInternAtom(s->dpy, "WM_DELETE_WINDOW", 0);
    x->XSetWMProtocols(s->dpy, s->win, &s->wm_delete, 1);
    XSizeHints hints = {0};
    hints.flags = PMinSize | PMaxSize;
    hints.min_width = hints.max_width = cfg->width;
    hints.min_height = hints.max_height = cfg->height;
    x->XSetWMNormalHints(s->dpy, s->win, &hints);
    if (cfg->fullscreen) {
        /* EWMH: ask the host window manager for a fullscreen window
         * (no decorations, above panels). Set before mapping. */
        long fs = (long)x->XInternAtom(s->dpy, "_NET_WM_STATE_FULLSCREEN", 0);
        Atom state = x->XInternAtom(s->dpy, "_NET_WM_STATE", 0);
        x->XChangeProperty(s->dpy, s->win, state, 4 /* XA_ATOM */, 32, 0 /* PropModeReplace */,
                           (const unsigned char *)&fs, 1);
    }

    /* Invisible host cursor: 1x1 bitmap with an empty mask. */
    static const char zero = 0;
    Pixmap bm = x->XCreateBitmapFromData(s->dpy, s->win, &zero, 1, 1);
    XColor black = {0};
    s->blank_cursor = x->XCreatePixmapCursor(s->dpy, bm, bm, &black, &black, 0, 0);
    x->XFreePixmap(s->dpy, bm);
    x->XDefineCursor(s->dpy, s->win, s->blank_cursor);

    s->gc = x->XCreateGC(s->dpy, s->win, 0, NULL);
    Bool supported = 0;
    s->detectable_repeat = x->XkbSetDetectableAutoRepeat(s->dpy, 1, &supported) && supported;
    x->XMapWindow(s->dpy, s->win);

    Window r, c;
    int rx, ry, wx, wy;
    unsigned mask = 0;
    if (x->XQueryPointer(s->dpy, s->win, &r, &c, &rx, &ry, &wx, &wy, &mask)) sync_locks(d, mask);
    x->XFlush(s->dpy);

    d->impl = s;
    d->fb = gfx_fb_wrap(s->pixels, cfg->width, cfg->height, cfg->width);
    K_INFO("x11", "window %dx%d, detectable auto-repeat %s, keyboard layout %s", cfg->width,
           cfg->height, s->detectable_repeat ? "on" : "off", plat_keymap_layout(d->keymap));
    return true;

fail:
    if (s->img) {
        s->img->data = NULL; /* pixels are freed below */
        s->img->f.destroy_image(s->img);
    }
    free(s->pixels);
    x->XCloseDisplay(s->dpy);
    dlclose(x->lib);
    free(s);
    return false;
}

static void x11_close(plat_display *d) {
    x11_state *s = d->impl;
    x11_api *x = &s->x;
    s->img->data = NULL; /* we own the pixels */
    s->img->f.destroy_image(s->img);
    x->XFreeGC(s->dpy, s->gc);
    x->XFreeCursor(s->dpy, s->blank_cursor);
    x->XDestroyWindow(s->dpy, s->win);
    x->XCloseDisplay(s->dpy);
    dlclose(x->lib);
    gfx_fb_destroy(d->fb);
    free(s->pixels);
    free(s);
}

static void put_rect(x11_state *s, gfx_rect r) {
    r = gfx_rect_intersect(r, (gfx_rect){0, 0, s->img->width, s->img->height});
    if (gfx_rect_empty(r)) return;
    s->x.XPutImage(s->dpy, s->win, s->gc, s->img, r.x, r.y, r.x, r.y, (unsigned)r.w,
                   (unsigned)r.h);
}

static void x11_present(plat_display *d, const gfx_rect *rects, int n) {
    x11_state *s = d->impl;
    for (int i = 0; i < n; i++) put_rect(s, rects[i]);
    s->x.XFlush(s->dpy);
}

static void emit_key(plat_display *d, const XEvent *xe, unsigned kc, bool press, bool repeat,
                     u64 time_ms) {
    d->pointer_x = xe->input.x;
    d->pointer_y = xe->input.y;
    sync_locks(d, xe->input.state);
    if (kc >= 8) plat_queue_key(d, kc - 8, press, repeat, time_ms);
}

static void translate(plat_display *d, x11_state *s, XEvent *xe) {
    plat_event ev = {0};
    ev.time_ms = k_now_ms();
    switch (xe->type) {
    case KeyPress:
    case KeyRelease: {
        unsigned kc = xe->input.detail & 0xFF;
        bool press = xe->type == KeyPress;
        if (!press && !s->detectable_repeat && s->x.XPending(s->dpy)) {
            /* Without detectable auto-repeat the server sends Release+Press
             * pairs with identical timestamps: drop such a release and flag
             * the press as a repeat. */
            XEvent next;
            s->x.XNextEvent(s->dpy, &next);
            if (next.type == KeyPress && next.input.detail == xe->input.detail &&
                next.input.time == xe->input.time) {
                emit_key(d, &next, kc, true, true, ev.time_ms);
                return;
            }
            s->key_down[kc] = 0;
            emit_key(d, xe, kc, false, false, ev.time_ms);
            translate(d, s, &next);
            return;
        }
        bool repeat = press && s->key_down[kc];
        s->key_down[kc] = press;
        emit_key(d, xe, kc, press, repeat, ev.time_ms);
        return;
    }
    case ButtonPress:
    case ButtonRelease: {
        unsigned b = xe->input.detail;
        ev.x = d->pointer_x = xe->input.x;
        ev.y = d->pointer_y = xe->input.y;
        ev.mods = plat_keymap_mods(d->keymap);
        if (b >= 4 && b <= 7) {
            if (xe->type == ButtonRelease) return;
            ev.type = PLAT_EV_WHEEL;
            if (b == 4) ev.wheel_dy = 1;
            if (b == 5) ev.wheel_dy = -1;
            if (b == 6) ev.wheel_dx = -1;
            if (b == 7) ev.wheel_dx = 1;
        } else {
            if (b > 3) return;
            ev.type = xe->type == ButtonPress ? PLAT_EV_MOUSE_DOWN : PLAT_EV_MOUSE_UP;
            ev.button = (int)b; /* X: 1 left, 2 middle, 3 right = PLAT_BTN_* */
        }
        plat_queue_push(d, &ev);
        return;
    }
    case MotionNotify:
    case EnterNotify:
        ev.type = PLAT_EV_MOUSE_MOVE;
        ev.x = d->pointer_x = xe->input.x;
        ev.y = d->pointer_y = xe->input.y;
        ev.mods = plat_keymap_mods(d->keymap);
        plat_queue_push(d, &ev);
        return;
    case LeaveNotify:
        ev.type = PLAT_EV_MOUSE_LEAVE;
        ev.x = xe->input.x;
        ev.y = xe->input.y;
        plat_queue_push(d, &ev);
        return;
    case FocusOut:
        plat_keymap_reset(d->keymap);
        memset(s->key_down, 0, sizeof s->key_down);
        ev.type = PLAT_EV_FOCUS_LOST;
        plat_queue_push(d, &ev);
        return;
    case Expose: {
        /* Repaint from the framebuffer, which always holds the last frame. */
        gfx_rect r = {xe->expose.x, xe->expose.y, xe->expose.width, xe->expose.height};
        put_rect(s, r);
        if (xe->expose.count == 0) s->x.XFlush(s->dpy);
        return;
    }
    case ClientMessage:
        if ((Atom)xe->client.data.l[0] == s->wm_delete) {
            ev.type = PLAT_EV_QUIT;
            plat_queue_push(d, &ev);
        }
        return;
    default:
        return;
    }
}

static void x11_pump(plat_display *d) {
    x11_state *s = d->impl;
    while (s->x.XPending(s->dpy)) {
        XEvent xe;
        s->x.XNextEvent(s->dpy, &xe);
        translate(d, s, &xe);
    }
}

static int x11_fd(plat_display *d) {
    x11_state *s = d->impl;
    return s->x.XConnectionNumber(s->dpy);
}

static void x11_wait(plat_display *d, int timeout_ms) {
    x11_state *s = d->impl;
    s->x.XFlush(s->dpy);
    struct pollfd p = {.fd = s->x.XConnectionNumber(s->dpy), .events = POLLIN};
    poll(&p, 1, timeout_ms);
}

const plat_backend_ops plat_x11_ops = {
    .name = "x11",
    .open = x11_open,
    .close = x11_close,
    .present = x11_present,
    .pump = x11_pump,
    .fd = x11_fd,
    .wait = x11_wait,
};
