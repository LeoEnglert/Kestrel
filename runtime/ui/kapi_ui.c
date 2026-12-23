/* Window API for programs: kestrel.ui (grant "ui"; ADR-0015).
 *
 * Like USER32 on Windows, the controls belong to the system: a program asks
 * for a window with a menu bar and an edit control, reads and sets the text,
 * shows message and input boxes and receives commands. The runtime draws
 * them and handles typing, selection, clipboard and the standard Edit
 * commands itself, so a program never sees the screen or other windows'
 * input. Blocking calls (message box, input box, wait) block only the
 * program's task. All of this runs on the scheduler's worker thread, the
 * same thread as the desktop task.
 *
 *   window(title, w, h, flags) -> win       set_title(win, title)
 *   menu(win, spec)                         enable(win, id, on)
 *   edit(win)                               edit_set(win, buf, len)
 *   edit_get(win, buf, cap) -> len          edit_modified(win, set: -1 query)
 *   msgbox(win, title, text, kind) -> id    inputbox(win, title, prompt, initial, out, cap) -> len | -1
 *   wait(ev[3], timeout_ms) -> 0 / 1        close(win)
 *
 * Controls (KST-19), placed in client coordinates below the menu bar:
 *   control(win, kind, x, y, w, h, text, id)   kinds: label, button, field
 *     (one line), check, radio (consecutive radios form a group), list
 *     (items = lines of text), canvas (a picture the program draws), text
 *     (several lines)
 *   set_text(win, id, text)   get_text(win, id, buf, cap) -> len
 *   set_value(win, id, v)     get_value(win, id): check state, radio,
 *                             selected list line (-1: none)
 *   fill/line/text_at/pixels(win, id, ...): draw on a canvas (0xRRGGBB)
 *   next(ev[6], timeout_ms): {type, win, id, x, y, extra}; besides commands
 *     and close: mouse down/up/move and keys on a canvas
 *   enable(win, id, on) also greys out and disables a control.
 *
 * Menu spec: one line per entry; a line without leading spaces is a menu
 * title, "  label\tshortcut\tid" an item, "  -" a separator. Ids 0xE001..
 * 0xE006 are the standard Edit commands (undo, cut, copy, paste, delete,
 * select all), carried out and enabled by the system. */
#include "core/lang.h"
#include "ui/kapi_ui.h"

#include "loader/loader_impl.h"
#include "core/paths.h"
#include "loader/users.h"
#include "gfx/theme.h"
#include "ui/dialog.h"
#include "ui/menu.h"
#include "ui/textedit.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <time.h>
#include <string.h>

#define KUI_MAX_WINS 32 /* windows per program (dialogs too) */
#define KUI_QUEUE 64
#define KUI_MAX_ITEMS 64
#define KUI_TEXT_MAX (16u << 20)
#define KUI_MAX_CTLS 128
#define KUI_CANVAS_MAX 4096
#define UI_PX_CLEAR 0x01000000u /* ui_pixels: leave this pixel as it is */

enum { EV_COMMAND = 1, EV_CLOSE = 2, EV_MOUSE_DOWN = 3, EV_MOUSE_UP = 4, EV_MOUSE_MOVE = 5, EV_KEY = 6, EV_CHAR = 7,
       EV_RESIZE = 8, EV_WHEEL = 9, EV_KEY_UP = 10 };
enum { ANCHOR_LEFT = 1, ANCHOR_TOP = 2, ANCHOR_RIGHT = 4, ANCHOR_BOTTOM = 8 };
enum { C_LABEL = 1, C_BUTTON, C_FIELD, C_CHECK, C_RADIO, C_LIST, C_CANVAS, C_TEXT, C_KIND_END };
/* KST-177: the Windows 2000 controls */
enum { C_GROUP = 11, C_TABS = 12, C_COMBO = 13, C_SLIDER = 14, C_PROGRESS = 15, UI_KIND_TABLE = 16, C_KIND_END2 };
#define UI_KIND_CODE 9 /* UI_CODE: C_TEXT with colours, line numbers, auto-indent */
#define UI_KIND_PASSWORD 10 /* UI_PASSWORD: C_FIELD showing '*' (KST-165) */

typedef struct {
    int kind, id;
    gfx_rect r;            /* client coordinates (menu bar included) */
    char *text;            /* caption; list: the items, one per line */
    int value;             /* check/radio state, list selection */
    int top;               /* list: first visible line */
    int group;             /* radio group */
    bool pressed;          /* button held down */
    bool hidden;           /* ui_show(.., 0): not drawn, not reachable */
    int anchor;            /* UI_ANCHOR_*: edges that keep their distance (0 = left|top) */
    gfx_rect r0;           /* the rect when anchored (without the menu bar)... */
    int bw, bh;            /* ...and the client area's size then */
    ui_textedit *te;       /* field, text */
    gfx_fb *fb;            /* canvas */
    u64 last_click;        /* list: double clicks */
    bool table;            /* list with column headers (UI_TABLE): head holds them */
    char *head;
    bool dflt;             /* the default button (Enter) */
    int drag;              /* slider / scroll bar: dragging (offset), -1 none */
} kui_ctl;
enum { ID_UNDO = 0xE001, ID_CUT, ID_COPY, ID_PASTE, ID_DELETE, ID_SELECT_ALL };

typedef struct kui_app kui_app;

typedef struct {
    kui_app *app;
    int handle;
    wm_window *w;
    ui_menubar *mb;
    ui_menu menus[8];
    int nmenus;
    ui_menu_item items[KUI_MAX_ITEMS];
    char *spec;                 /* labels point into this copy */
    int disabled[KUI_MAX_ITEMS];
    int ndisabled;
    ui_textedit *edit;
    int cw, ch;
    kui_ctl *ctls[KUI_MAX_CTLS];
    int nctls, focus, capture;  /* control indexes, -1 = none */
    int radio_group;
    bool client_size;           /* created with UI_CLIENT_SIZE: a menu bar adds its height */
    int posted_w, posted_h;     /* the size the program was last told (EV_RESIZE) */
    gfx_fb *own_icon;           /* ui_set_icon_pixels: the program's own 16x16 picture */
    wm_window *dialog;          /* open message / input / file dialog */
    bool dialog_is_file;
    bool dlg_done;
    int dlg_result;
    char *dlg_text;
    sched_waitq dlg_wq;
} kui_win;

struct kui_app {
    kld_domain *d;
    kui_win *wins[KUI_MAX_WINS];
    struct { int type, win, id, x, y, extra; } q[KUI_QUEUE];
    int qh, qn;
    sched_waitq wq;
    kld_pipe *evp;    /* ui_event_fd: readable (one byte) while events wait */
    kld_stream *evw;  /* its write end, kept by the runtime */
    kui_app *next;
};

static wm *g_wm;
static sched_waitq *g_wake;
static kui_app *g_apps;

static void repaint(kui_win *k)
{
    if (k && k->w) wm_window_invalidate(k->w, NULL);
    if (g_wake) sched_wake_all(g_wake);
}

static kui_app *app_of(kld_domain *d, bool create)
{
    for (kui_app *a = g_apps; a; a = a->next)
        if (a->d == d) return a;
    if (!create) return NULL;
    kui_app *a = K_NEW(kui_app);
    a->d = d;
    sched_waitq_init(&a->wq);
    a->next = g_apps;
    g_apps = a;
    return a;
}

static void post_ex(kui_app *a, int type, int win, int id, int x, int y, int extra)
{
    if ((type == EV_MOUSE_MOVE || type == EV_RESIZE) && a->qn) { /* moves and sizes coalesce: only the newest counts */
        int l = (a->qh + a->qn - 1) % KUI_QUEUE;
        if (a->q[l].type == type && a->q[l].win == win && a->q[l].id == id) {
            a->q[l].x = x, a->q[l].y = y, a->q[l].extra = extra;
            return;
        }
    }
    if (a->qn == KUI_QUEUE) return; /* the program does not read its events: drop */
    int i = (a->qh + a->qn++) % KUI_QUEUE;
    a->q[i].type = type, a->q[i].win = win, a->q[i].id = id;
    a->q[i].x = x, a->q[i].y = y, a->q[i].extra = extra;
    if (a->evw && a->evp->len == 0) kld_stream_write(a->evw, "e", 1); /* the event descriptor turns readable */
    sched_wake_all(&a->wq);
}

/* An event was taken: when none is left, the event descriptor is no longer
 * readable. */
static void taken(kui_app *a)
{
    if (!a->qn && a->evp) a->evp->len = 0, a->evp->head = 0;
}

static void post(kui_app *a, int type, int win, int id) { post_ex(a, type, win, id, 0, 0, 0); }

static kui_win *win_get(kld_domain *d, uint64_t h)
{
    kui_app *a = app_of(d, false);
    return a && h < KUI_MAX_WINS ? a->wins[h] : NULL;
}


/* ---- controls (KST-19) ------------------------------------------------------- */
static bool ctl_disabled(kui_win *k, int id)
{
    for (int i = 0; i < k->ndisabled; i++)
        if (k->disabled[i] == id) return true;
    return false;
}

static bool ctl_focusable(kui_win *k, const kui_ctl *c)
{
    return c->kind != C_LABEL && c->kind != C_GROUP && c->kind != C_PROGRESS && !c->hidden && !ctl_disabled(k, c->id);
}

static kui_ctl *ctl_find(kui_win *k, int id)
{
    for (int i = 0; i < k->nctls; i++)
        if (k->ctls[i]->id == id) return k->ctls[i];
    return NULL;
}

static void drop_close(bool pick);
static bool drop_is(const kui_ctl *c);
static void ctl_free(kui_ctl *c)
{
    if (c->te) ui_textedit_destroy(c->te);
    if (c->fb) gfx_fb_destroy(c->fb);
    if (drop_is(c)) drop_close(false);
    free(c->text);
    free(c->head);
    free(c);
}

static void ctl_invalidate(kui_win *k, const kui_ctl *c)
{
    if (k->w) wm_window_invalidate(k->w, &c->r);
    if (g_wake) sched_wake_all(g_wake);
}

static int list_count(const kui_ctl *c)
{
    if (!c->text || !*c->text) return 0;
    int n = 1;
    for (const char *p = c->text; *p; p++) n += *p == '\n' && p[1];
    return n;
}

/* Line i of a list: pointer and length. */
static const char *list_item(const kui_ctl *c, int i, usize *len)
{
    const char *p = c->text ? c->text : "";
    for (; i > 0 && p; i--) {
        p = strchr(p, '\n');
        if (p) p++;
    }
    if (!p) { *len = 0; return ""; }
    const char *e = strchr(p, '\n');
    *len = e ? (usize)(e - p) : strlen(p);
    return p;
}

static int list_rows(const kui_ctl *c) { return K_MAX(1, (c->r.h - 4 - (c->table ? 17 : 0)) / GFX_FONT_HEIGHT); }

static void list_scroll_to(kui_ctl *c)
{
    int rows = list_rows(c);
    if (c->value >= 0 && c->value < c->top) c->top = c->value;
    if (c->value >= c->top + rows) c->top = c->value - rows + 1;
    int max = K_MAX(0, list_count(c) - rows);
    c->top = K_CLAMP(c->top, 0, max);
}

static bool tick_ink(const void *ud, int x, int y)
{
    (void)ud; /* the Win2000 tick, 7 px wide, 3 px thick */
    int top = x < 3 ? 2 + x : 6 - x;
    return y >= top && y < top + 3;
}

static void draw_check(gfx_fb *fb, int x, int y, bool on, bool radio, bool disabled)
{
    gfx_color bg = disabled ? THEME_FACE : THEME_WINDOW, fg = disabled ? THEME_GRAY_TEXT : THEME_TEXT;
    if (!radio) {
        theme_draw_edge_fill(fb, (gfx_rect){x, y, 13, 13}, THEME_EDGE_SUNKEN, bg);
        if (on) gfx_draw_thin(fb, x + 3, y + 3, 7, 7, tick_ink, NULL, fg);
        return;
    }
    if (fb->scale != 100) { /* a circle made for its size on the screen: rings one pixel wide */
        gfx_rect d = gfx_dev_rect(fb, (gfx_rect){x, y, 12, 12});
        int n = K_MIN(d.w, d.h);
        double r = n / 2.0, cx = d.x + r, cy = d.y + r;
        for (int py = d.y; py < d.y + n; py++)
            for (int px = d.x; px < d.x + n; px++) {
                double dx = px + 0.5 - cx, dy = py + 0.5 - cy, dist = dx * dx + dy * dy;
                bool upper_left = dx + dy < 0;
                gfx_color col;
                if (dist > r * r) continue;
                else if (dist > (r - 1) * (r - 1)) col = upper_left ? THEME_SHADOW : THEME_HIGHLIGHT;
                else if (dist > (r - 2) * (r - 2)) col = upper_left ? THEME_DARK_SHADOW : THEME_LIGHT;
                else col = on && dist <= (r / 3) * (r / 3) ? fg : bg;
                gfx_dev_fill(fb, (gfx_rect){px, py, 1, 1}, col);
            }
        return;
    }
    /* a 12 px circle: shadow arcs up-left, highlight down-right */
    static const char *const ring[12] = {
        "....SSSS....", "..SSDDDDSS..", ".SDDWWWWDDH.", ".SDWWWWWWLH.", "SDWWWWWWWWLH", "SDWWWWWWWWLH",
        "SDWWWWWWWWLH", "SDWWWWWWWWLH", ".SDWWWWWWLH.", ".SLLWWWWLLH.", "..HHLLLLHH..", "....HHHH....",
    };
    for (int r = 0; r < 12; r++)
        for (int i = 0; i < 12; i++) {
            char ch = ring[r][i];
            gfx_color col = ch == 'S' ? THEME_SHADOW : ch == 'D' ? THEME_DARK_SHADOW : ch == 'H' ? THEME_HIGHLIGHT
                          : ch == 'L' ? THEME_LIGHT : ch == 'W' ? bg : 0;
            if (ch != '.') gfx_put_pixel(fb, x + i, y + r, col);
        }
    if (on) gfx_fill_rect(fb, (gfx_rect){x + 4, y + 4, 4, 4}, fg);
}

/* ---- Windows 2000 controls (KST-177): group box, tabs, drop-down list,
 * slider, progress bar, table (a list with column headers), scroll bars ---- */
#define TAB_H 20     /* tab row */
#define HDR_H 17     /* table column headers */
#define SB_W 16      /* scroll bar */
#define COMBO_ROWS 10

static int list_hdr(const kui_ctl *c) { return c->table ? HDR_H : 0; }

/* the scroll bar of a list (or none: w = 0) */
static gfx_rect list_sb(const kui_ctl *c)
{
    gfx_rect in = gfx_rect_inset(c->r, 2);
    int rows = K_MAX(1, (in.h - list_hdr(c)) / GFX_FONT_HEIGHT);
    if (list_count(c) <= rows) return (gfx_rect){0, 0, 0, 0};
    return (gfx_rect){in.x + in.w - SB_W, in.y, SB_W, in.h};
}

/* where on a scroll bar: 1 up, 2 down, 3 page up, 4 page down, 5 thumb (*thumb_y: its top) */
static int vscroll_hit(gfx_rect sb, int pos, int page, int range, int y, int *thumb_y)
{
    int bh = K_MIN(sb.w, sb.h / 2);
    if (y < sb.y + bh) return 1;
    if (y >= sb.y + sb.h - bh) return 2;
    int th_total = sb.h - 2 * bh;
    if (range <= page) return 0;
    int th = K_MAX(8, (int)((i64)th_total * page / range));
    int ty = sb.y + bh + (int)((i64)(th_total - th) * K_CLAMP(pos, 0, range - page) / (range - page));
    if (thumb_y) *thumb_y = ty;
    if (y < ty) return 3;
    if (y >= ty + th) return 4;
    return 5;
}

