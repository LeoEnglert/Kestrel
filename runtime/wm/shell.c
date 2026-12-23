/* Shell parts of the WM: taskbar (Start button, task buttons, tray clock)
 * and the Start menu (a stub until KST-21). */
#include "core/lang.h"
#include "wm/wm_impl.h"
#include "ui/menu.h"

#include <stdio.h>
#include <string.h>

#define TASKBTN_MAX_W 160
#define TASKBTN_GAP 3
#define TASKBAR_BTN_H 22
#define BANNER_W 21
#define MENU_ITEM_H 26
#define MENU_SEP_H 8

/* ---- taskbar geometry ------------------------------------------------------ */
gfx_rect wm_taskbar_rect(const wm *m) { return (gfx_rect){0, m->sh - WM_TASKBAR_H, m->sw, WM_TASKBAR_H}; }

gfx_rect wm_start_button_rect(const wm *m) {
    int tw = gfx_text_width(gfx_font_get(GFX_FONT_BOLD), k_tr("Start"));
    return (gfx_rect){2, m->sh - WM_TASKBAR_H + 4, 4 + 16 + 3 + tw + 4, TASKBAR_BTN_H};
}

static int grip_x(const wm *m) {
    gfx_rect s = wm_start_button_rect(m);
    return s.x + s.w + 4;
}

gfx_rect wm_tray_rect(const wm *m) {
    int tw = gfx_text_width(gfx_font_get(GFX_FONT_REGULAR), "00:00");
    int w = tw + 22 + (m->bat_pct >= 0 ? 24 : 0); /* the battery left of the clock */
    return (gfx_rect){m->sw - 2 - w, m->sh - WM_TASKBAR_H + 4, w, TASKBAR_BTN_H};
}

static void task_layout(const wm *m, int *x0, int *bw) {
    *x0 = grip_x(m) + 3 + 4;
    int avail = wm_tray_rect(m).x - 4 - *x0;
    int n = K_MAX(m->norder, 1);
    *bw = K_CLAMP((avail - (n - 1) * TASKBTN_GAP) / n, 24, TASKBTN_MAX_W);
}

static gfx_rect task_button_rect_at(const wm *m, int i) {
    int x0, bw;
    task_layout(m, &x0, &bw);
    return (gfx_rect){x0 + i * (bw + TASKBTN_GAP), m->sh - WM_TASKBAR_H + 4, bw, TASKBAR_BTN_H};
}

gfx_rect wm_task_button_rect(const wm *m, const wm_window *w) {
    for (int i = 0; i < m->norder; i++)
        if (m->order[i] == w) return task_button_rect_at(m, i);
    return (gfx_rect){0, 0, 0, 0};
}

int wm_task_button_at(const wm *m, int x, int y) {
    int limit = wm_tray_rect(m).x - 4;
    for (int i = 0; i < m->norder; i++) {
        gfx_rect r = task_button_rect_at(m, i);
        if (r.x + r.w > limit) break;
        if (gfx_rect_contains(r, x, y)) return i;
    }
    return -1;
}

void wm_damage_taskbar(wm *m) { wm_invalidate(m, wm_taskbar_rect(m)); }

/* ---- taskbar drawing ------------------------------------------------------- */
static void draw_task_button(wm *m, gfx_fb *fb, gfx_rect r, wm_window *w) {
    bool down = m->active == w && !w->minimized;
    gfx_rect in = theme_draw_button_frame(fb, r, down ? THEME_BTN_CHECKED : 0);
    int shift = down ? 1 : 0;
    gfx_push_clip(fb, in);
    gfx_blit_blend(fb, r.x + 4 + shift, r.y + 3 + shift, w->icon, gfx_fb_bounds(w->icon));
    int tx = r.x + 4 + 16 + 3 + shift;
    gfx_draw_text_ellipsis(fb, gfx_font_get(down ? GFX_FONT_BOLD : GFX_FONT_REGULAR), tx,
                           r.y + 4 + shift, r.x + r.w - 4 - tx, w->title, THEME_TEXT);
    gfx_pop_clip(fb);
}

/* the tray's battery (KST-236): 18x10, filled as full as it is (green, then
 * yellow below 30 %, red below 10 %); charging: a yellow bolt across it */
