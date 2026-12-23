/* Kestrel window manager and shell: windows (frame, caption, buttons), z-order,
 * focus, move/resize, minimise/maximise, desktop, taskbar with Start button,
 * task buttons and clock, a stub Start menu, and the software mouse cursor.
 *
 * The WM is independent of any event loop: feed it platform events with
 * wm_handle_event(), call wm_render() to repaint only damaged regions into a
 * framebuffer, then present the returned damage. Nothing here blocks, sleeps
 * or reads the clock except through wm_set_clock(). Single-threaded: all calls
 * must come from the same task. */
#ifndef KESTREL_WM_H
#define KESTREL_WM_H

#include "gfx/gfx.h"
#include "platform/platform.h"

typedef struct wm wm;
typedef struct wm_window wm_window;

#define WM_TASKBAR_H 28

/* Window styles. */
enum {
    WM_STYLE_SIZABLE = 1 << 0, /* 4-px resizable frame (otherwise 3-px dialog frame) */
    WM_STYLE_MINMAX  = 1 << 1, /* minimise + maximise caption buttons */
    WM_STYLE_ICON    = 1 << 2, /* caption icon (system menu area) */
    WM_STYLE_NO_TASKBAR = 1 << 3, /* no task button */
    WM_STYLE_DESKTOP = 1 << 4, /* the desktop (KST-169): no frame, always at the bottom, no task button */
    WM_STYLE_FULLSCREEN = 1 << 5, /* the whole screen above everything, the taskbar too (screen savers) */
    WM_STYLE_MAIN = WM_STYLE_SIZABLE | WM_STYLE_MINMAX | WM_STYLE_ICON,
    WM_STYLE_DIALOG = 0,
};

/* Client callbacks. All are optional. Coordinates in events passed to
 * `event` are relative to the client area's top-left corner. */
typedef struct {
    const char *title;
    gfx_rect rect;          /* outer frame rect in screen coordinates */
    unsigned style;         /* WM_STYLE_* */
    const gfx_fb *icon;     /* 16x16 ARGB icon (borrowed; NULL = default) */
    /* Paint the client area. `client` is in screen coordinates; the clip is
     * already set to the client area intersected with the damage. */
    void (*paint)(wm_window *w, gfx_fb *fb, gfx_rect client, void *user);
    /* Mouse events over the client (with capture while a button is held),
     * and keyboard/text events while the window is active. Return true if
     * handled. */
    bool (*event)(wm_window *w, const plat_event *ev, void *user);
    /* Asked before closing (close button, Alt+F4); return false to veto. */
    bool (*close)(wm_window *w, void *user);
    /* Called once when the window is destroyed (free `user` here). */
    void (*destroy)(wm_window *w, void *user);
    void *user;
} wm_window_desc;

/* ---- WM lifetime --------------------------------------------------------- */
wm *wm_create(int screen_w, int screen_h);
void wm_destroy(wm *m);
int wm_screen_width(const wm *m);
int wm_screen_height(const wm *m);
/* Work area: the screen minus the taskbar (used for maximised windows). */
gfx_rect wm_work_area(const wm *m);

/* ---- windows -------------------------------------------------------------- */
/* Create a window; it becomes the active, topmost window. */
wm_window *wm_window_create(wm *m, const wm_window_desc *desc);
/* Ask the window to close (runs the close callback), destroy if allowed. */
void wm_window_close(wm_window *w);
/* Destroy immediately (no veto). */
void wm_window_destroy(wm_window *w);

void wm_window_set_title(wm_window *w, const char *title);
/* the caption and taskbar icon: 16x16 ARGB (borrowed; NULL = Kestrel's logo) */
void wm_window_set_icon(wm_window *w, const gfx_fb *icon);
const char *wm_window_title(const wm_window *w);
void *wm_window_user(const wm_window *w);
wm *wm_window_wm(const wm_window *w);
gfx_rect wm_window_rect(const wm_window *w);        /* outer frame, screen coords */
gfx_rect wm_window_client_rect(const wm_window *w); /* client area, screen coords */
/* Move/resize the outer frame (restores a maximised window first). */
void wm_window_set_rect(wm_window *w, gfx_rect r);
/* Repaint part of the client area (client-relative rect; NULL = all). */
void wm_window_invalidate(wm_window *w, const gfx_rect *client_rel);

/* Make active + topmost; restores it if minimised. */
void wm_window_activate(wm_window *w);
void wm_window_minimize(wm_window *w);
void wm_window_maximize(wm_window *w);
void wm_window_restore(wm_window *w);
bool wm_window_is_minimized(const wm_window *w);
bool wm_window_is_maximized(const wm_window *w);
bool wm_window_is_active(const wm_window *w);