/* the first line for a thumb whose top is at y */
static int vscroll_pos(gfx_rect sb, int page, int range, int y)
{
    int bh = K_MIN(sb.w, sb.h / 2), th_total = sb.h - 2 * bh;
    int th = K_MAX(8, (int)((i64)th_total * page / range));
    if (th_total <= th || range <= page) return 0;
    return K_CLAMP((int)((i64)(y - sb.y - bh) * (range - page) / (th_total - th)), 0, range - page);
}

/* item i of a "a\nb\nc" text */
static const char *text_line(const char *t, int i, usize *len)
{
    const char *p = t ? t : "";
    for (; i > 0 && p; i--) { p = strchr(p, '\n'); if (p) p++; }
    if (!p) { *len = 0; return ""; }
    const char *e = strchr(p, '\n');
    *len = e ? (usize)(e - p) : strlen(p);
    return p;
}

static int text_lines(const char *t)
{
    if (!t || !*t) return 0;
    int n = 1;
    for (const char *p = t; *p; p++) n += *p == '\n' && p[1];
    return n;
}

/* table columns: "Name:120\tGroup" (a width after ':'; the last takes the rest) */
static int table_cols(const kui_ctl *c, int total, int *x, int *w, char names[][64], int max)
{
    int n = 0, used = 0;
    const char *p = c->head ? c->head : "";
    while (*p && n < max) {
        usize l = strcspn(p, "\t");
        char cell[80];
        snprintf(cell, sizeof cell, "%.*s", (int)l, p);
        char *colon = strrchr(cell, ':');
        int cw = 0;
        if (colon && colon[1] >= '0' && colon[1] <= '9') { cw = atoi(colon + 1); *colon = 0; }
        snprintf(names[n], 64, "%.63s", cell);
        w[n] = cw;
        n++;
        p += l;
        if (*p) p++;
    }
    int nfree = 0;
    for (int i = 0; i < n; i++) { if (w[i]) used += w[i]; else nfree++; }
    for (int i = 0, xx = 0; i < n; i++) {
        if (!w[i]) w[i] = K_MAX(40, (total - used) / K_MAX(1, nfree));
        if (i == n - 1 && xx + w[i] < total) w[i] = total - xx;
        x[i] = xx;
        xx += w[i];
    }
    return n;
}

static void draw_list(kui_win *k, kui_ctl *c, gfx_fb *fb, gfx_rect r, bool foc, bool dis)
{
    const gfx_font *f = gfx_font_get(GFX_FONT_REGULAR);
    gfx_rect in = theme_draw_edge_fill(fb, r, THEME_EDGE_SUNKEN, dis ? THEME_FACE : THEME_WINDOW);
    int n = list_count(c), rows = list_rows(c), hh = list_hdr(c);
    gfx_rect sb = list_sb(c);
    if (sb.w) sb.x += r.x - c->r.x, sb.y += r.y - c->r.y;
    int iw = in.w - sb.w;
    int cx[16], cw[16], ncol = 1;
    char names[16][64];
    if (c->table) {
        ncol = table_cols(c, iw, cx, cw, names, 16);
        for (int i = 0; i < ncol; i++) {
            gfx_rect h = {in.x + cx[i], in.y, cw[i], HDR_H};
            gfx_push_clip(fb, (gfx_rect){in.x, in.y, iw, HDR_H});
            gfx_fill_rect(fb, h, THEME_FACE);
            theme_draw_edge(fb, h, THEME_EDGE_BUTTON);
            gfx_draw_text_ellipsis(fb, f, h.x + 6, h.y + 2, h.w - 10, names[i], THEME_TEXT);
            gfx_pop_clip(fb);
        }
        if (cx[ncol - 1] + cw[ncol - 1] < iw)
            gfx_fill_rect(fb, (gfx_rect){in.x + cx[ncol - 1] + cw[ncol - 1], in.y, iw - cx[ncol - 1] - cw[ncol - 1], HDR_H}, THEME_FACE);
    }
    gfx_push_clip(fb, (gfx_rect){in.x, in.y + hh, iw, in.h - hh});
    for (int i = c->top; i < n && i < c->top + rows; i++) {
        usize len;
        const char *it = list_item(c, i, &len);
        gfx_rect row = {in.x, in.y + hh + (i - c->top) * GFX_FONT_HEIGHT, iw, GFX_FONT_HEIGHT};
        bool sel = i == c->value;
        gfx_color fg = sel && foc ? THEME_SELECTION_TEXT : dis ? THEME_GRAY_TEXT : THEME_TEXT;
        if (!c->table) {
            if (sel) gfx_fill_rect(fb, row, foc ? THEME_SELECTION : THEME_FACE);
            gfx_draw_text_n(fb, f, row.x + 2, row.y, it, len, fg);
        } else {
            /* the first cell is selected (Windows report view: full row) */
            if (sel) gfx_fill_rect(fb, row, foc ? THEME_SELECTION : THEME_FACE);
            const char *p = it, *end = it + len;
            for (int col = 0; col < ncol && p <= end; col++) {
                const char *tab = memchr(p, '\t', (usize)(end - p));
                usize l = tab ? (usize)(tab - p) : (usize)(end - p);
                char cell[256];
                snprintf(cell, sizeof cell, "%.*s", (int)K_MIN(l, sizeof cell - 1), p);
                gfx_draw_text_ellipsis(fb, f, row.x + cx[col] + 6, row.y, cw[col] - 10, cell, fg);
                if (!tab) break;
                p = tab + 1;
            }
        }
        if (sel && foc) gfx_dotted_rect(fb, row, THEME_SELECTION_TEXT);
    }
    gfx_pop_clip(fb);
    if (sb.w) theme_draw_vscrollbar(fb, sb, c->top, rows, n);
}

static void draw_group(kui_ctl *c, gfx_fb *fb, gfx_rect r, bool dis)
{
    const char *t = c->text ? c->text : "";
    int ty = r.y + GFX_FONT_HEIGHT / 2;
    theme_draw_edge(fb, (gfx_rect){r.x, ty, r.w, r.h - (ty - r.y)}, THEME_EDGE_ETCHED);
    if (*t) {
        int tw = ui_mnemonic_text_width(t);
        gfx_fill_rect(fb, (gfx_rect){r.x + 7, r.y, tw + 4, GFX_FONT_HEIGHT + 1}, THEME_FACE);
        ui_draw_mnemonic_text(fb, r.x + 9, r.y, t, THEME_TEXT, dis);
    }
}

/* tab i: its rect (client coordinates; selected tabs are 2 px bigger) */
static gfx_rect tab_rect(const kui_ctl *c, int i)
{
    int x = c->r.x + 2;
    for (int j = 0; j <= i; j++) {
        usize len;
        const char *s = text_line(c->text, j, &len);
        char name[128];
        snprintf(name, sizeof name, "%.*s", (int)K_MIN(len, 127), s);
        int w = ui_mnemonic_text_width(name) + 14;
        if (j == i) {
            gfx_rect r = {x, c->r.y + 2, w, TAB_H - 2};
            if (i == c->value) r = (gfx_rect){x - 2, c->r.y, w + 4, TAB_H + 1};
            return r;
        }
        x += w;
    }
    return (gfx_rect){0, 0, 0, 0};
}

static void draw_tabs(kui_ctl *c, gfx_fb *fb, gfx_rect r, bool foc, bool dis)
{
    int dx = r.x - c->r.x, dy = r.y - c->r.y;
    gfx_rect page = {r.x, r.y + TAB_H, r.w, r.h - TAB_H};
    gfx_fill_rect(fb, page, THEME_FACE);
    theme_draw_edge(fb, page, THEME_EDGE_WINDOW);
    int n = text_lines(c->text);
    for (int pass = 0; pass < 2; pass++) /* the selected tab last, over its neighbours */
        for (int i = 0; i < n; i++) {
            bool sel = i == c->value;
            if (sel != (pass == 1)) continue;
            gfx_rect t = tab_rect(c, i);
            t.x += dx, t.y += dy;
            gfx_fill_rect(fb, (gfx_rect){t.x, t.y, t.w, t.h}, THEME_FACE);
            gfx_vline(fb, t.x, t.y + 2, t.h - 2, THEME_HIGHLIGHT);
            gfx_put_pixel(fb, t.x + 1, t.y + 1, THEME_HIGHLIGHT);
            gfx_hline(fb, t.x + 2, t.y, t.w - 4, THEME_HIGHLIGHT);
            gfx_vline(fb, t.x + t.w - 2, t.y + 1, t.h - 1, THEME_SHADOW);
            gfx_vline(fb, t.x + t.w - 1, t.y + 2, t.h - 2, THEME_DARK_SHADOW);
            gfx_put_pixel(fb, t.x + t.w - 2, t.y + 1, THEME_DARK_SHADOW);
            if (sel) gfx_hline(fb, t.x + 1, t.y + t.h - 1, t.w - 3, THEME_FACE); /* open into the page */
            usize len;
            const char *s = text_line(c->text, i, &len);
            char name[128];
            snprintf(name, sizeof name, "%.*s", (int)K_MIN(len, 127), s);
            int tx = t.x + (t.w - ui_mnemonic_text_width(name)) / 2, ty = t.y + (sel ? 3 : 3);
            ui_draw_mnemonic_text(fb, tx, ty, name, THEME_TEXT, dis);
            if (sel && foc) gfx_dotted_rect(fb, (gfx_rect){tx - 2, ty - 1, ui_mnemonic_text_width(name) + 4, GFX_FONT_HEIGHT + 2}, THEME_TEXT);
        }
}

static void combo_text(const kui_ctl *c, char *out, usize n)
{
    usize len = 0;
    const char *s = c->value >= 0 ? text_line(c->text, c->value, &len) : "";
    snprintf(out, n, "%.*s", (int)K_MIN(len, n - 1), s);
}

static struct { kui_win *k; kui_ctl *c; int hot, top, drag; } g_drop; /* the open drop-down */

static void draw_combo(kui_ctl *c, gfx_fb *fb, gfx_rect r, bool foc, bool dis)
{
    const gfx_font *f = gfx_font_get(GFX_FONT_REGULAR);
    gfx_rect in = theme_draw_edge_fill(fb, r, THEME_EDGE_SUNKEN, dis ? THEME_FACE : THEME_WINDOW);
    gfx_rect btn = {in.x + in.w - SB_W, in.y, SB_W, in.h};
    theme_draw_scroll_arrow(fb, btn, THEME_ARROW_DOWN, g_drop.c == c);
    char t[256];
    combo_text(c, t, sizeof t);
    gfx_rect tr = {in.x + 1, in.y + 1, in.w - SB_W - 2, in.h - 2};
    bool hi = foc && g_drop.c != c;
    if (hi) gfx_fill_rect(fb, tr, THEME_SELECTION);
    gfx_push_clip(fb, tr);
    gfx_draw_text_ellipsis(fb, f, tr.x + 2, tr.y + (tr.h - GFX_FONT_HEIGHT) / 2, tr.w - 4, t,
                           hi ? THEME_SELECTION_TEXT : dis ? THEME_GRAY_TEXT : THEME_TEXT);
    gfx_pop_clip(fb);
    if (hi) gfx_dotted_rect(fb, tr, THEME_SELECTION_TEXT);
}

/* slider: "MIN MAX [TICKS]" in its text */
static void slider_range(const kui_ctl *c, int *mn, int *mx, int *ticks)
{
    *mn = 0, *mx = 10, *ticks = 0;
    if (c->text && *c->text) {
        char *e;
        long a = strtol(c->text, &e, 10), b = strtol(e, &e, 10), t = strtol(e, NULL, 10);
        *mn = (int)a, *mx = (int)(b > a ? b : a + 1), *ticks = (int)t;
    }
}

static gfx_rect slider_thumb(const kui_ctl *c, gfx_rect r)
{
    int mn, mx, ticks;
    slider_range(c, &mn, &mx, &ticks);
    int x0 = r.x + 8, x1 = r.x + r.w - 9;
    int x = x0 + (int)((i64)(x1 - x0) * (K_CLAMP(c->value, mn, mx) - mn) / (mx - mn));
    return (gfx_rect){x - 5, r.y + 2, 11, 20};
}

static void draw_slider(kui_ctl *c, gfx_fb *fb, gfx_rect r, bool foc, bool dis)
{
    int mn, mx, ticks;
    slider_range(c, &mn, &mx, &ticks);
    theme_draw_edge(fb, (gfx_rect){r.x + 4, r.y + 10, r.w - 8, 4}, THEME_EDGE_SUNKEN);
    gfx_rect th = slider_thumb(c, r);
    /* the Win2000 thumb: a box with a point at the bottom */
    gfx_fill_rect(fb, (gfx_rect){th.x, th.y, th.w, th.h - 5}, THEME_FACE);
    for (int i = 0; i < 5; i++) gfx_hline(fb, th.x + i + 1, th.y + th.h - 5 + i, th.w - 2 * i - 2, THEME_FACE);
    gfx_hline(fb, th.x, th.y, th.w, THEME_HIGHLIGHT);
    gfx_vline(fb, th.x, th.y, th.h - 5, THEME_HIGHLIGHT);
    gfx_vline(fb, th.x + th.w - 1, th.y, th.h - 5, THEME_DARK_SHADOW);
    gfx_vline(fb, th.x + th.w - 2, th.y + 1, th.h - 6, THEME_SHADOW);
    for (int i = 0; i < 5; i++) {
        gfx_put_pixel(fb, th.x + i, th.y + th.h - 5 + i, THEME_HIGHLIGHT);
        gfx_put_pixel(fb, th.x + th.w - 1 - i, th.y + th.h - 5 + i, THEME_DARK_SHADOW);
        gfx_put_pixel(fb, th.x + th.w - 2 - i, th.y + th.h - 5 + i, THEME_SHADOW);
    }
    if (dis) gfx_fill_checker(fb, (gfx_rect){th.x + 2, th.y + 2, th.w - 4, th.h - 9}, THEME_HIGHLIGHT, THEME_FACE);
    int n = ticks > 0 ? ticks : K_MIN(mx - mn, 20);
    int x0 = r.x + 8, x1 = r.x + r.w - 9;
    for (int i = 0; i <= n && n > 0; i++) gfx_vline(fb, x0 + (x1 - x0) * i / n, r.y + 25, i == 0 || i == n ? 4 : 3, THEME_TEXT);
    if (foc) gfx_dotted_rect(fb, gfx_rect_inset(r, 0), THEME_TEXT);
}

static void draw_progress(kui_ctl *c, gfx_fb *fb, gfx_rect r)
{
    gfx_rect in = theme_draw_edge_fill(fb, r, THEME_EDGE_THIN_SUNKEN, THEME_FACE);
    int fill = (in.w - 2) * K_CLAMP(c->value, 0, 100) / 100;
    for (int x = 0; x < fill; x += 8) /* blocks, as in Windows 2000 */
        gfx_fill_rect(fb, (gfx_rect){in.x + 1 + x, in.y + 1, K_MIN(6, fill - x), in.h - 2}, THEME_SELECTION);
}