static void draw_battery(gfx_fb *fb, int x, int y, int pct, bool charging) {
    gfx_color black = GFX_RGB(0, 0, 0);
    gfx_hline(fb, x, y, 16, black), gfx_hline(fb, x, y + 9, 16, black);
    gfx_vline(fb, x, y, 10, black), gfx_vline(fb, x + 15, y, 10, black);
    gfx_fill_rect(fb, (gfx_rect){x + 16, y + 3, 2, 4}, black);
    gfx_fill_rect(fb, (gfx_rect){x + 1, y + 1, 14, 8}, GFX_RGB(255, 255, 255));
    int w = (14 * K_CLAMP(pct, 0, 100) + 50) / 100;
    gfx_color c = pct < 10 ? GFX_RGB(220, 0, 0) : pct < 30 ? GFX_RGB(230, 190, 0) : GFX_RGB(0, 170, 40);
    if (w > 0) gfx_fill_rect(fb, (gfx_rect){x + 1, y + 1, w, 8}, c);
    if (charging) { /* a bolt: from top right to bottom left */
        gfx_color bolt = GFX_RGB(255, 230, 0), edge = GFX_RGB(0, 0, 0);
        static const signed char pts[][2] = {{9, 1}, {8, 2}, {7, 3}, {6, 4}, {7, 4}, {8, 4}, {9, 4}, {8, 5}, {7, 6}, {6, 7}, {5, 8}};
        for (unsigned i = 0; i < sizeof pts / sizeof pts[0]; i++) {
            gfx_fill_rect(fb, (gfx_rect){x + pts[i][0] - 1, y + pts[i][1], 1, 1}, edge);
            gfx_fill_rect(fb, (gfx_rect){x + pts[i][0], y + pts[i][1], 2, 1}, bolt);
        }
    }
}

void wm_draw_taskbar(wm *m, gfx_fb *fb) {
    gfx_rect tb = wm_taskbar_rect(m);
    gfx_fill_rect(fb, tb, THEME_FACE);
    gfx_hline(fb, tb.x, tb.y, tb.w, THEME_LIGHT);
    gfx_hline(fb, tb.x, tb.y + 1, tb.w, THEME_HIGHLIGHT);

    /* Start button: latched down while the menu is open. */
    gfx_rect sb = wm_start_button_rect(m);
    unsigned flags = m->menu_open ? (THEME_BTN_CHECKED | THEME_BTN_PRESSED) : 0;
    theme_draw_button_frame(fb, sb, flags);
    int shift = m->menu_open ? 1 : 0;
    const gfx_fb *logo = wm_art(WM_ART_LOGO16);
    gfx_blit_blend(fb, sb.x + 4 + shift, sb.y + 3 + shift, logo, gfx_fb_bounds(logo));
    gfx_draw_text(fb, gfx_font_get(GFX_FONT_BOLD), sb.x + 4 + 16 + 3 + shift, sb.y + 4 + shift,
                  k_tr("Start"), THEME_TEXT);

    /* Band grip between Start and the task buttons. */
    theme_draw_edge(fb, (gfx_rect){grip_x(m), tb.y + 5, 3, TASKBAR_BTN_H - 2},
                    THEME_EDGE_THIN_RAISED);

    int limit = wm_tray_rect(m).x - 4;
    for (int i = 0; i < m->norder; i++) {
        gfx_rect r = task_button_rect_at(m, i);
        if (r.x + r.w > limit) break; /* no room: hidden (Win2000 would page) */
        draw_task_button(m, fb, r, m->order[i]);
    }

    gfx_rect tray = wm_tray_rect(m);
    theme_draw_edge(fb, tray, THEME_EDGE_THIN_SUNKEN);
    char clock[12];
    int hh = K_CLAMP(m->clock_h, 0, 23), mm = K_CLAMP(m->clock_m, 0, 59);
    if (m->clock12) snprintf(clock, sizeof clock, "%d:%02d %s", hh % 12 ? hh % 12 : 12, mm, hh < 12 ? "AM" : "PM");
    else snprintf(clock, sizeof clock, "%02d:%02d", hh, mm);
    const gfx_font *f = gfx_font_get(GFX_FONT_REGULAR);
    int tw = gfx_text_width(f, clock) - 1;
    gfx_rect ct = tray;
    if (m->bat_pct >= 0) {
        draw_battery(fb, tray.x + 5, tray.y + (tray.h - 10) / 2, m->bat_pct, m->bat_charging);
        ct.x += 24, ct.w -= 24;
    }
    gfx_draw_text(fb, f, ct.x + (ct.w - tw) / 2, tray.y + 4, clock, THEME_TEXT);
}

/* ---- Start menu ------------------------------------------------------------ */
typedef enum { ACT_NONE, ACT_SUBMENU, ACT_COMMAND, ACT_LOGOFF, ACT_SHUTDOWN } menu_action;

typedef struct {
    const char *label; /* NULL = separator */
    const char *icon;  /* Kestrel icon name (wm_icon_named) */
    menu_action action;
    int arg;           /* WM_SUB_* or WM_CMD_* */
} menu_item;

static const menu_item MENU[] = {
    {"&Programs", "program", ACT_SUBMENU, WM_SUB_PROGRAMS},
    {"&Documents", "documents", ACT_SUBMENU, WM_SUB_DOCUMENTS},
    {"&Settings", "controlpanel", ACT_SUBMENU, WM_SUB_SETTINGS},
    {"S&earch", "search", ACT_SUBMENU, WM_SUB_SEARCH},
    {"&Help", "help", ACT_COMMAND, WM_CMD_HELP},
    {"&Run...", "run", ACT_COMMAND, WM_CMD_RUN},
    {NULL, NULL, ACT_NONE, 0},
    {"&Log Off...", "logoff", ACT_LOGOFF, 0},
    {"Sh&ut Down...", "shutdown", ACT_SHUTDOWN, 0},
};

