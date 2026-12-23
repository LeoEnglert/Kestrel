/* Window manager core: window list, z-order, focus, frames, hit testing,
 * move/resize/min/max, event dispatch and damage-driven rendering. */
#include "wm/wm_impl.h"

#include <stdlib.h>
#include <string.h>

/* ---- small helpers -------------------------------------------------------- */
static void ptr_remove(wm_window **arr, int *n, wm_window *w) {
    for (int i = 0; i < *n; i++) {
        if (arr[i] == w) {
            memmove(&arr[i], &arr[i + 1], (usize)(*n - i - 1) * sizeof *arr);
            (*n)--;
            return;
        }
    }
}

static void ptr_push(wm_window ***arr, int *n, int *cap, wm_window *w) {
    if (*n == *cap) {
        *cap = *cap ? *cap * 2 : 8;
        *arr = k_xrealloc(*arr, (usize)*cap * sizeof **arr);
    }
    (*arr)[(*n)++] = w;
}

static gfx_rect screen_rect(const wm *m) { return (gfx_rect){0, 0, m->sw, m->sh}; }

void wm_invalidate(wm *m, gfx_rect r) { gfx_damage_add(&m->damage, r, screen_rect(m)); }
void wm_invalidate_all(wm *m) { wm_invalidate(m, screen_rect(m)); }
bool wm_needs_render(const wm *m) { return !gfx_damage_empty(&m->damage); }

static gfx_rect cursor_rect(const wm *m) {
    return (gfx_rect){m->cx, m->cy, WM_CURSOR_W, WM_CURSOR_H};
}

/* ---- lifetime ------------------------------------------------------------ */
wm *wm_create(int screen_w, int screen_h) {
    wm *m = K_NEW(wm);
    m->sw = screen_w;
    m->sh = screen_h;
    m->cx = screen_w / 2;
    m->cy = screen_h / 2;
    m->cursor_visible = true;
    m->menu_hover = -1;
    m->bat_pct = -1;
    wm_invalidate_all(m);
    return m;
}

static void free_window(wm_window *w) {
    free(w->title);
    free(w);
}

static void flush_graveyard(wm *m) {
    for (int i = 0; i < m->ngrave; i++) free_window(m->graveyard[i]);
    m->ngrave = 0;
}

void wm_destroy(wm *m) {
    if (!m) return;
    while (m->nz > 0) wm_window_destroy(m->z[m->nz - 1]);
    flush_graveyard(m);
    free(m->graveyard);
    free(m->z);
    free(m->order);
    free(m);
}

int wm_screen_width(const wm *m) { return m->sw; }
int wm_screen_height(const wm *m) { return m->sh; }
gfx_rect wm_work_area(const wm *m) { return (gfx_rect){0, 0, m->sw, m->sh - WM_TASKBAR_H}; }
bool wm_quit_requested(const wm *m) { return m->quit; }
void wm_request_quit(wm *m) { m->quit = true; }
void wm_set_logoff(wm *m, void (*fn)(wm *m, void *ud), void *ud) { m->logoff = fn, m->logoff_ud = ud; }
void wm_set_locked(wm *m, bool locked) {
    if (locked) wm_start_menu_set_open(m, false);
    m->locked = locked;
}
bool wm_start_menu_open(const wm *m) { return m->menu_open; }

void wm_set_cursor_visible(wm *m, bool visible) {
    if (m->cursor_visible == visible) return;
    m->cursor_visible = visible;
    wm_invalidate(m, cursor_rect(m));
}

void wm_set_clock_12h(wm *m, bool on) {
    if (m->clock12 == on) return;
    m->clock12 = on;
    wm_invalidate(m, wm_tray_rect(m));
}

void wm_set_clock(wm *m, int hour, int minute) {
    if (hour == m->clock_h && minute == m->clock_m) return;
    m->clock_h = hour;
    m->clock_m = minute;
    wm_invalidate(m, wm_tray_rect(m));
}

void wm_set_battery(wm *m, int percent, bool charging) {
    percent = percent < 0 ? -1 : K_MIN(percent, 100);
    if (percent == m->bat_pct && charging == m->bat_charging) return;
    bool resize = (percent < 0) != (m->bat_pct < 0); /* the tray grows or shrinks */
    m->bat_pct = percent;
    m->bat_charging = charging;
    wm_invalidate(m, resize ? wm_taskbar_rect(m) : wm_tray_rect(m));
}

void wm_set_battery_open(wm *m, void (*open)(wm *m, void *ud), void *ud) {
    m->bat_open = open;
    m->bat_ud = ud;
}

/* ---- geometry -------------------------------------------------------------- */
int wm_frame_thickness(const wm_window *w) {
    if (w->style & (WM_STYLE_DESKTOP | WM_STYLE_FULLSCREEN)) return 0;
    return (w->style & WM_STYLE_SIZABLE) ? THEME_FRAME_SIZABLE : THEME_FRAME_DIALOG;
}