static void ctl_paint(kui_win *k, kui_ctl *c, gfx_fb *fb, int ox, int oy, bool active)
{
    gfx_rect r = {ox + c->r.x, oy + c->r.y, c->r.w, c->r.h};
    bool dis = ctl_disabled(k, c->id), foc = active && k->focus >= 0 && k->ctls[k->focus] == c;
    const char *t = c->text ? c->text : "";
    gfx_push_clip(fb, r);
    switch (c->kind) {
    case C_LABEL: { /* one line per \n (KST-161) */
        gfx_push_clip(fb, r);
        int ly = r.y;
        for (const char *l = t; ly < r.y + r.h;) {
            const char *nl = strchr(l, '\n');
            char line[512];
            snprintf(line, sizeof line, "%.*s", (int)(nl ? nl - l : (long)strlen(l)), l);
            ui_draw_mnemonic_text(fb, r.x, ly, line, THEME_TEXT, dis);
            ly += GFX_FONT_HEIGHT + 2;
            if (!nl) break;
            l = nl + 1;
        }
        gfx_pop_clip(fb);
        break;
    }
    case C_BUTTON: {
        bool dflt = c->dflt || (foc && c->kind == C_BUTTON); /* Windows: the focused button is the default */
        unsigned fl = (c->pressed ? THEME_BTN_PRESSED : 0) | (dis ? THEME_BTN_DISABLED : 0) | (dflt && active ? THEME_BTN_DEFAULT : 0);
        gfx_rect in = theme_draw_button_frame(fb, r, fl);
        int sh = c->pressed ? 1 : 0, tw = ui_mnemonic_text_width(t) - 1;
        gfx_push_clip(fb, in);
        ui_draw_mnemonic_text(fb, r.x + (r.w - tw) / 2 + sh, r.y + (r.h - GFX_FONT_HEIGHT) / 2 + sh, t, THEME_TEXT, dis);
        gfx_pop_clip(fb);
        if (foc && r.w > 8 && r.h > 8) gfx_dotted_rect(fb, gfx_rect_inset(r, 4), THEME_TEXT);
        break;
    }
    case C_CHECK: case C_RADIO: {
        int cy = r.y + (r.h - 13) / 2;
        draw_check(fb, r.x, cy, c->value != 0, c->kind == C_RADIO, dis);
        int tx = r.x + 17, ty = r.y + (r.h - GFX_FONT_HEIGHT) / 2;
        ui_draw_mnemonic_text(fb, tx, ty, t, THEME_TEXT, dis);
        if (foc) gfx_dotted_rect(fb, (gfx_rect){tx - 2, ty - 1, ui_mnemonic_text_width(t) + 4, GFX_FONT_HEIGHT + 2}, THEME_TEXT);
        break;
    }
    case C_FIELD: case C_TEXT: {
        bool ro = c->kind == C_FIELD && ui_textedit_readonly(c->te); /* read-only field: grey like Windows */
        theme_draw_edge_fill(fb, r, THEME_EDGE_SUNKEN, dis || ro ? THEME_FACE : THEME_WINDOW);
        ui_textedit_paint(c->te, fb, ox, oy, foc);
        break;
    }
    case C_LIST: draw_list(k, c, fb, r, foc, dis); break;
    case C_GROUP: draw_group(c, fb, r, dis); break;
    case C_TABS: draw_tabs(c, fb, r, foc, dis); break;
    case C_COMBO: draw_combo(c, fb, r, foc, dis); break;
    case C_SLIDER: draw_slider(c, fb, r, foc, dis); break;
    case C_PROGRESS: draw_progress(c, fb, r); break;
    case C_CANVAS:
        gfx_blit(fb, r.x, r.y, c->fb, gfx_fb_bounds(c->fb));
        break;
    }
    gfx_pop_clip(fb);
}

static void focus_set(kui_win *k, int i)
{
    if (k->focus == i) return;
    if (k->focus >= 0) ctl_invalidate(k, k->ctls[k->focus]);
    k->focus = i;
    if (i >= 0) ctl_invalidate(k, k->ctls[i]);
}

static void focus_next(kui_win *k, int dir)
{
    for (int step = 1; step <= k->nctls; step++) {
        int i = ((k->focus < 0 ? (dir > 0 ? -1 : 0) : k->focus) + dir * step + k->nctls * 2) % k->nctls;
        if (ctl_focusable(k, k->ctls[i])) { focus_set(k, i); return; }
    }
}

static void radio_pick(kui_win *k, kui_ctl *c)
{
    for (int i = 0; i < k->nctls; i++)
        if (k->ctls[i]->kind == C_RADIO && k->ctls[i]->group == c->group && k->ctls[i]->value) {
            k->ctls[i]->value = 0;
            ctl_invalidate(k, k->ctls[i]);
        }
    c->value = 1;
}

static void activate(kui_win *k, kui_ctl *c) /* click, Space or Enter */
{
    if (c->kind == C_CHECK) c->value = !c->value;
    if (c->kind == C_RADIO) radio_pick(k, c);
    ctl_invalidate(k, c);
    post_ex(k->app, EV_COMMAND, k->handle, c->id, c->value, 0, 0);
}

static void list_select(kui_win *k, kui_ctl *c, int v, bool dbl)
{
    int n = list_count(c);
    if (!n) return;
    v = K_CLAMP(v, 0, n - 1);
    bool changed = v != c->value;
    c->value = v;
    list_scroll_to(c);
    ctl_invalidate(k, c);
    if (changed || dbl) post_ex(k->app, EV_COMMAND, k->handle, c->id, v, dbl ? 1 : 0, 0);
}

static int ctl_at(kui_win *k, int x, int y)
{
    for (int i = k->nctls - 1; i >= 0; i--)
        if (!k->ctls[i]->hidden && k->ctls[i]->kind != C_GROUP && k->ctls[i]->kind != C_PROGRESS &&
            gfx_rect_contains(k->ctls[i]->r, x, y))
            return i;
    return -1;
}

/* ---- the drop-down list of a combo (a WM popup) ---- */
static gfx_rect drop_rect(void)
{
    kui_ctl *c = g_drop.c;
    gfx_rect cl = wm_window_client_rect(g_drop.k->w);
    int n = text_lines(c->text), rows = K_MIN(n, COMBO_ROWS);
    gfx_rect r = {cl.x + c->r.x, cl.y + c->r.y + c->r.h, c->r.w, rows * GFX_FONT_HEIGHT + 2};
    int sh = wm_screen_height(g_wm) - WM_TASKBAR_H;
    if (r.y + r.h > sh) r.y = cl.y + c->r.y - r.h;
    return r;
}

static gfx_rect drop_sb(gfx_rect r)
{
    int n = text_lines(g_drop.c->text);
    if (n <= COMBO_ROWS) return (gfx_rect){0, 0, 0, 0};
    return (gfx_rect){r.x + r.w - 1 - SB_W, r.y + 1, SB_W, r.h - 2};
}

static void drop_paint(wm *m, gfx_fb *fb, gfx_rect r, void *ud)
{
    (void)m, (void)ud;
    const gfx_font *f = gfx_font_get(GFX_FONT_REGULAR);
    kui_ctl *c = g_drop.c;
    (void)f;
    gfx_fill_rect(fb, r, THEME_WINDOW);
    gfx_rect_outline(fb, r, THEME_FRAME);
    gfx_rect sb = drop_sb(r);
    int n = text_lines(c->text), rows = K_MIN(n, COMBO_ROWS), iw = r.w - 2 - sb.w;
    for (int i = g_drop.top; i < n && i < g_drop.top + rows; i++) {
        gfx_rect row = {r.x + 1, r.y + 1 + (i - g_drop.top) * GFX_FONT_HEIGHT, iw, GFX_FONT_HEIGHT};
        bool hot = i == g_drop.hot;
        if (hot) gfx_fill_rect(fb, row, THEME_SELECTION);
        usize len;
        const char *s = text_line(c->text, i, &len);
        char t[256];
        snprintf(t, sizeof t, "%.*s", (int)K_MIN(len, 255), s);
        gfx_push_clip(fb, row);
        gfx_draw_text(fb, f, row.x + 2, row.y, t, hot ? THEME_SELECTION_TEXT : THEME_TEXT);
        gfx_pop_clip(fb);
    }
    if (sb.w) theme_draw_vscrollbar(fb, sb, g_drop.top, rows, n);
}

static void drop_scroll_to(int i)
{
    int n = text_lines(g_drop.c->text), rows = K_MIN(n, COMBO_ROWS);
    if (i < g_drop.top) g_drop.top = i;
    if (i >= g_drop.top + rows) g_drop.top = i - rows + 1;
    g_drop.top = K_CLAMP(g_drop.top, 0, K_MAX(0, n - rows));
}

static void combo_pick(kui_win *k, kui_ctl *c, int v)
{
    int n = text_lines(c->text);
    if (!n) return;
    v = K_CLAMP(v, 0, n - 1);
    if (v == c->value) return;
    c->value = v;
    ctl_invalidate(k, c);
    post_ex(k->app, EV_COMMAND, k->handle, c->id, v, 0, 0);
}

static bool drop_is(const kui_ctl *c) { return c && g_drop.c == c; }

static void drop_close(bool pick)
{
    kui_win *k = g_drop.k;
    kui_ctl *c = g_drop.c;
    if (!c) return;
    g_drop.c = NULL, g_drop.k = NULL;
    if (wm_popup_is_open(g_wm) && wm_popup_user(g_wm) == &g_drop) wm_popup_close(g_wm);
    if (pick && g_drop.hot >= 0) combo_pick(k, c, g_drop.hot);
    ctl_invalidate(k, c);
}

static void drop_dismiss(wm *m, void *ud)
{
    (void)m, (void)ud;
    kui_win *k = g_drop.k;
    kui_ctl *c = g_drop.c;
    g_drop.c = NULL, g_drop.k = NULL;
    if (k && c) ctl_invalidate(k, c);
}

static bool drop_event(wm *m, const plat_event *ev, void *ud)
{
    (void)ud;
    if (!g_drop.c) return false;
    gfx_rect r = drop_rect(), sb = drop_sb(r);
    int n = text_lines(g_drop.c->text), rows = K_MIN(n, COMBO_ROWS);
    if (ev->type == PLAT_EV_MOUSE_DOWN || ev->type == PLAT_EV_MOUSE_MOVE || ev->type == PLAT_EV_MOUSE_UP) {
        bool in = gfx_rect_contains(r, ev->x, ev->y);
        if (ev->type == PLAT_EV_MOUSE_UP) g_drop.drag = -1;
        if (g_drop.drag >= 0 && ev->type == PLAT_EV_MOUSE_MOVE) {
            g_drop.top = vscroll_pos(sb, rows, n, ev->y - g_drop.drag);
            wm_popup_invalidate(m);
            return true;
        }
        if (sb.w && gfx_rect_contains(sb, ev->x, ev->y)) {
            if (ev->type == PLAT_EV_MOUSE_DOWN) {
                int ty = 0, h = vscroll_hit(sb, g_drop.top, rows, n, ev->y, &ty);
                if (h == 1) g_drop.top--;
                else if (h == 2) g_drop.top++;
                else if (h == 3) g_drop.top -= rows;
                else if (h == 4) g_drop.top += rows;
                else if (h == 5) g_drop.drag = ev->y - ty;
                g_drop.top = K_CLAMP(g_drop.top, 0, n - rows);
                wm_popup_invalidate(m);
            }
            return true;
        }
        if (!in) {
            if (ev->type == PLAT_EV_MOUSE_DOWN) {
                /* a click on the combo itself closes it */
                gfx_rect cl = wm_window_client_rect(g_drop.k->w);
                gfx_rect cr = {cl.x + g_drop.c->r.x, cl.y + g_drop.c->r.y, g_drop.c->r.w, g_drop.c->r.h};
                if (gfx_rect_contains(cr, ev->x, ev->y)) { drop_close(false); return true; }
                return false; /* the WM dismisses */
            }
            return true;
        }
        int i = g_drop.top + (ev->y - r.y - 1) / GFX_FONT_HEIGHT;
        if (i >= 0 && i < n && i != g_drop.hot) { g_drop.hot = i; wm_popup_invalidate(m); }
        if (ev->type == PLAT_EV_MOUSE_UP && i >= 0 && i < n) drop_close(true);
        return true;
    }
    if (ev->type == PLAT_EV_WHEEL) {
        g_drop.top = K_CLAMP(g_drop.top - ev->wheel_dy * 3, 0, K_MAX(0, n - rows));
        wm_popup_invalidate(m);
        return true;
    }
    if (ev->type == PLAT_EV_KEY_DOWN) {
        int h = g_drop.hot;
        switch (ev->keysym) {
        case KSYM_UP: h--; break;
        case KSYM_DOWN: h++; break;
        case KSYM_PAGE_UP: h -= rows; break;
        case KSYM_PAGE_DOWN: h += rows; break;
        case KSYM_HOME: h = 0; break;
        case KSYM_END: h = n - 1; break;
        case KSYM_RETURN: case KSYM_KP_ENTER: drop_close(true); return true;
        case KSYM_ESCAPE: drop_close(false); return true;
        case KSYM_F1 + 3: drop_close(true); return true;
        case KSYM_TAB: drop_close(true); return false;
        default:
            if (ev->keysym < 0x80 && isalnum((int)ev->keysym)) { /* the next item starting with the letter */
                for (int s = 1; s <= n; s++) {
                    int j = (h + s + n) % n;
                    usize len;
                    const char *t = text_line(g_drop.c->text, j, &len);
                    if (len && tolower((unsigned char)t[0]) == tolower((int)ev->keysym)) { h = j; break; }
                }
                break;
            }
            return true;
        }
        g_drop.hot = K_CLAMP(h, 0, n - 1);
        drop_scroll_to(g_drop.hot);
        wm_popup_invalidate(m);
        return true;
    }
    return ev->type == PLAT_EV_TEXT;
}

static void drop_open(kui_win *k, kui_ctl *c)
{
    if (!text_lines(c->text)) return;
    g_drop.k = k, g_drop.c = c, g_drop.hot = c->value, g_drop.top = 0, g_drop.drag = -1;
    drop_scroll_to(K_MAX(0, c->value));
    if (g_drop.hot >= 0) {
        int n = text_lines(c->text), rows = K_MIN(n, COMBO_ROWS);
        g_drop.top = K_CLAMP(c->value - rows / 2, 0, K_MAX(0, n - rows));
    }
    wm_popup_desc d = {.rect = drop_rect(), .owner = k->w, .paint = drop_paint, .event = drop_event,
                       .dismiss = drop_dismiss, .user = &g_drop};
    wm_popup_open(g_wm, &d);
    ctl_invalidate(k, c);
}

static void slider_set(kui_win *k, kui_ctl *c, int v)
{
    int mn, mx, ticks;
    slider_range(c, &mn, &mx, &ticks);
    v = K_CLAMP(v, mn, mx);
    if (v == c->value) return;
    c->value = v;
    ctl_invalidate(k, c);
    post_ex(k->app, EV_COMMAND, k->handle, c->id, v, 0, 0);
}

static int slider_value_at(kui_ctl *c, int lx)
{
    int mn, mx, ticks;
    slider_range(c, &mn, &mx, &ticks);
    int x0 = 8, x1 = c->r.w - 9;
    if (x1 <= x0) return mn;
    return mn + (int)(((i64)(lx - x0) * (mx - mn) + (x1 - x0) / 2) / (x1 - x0));
}