static int item_h(const menu_item *it) { return it->label ? MENU_ITEM_H : MENU_SEP_H; }

gfx_rect wm_start_menu_rect(const wm *m) {
    int h = 3 + 3;
    for (usize i = 0; i < K_ARRAY_LEN(MENU); i++) h += item_h(&MENU[i]);
    int w = 3 + BANNER_W + 150 + 3;
    return (gfx_rect){0, m->sh - WM_TASKBAR_H - h, w, h};
}

static gfx_rect item_rect(const wm *m, int index) {
    gfx_rect mr = wm_start_menu_rect(m);
    int y = mr.y + 3;
    for (int i = 0; i < index; i++) y += item_h(&MENU[i]);
    int x = mr.x + 3 + BANNER_W;
    return (gfx_rect){x, y, mr.x + mr.w - 3 - x, item_h(&MENU[index])};
}

int wm_start_menu_item_at(const wm *m, int x, int y) {
    for (int i = 0; i < (int)K_ARRAY_LEN(MENU); i++)
        if (MENU[i].label && gfx_rect_contains(item_rect(m, i), x, y)) return i;
    return -1;
}

/* the menu item that opens submenu `sub` */
static int item_of_sub(int sub) {
    for (int i = 0; i < (int)K_ARRAY_LEN(MENU); i++)
        if (MENU[i].action == ACT_SUBMENU && MENU[i].arg == sub) return i;
    return 0;
}

/* the submenu that is open (the item under the pointer opens one), or -1;
 * none while the user types (the matches are shown instead) */
static int open_sub(const wm *m) {
    if (!m->menu_open || m->find_len > 0 || m->menu_hover < 0 || m->menu_hover >= (int)K_ARRAY_LEN(MENU)) return -1;
    return MENU[m->menu_hover].action == ACT_SUBMENU ? MENU[m->menu_hover].arg : -1;
}

/* ---- Start menu submenus (KST-98, KST-181) --------------------------------- */
int wm_add_menu_entry(wm *m, int sub, const char *label, const gfx_fb *icon, void (*run)(wm *m, void *ud), void *ud) {
    if (sub < 0 || sub >= WM_SUBMENUS || m->sub[sub].n == WM_PROG_MAX) return -1;
    int i = m->sub[sub].n++;
    snprintf(m->sub[sub].e[i].label, sizeof m->sub[sub].e[i].label, "%s", label);
    m->sub[sub].e[i].icon = icon;
    m->sub[sub].e[i].cmd[0] = 0;
    m->sub[sub].e[i].run = run;
    m->sub[sub].e[i].ud = ud;
    return i;
}

void wm_set_menu_entry_command(wm *m, int sub, int i, const char *cmd) {
    if (sub < 0 || sub >= WM_SUBMENUS || i < 0 || i >= m->sub[sub].n) return;
    snprintf(m->sub[sub].e[i].cmd, sizeof m->sub[sub].e[i].cmd, "%.*s", (int)strcspn(cmd, " \t"), cmd);
}

int wm_add_program(wm *m, const char *label, const gfx_fb *icon, void (*run)(wm *m, void *ud), void *ud) {
    return wm_add_menu_entry(m, WM_SUB_PROGRAMS, label, icon, run, ud);
}

void wm_truncate_programs(wm *m, int n) {
    if (n >= 0 && n < m->sub[WM_SUB_PROGRAMS].n) m->sub[WM_SUB_PROGRAMS].n = n;
    m->prog_hover = -1;
}

void wm_clear_menu(wm *m, int sub) {
    if (sub >= 0 && sub < WM_SUBMENUS) m->sub[sub].n = 0;
    m->prog_hover = -1;
}

void wm_set_menu_command(wm *m, int cmd, void (*run)(wm *m, void *ud), void *ud) {
    if (cmd >= 0 && cmd < WM_COMMANDS) m->cmd[cmd].run = run, m->cmd[cmd].ud = ud;
}

bool wm_programs_shown(const wm *m) { return open_sub(m) >= 0 || (m->menu_open && m->find_len > 0); }

/* ---- typing in the Start menu (KST-237) ------------------------------------
 * The open menu takes what is typed: beside it a box with the text and the
 * entries of Programs, Settings and Documents whose names contain it (those
 * that begin with it first), and a last row that runs the text as a command
 * ("terminal", "notes ~/a.txt"). Up/Down choose, Enter opens, Backspace
 * edits, Esc clears the text (a second Esc closes the menu). */