wm_window *wm_active_window(const wm *m);
/* Windows in z-order: index 0 is the bottom-most, count-1 the topmost. */
int wm_window_count(const wm *m);
wm_window *wm_window_at_z(const wm *m, int index);
int wm_window_z_index(const wm_window *w); /* -1 if not found */
wm_window *wm_find_window(const wm *m, const char *title);

/* ---- popups (menus, drop-down lists) -------------------------------------- *
 * One popup at a time, drawn above all windows. While it is open it gets
 * every mouse event (screen coordinates) and every key event first. A mouse
 * press it does not handle, Esc it does not handle, or its owner window
 * going away closes it (dismiss is called). */
typedef struct {
    gfx_rect rect;            /* screen coordinates */
    wm_window *owner;         /* closed when the owner is destroyed/deactivated */
    void (*paint)(wm *m, gfx_fb *fb, gfx_rect r, void *user);
    bool (*event)(wm *m, const plat_event *ev, void *user);
    void (*dismiss)(wm *m, void *user);
    void *user;
} wm_popup_desc;
/* Open a popup (closing any other first, with its dismiss). */
void wm_popup_open(wm *m, const wm_popup_desc *d);
/* Close without calling dismiss (the popup's own code closes it). */
void wm_popup_close(wm *m);
bool wm_popup_is_open(const wm *m);
void *wm_popup_user(const wm *m);
void wm_popup_set_rect(wm *m, gfx_rect r);
void wm_popup_invalidate(wm *m);

/* ---- input, time and rendering ------------------------------------------ */
/* Process one platform event. Returns true if the screen needs repainting. */
bool wm_handle_event(wm *m, const plat_event *ev);
/* Update the taskbar clock (24-hour). Damages the tray if the time changed. */
void wm_set_clock(wm *m, int hour, int minute);
void wm_set_clock_12h(wm *m, bool on);
/* The battery in the tray left of the clock (KST-236): percent, -1 for none
 * (not a laptop); charging draws a plug. A click on it calls open. */
void wm_set_battery(wm *m, int percent, bool charging);
void wm_set_battery_open(wm *m, void (*open)(wm *m, void *ud), void *ud);
/* Mark a screen region for repaint. */
void wm_invalidate(wm *m, gfx_rect r);
void wm_invalidate_all(wm *m);
bool wm_needs_render(const wm *m);
/* Repaint all damaged regions into fb (which must be screen-sized). The
 * repainted rects are copied to *out (may be NULL) for presenting, and the
 * WM's damage is cleared. Returns false if nothing was damaged. */
bool wm_render(wm *m, gfx_fb *fb, gfx_damage *out);
/* True once the user chose "Shut Down" in the Start menu. */
bool wm_quit_requested(const wm *m);
void wm_request_quit(wm *m); /* the desktop ends (as Shut Down) */
/* What Start > Log Off does (nothing until set). */
void wm_set_logoff(wm *m, void (*fn)(wm *m, void *ud), void *ud);
/* The login screen (KST-238): the Start menu does not open and the desktop's
 * hotkeys do nothing while nobody is signed in. */
void wm_set_locked(wm *m, bool locked);
void wm_set_cursor_visible(wm *m, bool visible);
bool wm_start_menu_open(const wm *m);

/* ---- hit testing (exposed for tests and future UI code) ----------------- */
typedef enum {
    WM_PART_NONE,      /* desktop */
    WM_PART_CLIENT,
    WM_PART_CAPTION,
    WM_PART_ICON,
    WM_PART_CLOSE,
    WM_PART_MAXIMIZE,
    WM_PART_MINIMIZE,
    WM_PART_FRAME,     /* non-sizable border */
    WM_PART_LEFT, WM_PART_RIGHT, WM_PART_TOP, WM_PART_BOTTOM,
    WM_PART_TOPLEFT, WM_PART_TOPRIGHT, WM_PART_BOTTOMLEFT, WM_PART_BOTTOMRIGHT,
    WM_PART_TASKBAR,   /* empty taskbar space */
    WM_PART_START,     /* Start button */
    WM_PART_TASKBUTTON,
    WM_PART_TRAY,
    WM_PART_START_MENU,
} wm_part;

typedef struct {
    wm_part part;
    wm_window *window; /* window hit, or the task button's window */
    int index;         /* Start menu item index for WM_PART_START_MENU,
                        * WM_PROG_BASE + i for program i of the Programs submenu,
                        * else -1 */
} wm_hit;
/* Offset of submenu entries in wm_hit.index: WM_PROG_BASE + sub * WM_SUB_STRIDE + i
 * (sub 0: Programs, so entry i of Programs is WM_PROG_BASE + i). */