static void tabs_pick(kui_win *k, kui_ctl *c, int v)
{
    int n = text_lines(c->text);
    if (!n) return;
    v = (v + n) % n;
    if (v == c->value) return;
    c->value = v;
    ctl_invalidate(k, c);
    post_ex(k->app, EV_COMMAND, k->handle, c->id, v, 0, 0);
}

static kui_ctl *default_button(kui_win *k)
{
    for (int i = 0; i < k->nctls; i++)
        if (k->ctls[i]->kind == C_BUTTON && k->ctls[i]->dflt && !k->ctls[i]->hidden && !ctl_disabled(k, k->ctls[i]->id))
            return k->ctls[i];
    return NULL;
}

/* Mouse and keyboard for the controls; true when used. */
static bool ctl_event(kui_win *k, const plat_event *ev)
{
    if (!k->nctls) return false;
    kui_app *a = k->app;
    if (ev->type == PLAT_EV_MOUSE_DOWN || ev->type == PLAT_EV_MOUSE_MOVE || ev->type == PLAT_EV_MOUSE_UP ||
        ev->type == PLAT_EV_WHEEL) {
        int i = k->capture >= 0 ? k->capture : ctl_at(k, ev->x, ev->y);
        if (i < 0) return false;
        kui_ctl *c = k->ctls[i];
        if (ctl_disabled(k, c->id)) return true;
        int lx = ev->x - c->r.x, ly = ev->y - c->r.y;
        bool inside = gfx_rect_contains(c->r, ev->x, ev->y);
        if (ev->type == PLAT_EV_MOUSE_DOWN && ctl_focusable(k, c)) focus_set(k, i);
        switch (c->kind) {
        case C_BUTTON: case C_CHECK: case C_RADIO:
            if (ev->type == PLAT_EV_MOUSE_DOWN && ev->button == PLAT_BTN_LEFT) { k->capture = i; c->pressed = true; }
            else if (ev->type == PLAT_EV_MOUSE_MOVE && k->capture == i && c->pressed != inside) c->pressed = inside;
            else if (ev->type == PLAT_EV_MOUSE_UP && k->capture == i) {
                k->capture = -1;
                bool hit = c->pressed;
                c->pressed = false;
                if (hit) activate(k, c);
            }
            ctl_invalidate(k, c);
            return true;
        case C_FIELD: case C_TEXT:
            if (ev->type == PLAT_EV_MOUSE_DOWN) k->capture = i;
            if (ev->type == PLAT_EV_MOUSE_UP) k->capture = -1;
            ui_textedit_event(c->te, ev);
            ctl_invalidate(k, c);
            return true;
        case C_LIST: {
            gfx_rect sb = list_sb(c);
            int n = list_count(c), rows = list_rows(c);
            if (ev->type == PLAT_EV_MOUSE_UP) { c->drag = -1; if (k->capture == i) k->capture = -1; return true; }
            if (ev->type == PLAT_EV_MOUSE_MOVE && c->drag >= 0 && k->capture == i) {
                c->top = vscroll_pos(sb, rows, n, ev->y - c->drag);
                ctl_invalidate(k, c);
                return true;
            }
            if (ev->type == PLAT_EV_MOUSE_DOWN && sb.w && gfx_rect_contains(sb, ev->x, ev->y)) {
                int ty = 0, h = vscroll_hit(sb, c->top, rows, n, ev->y, &ty);
                if (h == 1) c->top--;
                else if (h == 2) c->top++;
                else if (h == 3) c->top -= rows;
                else if (h == 4) c->top += rows;
                else if (h == 5) { c->drag = ev->y - ty; k->capture = i; }
                c->top = K_CLAMP(c->top, 0, K_MAX(0, n - rows));
                ctl_invalidate(k, c);
                return true;
            }
            ly -= list_hdr(c);
            if (ev->type == PLAT_EV_WHEEL) {
                c->top -= ev->wheel_dy * 3;
                int max = K_MAX(0, list_count(c) - list_rows(c));
                c->top = K_CLAMP(c->top, 0, max);
                ctl_invalidate(k, c);
            } else if (ev->type == PLAT_EV_MOUSE_DOWN && ly >= 2) {
                int row = c->top + (ly - 2) / GFX_FONT_HEIGHT;
                if (row < list_count(c)) {
                    bool dbl = row == c->value && ev->time_ms - c->last_click < (u64)plat_input.dblclick_ms;
                    c->last_click = ev->time_ms;
                    list_select(k, c, row, dbl);
                }
            }
            return true;
        }
        case C_TABS:
            if (ev->type == PLAT_EV_MOUSE_DOWN && ev->button == PLAT_BTN_LEFT && ly < TAB_H)
                for (int t = 0; t < text_lines(c->text); t++)
                    if (gfx_rect_contains(tab_rect(c, t), ev->x, ev->y)) { tabs_pick(k, c, t); break; }
            return true;
        case C_COMBO:
            if (ev->type == PLAT_EV_MOUSE_DOWN && ev->button == PLAT_BTN_LEFT) {
                if (g_drop.c == c) drop_close(false);
                else drop_open(k, c);
            }
            return true;
        case C_SLIDER: {
            gfx_rect th = slider_thumb(c, c->r);
            if (ev->type == PLAT_EV_MOUSE_DOWN && ev->button == PLAT_BTN_LEFT) {
                k->capture = i;
                if (gfx_rect_contains(th, ev->x, ev->y)) c->drag = ev->x - (th.x + 5);
                else { /* a page towards the click */
                    int mn, mx, ticks;
                    slider_range(c, &mn, &mx, &ticks);
                    int step = K_MAX(1, (mx - mn) / 5);
                    slider_set(k, c, c->value + (ev->x < th.x ? -step : step));
                    c->drag = -1;
                }
            } else if (ev->type == PLAT_EV_MOUSE_MOVE && k->capture == i && c->drag >= 0) {
                slider_set(k, c, slider_value_at(c, lx - c->drag));
            } else if (ev->type == PLAT_EV_MOUSE_UP && k->capture == i) {
                k->capture = -1, c->drag = -1;
            }
            return true;
        }
        case C_CANVAS: {
            /* value bit 1 (UI_CANVAS_MODS): the modifier keys in extra's bits 8.. */
            int mods = c->value & 2 ? (int)(ev->mods & (PLAT_MOD_SHIFT | PLAT_MOD_CTRL | PLAT_MOD_ALT)) << 8 : 0;
            if (ev->type == PLAT_EV_WHEEL) {
                post_ex(a, EV_WHEEL, k->handle, c->id, lx, ly, ev->wheel_dy);
            } else if (ev->type == PLAT_EV_MOUSE_DOWN) {
                k->capture = i;
                post_ex(a, EV_MOUSE_DOWN, k->handle, c->id, lx, ly, (int)ev->button | mods);
            } else if (ev->type == PLAT_EV_MOUSE_UP) {
                if (k->capture == i) k->capture = -1;
                post_ex(a, EV_MOUSE_UP, k->handle, c->id, lx, ly, (int)ev->button | mods);
            } else if (ev->type == PLAT_EV_MOUSE_MOVE) {
                post_ex(a, EV_MOUSE_MOVE, k->handle, c->id, lx, ly, k->capture == i ? 1 : 0);
            }
            return true;
        }
        default:
            return true;
        }
    }
    if (ev->type == PLAT_EV_KEY_UP && k->focus >= 0 && k->ctls[k->focus]->kind == C_CANVAS) {
        /* games need to know when a held key is let go (k3d_key) */
        post_ex(a, EV_KEY_UP, k->handle, k->ctls[k->focus]->id, (int)ev->keysym, (int)ev->mods, 0);
        return true;
    }
    if (ev->type != PLAT_EV_KEY_DOWN && ev->type != PLAT_EV_TEXT) return false;
    if (ev->type == PLAT_EV_KEY_DOWN && (ev->mods & PLAT_MOD_CTRL) &&
        (ev->keysym == KSYM_TAB || ev->keysym == KSYM_ISO_LEFT_TAB || ev->keysym == KSYM_PAGE_DOWN || ev->keysym == KSYM_PAGE_UP))
        for (int i = 0; i < k->nctls; i++) /* Ctrl+Tab: the next page of a property sheet */
            if (k->ctls[i]->kind == C_TABS && !k->ctls[i]->hidden) {
                bool back = (ev->mods & PLAT_MOD_SHIFT) || ev->keysym == KSYM_PAGE_UP;
                tabs_pick(k, k->ctls[i], k->ctls[i]->value + (back ? -1 : 1));
                return true;
            }
    if (ev->type == PLAT_EV_KEY_DOWN && (ev->keysym == KSYM_RETURN || ev->keysym == KSYM_KP_ENTER) &&
        !(ev->mods & (PLAT_MOD_CTRL | PLAT_MOD_ALT))) {
        kui_ctl *f = k->focus >= 0 ? k->ctls[k->focus] : NULL;
        kui_ctl *db = default_button(k);
        if (db && (!f || (f->kind != C_BUTTON && f->kind != C_TEXT && f->kind != C_CANVAS && !(f->kind == C_LIST)))) {
            activate(k, db);
            return true;
        }
    }
    if (ev->type == PLAT_EV_KEY_DOWN && (ev->keysym == KSYM_TAB || ev->keysym == KSYM_ISO_LEFT_TAB) &&
        !(ev->mods & (PLAT_MOD_CTRL | PLAT_MOD_ALT)) &&
        !(k->focus >= 0 && (k->ctls[k->focus]->kind == C_TEXT ||
                            (k->ctls[k->focus]->kind == C_CANVAS && (k->ctls[k->focus]->value & 1))))) {
        focus_next(k, ev->mods & PLAT_MOD_SHIFT ? -1 : 1);
        return true;
    }
    if (ev->type == PLAT_EV_KEY_DOWN && (ev->mods & PLAT_MOD_ALT) && !(ev->mods & PLAT_MOD_CTRL) && ev->keysym < 0x80) {
        /* Alt+letter: the control whose caption underlines it (a label: the next control) */
        char ch = (char)tolower((int)ev->keysym);
        for (int i = 0; i < k->nctls; i++) {
            kui_ctl *m = k->ctls[i];
            if (!m->text || m->hidden || ui_mnemonic(m->text) != ch || ctl_disabled(k, m->id)) continue;
            if (m->kind == C_LABEL) {
                for (int j = i + 1; j < k->nctls; j++)
                    if (ctl_focusable(k, k->ctls[j])) { focus_set(k, j); break; }
            } else {
                focus_set(k, i);
                if (m->kind == C_BUTTON || m->kind == C_CHECK || m->kind == C_RADIO) activate(k, m);
            }
            return true;
        }
    }
    if (k->focus < 0) return false;
    kui_ctl *c = k->ctls[k->focus];
    if (ctl_disabled(k, c->id)) return false;
    bool key = ev->type == PLAT_EV_KEY_DOWN;
    u32 ks = key ? ev->keysym : 0;
    switch (c->kind) {
    case C_BUTTON: case C_CHECK: case C_RADIO:
        if (key && (ks == 0x20 || ks == KSYM_RETURN || ks == KSYM_KP_ENTER)) { activate(k, c); return true; }
        return ev->type == PLAT_EV_TEXT && !strcmp(ev->text, " ");
    case C_FIELD:
        if (key && (ks == KSYM_RETURN || ks == KSYM_KP_ENTER)) {
            post_ex(a, EV_COMMAND, k->handle, c->id, 0, 1, 0);
            return true;
        }
        /* fall through */
    case C_TEXT:
        if (ui_textedit_event(c->te, ev)) { ctl_invalidate(k, c); return true; }
        return false;
    case C_TABS:
        if (key && (ks == KSYM_LEFT || ks == KSYM_RIGHT)) { tabs_pick(k, c, c->value + (ks == KSYM_LEFT ? -1 : 1)); return true; }
        return false;
    case C_COMBO: {
        if (!key) return false;
        if (ks == KSYM_F1 + 3 || ((ev->mods & PLAT_MOD_ALT) && (ks == KSYM_DOWN || ks == KSYM_UP))) { drop_open(k, c); return true; }
        int n = text_lines(c->text), v = c->value;
        if (ks == KSYM_UP || ks == KSYM_LEFT) v--;
        else if (ks == KSYM_DOWN || ks == KSYM_RIGHT) v++;
        else if (ks == KSYM_PAGE_UP) v -= COMBO_ROWS;
        else if (ks == KSYM_PAGE_DOWN) v += COMBO_ROWS;
        else if (ks == KSYM_HOME) v = 0;
        else if (ks == KSYM_END) v = n - 1;
        else if (ks < 0x80 && isalnum((int)ks) && !(ev->mods & (PLAT_MOD_CTRL | PLAT_MOD_ALT))) {
            for (int s = 1; s <= n; s++) {
                int j = (K_MAX(0, c->value) + s + n) % n;
                usize len;
                const char *t = text_line(c->text, j, &len);
                if (len && tolower((unsigned char)t[0]) == tolower((int)ks)) { v = j; break; }
            }
        } else return false;
        combo_pick(k, c, v);
        return true;
    }
    case C_SLIDER: {
        if (!key) return false;
        int mn, mx, ticks;
        slider_range(c, &mn, &mx, &ticks);
        int step = K_MAX(1, (mx - mn) / 5), v = c->value;
        if (ks == KSYM_LEFT || ks == KSYM_DOWN) v--;
        else if (ks == KSYM_RIGHT || ks == KSYM_UP) v++;
        else if (ks == KSYM_PAGE_UP) v -= step;
        else if (ks == KSYM_PAGE_DOWN) v += step;
        else if (ks == KSYM_HOME) v = mn;
        else if (ks == KSYM_END) v = mx;
        else return false;
        slider_set(k, c, v);
        return true;
    }
    case C_LIST: {
        if (!key) return false;
        int v = c->value;
        if (ks == KSYM_UP) v--;
        else if (ks == KSYM_DOWN) v++;
        else if (ks == KSYM_PAGE_UP) v -= list_rows(c);
        else if (ks == KSYM_PAGE_DOWN) v += list_rows(c);
        else if (ks == KSYM_HOME) v = 0;
        else if (ks == KSYM_END) v = list_count(c) - 1;
        else if (ks == KSYM_RETURN || ks == KSYM_KP_ENTER) { list_select(k, c, c->value, true); return true; }
        else return false;
        list_select(k, c, v, false);
        return true;
    }
    case C_CANVAS:
        if (key) post_ex(a, EV_KEY, k->handle, c->id, (int)ks, (int)ev->mods, ev->repeat);
        else {
            u32 cp = 0; /* first character of the text, decoded */
            const unsigned char *s = (const unsigned char *)ev->text;
            if (s[0] < 0x80) cp = s[0];
            else if ((s[0] & 0xE0) == 0xC0) cp = (u32)(s[0] & 0x1F) << 6 | (s[1] & 0x3F);
            else if ((s[0] & 0xF0) == 0xE0) cp = (u32)(s[0] & 0x0F) << 12 | (u32)(s[1] & 0x3F) << 6 | (s[2] & 0x3F);
            if (cp) post_ex(a, EV_CHAR, k->handle, c->id, (int)cp, 0, 0);
        }
        return true;
    }
    return false;
}

/* ---- the window ------------------------------------------------------------- */
/* the text the Edit menu works on: the window's editor, else the focused
 * field or text control */
static ui_textedit *edit_target(kui_win *k)
{
    if (k->edit) return k->edit;
    if (k->focus >= 0 && k->focus < k->nctls) return k->ctls[k->focus]->te;
    return NULL;
}