#define WM_FIND_BASE 900 /* hit index of find row r: WM_FIND_BASE + r */
#define FIND_EDIT_H 28
#define FIND_W 250

void wm_set_start_run(wm *m, void (*run)(wm *m, const char *text, void *ud), void *ud) {
    m->run_text = run, m->run_text_ud = ud;
}

static int find_rows(const wm *m) { return m->find_n + (m->run_text ? 1 : 0); }

static gfx_rect find_rect(const wm *m) {
    gfx_rect mr = wm_start_menu_rect(m);
    int h = 3 + FIND_EDIT_H + K_MAX(find_rows(m), 1) * MENU_ITEM_H + 3;
    int y = K_MAX(0, mr.y + mr.h - h);
    return (gfx_rect){mr.x + mr.w - 3, y, FIND_W, h};
}

static gfx_rect find_row_rect(const wm *m, int r) {
    gfx_rect fr = find_rect(m);
    return (gfx_rect){fr.x + 3, fr.y + 3 + FIND_EDIT_H + r * MENU_ITEM_H, fr.w - 6, MENU_ITEM_H};
}

static char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }

/* where `needle` is in `hay` (ASCII letters in any case), or -1 */
static int find_in(const char *hay, const char *needle) {
    for (int i = 0; hay[i]; i++) {
        int j = 0;
        while (needle[j] && hay[i + j] && lower(hay[i + j]) == lower(needle[j])) j++;
        if (!needle[j]) return i;
    }
    return -1;
}

static void find_update(wm *m) {
    static const int SUBS[] = { WM_SUB_PROGRAMS, WM_SUB_SETTINGS, WM_SUB_DOCUMENTS };
    m->find_n = 0;
    /* pass 0: names beginning with the text or one of their words; pass 1: the rest */
    for (int pass = 0; pass < 2; pass++)
        for (usize k = 0; k < K_ARRAY_LEN(SUBS); k++)
            for (int i = 0; i < m->sub[SUBS[k]].n && m->find_n < WM_FIND_MAX; i++) {
                const char *label = k_tr(m->sub[SUBS[k]].e[i].label);
                const char *cmd = m->sub[SUBS[k]].e[i].cmd;
                int at = find_in(label, m->find), cat = find_in(cmd, m->find);
                if ((at < 0 && cat < 0) || !m->sub[SUBS[k]].e[i].run) continue;
                /* first: the name or the program begins with it ("term": Kestrel Shell, which is terminal) */
                bool word = at == 0 || (at > 0 && label[at - 1] == ' ') || cat == 0;
                if (word != (pass == 0)) continue;
                int id = SUBS[k] * WM_SUB_STRIDE + i;
                bool dup = false; /* the same program in two menus: once */
                for (int h = 0; h < m->find_n; h++) {
                    int hs = m->find_hits[h] / WM_SUB_STRIDE, hi = m->find_hits[h] % WM_SUB_STRIDE;
                    dup |= !strcmp(k_tr(m->sub[hs].e[hi].label), label);
                }
                if (!dup) m->find_hits[m->find_n++] = id;
            }
    m->find_sel = 0;
}

/* repaint around the menu after the text or the choice changed */
static void find_invalidate(wm *m, gfx_rect old) {
    if (old.w) wm_invalidate(m, old);
    if (m->find_len) wm_invalidate(m, find_rect(m));
}

static void find_set(wm *m, const char *text) {
    gfx_rect old = m->find_len ? find_rect(m) : (gfx_rect){0, 0, 0, 0};
    int sub = open_sub(m);
    if (sub >= 0) wm_invalidate(m, wm_programs_rect(m));
    snprintf(m->find, sizeof m->find, "%s", text);
    m->find_len = (int)strlen(m->find);
    if (m->find_len) {
        if (m->menu_hover >= 0) wm_invalidate(m, wm_start_menu_rect(m));
        m->menu_hover = -1, m->prog_hover = -1;
        find_update(m);
    }
    find_invalidate(m, old);
}

static void find_run(wm *m, int row) {
    if (row < 0 || row >= find_rows(m)) return;
    char text[sizeof m->find];
    snprintf(text, sizeof text, "%s", m->find);
    if (row < m->find_n) {
        int id = m->find_hits[row];
        wm_start_menu_activate(m, WM_PROG_BASE + id);
        return;
    }
    void (*run)(wm *, const char *, void *) = m->run_text;
    void *ud = m->run_text_ud;
    wm_start_menu_set_open(m, false);
    run(m, text, ud);
}