#define WM_PROG_BASE 1000
#define WM_SUB_STRIDE 100
/* The Start menu's submenus and commands (KST-181). */
enum { WM_SUB_PROGRAMS, WM_SUB_DOCUMENTS, WM_SUB_SETTINGS, WM_SUB_SEARCH, WM_SUBMENUS };
enum { WM_CMD_HELP, WM_CMD_RUN, WM_CMD_FEEDBACK /* Ctrl+Alt+F, KST-49 */, WM_COMMANDS };

wm_hit wm_hit_test(const wm *m, int x, int y);
/* Screen rect of a window's task button (empty if none). */
gfx_rect wm_task_button_rect(const wm *m, const wm_window *w);
gfx_rect wm_start_button_rect(const wm *m);
/* Screen rect of the Start menu, and of its Programs submenu (whether or not
 * it is shown; shown = the pointer rests on "Programs" or a program). */
gfx_rect wm_start_menu_rect(const wm *m);
gfx_rect wm_programs_rect(const wm *m);
bool wm_programs_shown(const wm *m);
/* Screen rect of a caption button part (WM_PART_CLOSE/MAXIMIZE/MINIMIZE). */
gfx_rect wm_window_part_rect(const wm_window *w, wm_part part);

/* ---- Start menu > Programs (KST-98) ---------------------------------------- */
/* Add a program to the Start menu's "Programs" submenu: clicking it runs
 * `run(m, ud)` (icon: a 16x16 ARGB image or NULL). Returns its index or -1. */
int wm_add_program(wm *m, const char *label, const gfx_fb *icon, void (*run)(wm *m, void *ud), void *ud);
/* Keep only the first n entries of Start > Programs. */
void wm_truncate_programs(wm *m, int n);
/* An entry of any Start submenu (WM_SUB_*); returns its index or -1. */
int wm_add_menu_entry(wm *m, int sub, const char *label, const gfx_fb *icon, void (*run)(wm *m, void *ud), void *ud);
/* The program an entry starts ("terminal"): typing it in the Start menu
 * finds the entry too (KST-237). */
void wm_set_menu_entry_command(wm *m, int sub, int i, const char *cmd);
/* Remove the entries of a submenu. */
void wm_clear_menu(wm *m, int sub);
/* What Enter does with text typed in the Start menu that names no entry
 * (KST-237): a program name with arguments, as Run... */
void wm_set_start_run(wm *m, void (*run)(wm *m, const char *text, void *ud), void *ud);
/* What Start > Help / Run... do (WM_CMD_*). */
void wm_set_menu_command(wm *m, int cmd, void (*run)(wm *m, void *ud), void *ud);
/* Kestrel's icons (sdk/include/kestrel_iconart.h) for the window manager:
 * by name ("computer", "folder", "notes", ...; -1 if unknown), 16 or 32 px. */
int wm_icon_named(const char *name);
const gfx_fb *wm_icon(int id, int size);

/* ---- scripting (runtime/wm/script.c) ------------------------------------ */

/* Run a WM test script (one command per line, '#' comments):
 *   move X Y | down [left|right|middle] | up [button] | click X Y |
 *   dblclick X Y | drag X0 Y0 X1 Y1 [STEPS] | wheel X Y DY |
 *   glide X0 Y0 X1 Y1 [STEPS] (pointer motion without a button, like a hand
 *   moving the mouse; many steps = slow, 1 step = a quick flick) |
 *   key NAME... (chord: pressed in order, released in reverse; names are
 *   scancode names like a, q, 1, enter, esc, space, shift, ctrl, alt, altgr,
 *   f4, tab, backspace, grave, equal, minus, 102nd, ...) |
 *   clock HH:MM | wait MS | shot FILE.png (relative to shot_dir) |
 *   run PROGRAM ARGS... (started in the user's folder, as Start > Run does)
 * Events go through `d` (normally the headless backend) and its keymap.
 * Returns false (after logging) on a syntax error or failed screenshot. */
bool wm_script_run(wm *m, plat_display *d, const char *script, const char *shot_dir);
/* Map a scancode name ("q", "altgr", "enter", ...) to KEY_*; 0 if unknown. */
u32 wm_script_scancode(const char *name);

/* Built-in pixel art (shared, immutable). */
const gfx_fb *wm_icon_logo16(void);      /* Kestrel logo, 16x16 */
const gfx_fb *wm_icon_notes16(void);     /* text document, 16x16 */

#endif