static bool cmd_enabled(int id, void *ud)
{
    kui_win *k = ud;
    usize n;
    ui_textedit *te = edit_target(k);
    switch (id) {
    case ID_UNDO: case ID_SELECT_ALL: return te != NULL;
    case ID_CUT: case ID_COPY: case ID_DELETE: return te && ui_textedit_has_selection(te);
    case ID_PASTE: ui_clipboard_get(&n); return te && n > 0;
    default:
        for (int i = 0; i < k->ndisabled; i++)
            if (k->disabled[i] == id) return false;
        return true;
    }
}

static void command(int id, void *ud)
{
    kui_win *k = ud;
    if (k->dialog) { wm_window_activate(k->dialog); return; }
    if (id >= ID_UNDO && id <= ID_SELECT_ALL) {
        ui_textedit *te = edit_target(k);
        if (!te) return;
        switch (id) {
        case ID_UNDO: ui_textedit_undo(te); break;
        case ID_CUT: ui_textedit_cut(te); break;
        case ID_COPY: ui_textedit_copy(te); break;
        case ID_PASTE: ui_textedit_paste(te); break;
        case ID_DELETE: ui_textedit_delete(te); break;
        default: ui_textedit_select_all(te); break;
        }
        repaint(k);
        return;
    }
    post(k->app, EV_COMMAND, k->handle, id);
}

static void ctl_place(kui_win *k, kui_ctl *c, int x, int y, int w, int h)
{
    int top = k->mb ? UI_MENUBAR_H : 0;
    w = K_CLAMP(w, 1, KUI_CANVAS_MAX), h = K_CLAMP(h, 1, KUI_CANVAS_MAX);
    c->r = (gfx_rect){x, y + top, w, h};
    if (c->te) ui_textedit_set_rect(c->te, gfx_rect_inset(c->r, 2));
    if (c->fb && (c->fb->width != w || c->fb->height != h)) { /* a canvas keeps its picture's top left */
        gfx_fb *n = gfx_fb_create_ui(w, h);
        gfx_clear(n, THEME_WINDOW);
        gfx_blit(n, 0, 0, c->fb, (gfx_rect){0, 0, c->fb->width, c->fb->height});
        gfx_fb_destroy(c->fb);
        c->fb = n;
    }
}

/* the client area below the menu bar */
static void client_size(kui_win *k, int *w, int *h)
{
    gfx_rect c = wm_window_client_rect(k->w);
    *w = c.w;
    *h = c.h - (k->mb ? UI_MENUBAR_H : 0);
}

static void layout(kui_win *k, int cw, int ch)
{
    k->cw = cw, k->ch = ch;
    int top = k->mb ? UI_MENUBAR_H : 0;
    if (k->edit) ui_textedit_set_rect(k->edit, (gfx_rect){0, top, cw, ch - top});
    int w = cw, h = ch - top;
    for (int i = 0; i < k->nctls; i++) { /* anchored controls follow the window's edges */
        kui_ctl *c = k->ctls[i];
        if (!c->anchor) continue;
        gfx_rect r = c->r0;
        int dw = w - c->bw, dh = h - c->bh;
        if (c->anchor & ANCHOR_RIGHT) { if (c->anchor & ANCHOR_LEFT) r.w += dw; else r.x += dw; }
        if (c->anchor & ANCHOR_BOTTOM) { if (c->anchor & ANCHOR_TOP) r.h += dh; else r.y += dh; }
        ctl_place(k, c, r.x, r.y, K_MAX(r.w, 4), K_MAX(r.h, 4));
    }
    if (w != k->posted_w || h != k->posted_h) { /* also the first size */
        k->posted_w = w, k->posted_h = h;
        post_ex(k->app, EV_RESIZE, k->handle, 0, w, h, 0);
    }
}

static void paint(wm_window *w, gfx_fb *fb, gfx_rect c, void *user)
{
    kui_win *k = user;
    if (c.w != k->cw || c.h != k->ch) layout(k, c.w, c.h);
    gfx_fill_rect(fb, c, THEME_FACE);
    if (k->mb) ui_menubar_paint(k->mb, fb, c);
    if (k->edit) ui_textedit_paint(k->edit, fb, c.x, c.y, wm_window_is_active(w));
    for (int i = 0; i < k->nctls; i++)
        if (!k->ctls[i]->hidden) ctl_paint(k, k->ctls[i], fb, c.x, c.y, wm_window_is_active(w));
}

/* the key of a shortcut hint ("Ctrl+S", "F5", "Ctrl+F5", "Shift+F5"):
 * keysym and modifiers, or 0 */
static u32 shortcut_key(const char *s, u32 *mods)
{
    *mods = 0;
    for (;;) {
        if (!strncmp(s, "Ctrl+", 5)) *mods |= PLAT_MOD_CTRL, s += 5;
        else if (!strncmp(s, "Shift+", 6)) *mods |= PLAT_MOD_SHIFT, s += 6;
        else break;
    }
    if (s[0] == 'F' && s[1] >= '1' && s[1] <= '9') {
        int n = atoi(s + 1);
        return n >= 1 && n <= 12 ? KSYM_F1 + (u32)(n - 1) : 0;
    }
    if ((*mods & PLAT_MOD_CTRL) && s[0] && !s[1]) return (u32)tolower((unsigned char)s[0]);
    return 0;
}

/* Accelerators from the menu's shortcut hints: Ctrl+letter, F1..F12 with
 * Ctrl/Shift. */
static bool accelerator(kui_win *k, const plat_event *ev)
{
    if (ev->type != PLAT_EV_KEY_DOWN || (ev->mods & (PLAT_MOD_ALTGR | PLAT_MOD_ALT))) return false;
    bool fkey = ev->keysym >= KSYM_F1 && ev->keysym < KSYM_F1 + 12;
    if (!fkey && !(ev->mods & PLAT_MOD_CTRL)) return false;
    for (int m = 0; m < k->nmenus; m++)
        for (int i = 0; i < k->menus[m].nitems; i++) {
            const ui_menu_item *it = &k->menus[m].items[i];
            if (!it->label || !it->shortcut) continue;
            u32 mods, key = shortcut_key(it->shortcut, &mods);
            u32 ks = ev->keysym < 0x80 ? (u32)tolower((int)ev->keysym) : ev->keysym; /* Shift: 'N' */
            if (!key || key != ks || mods != (ev->mods & (PLAT_MOD_CTRL | PLAT_MOD_SHIFT))) continue;
            if (it->id >= ID_UNDO && it->id <= ID_SELECT_ALL) return false; /* the edit control does these */
            if (cmd_enabled(it->id, k)) command(it->id, k);
            return true;
        }
    return false;
}

static bool event(wm_window *w, const plat_event *ev, void *user)
{
    kui_win *k = user;
    (void)w;
    if (k->mb && ui_menubar_event(k->mb, ev)) return true;
    if (accelerator(k, ev)) return true;
    if (k->edit && ui_textedit_event(k->edit, ev)) { repaint(k); return true; }
    return ctl_event(k, ev);
}

static bool on_close(wm_window *w, void *user)
{
    kui_win *k = user;
    (void)w;
    if (k->dialog) { wm_window_activate(k->dialog); return false; }
    post(k->app, EV_CLOSE, k->handle, 0);
    return false; /* the program decides (ui.close) */
}

static void finish_dialog(kui_win *k)
{
    k->dialog = NULL;
    k->dlg_done = true;
    sched_wake_all(&k->dlg_wq);
}

static void on_destroy(wm_window *w, void *user)
{
    kui_win *k = user;
    (void)w;
    if (k->dialog) {
        if (k->dialog_is_file) ui_filedlg_abandon(k->dialog);
        else ui_dialog_abandon(k->dialog);
        finish_dialog(k);
        k->dlg_result = UI_ID_CANCEL;
    }
    if (k->mb) ui_menubar_destroy(k->mb);
    if (k->edit) ui_textedit_destroy(k->edit);
    if (k->own_icon) gfx_fb_destroy(k->own_icon);
    for (int i = 0; i < k->nctls; i++) ctl_free(k->ctls[i]);
    if (k->app) k->app->wins[k->handle] = NULL;
    free(k->spec);
    free(k->dlg_text);
    free(k);
}

/* ---- imports ---------------------------------------------------------------- */
/* ---- the user's language (KST-56) ----
 * Words a program shows -- titles, labels, buttons, check boxes, group
 * boxes, tabs, table headers, menus, message boxes -- by the string table
 * (core/lang.h). Never what users type (fields, text), a list's or table's
 * rows, or a drop-down's items (programs read those back). */
static bool lang_on(void) { return strcmp(k_lang(), "en") != 0; }

static char *tr_owned(char *text) /* takes text, returns the translation (malloc) */
{
    if (!lang_on() || !*text) return text;
    usize cap = strlen(text) * 3 + 256;
    char *out = k_xmalloc(cap);
    k_tr_lines(text, out, cap);
    free(text);
    return out;
}

static void tr_buf(char *buf, usize cap) /* in place */
{
    if (!lang_on() || !*buf) return;
    char *out = k_xmalloc(cap);
    k_tr_lines(buf, out, cap);
    snprintf(buf, cap, "%s", out);
    free(out);
}

/* "Name:120\tGroup": each header's name (the width after ':' stays) */
static char *tr_head(char *head)
{
    if (!lang_on()) return head;
    usize cap = strlen(head) * 3 + 256, k = 0;
    char *out = k_xmalloc(cap);
    out[0] = 0;
    for (const char *p = head; *p;) {
        usize len = strcspn(p, "\t");
        char cell[256], *colon;
        snprintf(cell, sizeof cell, "%.*s", (int)K_MIN(len, sizeof cell - 1), p);
        colon = strrchr(cell, ':');
        const char *width = "";
        if (colon && colon[1] && strspn(colon + 1, "0123456789") == strlen(colon + 1)) width = colon, *colon = 0;
        char w[16];
        snprintf(w, sizeof w, "%s%s", *width ? ":" : "", *width ? width + 1 : "");
        if (k < cap) k += (usize)snprintf(out + k, cap - k, "%s%s%s", k ? "\t" : "", k_tr(cell), w);
        p += len + (p[len] == '\t');
    }
    free(head);
    return out;
}

static bool tr_kind(int kind)
{
    return kind == C_LABEL || kind == C_BUTTON || kind == C_CHECK || kind == C_RADIO || kind == C_GROUP || kind == C_TABS;
}

static int64_t api_window(kld_domain *d, const uint64_t *a)
{
    if (!g_wm) return -ENOSYS;
    char title[256];
    int rc = kld_mem_str(d, (uint32_t)a[0], title, sizeof title);
    if (rc) return rc;
    tr_buf(title, sizeof title);
    kui_app *app = app_of(d, true);
    int slot = -1;
    for (int i = 0; i < KUI_MAX_WINS; i++)
        if (!app->wins[i]) { slot = i; break; }
    if (slot < 0) {
        K_WARN("ui", "'%s' has %d windows open (the most a program may)", kld_domain_name(d), KUI_MAX_WINS);
        return -EMFILE;
    }
    gfx_rect wa = wm_work_area(g_wm);
    int w = (int)K_CLAMP((int32_t)a[1], 60, wa.w), h = (int)K_CLAMP((int32_t)a[2], 30, wa.h);
    static int cascade;
    int off = (cascade++ % 6) * 24;
    kui_win *k = K_NEW(kui_win);
    k->app = app;
    k->handle = slot;
    k->focus = k->capture = -1;
    sched_waitq_init(&k->dlg_wq);
    /* every window shows its program's icon (explorer, notes, browser...) */
    int own = wm_icon_named(kld_domain_name(d));
    wm_window_desc desc = {
        .title = title,
        .rect = {wa.x + K_MAX(0, (wa.w - w) / 2 - 60) + off, wa.y + 40 + off, w, h},
        .style = a[3] & 4 ? WM_STYLE_DESKTOP : a[3] & 8 ? WM_STYLE_FULLSCREEN : WM_STYLE_MAIN, /* UI_DESKTOP, UI_FULLSCREEN */
        .icon = own >= 0 ? wm_icon(own, 16) : wm_icon_logo16(),
        .paint = paint, .event = event, .close = on_close, .destroy = on_destroy, .user = k,
    };
    k->w = wm_window_create(g_wm, &desc);
    if (!k->w) { free(k); return -ENOMEM; }
    if (a[3] & 4) wm_window_set_rect(k->w, wa); /* the desktop: the whole work area */
    k->client_size = a[3] & 1;
    if (k->client_size && !(a[3] & 4)) { /* UI_CLIENT_SIZE: w, h are the client area's size */
        gfx_rect o = wm_window_rect(k->w), in = wm_window_client_rect(k->w);
        o.w = K_MIN(w + (o.w - in.w), wa.w);
        o.h = K_MIN(h + (o.h - in.h), wa.h);
        /* the whole window above the taskbar (a small screen, e.g. 960x540 at 200%) */
        if (o.x + o.w > wa.x + wa.w) o.x = wa.x + wa.w - o.w;
        if (o.y + o.h > wa.y + wa.h) o.y = wa.y + wa.h - o.h;
        o.x = K_MAX(wa.x, o.x), o.y = K_MAX(wa.y, o.y);
        wm_window_set_rect(k->w, o);
    }
    app->wins[slot] = k;
    if (a[3] & 2) wm_window_maximize(k->w); /* UI_MAXIMIZED */
    if (!(a[3] & 4) || wm_window_count(g_wm) == 1) wm_window_activate(k->w);
    repaint(k);
    return slot;
}

static int64_t api_set_title(kld_domain *d, const uint64_t *a)
{
    kui_win *k = win_get(d, a[0]);
    if (!k) return -EBADF;
    char title[256];
    int rc = kld_mem_str(d, (uint32_t)a[1], title, sizeof title);
    if (rc) return rc;
    wm_window_set_title(k->w, title);
    repaint(k);
    return 0;
}

static int64_t api_menu(kld_domain *d, const uint64_t *a)
{
    kui_win *k = win_get(d, a[0]);
    if (!k) return -EBADF;
    char *spec = k_xmalloc(8192);
    int rc = kld_mem_str(d, (uint32_t)a[1], spec, 8192);
    if (rc) { free(spec); return rc; }
    if (lang_on()) {
        char *t = k_xmalloc(16384);
        k_tr_menu(spec, t, 16384);
        free(spec);
        spec = t;
    }
    if (k->mb) ui_menubar_destroy(k->mb);
    k->mb = NULL;
    free(k->spec);
    k->spec = spec;
    k->nmenus = 0;
    int nitems = 0;
    for (char *line = spec; line && *line;) {
        char *next = strchr(line, '\n');
        if (next) *next++ = 0;
        if (line[0] != ' ') {
            if (k->nmenus == (int)K_ARRAY_LEN(k->menus)) break;
            k->menus[k->nmenus++] = (ui_menu){ line, &k->items[nitems], 0 };
        } else if (k->nmenus && nitems < KUI_MAX_ITEMS) {
            while (*line == ' ') line++;
            ui_menu_item *it = &k->items[nitems++];
            if (!strcmp(line, "-")) *it = (ui_menu_item){ NULL, 0, NULL };
            else {
                char *t1 = strchr(line, '\t'), *t2 = t1 ? strchr(t1 + 1, '\t') : NULL;
                if (t1) *t1 = 0;
                if (t2) *t2 = 0;
                *it = (ui_menu_item){ line, t2 ? (int)strtol(t2 + 1, NULL, 0) : 0, t1 && t1[1] ? t1 + 1 : NULL };
            }
            k->menus[k->nmenus - 1].nitems++;
        }
        line = next;
    }
    bool had = k->mb != NULL;
    if (k->nmenus) k->mb = ui_menubar_create(k->w, k->menus, k->nmenus, command, cmd_enabled, k);
    if (k->client_size && had != (k->mb != NULL) && !wm_window_is_maximized(k->w)) { /* keep the requested client area below the menu bar */
        gfx_rect o = wm_window_rect(k->w);
        o.h += k->mb ? UI_MENUBAR_H : -UI_MENUBAR_H;
        wm_window_set_rect(k->w, o);
    }
    for (int i = 0; i < k->nctls; i++) { /* controls stay below the menu bar */
        kui_ctl *c = k->ctls[i];
        ctl_place(k, c, c->r.x, c->r.y - (had ? UI_MENUBAR_H : 0), c->r.w, c->r.h); /* adds the new height */
    }
    k->cw = -1; /* re-layout */
    repaint(k);
    return 0;
}