static void draw_find(wm *m, gfx_fb *fb) {
    gfx_rect fr = find_rect(m);
    gfx_fill_rect(fb, fr, THEME_FACE);
    theme_draw_edge(fb, fr, THEME_EDGE_WINDOW);
    const gfx_font *f = gfx_font_get(GFX_FONT_REGULAR);
    gfx_rect box = {fr.x + 6, fr.y + 6, fr.w - 12, FIND_EDIT_H - 6};
    gfx_fill_rect(fb, box, THEME_WINDOW);
    theme_draw_edge(fb, box, THEME_EDGE_SUNKEN);
    gfx_push_clip(fb, (gfx_rect){box.x + 2, box.y + 2, box.w - 4, box.h - 4});
    int tx = box.x + 5, ty = box.y + (box.h - GFX_FONT_HEIGHT) / 2;
    int tw = gfx_text_width(f, m->find);
    if (tx + tw + 3 > box.x + box.w - 3) tx = box.x + box.w - 6 - tw; /* the end of a long text stays seen */
    gfx_draw_text(fb, f, tx, ty, m->find, THEME_TEXT);
    gfx_fill_rect(fb, (gfx_rect){tx + tw + 1, ty, 1, GFX_FONT_HEIGHT}, THEME_TEXT); /* the caret */
    gfx_pop_clip(fb);
    if (!find_rows(m)) {
        gfx_rect r = find_row_rect(m, 0);
        gfx_draw_text(fb, f, r.x + 8, r.y + (r.h - GFX_FONT_HEIGHT) / 2, k_tr("(No program found)"), THEME_GRAY_TEXT);
        return;
    }
    for (int row = 0; row < find_rows(m); row++) {
        gfx_rect r = find_row_rect(m, row);
        bool hot = row == m->find_sel;
        if (hot) gfx_fill_rect(fb, r, THEME_SELECTION);
        gfx_color fg = hot ? THEME_SELECTION_TEXT : THEME_TEXT;
        const gfx_fb *icon;
        char label[96];
        if (row < m->find_n) {
            int sub = m->find_hits[row] / WM_SUB_STRIDE, i = m->find_hits[row] % WM_SUB_STRIDE;
            icon = m->sub[sub].e[i].icon ? m->sub[sub].e[i].icon : wm_icon(wm_icon_named("program"), 16);
            snprintf(label, sizeof label, "%s", k_tr(m->sub[sub].e[i].label));
        } else {
            icon = wm_icon(wm_icon_named("run"), 16);
            snprintf(label, sizeof label, "%s \"%.40s\"", k_tr("Run"), m->find);
        }
        gfx_blit_blend(fb, r.x + 6, r.y + (r.h - 16) / 2, icon, gfx_fb_bounds(icon));
        gfx_push_clip(fb, r);
        gfx_draw_text(fb, f, r.x + 30, r.y + (r.h - GFX_FONT_HEIGHT) / 2, label, fg);
        gfx_pop_clip(fb);
    }
}

/* the next menu item that is not a separator, going `dir` (+1/-1) from `i` */
static int next_item(int i, int dir) {
    int n = (int)K_ARRAY_LEN(MENU);
    for (int k = 0; k < n; k++) {
        i = i < 0 ? (dir > 0 ? 0 : n - 1) : (i + dir + n) % n;
        if (MENU[i].label) return i;
    }
    return 0;
}

bool wm_start_menu_key(wm *m, const plat_event *ev) {
    if (ev->type == PLAT_EV_TEXT) {
        unsigned char c = (unsigned char)ev->text[0];
        if (c < 0x20 || c == 0x7f) return false;
        if (m->find_len + strlen(ev->text) >= sizeof m->find) return true;
        char t[sizeof m->find];
        size_t tl = strlen(ev->text);
        memcpy(t, m->find, (size_t)m->find_len);
        memcpy(t + m->find_len, ev->text, tl + 1);
        if (!m->find_len && t[0] == ' ') return true; /* no text begins with a blank */
        find_set(m, t);
        return true;
    }
    if (ev->type != PLAT_EV_KEY_DOWN) return false;
    u32 k = ev->keysym;
    bool enter = k == KSYM_RETURN || k == KSYM_KP_ENTER;
    if (m->find_len) {
        if (k == KSYM_ESCAPE) { find_set(m, ""); wm_invalidate(m, wm_start_menu_rect(m)); return true; }
        if (k == KSYM_BACKSPACE) {
            char t[sizeof m->find];
            snprintf(t, sizeof t, "%s", m->find);
            int n = m->find_len;
            while (n > 0 && ((unsigned char)t[--n] & 0xc0) == 0x80) {} /* a whole UTF-8 letter */
            t[n] = 0;
            gfx_rect old = find_rect(m);
            find_set(m, t);
            if (!m->find_len) wm_invalidate(m, old);
            return true;
        }
        if (k == KSYM_UP || k == KSYM_DOWN) {
            int rows = find_rows(m);
            if (rows) {
                wm_invalidate(m, find_row_rect(m, m->find_sel));
                m->find_sel = (m->find_sel + (k == KSYM_DOWN ? 1 : rows - 1)) % rows;
                wm_invalidate(m, find_row_rect(m, m->find_sel));
            }
            return true;
        }
        if (enter) { find_run(m, m->find_sel); return true; }
        return k != KSYM_ESCAPE;
    }
    /* no text: the arrows walk the menu and its submenus, as in Windows */
    int sub = open_sub(m);
    bool in_sub = sub >= 0 && m->prog_hover >= 0;
    if (k == KSYM_UP || k == KSYM_DOWN) {
        int dir = k == KSYM_DOWN ? 1 : -1;
        if (in_sub) {
            int n = m->sub[sub].n;
            if (n) wm_start_menu_set_hover(m, WM_PROG_BASE + sub * WM_SUB_STRIDE + (m->prog_hover + dir + n) % n);
        } else {
            wm_start_menu_set_hover(m, next_item(m->menu_hover, dir));
        }
        return true;
    }
    if (k == KSYM_RIGHT && sub >= 0 && !in_sub && m->sub[sub].n) {
        wm_start_menu_set_hover(m, WM_PROG_BASE + sub * WM_SUB_STRIDE);
        return true;
    }
    if (k == KSYM_LEFT && in_sub) {
        wm_start_menu_set_hover(m, item_of_sub(sub));
        return true;
    }
    if (enter || (k == KSYM_RIGHT && !in_sub && m->menu_hover >= 0)) {
        if (in_sub) wm_start_menu_activate(m, WM_PROG_BASE + sub * WM_SUB_STRIDE + m->prog_hover);
        else if (m->menu_hover >= 0 && MENU[m->menu_hover].action == ACT_SUBMENU) {
            if (m->sub[sub].n) wm_start_menu_set_hover(m, WM_PROG_BASE + sub * WM_SUB_STRIDE);
        } else if (m->menu_hover >= 0 && enter) wm_start_menu_activate(m, m->menu_hover);
        return true;
    }
    return false;
}