gfx_rect wm_window_caption_rect(const wm_window *w) {
    int t = wm_frame_thickness(w);
    return (gfx_rect){w->rect.x + t, w->rect.y + t, w->rect.w - 2 * t, THEME_CAPTION_H};
}

gfx_rect wm_window_rect(const wm_window *w) { return w->rect; }

gfx_rect wm_window_client_rect(const wm_window *w) {
    if (w->style & (WM_STYLE_DESKTOP | WM_STYLE_FULLSCREEN)) return w->rect;
    int t = wm_frame_thickness(w);
    int top = t + THEME_CAPTION_H + 1;
    return (gfx_rect){w->rect.x + t, w->rect.y + top, w->rect.w - 2 * t, w->rect.h - top - t};
}

gfx_rect wm_window_part_rect(const wm_window *w, wm_part part) {
    gfx_rect cap = wm_window_caption_rect(w);
    gfx_rect close = {cap.x + cap.w - 2 - THEME_CAPTION_BTN_W, cap.y + 2, THEME_CAPTION_BTN_W,
                      THEME_CAPTION_BTN_H};
    gfx_rect max = close;
    max.x -= 2 + THEME_CAPTION_BTN_W;
    gfx_rect min = max;
    min.x -= THEME_CAPTION_BTN_W;
    switch (part) {
    case WM_PART_CLOSE: return close;
    case WM_PART_MAXIMIZE: return (w->style & WM_STYLE_MINMAX) ? max : (gfx_rect){0, 0, 0, 0};
    case WM_PART_MINIMIZE: return (w->style & WM_STYLE_MINMAX) ? min : (gfx_rect){0, 0, 0, 0};
    case WM_PART_ICON:
        return (w->style & WM_STYLE_ICON) ? (gfx_rect){cap.x + 2, cap.y + 1, 16, 16}
                                          : (gfx_rect){0, 0, 0, 0};
    default: return (gfx_rect){0, 0, 0, 0};
    }
}

void wm_damage_window(wm_window *w) { wm_invalidate(w->m, w->rect); }

/* ---- windows ------------------------------------------------------------- */
wm_window *wm_window_create(wm *m, const wm_window_desc *desc) {
    wm_window *w = K_NEW(wm_window);
    w->m = m;
    w->title = k_xstrdup(desc->title ? desc->title : "");
    w->rect = desc->rect;
    w->rect.w = K_MAX(w->rect.w, WM_MIN_TRACK_W);
    w->rect.h = K_MAX(w->rect.h, WM_MIN_TRACK_H);
    if (!(desc->style & WM_STYLE_DESKTOP)) { /* a small screen (e.g. 960x540 at 200%): it fits above the taskbar */
        int work_w = m->sw, work_h = m->sh - WM_TASKBAR_H;
        if (w->rect.w > work_w) w->rect.w = K_MAX(WM_MIN_TRACK_W, work_w);
        if (w->rect.h > work_h) w->rect.h = K_MAX(WM_MIN_TRACK_H, work_h);
        if (w->rect.x + w->rect.w > work_w) w->rect.x = work_w - w->rect.w;
        if (w->rect.y + w->rect.h > work_h) w->rect.y = work_h - w->rect.h;
        w->rect.x = K_MAX(0, w->rect.x), w->rect.y = K_MAX(0, w->rect.y);
    }
    w->restore_rect = w->rect;
    w->style = desc->style;
    if (w->style & WM_STYLE_DESKTOP) {
        w->style = WM_STYLE_DESKTOP | WM_STYLE_NO_TASKBAR;
        w->rect = w->restore_rect = desc->rect; /* any size: it covers the work area */
    }
    if (w->style & WM_STYLE_FULLSCREEN) {
        w->style = WM_STYLE_FULLSCREEN | WM_STYLE_NO_TASKBAR;
        w->rect = w->restore_rect = (gfx_rect){0, 0, m->sw, m->sh};
    }
    w->icon = desc->icon ? desc->icon : wm_art(WM_ART_LOGO16);
    w->cb = *desc;
    ptr_push(&m->z, &m->nz, &m->capz, w);
    if (w->style & WM_STYLE_DESKTOP) { /* the bottom of the stack */
        memmove(m->z + 1, m->z, sizeof *m->z * (usize)(m->nz - 1));
        m->z[0] = w;
    }
    if (!(w->style & WM_STYLE_NO_TASKBAR)) ptr_push(&m->order, &m->norder, &m->caporder, w);
    if (!(w->style & WM_STYLE_DESKTOP) || m->nz == 1) wm_window_activate(w); /* the desktop takes no focus */
    wm_damage_window(w);
    wm_damage_taskbar(m);
    return w;
}

static wm_window *topmost_visible(const wm *m, const wm_window *except) {
    for (int i = m->nz - 1; i >= 0; i--)
        if (m->z[i] != except && !m->z[i]->minimized && !m->z[i]->dead) return m->z[i];
    return NULL;
}