static int64_t api_enable(kld_domain *d, const uint64_t *a)
{
    kui_win *k = win_get(d, a[0]);
    if (!k) return -EBADF;
    int id = (int)(int32_t)a[1];
    bool on = a[2] != 0;
    int i = 0;
    while (i < k->ndisabled && k->disabled[i] != id) i++;
    if (on && i < k->ndisabled) k->disabled[i] = k->disabled[--k->ndisabled];
    else if (!on && i == k->ndisabled && k->ndisabled < KUI_MAX_ITEMS) k->disabled[k->ndisabled++] = id;
    return 0;
}

/* text_state(win, id, set): a field or text control's state (KST-158):
 * bit 0 modified since loaded / set (set = 0 or 1 sets it, -1 queries),
 * bits 1..7 count changes to the text (KST-234), bits 8..19 the caret's
 * column (1-based), bits 20.. its line (1-based) */
static int64_t api_text_state(kld_domain *d, const uint64_t *a)
{
    kui_win *k = win_get(d, a[0]);
    kui_ctl *c = k ? ctl_find(k, (int)(int32_t)a[1]) : NULL;
    if (!c || !c->te) return -EBADF;
    int set = (int)(int32_t)a[2];
    if (set >= 0) ui_textedit_set_modified(c->te, set != 0);
    int line, col;
    ui_textedit_caret_line_col(c->te, &line, &col);
    line = K_MIN(line + 1, 0x7FF), col = K_MIN(col + 1, 0xFFF);
    return (int64_t)((uint32_t)line << 20 | (uint32_t)col << 8 | ((uint32_t)ui_textedit_generation(c->te) & 0x7F) << 1 |
                     (ui_textedit_modified(c->te) ? 1u : 0u));
}

/* code(win, id, op, text): code assistance in a code control (KST-234):
 * op 1 the error marks, 2 the known words (textedit.h has the formats),
 * 3 insert text at the caret (replacing the selection) */
static int64_t api_code(kld_domain *d, const uint64_t *a)
{
    kui_win *k = win_get(d, a[0]);
    kui_ctl *c = k ? ctl_find(k, (int)(int32_t)a[1]) : NULL;
    if (!c || !c->te || c->kind != C_TEXT) return -EBADF;
    int op = (int)(int32_t)a[2];
    if (op < 1 || op > 3) return -EINVAL;
    usize cap = 8u << 20;
    char *text = k_xmalloc(cap);
    int rc = kld_mem_str(d, (uint32_t)a[3], text, cap);
    if (!rc) {
        if (op == 1) ui_textedit_set_marks(c->te, text);
        else if (op == 2) ui_textedit_set_words(c->te, text);
        else ui_textedit_insert(c->te, text, strlen(text));
        ctl_invalidate(k, c);
    }
    free(text);
    return rc;
}

/* clipboard_set(text, len) / clipboard_get(buf, cap): the clipboard every
 * text field and the shell use (KST-215: copy and paste in web pages).
 * get copies at most cap bytes and returns the whole length. */
static int64_t api_clipboard_set(kld_domain *d, const uint64_t *a)
{
    usize len = (usize)(uint32_t)a[1];
    if (len > (16u << 20)) return -E2BIG;
    char *buf = k_xmalloc(len + 1);
    int rc = kld_mem_read(d, (uint32_t)a[0], buf, len);
    if (!rc) ui_clipboard_set(buf, len);
    free(buf);
    return rc;
}

static int64_t api_clipboard_get(kld_domain *d, const uint64_t *a)
{
    usize n;
    const char *s = ui_clipboard_get(&n);
    usize cap = (usize)(uint32_t)a[1], k = n < cap ? n : cap;
    if (k) {
        int rc = kld_mem_write(d, (uint32_t)a[0], s, k);
        if (rc) return rc;
    }
    return (int64_t)n;
}

/* place(win, id, x, y, w, h): move / resize a control (KST-158) */
static int64_t api_place(kld_domain *d, const uint64_t *a)
{
    kui_win *k = win_get(d, a[0]);
    kui_ctl *c = k ? ctl_find(k, (int)(int32_t)a[1]) : NULL;
    if (!c) return -EBADF;
    int x = (int)(int32_t)a[2], y = (int)(int32_t)a[3], w = (int)(int32_t)a[4], h = (int)(int32_t)a[5];
    if (w <= 0 || h <= 0 || w > KUI_CANVAS_MAX || h > KUI_CANVAS_MAX || x < -KUI_CANVAS_MAX || y < -KUI_CANVAS_MAX ||
        x > KUI_CANVAS_MAX || y > KUI_CANVAS_MAX)
        return -EINVAL;
    ctl_place(k, c, x, y, w, h);
    if (c->anchor) {
        c->r0 = (gfx_rect){x, y, w, h};
        client_size(k, &c->bw, &c->bh);
    }
    repaint(k);
    return 0;
}

/* anchor(win, id, edges): the control keeps its distance to these edges of
 * the window when it is resized: left|right stretches it (KST-158) */
static int64_t api_anchor(kld_domain *d, const uint64_t *a)
{
    kui_win *k = win_get(d, a[0]);
    kui_ctl *c = k ? ctl_find(k, (int)(int32_t)a[1]) : NULL;
    if (!c) return -EBADF;
    int f = (int)(int32_t)a[2] & 15;
    if (f && !(f & (ANCHOR_LEFT | ANCHOR_RIGHT))) f |= ANCHOR_LEFT;
    if (f && !(f & (ANCHOR_TOP | ANCHOR_BOTTOM))) f |= ANCHOR_TOP;
    c->anchor = f == (ANCHOR_LEFT | ANCHOR_TOP) ? 0 : f;
    int top = k->mb ? UI_MENUBAR_H : 0;
    c->r0 = (gfx_rect){c->r.x, c->r.y - top, c->r.w, c->r.h};
    client_size(k, &c->bw, &c->bh);
    if (k->cw >= 0) { /* already laid out: apply for the current size at once */
        int cw = k->cw, ch = k->ch;
        k->cw = -2;
        layout(k, cw, ch);
    }
    repaint(k);
    return 0;
}

/* show(win, id, on): hide or show a control (KST-157) */
/* ui_set_icon(win, name): one of Kestrel's icons by name ("notes",
 * "browser", "folder", ... as in kestrel_iconart.h) */
static int64_t api_set_icon(kld_domain *d, const uint64_t *a)
{
    kui_win *k = win_get(d, a[0]);
    if (!k) return -EBADF;
    char name[64];
    int rc = kld_mem_str(d, (uint32_t)a[1], name, sizeof name);
    if (rc) return rc;
    int id = wm_icon_named(name);
    if (id < 0) return -ENOENT;
    wm_window_set_icon(k->w, wm_icon(id, 16));
    return 0;
}

/* ui_set_icon_pixels(win, rgb): the program's own 16x16 picture, 256
 * colours 0xRRGGBB row by row, UI_PX_CLEAR for transparent pixels */
static int64_t api_set_icon_pixels(kld_domain *d, const uint64_t *a)
{
    kui_win *k = win_get(d, a[0]);
    if (!k) return -EBADF;
    const uint32_t *px = kld_mem_ptr(d, (uint32_t)a[1], 256 * 4);
    if (!px) return -EFAULT;
    gfx_fb *icon = gfx_fb_create(16, 16);
    if (!icon) return -ENOMEM;
    for (int i = 0; i < 256; i++) {
        uint32_t v = px[i];
        icon->pixels[i] = v == UI_PX_CLEAR ? 0 : 0xFF000000u | (v & 0xFFFFFFu);
    }
    wm_window_set_icon(k->w, icon);
    if (k->own_icon) gfx_fb_destroy(k->own_icon);
    k->own_icon = icon;
    return 0;
}

/* ui_readonly(win, id, on): a field or text the user can select and copy
 * from but not change (shown on the window colour, like Windows) */
static int64_t api_readonly(kld_domain *d, const uint64_t *a)
{
    kui_win *k = win_get(d, a[0]);
    kui_ctl *c = k ? ctl_find(k, (int)(int32_t)a[1]) : NULL;
    if (!c) return -EBADF;
    if (!c->te) return -EINVAL;
    ui_textedit_set_readonly(c->te, a[2] != 0);
    ctl_invalidate(k, c);
    return 0;
}

static int64_t api_show(kld_domain *d, const uint64_t *a)
{
    kui_win *k = win_get(d, a[0]);
    kui_ctl *c = k ? ctl_find(k, (int)(int32_t)a[1]) : NULL;
    if (!c) return -EBADF;
    c->hidden = a[2] == 0;
    if (c->hidden && k->focus >= 0 && k->ctls[k->focus] == c) focus_set(k, -1);
    repaint(k);
    return 0;
}

/* ui.focus(win, id): the control gets the keyboard; a field's text is
 * selected (as when Tab reaches it), so typing replaces it */
/* Shut Down on the login screen (KST-238): only while nobody is signed in,
 * when the system's login is all that runs; signed in, Start > Shut Down */
static int64_t api_shutdown(kld_domain *d, const uint64_t *a)
{
    (void)d, (void)a;
    if (!ku_locked()) return -EPERM;
    wm_request_quit(g_wm);
    return 0;
}

static int64_t api_focus(kld_domain *d, const uint64_t *a)
{
    kui_win *k = win_get(d, a[0]);
    kui_ctl *c = k ? ctl_find(k, (int)(int32_t)a[1]) : NULL;
    if (!c) return -EBADF;
    if (c->hidden) return -EINVAL;
    for (int i = 0; i < k->nctls; i++)
        if (k->ctls[i] == c) focus_set(k, i);
    if (c->kind == C_FIELD && c->te) ui_textedit_select_all(c->te); /* passwords are fields too */
    repaint(k);
    return 0;
}

static int64_t api_edit(kld_domain *d, const uint64_t *a)
{
    kui_win *k = win_get(d, a[0]);
    if (!k) return -EBADF;
    if (!k->edit) {
        k->edit = ui_textedit_create(true);
        ui_textedit_set_font(k->edit, GFX_FONT_MONO); /* Courier, like the terminal */
    }
    k->cw = -1;
    repaint(k);
    return 0;
}

static int64_t api_edit_set(kld_domain *d, const uint64_t *a)
{
    kui_win *k = win_get(d, a[0]);
    if (!k || !k->edit) return -EBADF;
    uint64_t len = a[2];
    if (len > KUI_TEXT_MAX) return -EFBIG;
    const char *p = kld_mem_ptr(d, (uint32_t)a[1], (usize)len);
    if (!p && len) return -EFAULT;
    ui_textedit_set_text(k->edit, len ? p : "", (usize)len);
    repaint(k);
    return 0;
}

static int64_t api_edit_get(kld_domain *d, const uint64_t *a)
{
    kui_win *k = win_get(d, a[0]);
    if (!k || !k->edit) return -EBADF;
    usize n;
    const char *t = ui_textedit_text(k->edit, &n);
    uint64_t cap = a[2];
    if (cap > KV_WINDOW_SIZE) return -EINVAL;
    if (cap) {
        char *p = kld_mem_ptr(d, (uint32_t)a[1], (usize)cap);
        if (!p) return -EFAULT;
        memcpy(p, t, n < cap ? n : (usize)cap);
    }
    return (int64_t)n;
}

static int64_t api_edit_modified(kld_domain *d, const uint64_t *a)
{
    kui_win *k = win_get(d, a[0]);
    if (!k || !k->edit) return -EBADF;
    int32_t set = (int32_t)a[1];
    if (set >= 0) ui_textedit_set_modified(k->edit, set != 0);
    return ui_textedit_modified(k->edit);
}

static void msg_done(int result, void *ud)
{
    kui_win *k = ud;
    k->dlg_result = result;
    finish_dialog(k);
}

static void input_done(const char *text, void *ud)
{
    kui_win *k = ud;
    free(k->dlg_text);
    k->dlg_text = text ? k_xstrdup(text) : NULL;
    finish_dialog(k);
}

/* Waits (this task only) until the dialog is answered. */
static void dialog_wait(kui_win *k)
{
    repaint(k);
    while (!k->dlg_done)
        if (sched_wait(&k->dlg_wq, -1) == -EFAULT) return; /* killed: its windows close with it */
}

static int64_t api_msgbox(kld_domain *d, const uint64_t *a)
{
    kui_win *k = win_get(d, a[0]);
    if (!k) return -EBADF;
    if (k->dialog) return -EBUSY;
    char title[128], text[2048];
    int rc = kld_mem_str(d, (uint32_t)a[1], title, sizeof title);
    if (!rc) rc = kld_mem_str(d, (uint32_t)a[2], text, sizeof text);
    if (rc) return rc;
    tr_buf(title, sizeof title), tr_buf(text, sizeof text);
    k->dlg_done = false;
    k->dlg_result = UI_ID_CANCEL;
    k->dialog = ui_msgbox(g_wm, k->w, title, text, a[3] ? UI_MB_YES_NO_CANCEL : UI_MB_OK, msg_done, k);
    dialog_wait(k);
    return k->dlg_result;
}

static int64_t api_inputbox(kld_domain *d, const uint64_t *a)
{
    kui_win *k = win_get(d, a[0]);
    if (!k) return -EBADF;
    if (k->dialog) return -EBUSY;
    char title[128], prompt[512], initial[1024];
    int rc = kld_mem_str(d, (uint32_t)a[1], title, sizeof title);
    if (!rc) rc = kld_mem_str(d, (uint32_t)a[2], prompt, sizeof prompt);
    if (!rc) rc = kld_mem_str(d, (uint32_t)a[3], initial, sizeof initial);
    if (rc) return rc;
    tr_buf(title, sizeof title), tr_buf(prompt, sizeof prompt);
    uint64_t cap = a[5];
    if (!cap || cap > 65536) return -EINVAL;
    if (!kld_mem_ptr(d, (uint32_t)a[4], (usize)cap)) return -EFAULT;
    k->dlg_done = false;
    free(k->dlg_text);
    k->dlg_text = NULL;
    k->dialog = ui_inputbox(g_wm, k->w, title, prompt, initial, input_done, k);
    dialog_wait(k);
    /* the window may have gone meanwhile only with the program: k is valid */
    if (!k->dlg_text) return -1;
    char *out = kld_mem_ptr(d, (uint32_t)a[4], (usize)cap);
    if (!out) return -EFAULT;
    usize n = strlen(k->dlg_text);
    if (n >= cap) n = (usize)cap - 1;
    memcpy(out, k->dlg_text, n);
    out[n] = 0;
    return (int64_t)n;
}