/* the rect of submenu `sub`, beside its item (moved up if it would leave the screen) */
static gfx_rect sub_rect(const wm *m, int sub) {
    gfx_rect it = item_rect(m, item_of_sub(sub));
    int h = 3 + 3 + K_MAX(m->sub[sub].n, 1) * MENU_ITEM_H;
    int y = it.y - 3;
    int bottom = m->sh - WM_TASKBAR_H;
    if (y + h > bottom) y = K_MAX(0, bottom - h);
    return (gfx_rect){wm_start_menu_rect(m).x + wm_start_menu_rect(m).w - 3, y, 190, h};
}

gfx_rect wm_programs_rect(const wm *m) {
    if (m->menu_open && m->find_len) return find_rect(m);
    int sub = open_sub(m);
    return sub_rect(m, sub >= 0 ? sub : WM_SUB_PROGRAMS);
}

static gfx_rect entry_rect(const wm *m, int sub, int i) {
    gfx_rect pr = sub_rect(m, sub);
    return (gfx_rect){pr.x + 3, pr.y + 3 + i * MENU_ITEM_H, pr.w - 6, MENU_ITEM_H};
}

int wm_program_at(const wm *m, int x, int y) {
    int sub = open_sub(m);
    if (sub < 0) return -1;
    for (int i = 0; i < m->sub[sub].n; i++)
        if (gfx_rect_contains(entry_rect(m, sub, i), x, y)) return i;
    return -1;
}

/* The region that keeps a submenu open: its item, the menu's right border
 * beside it and the submenu's own frame. A pointer travelling from the item
 * into the submenu crosses these borders; they must hit as the item, not as
 * "no item" which would hide the submenu (KST-108). */
static bool in_bridge(const wm *m, int sub, int x, int y) {
    gfx_rect it = item_rect(m, item_of_sub(sub)), pr = sub_rect(m, sub);
    gfx_rect band = {it.x, it.y, pr.x + 3 - it.x, it.h}; /* the item and the border beside it */
    return gfx_rect_contains(band, x, y) || gfx_rect_contains(pr, x, y);
}

int wm_start_menu_hit(const wm *m, int x, int y) {
    if (m->find_len) {
        if (gfx_rect_contains(find_rect(m), x, y)) {
            for (int r = 0; r < find_rows(m); r++)
                if (gfx_rect_contains(find_row_rect(m, r), x, y)) return WM_FIND_BASE + r;
            return -1;
        }
        if (gfx_rect_contains(wm_start_menu_rect(m), x, y)) return -1; /* the menu waits while the text is there */
        return -2;
    }
    int sub = open_sub(m);
    bool in_menu = gfx_rect_contains(wm_start_menu_rect(m), x, y);
    bool in_sub = sub >= 0 && gfx_rect_contains(sub_rect(m, sub), x, y);
    if (!in_menu && !in_sub) return -2;
    int pi = wm_program_at(m, x, y);
    if (pi >= 0) return WM_PROG_BASE + sub * WM_SUB_STRIDE + pi;
    if (sub >= 0 && in_sub) return item_of_sub(sub); /* the submenu's frame: keep it open */
    int i = wm_start_menu_item_at(m, x, y);
    if (i >= 0) return i;
    return sub >= 0 && in_bridge(m, sub, x, y) ? item_of_sub(sub) : -1;
}