/* ---- popups ------------------------------------------------------------------ */
bool wm_popup_is_open(const wm *m) { return m->popup_open; }
void *wm_popup_user(const wm *m) { return m->popup_open ? m->popup.user : NULL; }
void wm_popup_invalidate(wm *m) {
    if (m->popup_open) wm_invalidate(m, m->popup.rect);
}

void wm_popup_close(wm *m) {
    if (!m->popup_open) return;
    wm_invalidate(m, m->popup.rect);
    m->popup_open = false;
}

void wm_popup_dismiss(wm *m) {
    if (!m->popup_open) return;
    wm_popup_desc d = m->popup;
    wm_popup_close(m);
    if (d.dismiss) d.dismiss(m, d.user);
}

void wm_popup_open(wm *m, const wm_popup_desc *d) {
    wm_popup_dismiss(m);
    m->popup = *d;
    m->popup_open = true;
    wm_invalidate(m, d->rect);
}

void wm_popup_set_rect(wm *m, gfx_rect r) {
    if (!m->popup_open) return;
    wm_invalidate(m, m->popup.rect);
    m->popup.rect = r;
    wm_invalidate(m, r);
}

static void set_active(wm *m, wm_window *w) {
    if (m->active == w) return;
    if (m->popup_open && m->popup.owner && m->popup.owner != w) wm_popup_dismiss(m);
    if (m->active) wm_damage_window(m->active);
    m->active = w;
    if (w) wm_damage_window(w);
    wm_damage_taskbar(m);
}

void wm_window_destroy(wm_window *w) {
    if (w->dead) return;
    wm *m = w->m;
    if (m->popup_open && m->popup.owner == w) wm_popup_dismiss(m);
    w->dead = true;
    wm_damage_window(w);
    wm_damage_taskbar(m);
    ptr_remove(m->z, &m->nz, w);
    ptr_remove(m->order, &m->norder, w);
    if (m->drag_win == w) {
        m->drag = DRAG_NONE;
        m->drag_win = NULL;
    }
    if (m->last_click_win == w) m->last_click_win = NULL;
    if (m->active == w) {
        m->active = NULL;
        set_active(m, topmost_visible(m, NULL));
    }
    if (w->cb.destroy) w->cb.destroy(w, w->cb.user);
    if (m->event_depth > 0) ptr_push(&m->graveyard, &m->ngrave, &m->capgrave, w);
    else free_window(w);
}

void wm_window_close(wm_window *w) {
    if (w->dead) return;
    if (w->cb.close && !w->cb.close(w, w->cb.user)) return;
    wm_window_destroy(w);
}

void wm_window_set_title(wm_window *w, const char *title) {
    free(w->title);
    w->title = k_xstrdup(title ? title : "");
    wm_invalidate(w->m, wm_window_caption_rect(w));
    wm_damage_taskbar(w->m);
}

void wm_window_set_icon(wm_window *w, const gfx_fb *icon) {
    w->icon = icon ? icon : wm_art(WM_ART_LOGO16);
    wm_invalidate(w->m, wm_window_caption_rect(w));
    wm_damage_taskbar(w->m);
}

const char *wm_window_title(const wm_window *w) { return w->title; }
void *wm_window_user(const wm_window *w) { return w->cb.user; }
wm *wm_window_wm(const wm_window *w) { return w->m; }
bool wm_window_is_minimized(const wm_window *w) { return w->minimized; }
bool wm_window_is_maximized(const wm_window *w) { return w->maximized; }
bool wm_window_is_active(const wm_window *w) { return w->m->active == w; }
wm_window *wm_active_window(const wm *m) { return m->active; }
int wm_window_count(const wm *m) { return m->nz; }
wm_window *wm_window_at_z(const wm *m, int i) { return i >= 0 && i < m->nz ? m->z[i] : NULL; }

int wm_window_z_index(const wm_window *w) {
    for (int i = 0; i < w->m->nz; i++)
        if (w->m->z[i] == w) return i;
    return -1;
}

wm_window *wm_find_window(const wm *m, const char *title) {
    for (int i = 0; i < m->nz; i++)
        if (!strcmp(m->z[i]->title, title)) return m->z[i];
    return NULL;
}

static void set_rect(wm_window *w, gfx_rect r) {
    if (gfx_rect_eq(r, w->rect)) return;
    wm_damage_window(w);
    w->rect = r;
    wm_damage_window(w);
}

void wm_window_set_rect(wm_window *w, gfx_rect r) {
    w->maximized = false;
    r.w = K_MAX(r.w, WM_MIN_TRACK_W);
    r.h = K_MAX(r.h, WM_MIN_TRACK_H);
    set_rect(w, r);
}