/* filedlg(win, mode, title, dir, name, filter, out, cap) -> length of the
 * chosen path, -1 cancelled (KST-156). The dialog lists folders with the
 * program's own permissions. */
static long long fd_list(void *ud, const char *dir, char **out)
{
    kui_win *k = ud;
    return kld_fs_list(k->app->d, dir, out);
}

static int64_t api_filedlg(kld_domain *d, const uint64_t *a)
{
    kui_win *k = win_get(d, a[0]);
    if (!k) return -EBADF;
    if (k->dialog) return -EBUSY;
    int mode = (int)(int32_t)a[1];
    if (mode < UI_FD_OPEN || mode > UI_FD_FOLDER) return -EINVAL;
    char title[128], dir[1024], name[512], filter[128];
    int rc = kld_mem_str(d, (uint32_t)a[2], title, sizeof title);
    if (!rc) rc = a[3] ? kld_mem_str(d, (uint32_t)a[3], dir, sizeof dir) : (dir[0] = 0, 0);
    if (!rc) rc = a[4] ? kld_mem_str(d, (uint32_t)a[4], name, sizeof name) : (name[0] = 0, 0);
    if (!rc) rc = a[5] ? kld_mem_str(d, (uint32_t)a[5], filter, sizeof filter) : (filter[0] = 0, 0);
    if (rc) return rc;
    tr_buf(title, sizeof title);
    uint64_t cap = a[7];
    if (!cap || cap > 65536 || !kld_mem_ptr(d, (uint32_t)a[6], (usize)cap)) return -EFAULT;
    char start[1100];
    if (dir[0] == '/') snprintf(start, sizeof start, "%s", dir);
    else if (dir[0] == '~' && (dir[1] == 0 || dir[1] == '/')) { /* the user's folder */
        char home[64 + 1];
        if (!k_path_from_host(k_path(KP_HOME), home, sizeof home)) snprintf(home, sizeof home, "/");
        snprintf(start, sizeof start, "%s%.1000s", home, dir + 1);
    } else {
        const char *cwd = kld_domain_cwd(d);
        snprintf(start, sizeof start, "%s%s%s", cwd, dir[0] && strcmp(cwd, "/") ? "/" : "", dir);
    }
    k->dlg_done = false;
    free(k->dlg_text);
    k->dlg_text = NULL;
    k->dialog_is_file = true;
    k->dialog = ui_filedlg(g_wm, k->w, mode, title, start, name, filter, fd_list, input_done, k);
    dialog_wait(k);
    k->dialog_is_file = false;
    if (!k->dlg_text) return -1;
    char *out = kld_mem_ptr(d, (uint32_t)a[6], (usize)cap);
    if (!out) return -EFAULT;
    usize n = strlen(k->dlg_text);
    if (n >= cap) return -ENAMETOOLONG;
    memcpy(out, k->dlg_text, n + 1);
    return (int64_t)n;
}

static int64_t api_wait(kld_domain *d, const uint64_t *a)
{
    int32_t *ev = kld_mem_ptr(d, (uint32_t)a[0], 12);
    if (!ev) return -EFAULT;
    kui_app *app = app_of(d, true);
    int timeout = (int)(int32_t)a[1];
    if (!app->qn && timeout != 0) sched_wait(&app->wq, timeout < 0 ? -1 : timeout);
    while (!app->qn && timeout < 0)
        if (sched_wait(&app->wq, -1) == -EFAULT) return -EFAULT; /* killed */
    if (!app->qn) return 0;
    int32_t v[3] = { app->q[app->qh].type, app->q[app->qh].win, app->q[app->qh].id };
    app->qh = (app->qh + 1) % KUI_QUEUE;
    app->qn--;
    taken(app);
    memcpy(ev, v, sizeof v);
    return 1;
}

/* ---- controls: imports ------------------------------------------------------ */
static int64_t api_control(kld_domain *d, const uint64_t *a)
{
    kui_win *k = win_get(d, a[0]);
    if (!k) return -EBADF;
    int kind = (int)(int32_t)a[1], x = (int)(int32_t)a[2], y = (int)(int32_t)a[3];
    int w = (int)(int32_t)a[4], h = (int)(int32_t)a[5], id = (int)(int32_t)a[7];
    bool code = kind == UI_KIND_CODE, password = kind == UI_KIND_PASSWORD, table = kind == UI_KIND_TABLE;
    if (code) kind = C_TEXT; /* a text control in code mode (KST-31) */
    if (password) kind = C_FIELD;
    if (table) kind = C_LIST;
    if (kind < C_LABEL || (kind >= C_KIND_END && kind < C_GROUP) || kind >= UI_KIND_TABLE) return -EINVAL;
    if (w <= 0 || h <= 0 || w > KUI_CANVAS_MAX || h > KUI_CANVAS_MAX || x < -KUI_CANVAS_MAX || y < -KUI_CANVAS_MAX ||
        x > KUI_CANVAS_MAX || y > KUI_CANVAS_MAX)
        return -EINVAL;
    if (ctl_find(k, id)) return -EEXIST;
    if (k->nctls == KUI_MAX_CTLS) return -EMFILE;
    char *text = k_xmalloc(65536);
    int rc = a[6] ? kld_mem_str(d, (uint32_t)a[6], text, 65536) : (text[0] = 0, 0);
    if (rc) { free(text); return rc; }
    kui_ctl *c = K_NEW(kui_ctl);
    c->kind = kind, c->id = id, c->value = kind == C_LIST || kind == C_COMBO ? -1 : 0;
    c->drag = -1, c->table = table;
    if (kind == C_FIELD || kind == C_TEXT) {
        c->te = ui_textedit_create(kind == C_TEXT);
        if (kind == C_TEXT) ui_textedit_set_font(c->te, GFX_FONT_MONO);
        if (code) ui_textedit_set_code(c->te, true);
        if (password) ui_textedit_set_password(c->te, true);
        ui_textedit_set_text(c->te, text, strlen(text));
        free(text);
    } else {
        if (tr_kind(kind)) text = tr_owned(text);
        c->text = k_xrealloc(text, strlen(text) + 1);
    }
    if (table) { /* the first line: the column headers */
        char *nl = strchr(c->text, '\n');
        c->head = k_xmalloc(strlen(c->text) + 1);
        snprintf(c->head, strlen(c->text) + 1, "%.*s", nl ? (int)(nl - c->text) : (int)strlen(c->text), c->text);
        memmove(c->text, nl ? nl + 1 : c->text + strlen(c->text), strlen(nl ? nl + 1 : "") + 1);
        c->head = tr_head(c->head);
    }
    if (kind == C_SLIDER) { int mn, mx, t; slider_range(c, &mn, &mx, &t); c->value = mn; }
    if (kind == C_COMBO && text_lines(c->text)) c->value = 0;
    if (kind == C_CANVAS) {
        c->fb = gfx_fb_create_ui(w, h);
        gfx_clear(c->fb, THEME_WINDOW);
    }
    if (kind == C_RADIO) {
        bool follows = k->nctls && k->ctls[k->nctls - 1]->kind == C_RADIO;
        c->group = follows ? k->ctls[k->nctls - 1]->group : ++k->radio_group;
        if (!follows) c->value = 1; /* the first of a group starts selected */
    }
    ctl_place(k, c, x, y, w, h);
    k->ctls[k->nctls++] = c;
    if (k->focus < 0 && ctl_focusable(k, c)) k->focus = k->nctls - 1;
    repaint(k);
    return 0;
}

static int64_t api_set_text(kld_domain *d, const uint64_t *a)
{
    kui_win *k = win_get(d, a[0]);
    kui_ctl *c = k ? ctl_find(k, (int)(int32_t)a[1]) : NULL;
    if (!c) return -EBADF;
    if (c->kind == C_CANVAS) return -EINVAL;
    usize cap = c->te ? KUI_TEXT_MAX : 1u << 20;
    char *text = k_xmalloc(cap);
    int rc = kld_mem_str(d, (uint32_t)a[2], text, cap);
    if (rc) { free(text); return rc; }
    if (c->te) {
        ui_textedit_set_text(c->te, text, strlen(text));
        free(text);
    } else {
        free(c->text);
        if (tr_kind(c->kind)) text = tr_owned(text);
        c->text = k_xrealloc(text, strlen(text) + 1);
        if (c->table) { /* first line: headers */
            char *nl = strchr(c->text, '\n');
            free(c->head);
            usize hl = nl ? (usize)(nl - c->text) : strlen(c->text);
            c->head = k_xmalloc(hl + 1);
            memcpy(c->head, c->text, hl);
            c->head[hl] = 0;
            memmove(c->text, nl ? nl + 1 : c->text + hl, strlen(nl ? nl + 1 : "") + 1);
            c->head = tr_head(c->head);
        }
        if (g_drop.c == c) drop_close(false);
        if (c->kind == C_COMBO || c->kind == C_TABS) {
            int n = text_lines(c->text);
            if (c->value >= n) c->value = n ? n - 1 : -1;
            if (c->value < 0 && n) c->value = 0;
        }
        if (c->kind == C_SLIDER) { int mn, mx, t; slider_range(c, &mn, &mx, &t); c->value = K_CLAMP(c->value, mn, mx); }
        if (c->kind == C_LIST) {
            if (c->value >= list_count(c)) c->value = -1;
            list_scroll_to(c);
        }
    }
    ctl_invalidate(k, c);
    return 0;
}

/* tr(text, out, cap): text in the user's language (KST-56), for what a
 * program draws itself; returns the length (out gets at most cap bytes) */
static int64_t api_tr(kld_domain *d, const uint64_t *a)
{
    char text[1024], buf[4096];
    int rc = kld_mem_str(d, (uint32_t)a[0], text, sizeof text);
    if (rc) return rc;
    k_tr_lines(text, buf, sizeof buf);
    usize n = strlen(buf), cap = (usize)a[2];
    if (!cap) return (int64_t)n;
    char *out = kld_mem_ptr(d, (uint32_t)a[1], cap);
    if (!out) return -EFAULT;
    usize m = n < cap - 1 ? n : cap - 1;
    memcpy(out, buf, m);
    out[m] = 0;
    return (int64_t)n;
}

static int64_t api_get_text(kld_domain *d, const uint64_t *a)
{
    kui_win *k = win_get(d, a[0]);
    kui_ctl *c = k ? ctl_find(k, (int)(int32_t)a[1]) : NULL;
    if (!c) return -EBADF;
    usize n;
    const char *t;
    if (c->te) t = ui_textedit_text(c->te, &n);
    else if (c->kind == C_LIST) t = c->value >= 0 ? list_item(c, c->value, &n) : (n = 0, "");
    else if (c->kind == C_COMBO || c->kind == C_TABS) t = c->value >= 0 ? text_line(c->text, c->value, &n) : (n = 0, "");
    else t = c->text ? c->text : "", n = strlen(t);
    uint64_t cap = a[3];
    if (cap > KV_WINDOW_SIZE) return -EINVAL;
    if (cap) {
        char *p = kld_mem_ptr(d, (uint32_t)a[2], (usize)cap);
        if (!p) return -EFAULT;
        usize m = n < cap - 1 ? n : (usize)cap - 1;
        memcpy(p, t, m);
        p[m] = 0;
    }
    return (int64_t)n;
}

static int64_t api_set_value(kld_domain *d, const uint64_t *a)
{
    kui_win *k = win_get(d, a[0]);
    kui_ctl *c = k ? ctl_find(k, (int)(int32_t)a[1]) : NULL;
    if (!c) return -EBADF;
    int v = (int)(int32_t)a[2];
    if (c->kind == C_RADIO) { if (v) radio_pick(k, c); else c->value = 0; }
    else if (c->kind == C_LIST) { c->value = v < 0 || v >= list_count(c) ? -1 : v; list_scroll_to(c); }
    else if (c->kind == C_CHECK) c->value = v != 0;
    else if (c->kind == C_BUTTON) { /* 1: the default button (Enter) */
        if (v) for (int i = 0; i < k->nctls; i++) if (k->ctls[i]->kind == C_BUTTON && k->ctls[i]->dflt) { k->ctls[i]->dflt = false; ctl_invalidate(k, k->ctls[i]); }
        c->dflt = v != 0;
    }
    else if (c->kind == C_TABS || c->kind == C_COMBO) { int n = text_lines(c->text); c->value = v < 0 || v >= n ? (c->kind == C_COMBO ? -1 : 0) : v; }
    else if (c->kind == C_SLIDER) { int mn, mx, t; slider_range(c, &mn, &mx, &t); c->value = K_CLAMP(v, mn, mx); }
    else if (c->kind == C_PROGRESS) c->value = K_CLAMP(v, 0, 100);
    else if (c->kind == C_CANVAS) { /* flags: 1 every key, Tab too (a terminal); 2 modifiers on clicks; focused */
        c->value = v & 3;
        for (int i = 0; i < k->nctls; i++)
            if (k->ctls[i] == c) focus_set(k, i);
    }
    else if (c->kind == C_TEXT) { /* go to line v (1-based) and focus it */
        ui_textedit_goto_line(c->te, v);
        for (int i = 0; i < k->nctls; i++)
            if (k->ctls[i] == c) focus_set(k, i);
    }
    else return -EINVAL;
    ctl_invalidate(k, c);
    return 0;
}

static int64_t api_get_value(kld_domain *d, const uint64_t *a)
{
    kui_win *k = win_get(d, a[0]);
    kui_ctl *c = k ? ctl_find(k, (int)(int32_t)a[1]) : NULL;
    if (!c) return -EBADF;
    if (c->kind == C_TEXT) { /* the caret's line, 1-based */
        int line, col;
        ui_textedit_caret_line_col(c->te, &line, &col);
        return line + 1;
    }
    return c->value;
}

static kui_ctl *canvas_get(kld_domain *d, const uint64_t *a, kui_win **kp)
{
    kui_win *k = win_get(d, a[0]);
    kui_ctl *c = k ? ctl_find(k, (int)(int32_t)a[1]) : NULL;
    *kp = k;
    return c && c->kind == C_CANVAS ? c : NULL;
}

static gfx_color rgb(uint64_t v) { return 0xFF000000u | ((u32)v & 0xFFFFFFu); }

static int64_t api_fill(kld_domain *d, const uint64_t *a)
{
    kui_win *k;
    kui_ctl *c = canvas_get(d, a, &k);
    if (!c) return -EBADF;
    gfx_fill_rect(c->fb, (gfx_rect){(int32_t)a[2], (int32_t)a[3], (int32_t)a[4], (int32_t)a[5]}, rgb(a[6]));
    ctl_invalidate(k, c);
    return 0;
}

static int64_t api_line(kld_domain *d, const uint64_t *a)
{
    kui_win *k;
    kui_ctl *c = canvas_get(d, a, &k);
    if (!c) return -EBADF;
    int x0 = (int32_t)a[2], y0 = (int32_t)a[3], x1 = (int32_t)a[4], y1 = (int32_t)a[5];
    /* clamp far-away ends so the loop stays short */
    x0 = K_CLAMP(x0, -KUI_CANVAS_MAX, 2 * KUI_CANVAS_MAX), x1 = K_CLAMP(x1, -KUI_CANVAS_MAX, 2 * KUI_CANVAS_MAX);
    y0 = K_CLAMP(y0, -KUI_CANVAS_MAX, 2 * KUI_CANVAS_MAX), y1 = K_CLAMP(y1, -KUI_CANVAS_MAX, 2 * KUI_CANVAS_MAX);
    gfx_line(c->fb, x0, y0, x1, y1, rgb(a[6])); /* one screen pixel thin */
    ctl_invalidate(k, c);
    return 0;
}

