/* Internal WM state shared by wm.c (windows), shell.c (taskbar, Start menu),
 * icons.c, demo.c and script.c. */
#ifndef KESTREL_WM_IMPL_H
#define KESTREL_WM_IMPL_H

#include "gfx/font.h"
#include "gfx/theme.h"
#include "wm/wm.h"

typedef enum {
    WM_ART_CURSOR,
    WM_ART_LOGO16,
    WM_ART_LOGO32,
    WM_ART_NOTES16,
    WM_ART_FOLDER16,
    WM_ART_COMPUTER16,
    WM_ART_SEARCH16,
    WM_ART_HELP16,
    WM_ART_RUN16,
} wm_art_id;
const gfx_fb *wm_art(wm_art_id id);

#define WM_CURSOR_W 12
#define WM_CURSOR_H 19
#define WM_MIN_TRACK_W 112 /* SM_CXMINTRACK */
#define WM_MIN_TRACK_H 27  /* SM_CYMINTRACK */
#define WM_DBLCLICK_MS 500
#define WM_DBLCLICK_DIST 4

struct wm_window {
    wm *m;
    char *title;
    gfx_rect rect;         /* outer frame */
    gfx_rect restore_rect; /* rect before maximising */
    unsigned style;
    bool minimized, maximized, dead;
    const gfx_fb *icon;
    wm_window_desc cb;     /* callbacks + user (title/rect fields unused) */
};

typedef enum { DRAG_NONE, DRAG_MOVE, DRAG_RESIZE, DRAG_CAPBTN, DRAG_CLIENT } wm_drag_mode;

#define WM_PROG_MAX 24
#define WM_FIND_MAX 10

struct wm {
    int sw, sh;
    /* z-order, bottom first; and creation order for the taskbar. Both own no
     * memory of the windows themselves (windows are owned by the wm). */
    wm_window **z;
    int nz, capz;
    wm_window **order;
    int norder, caporder;
    wm_window *active;
    gfx_damage damage;
    /* Windows destroyed while an event is being dispatched are freed once
     * the dispatch has finished (callers may still hold the pointer). */
    wm_window **graveyard;
    int ngrave, capgrave;
    int event_depth;

    int cx, cy;              /* cursor position */
    bool cursor_visible;

    wm_drag_mode drag;
    wm_window *drag_win;
    wm_part drag_part;
    int drag_x0, drag_y0;
    gfx_rect drag_rect0;
    bool capbtn_pressed;     /* pointer is over the captured caption button */
    int drag_button;

    u64 last_click_ms;
    int last_click_x, last_click_y;
    wm_window *last_click_win;

    int clock_h, clock_m;
    bool clock12;            /* 1:05 PM (Regional Options) */
    int bat_pct;             /* the battery in the tray (KST-236); -1: none */
    bool bat_charging;
    void (*bat_open)(wm *m, void *ud); /* a click on it: Power Options */
    void *bat_ud;
    bool menu_open;
    bool locked;             /* the login screen: no Start menu, no hotkeys (KST-238) */
    int menu_hover;          /* -1 = none */
    bool quit;
    void (*logoff)(wm *m, void *ud); /* Start > Log Off (KST-165) */
    void *logoff_ud;
    /* Start menu submenus (KST-98, KST-181): Programs, Documents, Settings,
     * Search: their entries, run on click */
    struct {
        struct { char label[40]; char cmd[32]; const gfx_fb *icon; void (*run)(wm *m, void *ud); void *ud; } e[WM_PROG_MAX];
        int n;
    } sub[WM_SUBMENUS];
    int prog_hover;          /* entry under the pointer in the open submenu, -1 none */
    /* typing in the open Start menu (KST-237): the text, the entries it
     * matches (sub * WM_SUB_STRIDE + i; the last row runs the text as a
     * command) and the chosen row */
    char find[48];
    int find_len;
    int find_hits[WM_FIND_MAX];
    int find_n;
    int find_sel;
    void (*run_text)(wm *m, const char *text, void *ud);
    void *run_text_ud;
    /* Start menu commands without a submenu (Help, Run...) */
    struct { void (*run)(wm *m, void *ud); void *ud; } cmd[WM_COMMANDS];
    bool popup_open;
    wm_popup_desc popup;
};

/* wm.c */
void wm_popup_dismiss(wm *m); /* close the popup and call its dismiss */
int wm_frame_thickness(const wm_window *w);
gfx_rect wm_window_caption_rect(const wm_window *w);
void wm_damage_window(wm_window *w);
void wm_damage_taskbar(wm *m);

/* shell.c */
gfx_rect wm_taskbar_rect(const wm *m);
gfx_rect wm_tray_rect(const wm *m);
gfx_rect wm_start_menu_rect(const wm *m);
int wm_start_menu_item_at(const wm *m, int x, int y);
/* Entry under (x, y) while the Start menu is open: a menu item, WM_PROG_BASE + i
 * for a program of the submenu, 0 over the borders between "Programs" and its
 * submenu, -1 elsewhere in the menu and -2 outside it. */
int wm_start_menu_hit(const wm *m, int x, int y);
/* Run a Start menu item (closes the menu). */
void wm_start_menu_activate(wm *m, int index);
void wm_start_menu_set_open(wm *m, bool open);
void wm_start_menu_set_hover(wm *m, int index);
void wm_draw_taskbar(wm *m, gfx_fb *fb);
void wm_draw_start_menu(wm *m, gfx_fb *fb);
/* keys in the open Start menu: typing finds programs, arrows and Enter
 * choose (KST-237); true when used */
bool wm_start_menu_key(wm *m, const plat_event *ev);
gfx_rect wm_programs_rect(const wm *m);
bool wm_programs_shown(const wm *m);
void wm_draw_programs(wm *m, gfx_fb *fb);
int wm_program_at(const wm *m, int x, int y);
/* Index into m->order of the window owning the task button at (x, y), or -1. */
int wm_task_button_at(const wm *m, int x, int y);

#endif