void wm_window_invalidate(wm_window *w, const gfx_rect *rel) {
    gfx_rect c = wm_window_client_rect(w);
    if (rel) c = gfx_rect_intersect(c, (gfx_rect){c.x + rel->x, c.y + rel->y, rel->w, rel->h});
    if (!w->minimized) wm_invalidate(w->m, c);
}

void wm_window_activate(wm_window *w) {
    wm *m = w->m;
    if (w->dead) return;
    if (w->minimized) {
        w->minimized = false;
        wm_damage_window(w);
    }
    if (m->nz && m->z[m->nz - 1] != w && !(w->style & WM_STYLE_DESKTOP)) { /* the desktop stays below */
        ptr_remove(m->z, &m->nz, w);
        ptr_push(&m->z, &m->nz, &m->capz, w);
        wm_damage_window(w);
    }
    set_active(m, w);
}

void wm_window_minimize(wm_window *w) {
    wm *m = w->m;
    if (w->minimized || (w->style & WM_STYLE_DESKTOP)) return;
    w->minimized = true;
    wm_damage_window(w);
    wm_damage_taskbar(m);
    if (m->active == w) set_active(m, topmost_visible(m, w));
}

void wm_window_maximize(wm_window *w) {
    if (w->maximized || !(w->style & WM_STYLE_SIZABLE) || (w->style & WM_STYLE_DESKTOP)) return;
    if (w->minimized) wm_window_activate(w);
    int t = wm_frame_thickness(w);
    gfx_rect wa = wm_work_area(w->m);
    w->restore_rect = w->rect;
    w->maximized = true;
    /* Like Windows, the sizing frame of a maximised window lies off screen. */
    set_rect(w, (gfx_rect){wa.x - t, wa.y - t, wa.w + 2 * t, wa.h + 2 * t});
}

void wm_window_restore(wm_window *w) {
    if (w->minimized) {
        wm_window_activate(w);
        return;
    }
    if (!w->maximized) return;
    w->maximized = false;
    set_rect(w, w->restore_rect);
}

/* ---- hit testing --------------------------------------------------------- */
static wm_part frame_part(const wm_window *w, int x, int y) {
    if (!(w->style & WM_STYLE_SIZABLE) || w->maximized) return WM_PART_FRAME;
    gfx_rect r = w->rect;
    int t = wm_frame_thickness(w);
    int corner = THEME_CAPTION_H + t; /* corner grab zones along each edge */
    bool l = x < r.x + t, rt = x >= r.x + r.w - t, tp = y < r.y + t, b = y >= r.y + r.h - t;
    if (l || rt) {
        if (y < r.y + corner) tp = true;
        if (y >= r.y + r.h - corner) b = true;
    }
    if (tp || b) {
        if (x < r.x + corner) l = true;
        if (x >= r.x + r.w - corner) rt = true;
    }
    if (tp && l) return WM_PART_TOPLEFT;
    if (tp && rt) return WM_PART_TOPRIGHT;
    if (b && l) return WM_PART_BOTTOMLEFT;
    if (b && rt) return WM_PART_BOTTOMRIGHT;
    if (l) return WM_PART_LEFT;
    if (rt) return WM_PART_RIGHT;
    if (tp) return WM_PART_TOP;
    if (b) return WM_PART_BOTTOM;
    return WM_PART_FRAME;
}

static wm_part window_part(const wm_window *w, int x, int y) {
    if (w->style & (WM_STYLE_DESKTOP | WM_STYLE_FULLSCREEN)) return WM_PART_CLIENT;
    static const wm_part btns[] = {WM_PART_CLOSE, WM_PART_MAXIMIZE, WM_PART_MINIMIZE, WM_PART_ICON};
    for (usize i = 0; i < K_ARRAY_LEN(btns); i++)
        if (gfx_rect_contains(wm_window_part_rect(w, btns[i]), x, y)) return btns[i];
    gfx_rect cap = wm_window_caption_rect(w);
    if (gfx_rect_contains(wm_window_client_rect(w), x, y)) return WM_PART_CLIENT;
    cap.h += 1; /* the 1-px line under the caption also drags */
    if (gfx_rect_contains(cap, x, y)) return WM_PART_CAPTION;
    return frame_part(w, x, y);
}

wm_hit wm_hit_test(const wm *m, int x, int y) {
    wm_hit h = {WM_PART_NONE, NULL, -1};
    if (m->menu_open) {
        h.index = wm_start_menu_hit(m, x, y);
        if (h.index != -2) {
            h.part = WM_PART_START_MENU;
            return h;
        }
        h.index = -1;
    }
    if (m->nz && (m->z[m->nz - 1]->style & WM_STYLE_FULLSCREEN) && !m->z[m->nz - 1]->minimized) {
        h.window = m->z[m->nz - 1]; /* a screen saver gets every click */
        h.part = WM_PART_CLIENT;
        return h;
    }
    if (gfx_rect_contains(wm_taskbar_rect(m), x, y)) {
        h.part = WM_PART_TASKBAR;
        int ti;
        if (gfx_rect_contains(wm_start_button_rect(m), x, y)) h.part = WM_PART_START;
        else if (gfx_rect_contains(wm_tray_rect(m), x, y)) h.part = WM_PART_TRAY;
        else if ((ti = wm_task_button_at(m, x, y)) >= 0) {
            h.part = WM_PART_TASKBUTTON;
            h.window = m->order[ti];
        }
        return h;
    }
    for (int i = m->nz - 1; i >= 0; i--) {
        wm_window *w = m->z[i];
        if (w->minimized || !gfx_rect_contains(w->rect, x, y)) continue;
        h.window = w;
        h.part = window_part(w, x, y);
        return h;
    }
    return h;
}