static int64_t api_text_at(kld_domain *d, const uint64_t *a)
{
    kui_win *k;
    kui_ctl *c = canvas_get(d, a, &k);
    if (!c) return -EBADF;
    char text[1024];
    int rc = kld_mem_str(d, (uint32_t)a[4], text, sizeof text);
    if (rc) return rc;
    int w = gfx_draw_text(c->fb, gfx_font_get(GFX_FONT_REGULAR), (int32_t)a[2], (int32_t)a[3], text, rgb(a[5]));
    ctl_invalidate(k, c);
    return w - (int32_t)a[2]; /* the width, as documented */
}

/* text_font(win, id, x, y, text, color, font): 0 regular, 1 bold, 2 mono
 * (KST-162); returns the width */
static const gfx_font *ui_font(int64_t f)
{
    return gfx_font_get(f == 1 ? GFX_FONT_BOLD : f == 2 ? GFX_FONT_MONO : GFX_FONT_REGULAR);
}

static int64_t api_text_font(kld_domain *d, const uint64_t *a)
{
    kui_win *k;
    kui_ctl *c = canvas_get(d, a, &k);
    if (!c) return -EBADF;
    char text[1024];
    int rc = kld_mem_str(d, (uint32_t)a[4], text, sizeof text);
    if (rc) return rc;
    int x = (int32_t)a[2];
    int end = gfx_draw_text(c->fb, ui_font((int32_t)a[6]), x, (int32_t)a[3], text, rgb(a[5]));
    ctl_invalidate(k, c);
    return end - x;
}

/* font_size(font): line height << 16 | the width of "M" */
static int64_t api_font_size(kld_domain *d, const uint64_t *a)
{
    (void)d;
    const gfx_font *f = ui_font((int32_t)a[0]);
    return (int64_t)gfx_font_height(f) << 16 | gfx_text_width(f, "M");
}

/* pixels(win, id, x, y, w, h, data): w*h 0xRRGGBB values, row by row */
static int64_t api_pixels(kld_domain *d, const uint64_t *a)
{
    kui_win *k;
    kui_ctl *c = canvas_get(d, a, &k);
    if (!c) return -EBADF;
    int x = (int32_t)a[2], y = (int32_t)a[3], w = (int32_t)a[4], h = (int32_t)a[5];
    if (w <= 0 || h <= 0 || w > KUI_CANVAS_MAX || h > KUI_CANVAS_MAX) return -EINVAL;
    const u32 *px = kld_mem_ptr(d, (uint32_t)a[6], (usize)w * (usize)h * 4);
    if (!px) return -EFAULT;
    /* the picture as it is; with UI scaling icons keep their exact pixels
     * (whole-number enlargement) and big pictures fill their place (gfx_blit) */
    gfx_fb *pic = gfx_fb_create(w, h);
    for (usize i = 0; i < (usize)w * (usize)h; i++) {
        u32 v;
        memcpy(&v, px + i, 4);
        pic->pixels[i] = v == UI_PX_CLEAR ? 0 : 0xFF000000u | (v & 0xFFFFFFu); /* transparent (icons) */
    }
    gfx_blit_blend(c->fb, x, y, pic, gfx_fb_bounds(pic));
    gfx_fb_destroy(pic);
    ctl_invalidate(k, c);
    return 0;
}

/* A GPU frame (kestrel.gpu, KST-230) into canvas id of window win: w x h
 * RGBA bytes, the bottom row first (as GL reads them). tmp: a w x h picture
 * the caller keeps between frames. */
int kui_canvas_frame(kld_domain *d, int win, int id, const u8 *rgba, int w, int h, gfx_fb **tmp)
{
    kui_win *k;
    uint64_t a[2] = {(uint64_t)(int64_t)win, (uint64_t)(int64_t)id};
    kui_ctl *c = canvas_get(d, a, &k);
    if (!c) return -EBADF;
    if (!*tmp || (*tmp)->width != w || (*tmp)->height != h) {
        if (*tmp) gfx_fb_destroy(*tmp);
        *tmp = gfx_fb_create(w, h);
    }
    gfx_fb *pic = *tmp;
    for (int y = 0; y < h; y++) {
        const u8 *src = rgba + (usize)(h - 1 - y) * (usize)w * 4;
        u32 *dst = pic->pixels + (usize)y * (usize)pic->stride;
        for (int x = 0; x < w; x++, src += 4)
            dst[x] = 0xFF000000u | (u32)src[0] << 16 | (u32)src[1] << 8 | src[2];
    }
    gfx_blit(c->fb, 0, 0, pic, gfx_fb_bounds(pic));
    ctl_invalidate(k, c);
    return 0;
}

/* next(ev[6], timeout): like wait, with x, y and extra */
static int64_t api_next(kld_domain *d, const uint64_t *a)
{
    int32_t *ev = kld_mem_ptr(d, (uint32_t)a[0], 24);
    if (!ev) return -EFAULT;
    kui_app *app = app_of(d, true);
    int timeout = (int)(int32_t)a[1];
    if (!app->qn && timeout != 0) sched_wait(&app->wq, timeout < 0 ? -1 : timeout);
    while (!app->qn && timeout < 0)
        if (sched_wait(&app->wq, -1) == -EFAULT) return -EFAULT; /* killed */
    if (!app->qn) return 0;
    int32_t v[6] = { app->q[app->qh].type, app->q[app->qh].win, app->q[app->qh].id,
                     app->q[app->qh].x, app->q[app->qh].y, app->q[app->qh].extra };
    app->qh = (app->qh + 1) % KUI_QUEUE;
    app->qn--;
    taken(app);
    memcpy(ev, v, sizeof v);
    return 1;
}

/* ui_event_fd(): a descriptor that is readable while events wait, for a
 * main loop that waits on descriptors (GLib: WebKit, GTK). The program
 * still takes the events with ui_next(ev, 0). */
static int64_t api_event_fd(kld_domain *d, const uint64_t *a)
{
    (void)a;
    kui_app *app = app_of(d, true);
    if (!app->evp) {
        app->evp = kld_pipe_create();
        app->evw = kld_stream_pipe_end(app->evp, true);
        if (app->qn) kld_stream_write(app->evw, "e", 1);
    }
    return kld_file_add(d, kld_stream_pipe_end(app->evp, false));
}

static int64_t api_close(kld_domain *d, const uint64_t *a)
{
    kui_win *k = win_get(d, a[0]);
    if (!k) return -EBADF;
    wm_window_destroy(k->w); /* on_destroy frees k */
    if (g_wake) sched_wake_all(g_wake);
    return 0;
}

static const krt_api g_ui_api[] = {
    { "kestrel.ui", "window",        "i:piii",   KLD_CAP_UI, api_window },
    { "kestrel.ui", "set_title",     "i:ip",     KLD_CAP_UI, api_set_title },
    { "kestrel.ui", "menu",          "i:ip",     KLD_CAP_UI, api_menu },
    { "kestrel.ui", "enable",        "i:iii",    KLD_CAP_UI, api_enable },
    { "kestrel.ui", "edit",          "i:i",      KLD_CAP_UI, api_edit },
    { "kestrel.ui", "edit_set",      "i:ipi",    KLD_CAP_UI, api_edit_set },
    { "kestrel.ui", "edit_get",      "i:ipi",    KLD_CAP_UI, api_edit_get },
    { "kestrel.ui", "edit_modified", "i:ii",     KLD_CAP_UI, api_edit_modified },
    { "kestrel.ui", "msgbox",        "i:ippi",   KLD_CAP_UI, api_msgbox },
    { "kestrel.ui", "show",          "i:iii",    KLD_CAP_UI, api_show },
    { "kestrel.ui", "focus",         "i:ii",     KLD_CAP_UI, api_focus },
    { "kestrel.ui", "set_icon",      "i:ip",     KLD_CAP_UI, api_set_icon },
    { "kestrel.ui", "set_icon_pixels", "i:ip",   KLD_CAP_UI, api_set_icon_pixels },
    { "kestrel.ui", "readonly",      "i:iii",    KLD_CAP_UI, api_readonly },
    { "kestrel.ui", "place",         "i:iiiiii", KLD_CAP_UI, api_place },
    { "kestrel.ui", "anchor",        "i:iii",    KLD_CAP_UI, api_anchor },
    { "kestrel.ui", "text_state",    "i:iii",    KLD_CAP_UI, api_text_state },
    { "kestrel.ui", "code",          "i:iiii",   KLD_CAP_UI, api_code },
    { "kestrel.ui", "clipboard_set", "i:ii",     KLD_CAP_UI, api_clipboard_set },
    { "kestrel.ui", "clipboard_get", "i:ii",     KLD_CAP_UI, api_clipboard_get },
    { "kestrel.ui", "text_font",     "i:iiiipii", KLD_CAP_UI, api_text_font },
    { "kestrel.ui", "font_size",     "i:i",      KLD_CAP_UI, api_font_size },
    { "kestrel.ui", "filedlg",       "i:iipppppi", KLD_CAP_UI, api_filedlg },
    { "kestrel.ui", "inputbox",      "i:ipppip", KLD_CAP_UI, api_inputbox },
    { "kestrel.ui", "wait",          "i:pi",     KLD_CAP_UI, api_wait },
    { "kestrel.ui", "close",         "i:i",      KLD_CAP_UI, api_close },
    { "kestrel.ui", "control",       "i:iiiiiipi", KLD_CAP_UI, api_control },
    { "kestrel.ui", "set_text",      "i:iip",    KLD_CAP_UI, api_set_text },
    { "kestrel.ui", "get_text",      "i:iipi",   KLD_CAP_UI, api_get_text },
    { "kestrel.ui", "tr",            "i:ppi",    KLD_CAP_UI, api_tr },
    { "kestrel.ui", "set_value",     "i:iii",    KLD_CAP_UI, api_set_value },
    { "kestrel.ui", "get_value",     "i:ii",     KLD_CAP_UI, api_get_value },
    { "kestrel.ui", "fill",          "i:iiiiiii", KLD_CAP_UI, api_fill },
    { "kestrel.ui", "line",          "i:iiiiiii", KLD_CAP_UI, api_line },
    { "kestrel.ui", "text_at",       "i:iiiipi", KLD_CAP_UI, api_text_at },
    { "kestrel.ui", "pixels",        "i:iiiiiip", KLD_CAP_UI, api_pixels },
    { "kestrel.ui", "next",          "i:pi",     KLD_CAP_UI, api_next },
    { "kestrel.ui", "event_fd",      "i:",       KLD_CAP_UI, api_event_fd },
    { "kestrel.ui", "shutdown",      "i:",       KLD_CAP_UI, api_shutdown },
};

/* The program has ended: its windows (and open dialogs) go. */
/* ---- the crash report (KST-50, Dr. Watson) -------------------------------------
 * A program with windows that ends by a fault or a trap: the user is told
 * (its windows would otherwise just vanish) and a report is written to
 * /system/logs/crashes for whoever fixes it. The rest of the system goes on. */
static void crash_report(kld_domain *d, const char *title)
{
    char why[400], dir[600], path[720], when[32], stamp[32];
    if (kld_domain_state(d) == KLD_TRAPPED) snprintf(why, sizeof why, "it stopped itself (abort or a failed check, exit code %d)", kld_domain_exit_code(d));
    else kld_domain_fault_describe(d, why, sizeof why);
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    strftime(when, sizeof when, "%Y-%m-%d %H:%M:%S", &tm);
    strftime(stamp, sizeof stamp, "%Y%m%d-%H%M%S", &tm);
    snprintf(dir, sizeof dir, "%s/crashes", k_path(KP_LOGS));
    mkdir(dir, 0755);
    snprintf(path, sizeof path, "%s/%.64s-%s.txt", dir, kld_domain_name(d), stamp);
    FILE *f = fopen(path, "w");
    if (f) {
        fprintf(f, "Kestrel crash report\n\nProgram: %s\nWindow:  %s\nTime:    %s\nEnded:   %s\n", kld_domain_name(d), title, when, why);
        fprintf(f, "\nThe stack lists code offsets: build the program with a map (kestrel-iso --map, or kcc's\n"
                   "prog.map) to turn them into function names.\n");
        fclose(f);
    }
    char kpath[720], text[1600];
    if (!k_path_from_host(path, kpath, sizeof kpath)) snprintf(kpath, sizeof kpath, "%s", path);
    snprintf(text, sizeof text,
             "%s has encountered a problem and needs to close.\n\n"
             "Your other programs keep running. If you were working on something, the work since it was last saved is lost.\n\n"
             "What happened: %.400s\n\nA report was saved as %.700s.",
             kld_domain_name(d), why, kpath);
    K_WARN("ui", "crash report for '%s': %s", kld_domain_name(d), kpath);
    ui_msgbox(g_wm, NULL, kld_domain_name(d), text, UI_MB_OK, NULL, NULL);
}

static void domain_ended(kld_domain *d)
{
    for (kui_app **pp = &g_apps; *pp; pp = &(*pp)->next) {
        kui_app *a = *pp;
        if (a->d != d) continue;
        if (kld_domain_crashed(d))
            for (int i = 0; i < KUI_MAX_WINS; i++)
                if (a->wins[i]) { crash_report(d, wm_window_title(a->wins[i]->w)); break; }
        for (int i = 0; i < KUI_MAX_WINS; i++)
            if (a->wins[i]) {
                a->wins[i]->app = NULL;
                wm_window_destroy(a->wins[i]->w);
                a->wins[i] = NULL;
            }
        *pp = a->next;
        if (a->evw) kld_stream_unref(a->evw);
        if (a->evp) kld_pipe_unref(a->evp);
        free(a);
        if (g_wake) sched_wake_all(g_wake);
        return;
    }
}

/* ---- permission requests (KST-155) --------------------------------------------
 * The loader asks when a program uses something it has no permission for;
 * the program's task waits for the answer, one question at a time. The
 * dialog belongs to the system: programs cannot send it input. */
static struct { bool busy, done; int result; sched_waitq wq; } g_ask;

static void ask_done(int result, void *ud)
{
    (void)ud;
    g_ask.result = result;
    g_ask.done = true;
    sched_wake_all(&g_ask.wq);
}

static int ask_permission(const char *title, const char *text)
{
    if (!g_wm) return 0;
    while (g_ask.busy)
        if (sched_wait(&g_ask.wq, -1) == -EFAULT) return 0;
    g_ask.busy = true;
    g_ask.done = false;
    g_ask.result = UI_ID_DENY;
    ui_msgbox(g_wm, NULL, title, text, UI_MB_ALLOW_DENY, ask_done, NULL);
    if (g_wake) sched_wake_all(g_wake);
    while (!g_ask.done)
        if (sched_wait(&g_ask.wq, -1) == -EFAULT) break; /* killed while asking: the dialog answers nobody */
    g_ask.busy = false;
    sched_wake_all(&g_ask.wq);
    return g_ask.done && g_ask.result == UI_ID_ALLOW;
}

void kui_init(wm *m, sched_waitq *wake)
{
    sched_waitq_init(&g_ask.wq);
    kld_set_permission_asker(ask_permission);
    static bool registered;
    g_wm = m;
    g_wake = wake;
    if (!registered) {
        registered = true;
        kld_api_register(g_ui_api, K_ARRAY_LEN(g_ui_api));
        kld_on_domain_end(domain_ended);
    }
}