void wm_draw_programs(wm *m, gfx_fb *fb) {
    if (m->menu_open && m->find_len) { draw_find(m, fb); return; }
    int sub = open_sub(m);
    if (sub < 0) return;
    gfx_rect pr = sub_rect(m, sub);
    gfx_fill_rect(fb, pr, THEME_FACE);
    theme_draw_edge(fb, pr, THEME_EDGE_WINDOW);
    const gfx_font *f = gfx_font_get(GFX_FONT_REGULAR);
    if (m->sub[sub].n == 0) {
        gfx_draw_text(fb, f, pr.x + 8, pr.y + 3 + (MENU_ITEM_H - GFX_FONT_HEIGHT) / 2, "(Empty)", THEME_GRAY_TEXT);
        return;
    }
    for (int i = 0; i < m->sub[sub].n; i++) {
        gfx_rect r = entry_rect(m, sub, i);
        bool hot = m->prog_hover == i;
        if (hot) gfx_fill_rect(fb, r, THEME_SELECTION);
        gfx_color fg = hot ? THEME_SELECTION_TEXT : THEME_TEXT;
        const gfx_fb *icon = m->sub[sub].e[i].icon ? m->sub[sub].e[i].icon : wm_icon(wm_icon_named("program"), 16);
        gfx_blit_blend(fb, r.x + 6, r.y + (r.h - 16) / 2, icon, gfx_fb_bounds(icon));
        gfx_draw_text(fb, f, r.x + 30, r.y + (r.h - GFX_FONT_HEIGHT) / 2, k_tr(m->sub[sub].e[i].label), fg);
    }
}

void wm_start_menu_set_open(wm *m, bool open) {
    if (open && m->locked) return; /* the login screen: nothing to start (KST-238) */
    if (m->menu_open == open) return;
    if (open) wm_popup_dismiss(m);
    if (wm_programs_shown(m)) wm_invalidate(m, wm_programs_rect(m));
    m->menu_open = open;
    m->find[0] = 0, m->find_len = 0, m->find_n = 0, m->find_sel = 0;
    m->menu_hover = -1;
    m->prog_hover = -1;
    wm_invalidate(m, wm_start_menu_rect(m));
    wm_invalidate(m, wm_start_button_rect(m));
}

/* `index` is a menu item or WM_PROG_BASE + sub * WM_SUB_STRIDE + i for entry
 * i of a submenu (shown while its item or one of its entries is hovered). */
void wm_start_menu_set_hover(wm *m, int index) {
    if (index >= WM_FIND_BASE && index < WM_PROG_BASE) { /* a row of the matches */
        if (m->find_len && index - WM_FIND_BASE != m->find_sel) {
            wm_invalidate(m, find_row_rect(m, m->find_sel));
            m->find_sel = index - WM_FIND_BASE;
            wm_invalidate(m, find_row_rect(m, m->find_sel));
        }
        return;
    }
    if (m->find_len) return;
    int old_sub = open_sub(m), old_hover = m->menu_hover, old_prog = m->prog_hover;
    gfx_rect old_rect = old_sub >= 0 ? sub_rect(m, old_sub) : (gfx_rect){0, 0, 0, 0};
    if (index >= WM_PROG_BASE) {
        int sub = (index - WM_PROG_BASE) / WM_SUB_STRIDE, pi = (index - WM_PROG_BASE) % WM_SUB_STRIDE;
        m->menu_hover = item_of_sub(K_CLAMP(sub, 0, WM_SUBMENUS - 1));
        m->prog_hover = pi;
    } else {
        m->menu_hover = index;
        m->prog_hover = -1;
    }
    int sub = open_sub(m);
    if (old_hover != m->menu_hover) {
        if (old_hover >= 0) wm_invalidate(m, item_rect(m, old_hover));
        if (m->menu_hover >= 0) wm_invalidate(m, item_rect(m, m->menu_hover));
    }
    if (old_sub != sub) {
        if (old_sub >= 0) wm_invalidate(m, old_rect);
        if (sub >= 0) wm_invalidate(m, sub_rect(m, sub));
    } else if (sub >= 0 && old_prog != m->prog_hover) {
        if (old_prog >= 0) wm_invalidate(m, entry_rect(m, sub, old_prog));
        if (m->prog_hover >= 0) wm_invalidate(m, entry_rect(m, sub, m->prog_hover));
    }
}