/* ---- event handling ------------------------------------------------------ */
static void move_cursor(wm *m, int x, int y) {
    if (x == m->cx && y == m->cy) return;
    if (m->cursor_visible) wm_invalidate(m, cursor_rect(m));
    m->cx = x;
    m->cy = y;
    if (m->cursor_visible) wm_invalidate(m, cursor_rect(m));
}

static bool forward_to_client(wm_window *w, const plat_event *ev) {
    if (!w->cb.event || w->dead) return false;
    plat_event e = *ev;
    gfx_rect c = wm_window_client_rect(w);
    e.x -= c.x;
    e.y -= c.y;
    return w->cb.event(w, &e, w->cb.user);
}

static bool is_resize_part(wm_part p) { return p >= WM_PART_LEFT && p <= WM_PART_BOTTOMRIGHT; }

static void do_resize(wm *m, int px, int py) {
    wm_window *w = m->drag_win;
    gfx_rect r0 = m->drag_rect0, r = r0;
    int dx = px - m->drag_x0, dy = py - m->drag_y0;
    wm_part p = m->drag_part;
    bool l = p == WM_PART_LEFT || p == WM_PART_TOPLEFT || p == WM_PART_BOTTOMLEFT;
    bool rt = p == WM_PART_RIGHT || p == WM_PART_TOPRIGHT || p == WM_PART_BOTTOMRIGHT;
    bool tp = p == WM_PART_TOP || p == WM_PART_TOPLEFT || p == WM_PART_TOPRIGHT;
    bool b = p == WM_PART_BOTTOM || p == WM_PART_BOTTOMLEFT || p == WM_PART_BOTTOMRIGHT;
    if (l) {
        r.x = K_MIN(r0.x + dx, r0.x + r0.w - WM_MIN_TRACK_W);
        r.w = r0.x + r0.w - r.x;
    }
    if (rt) r.w = K_MAX(WM_MIN_TRACK_W, r0.w + dx);
    if (tp) {
        r.y = K_MIN(r0.y + dy, r0.y + r0.h - WM_MIN_TRACK_H);
        r.h = r0.y + r0.h - r.y;
    }
    if (b) r.h = K_MAX(WM_MIN_TRACK_H, r0.h + dy);
    set_rect(w, r);
}

static void begin_drag(wm *m, wm_drag_mode mode, wm_window *w, wm_part part, const plat_event *ev) {
    m->drag = mode;
    m->drag_win = w;
    m->drag_part = part;
    m->drag_x0 = ev->x;
    m->drag_y0 = ev->y;
    m->drag_rect0 = w ? w->rect : (gfx_rect){0, 0, 0, 0};
    m->drag_button = ev->button;
    m->capbtn_pressed = mode == DRAG_CAPBTN;
}

static void caption_button_action(wm_window *w, wm_part part) {
    switch (part) {
    case WM_PART_CLOSE: wm_window_close(w); break;
    case WM_PART_MINIMIZE: wm_window_minimize(w); break;
    case WM_PART_MAXIMIZE:
        if (w->maximized) wm_window_restore(w);
        else wm_window_maximize(w);
        break;
    default: break;
    }
}

static bool is_double_click(wm *m, const plat_event *ev, wm_window *w) {
    bool dbl = m->last_click_win == w && ev->time_ms - m->last_click_ms <= (u64)plat_input.dblclick_ms &&
               abs(ev->x - m->last_click_x) <= WM_DBLCLICK_DIST &&
               abs(ev->y - m->last_click_y) <= WM_DBLCLICK_DIST;
    m->last_click_win = dbl ? NULL : w; /* a third click starts a new pair */
    m->last_click_ms = ev->time_ms;
    m->last_click_x = ev->x;
    m->last_click_y = ev->y;
    return dbl;
}

static void task_button_click(wm *m, wm_window *w) {
    if (w->minimized) wm_window_activate(w);
    else if (m->active == w) wm_window_minimize(w);
    else wm_window_activate(w);
}

static void mouse_down(wm *m, const plat_event *ev) {
    wm_hit h = wm_hit_test(m, ev->x, ev->y);
    if (m->menu_open) {
        if (h.part == WM_PART_START_MENU) {
            wm_start_menu_set_hover(m, h.index);
            return; /* activates on button release */
        }
        wm_start_menu_set_open(m, false);
        /* Like Windows, the click that dismisses the menu is consumed, except
         * on the Start button itself, which just closes the menu. */
        return;
    }
    if (ev->button != PLAT_BTN_LEFT) {
        if (h.part == WM_PART_CLIENT) {
            wm_window_activate(h.window);
            begin_drag(m, DRAG_CLIENT, h.window, h.part, ev);
            forward_to_client(h.window, ev);
        }
        return;
    }
    switch (h.part) {
    case WM_PART_START: wm_start_menu_set_open(m, true); return;
    case WM_PART_TASKBUTTON: task_button_click(m, h.window); return;
    case WM_PART_TRAY:
        if (m->bat_pct >= 0 && m->bat_open && ev->x < wm_tray_rect(m).x + 26) m->bat_open(m, m->bat_ud);
        return;
    case WM_PART_TASKBAR: return;
    case WM_PART_NONE: set_active(m, NULL); return; /* desktop takes the focus */
    default: break;
    }
    wm_window *w = h.window;
    wm_window_activate(w);
    switch (h.part) {
    case WM_PART_CAPTION:
        if (is_double_click(m, ev, w) && (w->style & WM_STYLE_SIZABLE)) {
            if (w->maximized) wm_window_restore(w);
            else wm_window_maximize(w);
            return;
        }
        if (!w->maximized) begin_drag(m, DRAG_MOVE, w, h.part, ev);
        return;
    case WM_PART_ICON:
        if (is_double_click(m, ev, w)) wm_window_close(w);
        return;
    case WM_PART_CLOSE:
    case WM_PART_MINIMIZE:
    case WM_PART_MAXIMIZE:
        begin_drag(m, DRAG_CAPBTN, w, h.part, ev);
        wm_invalidate(m, wm_window_part_rect(w, h.part));
        return;
    case WM_PART_CLIENT:
        begin_drag(m, DRAG_CLIENT, w, h.part, ev);
        forward_to_client(w, ev);
        return;
    default:
        if (is_resize_part(h.part)) begin_drag(m, DRAG_RESIZE, w, h.part, ev);
        return;
    }
}

static void mouse_move(wm *m, const plat_event *ev) {
    wm_window *w = m->drag_win;
    switch (m->drag) {
    case DRAG_MOVE: {
        gfx_rect wa = wm_work_area(m);
        int px = K_CLAMP(ev->x, wa.x, wa.x + wa.w - 1);
        int py = K_CLAMP(ev->y, wa.y, wa.y + wa.h - 1);
        gfx_rect r = m->drag_rect0;
        r.x += px - m->drag_x0;
        r.y += py - m->drag_y0;
        set_rect(w, r);
        return;
    }
    case DRAG_RESIZE: do_resize(m, ev->x, ev->y); return;
    case DRAG_CAPBTN: {
        bool over = gfx_rect_contains(wm_window_part_rect(w, m->drag_part), ev->x, ev->y);
        if (over != m->capbtn_pressed) {
            m->capbtn_pressed = over;
            wm_invalidate(m, wm_window_part_rect(w, m->drag_part));
        }
        return;
    }
    case DRAG_CLIENT: forward_to_client(w, ev); return;
    case DRAG_NONE: break;
    }
    if (m->menu_open) {
        wm_hit h = wm_hit_test(m, ev->x, ev->y);
        if (h.part == WM_PART_START_MENU) wm_start_menu_set_hover(m, h.index);
        return;
    }
    wm_hit h = wm_hit_test(m, ev->x, ev->y);
    if (h.part == WM_PART_CLIENT) forward_to_client(h.window, ev);
}

static void mouse_up(wm *m, const plat_event *ev) {
    if (m->menu_open) {
        wm_hit h = wm_hit_test(m, ev->x, ev->y);
        if (h.part == WM_PART_START_MENU && h.index >= 0) wm_start_menu_activate(m, h.index);
        return;
    }
    if (ev->button != m->drag_button) return;
    wm_drag_mode mode = m->drag;
    wm_window *w = m->drag_win;
    m->drag = DRAG_NONE;
    m->drag_win = NULL;
    switch (mode) {
    case DRAG_CAPBTN:
        wm_invalidate(m, wm_window_part_rect(w, m->drag_part));
        if (m->capbtn_pressed) caption_button_action(w, m->drag_part);
        m->capbtn_pressed = false;
        break;
    case DRAG_CLIENT: forward_to_client(w, ev); break;
    default: break;
    }
}

static void toggle_start_menu(wm *m) { wm_start_menu_set_open(m, !m->menu_open); }