void wm_start_menu_activate(wm *m, int index) {
    if (index >= WM_FIND_BASE && index < WM_PROG_BASE) { find_run(m, index - WM_FIND_BASE); return; }
    if (index >= WM_PROG_BASE) {
        int sub = (index - WM_PROG_BASE) / WM_SUB_STRIDE, pi = (index - WM_PROG_BASE) % WM_SUB_STRIDE;
        if (sub < 0 || sub >= WM_SUBMENUS || pi >= m->sub[sub].n || !m->sub[sub].e[pi].run) return;
        void (*run)(wm *, void *) = m->sub[sub].e[pi].run;
        void *ud = m->sub[sub].e[pi].ud;
        wm_start_menu_set_open(m, false);
        run(m, ud);
        return;
    }
    if (index < 0 || index >= (int)K_ARRAY_LEN(MENU) || !MENU[index].label) return;
    const menu_item *it = &MENU[index];
    if (it->action == ACT_SUBMENU) { /* clicking it shows the submenu */
        wm_start_menu_set_hover(m, index);
        return;
    }
    wm_start_menu_set_open(m, false);
    switch (it->action) {
    case ACT_SHUTDOWN: m->quit = true; break;
    case ACT_LOGOFF: if (m->logoff) m->logoff(m, m->logoff_ud); break;
    case ACT_COMMAND: if (m->cmd[it->arg].run) m->cmd[it->arg].run(m, m->cmd[it->arg].ud); break;
    default: break;
    }
}

/* the item whose underlined letter is `ch` (Alt-free keys in the open menu) */
int wm_start_menu_mnemonic(const wm *m, char ch) {
    (void)m;
    for (int i = 0; i < (int)K_ARRAY_LEN(MENU); i++) {
        const char *amp = MENU[i].label ? strchr(k_tr(MENU[i].label), '&') : NULL;
        if (amp && amp[1] && (amp[1] | 32) == (ch | 32)) return i;
    }
    return -1;
}

/* Draw text rotated 90 degrees counter-clockwise (reading bottom to top);
 * (left, bottom) is where the top-left of the unrotated text cell lands. */
static int draw_text_vertical(gfx_fb *fb, const gfx_font *f, int left, int bottom, const char *s,
                              gfx_color c) {
    int tw = gfx_text_width(f, s);
    gfx_fb *tmp = gfx_fb_create_scaled(tw, GFX_FONT_HEIGHT, fb->scale); /* the screen's own pixels */
    gfx_draw_text(tmp, f, 0, 0, s, c);
    int dl = gfx_dev(fb, left), db = gfx_dev(fb, bottom);
    for (int ty = 0; ty < tmp->dh; ty++)
        for (int tx = 0; tx < tmp->dw; tx++)
            if (tmp->pixels[ty * tmp->stride + tx]) gfx_dev_fill(fb, (gfx_rect){dl + ty, db - tx, 1, 1}, c);
    gfx_fb_destroy(tmp);
    return bottom - tw;
}

void wm_draw_start_menu(wm *m, gfx_fb *fb) {
    gfx_rect mr = wm_start_menu_rect(m);
    gfx_fill_rect(fb, mr, THEME_FACE);
    theme_draw_edge(fb, mr, THEME_EDGE_WINDOW);
    gfx_rect banner = {mr.x + 3, mr.y + 3, BANNER_W, mr.h - 6};
    gfx_fill_gradient(fb, banner, GFX_HEX(0x000000), THEME_ACTIVE_CAPTION_1, GFX_GRADIENT_V);
    gfx_push_clip(fb, banner);
    int y = draw_text_vertical(fb, gfx_font_get(GFX_FONT_BOLD), banner.x + 4, banner.y + banner.h - 6,
                               "Kestrel", THEME_CAPTION_TEXT);
    draw_text_vertical(fb, gfx_font_get(GFX_FONT_REGULAR), banner.x + 4, y - 3, "OS",
                       THEME_ACTIVE_CAPTION_2);
    gfx_pop_clip(fb);

    for (int i = 0; i < (int)K_ARRAY_LEN(MENU); i++) {
        gfx_rect r = item_rect(m, i);
        if (!MENU[i].label) {
            theme_draw_etched_hline(fb, r.x + 1, r.y + r.h / 2 - 1, r.w - 2);
            continue;
        }
        bool hot = m->menu_hover == i;
        gfx_color fg = hot ? THEME_SELECTION_TEXT : THEME_TEXT;
        if (hot) gfx_fill_rect(fb, r, THEME_SELECTION);
        const gfx_fb *icon = wm_icon(wm_icon_named(MENU[i].icon), 16);
        gfx_blit_blend(fb, r.x + 6, r.y + (r.h - 16) / 2, icon, gfx_fb_bounds(icon));
        ui_draw_mnemonic_text(fb, r.x + 32, r.y + (r.h - GFX_FONT_HEIGHT) / 2, MENU[i].label, fg, false);
        if (MENU[i].action == ACT_SUBMENU)
            theme_draw_triangle(fb, r.x + r.w - 12, r.y + (r.h - 7) / 2, THEME_ARROW_RIGHT, fg);
    }
}