static void key_event(wm *m, const plat_event *ev) {
    u32 mods = ev->mods & (PLAT_MOD_SHIFT | PLAT_MOD_CTRL | PLAT_MOD_ALT | PLAT_MOD_ALTGR | PLAT_MOD_SUPER);
    if (ev->type == PLAT_EV_KEY_DOWN) {
        if (mods == PLAT_MOD_ALT && ev->keysym == KSYM_F1 + 3) { /* Alt+F4 */
            if (m->active) wm_window_close(m->active);
            return;
        }
        if ((mods & PLAT_MOD_CTRL) && (mods & PLAT_MOD_ALT) && !(mods & PLAT_MOD_SHIFT) &&
            ev->scancode == KEY_F && !ev->repeat && !m->locked) { /* Ctrl+Alt+F: feedback (KST-49); the key, not the letter (Ctrl+Alt is AltGr on German keyboards) */
            if (m->cmd[WM_CMD_FEEDBACK].run) m->cmd[WM_CMD_FEEDBACK].run(m, m->cmd[WM_CMD_FEEDBACK].ud);
            return;
        }
        if (mods == PLAT_MOD_ALT && ev->keysym == KSYM_TAB) {
            /* Alt+Tab: bring the bottom-most window to the top, so repeated
             * presses cycle through all windows (minimised ones included). */
            if (m->nz > 0) wm_window_activate(m->z[0]);
            return;
        }
        if ((mods == PLAT_MOD_CTRL && ev->keysym == KSYM_ESCAPE) ||
            ((ev->keysym == KSYM_SUPER_L || ev->keysym == KSYM_SUPER_R) && !ev->repeat)) {
            toggle_start_menu(m);
            return;
        }
        if (m->menu_open) {
            if (!wm_start_menu_key(m, ev) && ev->keysym == KSYM_ESCAPE) wm_start_menu_set_open(m, false);
            return;
        }
    }
    if (m->menu_open) {
        if (ev->type == PLAT_EV_TEXT && !(mods & (PLAT_MOD_CTRL | PLAT_MOD_ALT | PLAT_MOD_SUPER))) wm_start_menu_key(m, ev);
        return;
    }
    if (m->active) forward_to_client(m->active, ev);
}

/* A popup sees input first; returns true when the event is consumed. */
static bool popup_route(wm *m, const plat_event *ev) {
    if (!m->popup_open) return false;
    switch (ev->type) {
    case PLAT_EV_MOUSE_MOVE:
    case PLAT_EV_MOUSE_DOWN:
    case PLAT_EV_MOUSE_UP:
    case PLAT_EV_WHEEL: {
        if (ev->type != PLAT_EV_WHEEL) move_cursor(m, ev->x, ev->y);
        if (ev->type == PLAT_EV_MOUSE_MOVE) wm_set_cursor_visible(m, true);
        wm_popup_desc d = m->popup;
        bool handled = d.event && d.event(m, ev, d.user);
        if (!handled && ev->type == PLAT_EV_MOUSE_DOWN) wm_popup_dismiss(m); /* click consumed */
        return true;
    }
    case PLAT_EV_KEY_DOWN:
    case PLAT_EV_KEY_UP:
    case PLAT_EV_TEXT: {
        wm_popup_desc d = m->popup;
        if (d.event && d.event(m, ev, d.user)) return true;
        if (ev->type == PLAT_EV_KEY_DOWN && ev->keysym == KSYM_ESCAPE) {
            wm_popup_dismiss(m);
            return true;
        }
        return ev->type != PLAT_EV_KEY_UP; /* keys do not reach windows under a popup */
    }
    case PLAT_EV_FOCUS_LOST:
        wm_popup_dismiss(m);
        return false;
    default:
        return false;
    }
}

bool wm_handle_event(wm *m, const plat_event *ev) {
    m->event_depth++;
    if (popup_route(m, ev)) {
        if (--m->event_depth == 0) flush_graveyard(m);
        return wm_needs_render(m);
    }
    switch (ev->type) {
    case PLAT_EV_MOUSE_MOVE:
        wm_set_cursor_visible(m, true);
        move_cursor(m, ev->x, ev->y);
        mouse_move(m, ev);
        break;
    case PLAT_EV_MOUSE_DOWN:
        wm_set_cursor_visible(m, true);
        move_cursor(m, ev->x, ev->y);
        mouse_down(m, ev);
        break;
    case PLAT_EV_MOUSE_UP:
        move_cursor(m, ev->x, ev->y);
        mouse_up(m, ev);
        break;
    case PLAT_EV_WHEEL: {
        wm_hit h = wm_hit_test(m, ev->x, ev->y);
        if (h.part == WM_PART_CLIENT) forward_to_client(h.window, ev);
        break;
    }
    case PLAT_EV_MOUSE_LEAVE:
        wm_set_cursor_visible(m, false);
        break;
    case PLAT_EV_KEY_DOWN:
    case PLAT_EV_KEY_UP:
    case PLAT_EV_TEXT:
        key_event(m, ev);
        break;
    case PLAT_EV_FOCUS_LOST:
        if (m->drag == DRAG_CLIENT && m->drag_win) {
            plat_event up = *ev;
            up.type = PLAT_EV_MOUSE_UP;
            up.button = m->drag_button;
            up.x = m->cx;
            up.y = m->cy;
            forward_to_client(m->drag_win, &up);
        }
        m->drag = DRAG_NONE;
        m->drag_win = NULL;
        break;
    default:
        break;
    }
    if (--m->event_depth == 0) flush_graveyard(m);
    return wm_needs_render(m);
}

/* ---- rendering ------------------------------------------------------------ */
static void draw_window(wm *m, wm_window *w, gfx_fb *fb) {
    if (w->style & (WM_STYLE_DESKTOP | WM_STYLE_FULLSCREEN)) {
        gfx_push_clip(fb, w->rect);
        gfx_fill_rect(fb, w->rect, THEME_DESKTOP);
        if (w->cb.paint) w->cb.paint(w, fb, w->rect, w->cb.user);
        gfx_pop_clip(fb);
        return;
    }
    int t = wm_frame_thickness(w);
    bool active = m->active == w;
    theme_draw_window_frame(fb, w->rect, t);
    gfx_rect cap = wm_window_caption_rect(w);
    int text_right = cap.x + cap.w - 2 - THEME_CAPTION_BTN_W - 2;
    if (w->style & WM_STYLE_MINMAX) text_right -= 2 * THEME_CAPTION_BTN_W + 2;
    theme_draw_caption(fb, cap, w->title, (w->style & WM_STYLE_ICON) ? w->icon : NULL, active,
                       text_right);
    gfx_hline(fb, cap.x, cap.y + THEME_CAPTION_H, cap.w, THEME_FACE);
    static const wm_part parts[] = {WM_PART_MINIMIZE, WM_PART_MAXIMIZE, WM_PART_CLOSE};
    for (usize i = 0; i < K_ARRAY_LEN(parts); i++) {
        gfx_rect br = wm_window_part_rect(w, parts[i]);
        if (gfx_rect_empty(br)) continue;
        bool pressed = m->drag == DRAG_CAPBTN && m->drag_win == w && m->drag_part == parts[i] &&
                       m->capbtn_pressed;
        theme_capbtn kind = parts[i] == WM_PART_CLOSE      ? THEME_CAPBTN_CLOSE
                            : parts[i] == WM_PART_MINIMIZE ? THEME_CAPBTN_MINIMIZE
                            : w->maximized                 ? THEME_CAPBTN_RESTORE
                                                           : THEME_CAPBTN_MAXIMIZE;
        theme_draw_caption_button(fb, br, kind, pressed, false);
    }
    gfx_rect client = wm_window_client_rect(w);
    gfx_push_clip(fb, client);
    gfx_fill_rect(fb, client, THEME_FACE);
    if (w->cb.paint) w->cb.paint(w, fb, client, w->cb.user);
    gfx_pop_clip(fb);
}

bool wm_render(wm *m, gfx_fb *fb, gfx_damage *out) {
    if (out) gfx_damage_clear(out);
    if (gfx_damage_empty(&m->damage)) return false;
    K_ASSERT(fb->width == m->sw && fb->height == m->sh);
    gfx_damage dmg = m->damage;
    gfx_damage_clear(&m->damage);
    gfx_reset_clip(fb);
    const gfx_fb *cur = wm_art(WM_ART_CURSOR);
    for (int i = 0; i < dmg.count; i++) {
        gfx_rect d = dmg.rects[i];
        gfx_push_clip(fb, d);
        gfx_fill_rect(fb, d, THEME_DESKTOP);
        for (int z = 0; z < m->nz; z++) {
            wm_window *w = m->z[z];
            if (!w->minimized && !(w->style & WM_STYLE_FULLSCREEN) && gfx_rect_overlaps(w->rect, d)) draw_window(m, w, fb);
        }
        if (gfx_rect_overlaps(wm_taskbar_rect(m), d)) wm_draw_taskbar(m, fb);
        for (int z = 0; z < m->nz; z++) /* above the taskbar */
            if ((m->z[z]->style & WM_STYLE_FULLSCREEN) && !m->z[z]->minimized) draw_window(m, m->z[z], fb);
        if (m->menu_open && gfx_rect_overlaps(wm_start_menu_rect(m), d)) wm_draw_start_menu(m, fb);
        if (wm_programs_shown(m) && gfx_rect_overlaps(wm_programs_rect(m), d)) wm_draw_programs(m, fb);
        if (m->popup_open && m->popup.paint && gfx_rect_overlaps(m->popup.rect, d)) {
            gfx_push_clip(fb, m->popup.rect);
            m->popup.paint(m, fb, m->popup.rect, m->popup.user);
            gfx_pop_clip(fb);
        }
        if (m->cursor_visible) gfx_blit_blend(fb, m->cx, m->cy, cur, gfx_fb_bounds(cur));
        gfx_pop_clip(fb);
    }
    if (out) *out = dmg;
    return true;
}
