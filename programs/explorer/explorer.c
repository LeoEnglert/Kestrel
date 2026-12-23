/* explorer: the file manager (KST-163). Browse folders, open files with the
 * program that fits (Notes, IDE, Image Viewer, the program itself for .kxe),
 * open a folder as an IDE project, and create, rename, delete, cut, copy
 * and paste files and whole folders.
 *
 *   explorer [FOLDER]
 *
 * Mouse: click selects, Ctrl+click adds, Shift+click selects a range,
 * double-click opens, a click on a column heading sorts. Keys: arrows,
 * Home/End, PageUp/PageDown, Enter opens, Backspace goes up, Del deletes,
 * F2 renames, F5 refreshes, a letter jumps to the next name starting with it.
 */
#include <kestrel.h>
#include <ui.h>
#include <cmd.h>
#include <icons.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

enum {
    CMD_OPEN = 1, CMD_OPEN_IDE, CMD_NEW_FOLDER, CMD_NEW_FILE, CMD_RENAME, CMD_DELETE, CMD_EXIT,
    CMD_CUT, CMD_COPY, CMD_PASTE, CMD_SELECT_ALL, CMD_UP, CMD_BACK, CMD_REFRESH, CMD_TERMINAL,
    CMD_HOME, CMD_PROJECTS, CMD_ROOT, CMD_ABOUT, CMD_PROPERTIES,
    ID_BACK = 100, ID_UP, ID_ADDR, ID_GO, ID_PLACES, ID_VIEW, ID_STATUS, ID_IDE,
};

static const char MENU[] =
    "&File\n"
    "  &Open\t\t1\n"
    "  Open as &IDE project\t\t2\n"
    "  Open &Terminal here\t\t15\n"
    "  -\n"
    "  New &Folder\tCtrl+Shift+N\t3\n"
    "  &New Text File\tCtrl+N\t4\n"
    "  -\n"
    "  &Rename\tF2\t5\n"
    "  &Delete\t\t6\n"
    "  -\n"
    "  P&roperties\tAlt+Enter\t20\n"
    "  -\n"
    "  &Close\t\t7\n"
    "&Edit\n"
    "  Cu&t\tCtrl+X\t8\n"
    "  &Copy\tCtrl+C\t9\n"
    "  &Paste\tCtrl+V\t10\n"
    "  -\n"
    "  Select &All\tCtrl+A\t11\n"
    "&View\n"
    "  &Refresh\tF5\t14\n"
    "&Go\n"
    "  &Back\t\t13\n"
    "  &Up one level\t\t12\n"
    "  -\n"
    "  &Home\t\t16\n"
    "  &Projects\t\t17\n"
    "  &Computer\t\t18\n"
    "&Help\n"
    "  &About Explorer\t\t19\n";

/* ---- layout ---- */
static int g_win, W = 780, H = 480;
#define TOOL_H 30
#define STATUS_H 20
#define PLACES_W 140
#define ROW_H 18
#define HEAD_H 20
static int view_w(void) { return W - PLACES_W - 8; }
static int view_h(void) { return H - TOOL_H - STATUS_H - 4; }
static int rows_visible(void) { int r = (view_h() - HEAD_H) / ROW_H; return r < 1 ? 1 : r; }

/* ---- the folder shown ---- */
typedef struct {
    char *name;
    int dir;
    int64_t size, mtime;
    int sel;
} entry;

static char g_cwd[1024], g_home[1024];
static entry *g_e;
static int g_n, g_cap, g_focus = -1, g_anchor = -1, g_top;
static int g_sort = 0, g_desc = 0; /* 0 name, 1 size, 2 type, 3 modified */
static char *g_back[32];
static int g_nback;
static int64_t g_last_click;
static int g_last_row = -1;

/* clipboard: absolute paths; cut = move on paste */
static char **g_clip;
static int g_nclip, g_clip_cut;

/* ---- helpers ---- */
static void join(const char *dir, const char *name, char *out, int cap) {
    if (!strcmp(dir, "/")) snprintf(out, (size_t)cap, "/%s", name);
    else snprintf(out, (size_t)cap, "%s/%s", dir, name);
}

static const char *base_name(const char *p) {
    const char *s = strrchr(p, '/');
    return s && s[1] ? s + 1 : p;
}

static const char *ext_of(const char *name) {
    const char *d = strrchr(name, '.');
    return d && d != name ? d + 1 : "";
}

static int ieq(const char *a, const char *b) {
    while (*a && *b && tolower((unsigned char)*a) == tolower((unsigned char)*b)) a++, b++;
    return !*a && !*b;
}

static int icmp(const char *a, const char *b) {
    for (;; a++, b++) {
        int x = tolower((unsigned char)*a), y = tolower((unsigned char)*b);
        if (x != y || !x) return x - y;
    }
}

static const char *type_raw(const entry *e) {
    if (e->dir) return "File folder";
    const char *x = ext_of(e->name);
    if (ieq(x, "c")) return "C source";
    if (ieq(x, "h")) return "C header";
    if (ieq(x, "txt") || ieq(x, "md")) return "Text document";
    if (ieq(x, "kxe")) return "Program";
    if (ieq(x, "form")) return "Window form";
    if (ieq(x, "ppm") || ieq(x, "bmp") || ieq(x, "png")) return "Picture";
    if (ieq(x, "log")) return "Log file";
    static char t[32];
    if (*x) { snprintf(t, sizeof t, "%.8s file", x); for (char *p = t; *p && *p != ' '; p++) *p = (char)toupper((unsigned char)*p); return t; }
    return "File";
}

static const char *type_of(const entry *e) { return ui_t(type_raw(e)); } /* KST-56 */

static void fmt_size(int64_t n, char *out, int cap) {
    if (n < 1024) snprintf(out, (size_t)cap, "%d bytes", (int)n);
    else if (n < 1024 * 1024) snprintf(out, (size_t)cap, "%d KB", (int)((n + 1023) / 1024));
    else snprintf(out, (size_t)cap, "%d.%d MB", (int)(n / (1024 * 1024)), (int)(n % (1024 * 1024) * 10 / (1024 * 1024)));
}

/* ms since 1970 (UTC) -> "2026-12-16 11:58" */
static void fmt_time(int64_t ms, char *out, int cap) {
    if (ms <= 0) { out[0] = 0; return; }
    int64_t s = ms / 1000, days = s / 86400, rem = s % 86400;
    /* civil from days (H. Hinnant) */
    int64_t z = days + 719468, era = (z >= 0 ? z : z - 146096) / 146097;
    int64_t doe = z - era * 146097, yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t y = yoe + era * 400, doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    int d = (int)(doy - (153 * mp + 2) / 5 + 1), m = (int)(mp < 10 ? mp + 3 : mp - 9);
    if (m <= 2) y++;
    snprintf(out, (size_t)cap, "%04d-%02d-%02d %02d:%02d", (int)y, m, d, (int)(rem / 3600), (int)(rem / 60 % 60));
}

static void message(const char *text) { ui_msgbox(g_win, "Explorer", text, UI_MB_OK); }

static void error_msg(const char *what, const char *path, int rc) {
    char m[1400];
    snprintf(m, sizeof m, "%s %s:\n%s", what, path, strerror(-rc));
    message(m);
}

/* ---- reading a folder ---- */
static int cmp_entry(const void *pa, const void *pb) {
    const entry *a = pa, *b = pb;
    if (a->dir != b->dir) return b->dir - a->dir; /* folders first */
    int r = 0;
    if (g_sort == 1) r = a->size < b->size ? -1 : a->size > b->size;
    else if (g_sort == 2) r = icmp(type_of(a), type_of(b));
    else if (g_sort == 3) r = a->mtime < b->mtime ? -1 : a->mtime > b->mtime;
    if (!r) r = icmp(a->name, b->name);
    return g_desc ? -r : r;
}

static void clear_entries(void) {
    for (int i = 0; i < g_n; i++) free(g_e[i].name);
    g_n = 0;
}

static void update_status(void);
static void paint(void);

/* Read g_cwd; keep the selection by name when `keep` */
static int load(int keep) {
    int need = 64 * 1024;
    char *buf = NULL;
    for (;;) {
        buf = realloc(buf, (size_t)need + 1);
        int r = k_list(g_cwd, buf, need);
        if (r < 0) { free(buf); return r; }
        if (r <= need) { buf[r] = 0; break; }
        need = r;
    }
    /* names selected before */
    char **old = NULL;
    int nold = 0;
    char focus_name[256] = "";
    if (keep) {
        old = malloc(sizeof *old * (size_t)(g_n + 1));
        for (int i = 0; i < g_n; i++) if (g_e[i].sel) old[nold++] = strdup(g_e[i].name);
        if (g_focus >= 0 && g_focus < g_n) snprintf(focus_name, sizeof focus_name, "%s", g_e[g_focus].name);
    }
    clear_entries();
    for (char *l = buf; *l;) {
        char *nl = strchr(l, '\n');
        if (nl) *nl = 0;
        if (l[0] && l[1] == ' ' && l[2]) {
            if (g_n == g_cap) { g_cap = g_cap ? g_cap * 2 : 256; g_e = realloc(g_e, sizeof *g_e * (size_t)g_cap); }
            entry *e = &g_e[g_n++];
            memset(e, 0, sizeof *e);
            e->name = strdup(l + 2);
            e->dir = l[0] == 'd';
            char p[1300];
            join(g_cwd, e->name, p, sizeof p);
            k_stat_t st;
            if (k_stat(p, &st) == 0) e->size = st.size, e->mtime = st.mtime_ms;
        }
        if (!nl) break;
        l = nl + 1;
    }
    free(buf);
    qsort(g_e, (size_t)g_n, sizeof *g_e, cmp_entry);
    g_focus = g_anchor = -1;
    if (keep) {
        for (int i = 0; i < g_n; i++) {
            for (int j = 0; j < nold; j++) if (!strcmp(old[j], g_e[i].name)) g_e[i].sel = 1;
            if (!strcmp(focus_name, g_e[i].name)) g_focus = g_anchor = i;
        }
        for (int j = 0; j < nold; j++) free(old[j]);
        free(old);
    } else g_top = 0;
    if (g_top > g_n - 1) g_top = g_n > 0 ? g_n - 1 : 0;
    return 0;
}

static void show_path(void) {
    char t[1100];
    snprintf(t, sizeof t, "%s - Explorer", !strcmp(g_cwd, "/") ? "Computer" : base_name(g_cwd));
    ui_set_title(g_win, t);
    ui_set_text(g_win, ID_ADDR, g_cwd);
    ui_enable(g_win, ID_BACK, g_nback > 0);
    ui_enable(g_win, ID_UP, strcmp(g_cwd, "/") != 0);
}

/* Go to a folder (absolute or relative to the one shown). */
static int go(const char *path, int remember) {
    char abs[1024], save[1024];
    if (path[0] == '/') snprintf(abs, sizeof abs, "%s", path);
    else join(g_cwd, path, abs, sizeof abs);
    /* the runtime normalises ".." and "." for us via chdir */
    snprintf(save, sizeof save, "%s", g_cwd);
    int rc = k_chdir(abs);
    if (rc < 0) { error_msg("Cannot open", abs, rc); return rc; }
    k_getcwd(g_cwd, sizeof g_cwd);
    rc = load(0);
    if (rc < 0) {
        error_msg("Cannot read", g_cwd, rc);
        snprintf(g_cwd, sizeof g_cwd, "%s", save);
        k_chdir(g_cwd);
        load(0);
    } else if (remember && strcmp(save, g_cwd)) {
        if (g_nback == 32) { free(g_back[0]); memmove(g_back, g_back + 1, sizeof *g_back * 31); g_nback--; }
        g_back[g_nback++] = strdup(save);
    }
    if (g_n) g_focus = g_anchor = 0;
    show_path();
    update_status();
    paint();
    return rc;
}

static void go_up(void) {
    if (!strcmp(g_cwd, "/")) return;
    char child[256];
    snprintf(child, sizeof child, "%s", base_name(g_cwd));
    if (go("..", 1) < 0) return;
    for (int i = 0; i < g_n; i++)
        if (!strcmp(g_e[i].name, child)) { /* the folder we came from */
            g_focus = g_anchor = i;
            g_e[i].sel = 1;
            if (i >= g_top + rows_visible()) g_top = i - rows_visible() + 1;
        }
    update_status();
    paint();
}

static void go_back(void) {
    if (!g_nback) return;
    char *p = g_back[--g_nback];
    go(p, 0);
    free(p);
}

/* ---- painting ---- */
static void columns(int *x_size, int *x_type, int *x_time) {
    int w = view_w();
    *x_time = w - 130;
    *x_type = *x_time - 120;
    *x_size = *x_type - 80;
    if (*x_size < 160) *x_size = 160, *x_type = 240, *x_time = 360;
}

/* the 16-pixel icon of an entry, from Kestrel's icon set */
static int icon_for(int dir, const char *name) {
    const char *x = ext_of(name);
    if (dir) return KI_FOLDER;
    if (ieq(x, "kxe")) return KI_PROGRAM;
    if (ieq(x, "c") || ieq(x, "h") || ieq(x, "mk") || !strcmp(name, "Makefile")) return KI_SOURCE;
    if (ieq(x, "txt") || ieq(x, "md") || ieq(x, "log") || ieq(x, "cfg") || ieq(x, "conf")) return KI_TEXT;
    if (ieq(x, "ppm") || ieq(x, "bmp") || ieq(x, "png")) return KI_PICTURE;
    if (ieq(x, "htm") || ieq(x, "html")) return KI_BROWSER;
    return KI_FILE;
}

static void icon(int x, int y, int dir, const char *name) {
    ki_put(g_win, ID_VIEW, icon_for(dir, name), x, y, 16);
}

static void text_clip(int x, int y, const char *s, int maxw, int color) {
    char t[300];
    snprintf(t, sizeof t, "%s", s);
    /* shorten with "..." until it fits (the width ui_text_at returns) */
    int n = (int)strlen(t);
    for (;;) {
        int w = ui_text_at(g_win, ID_VIEW, -10000, -10000, t, 0);
        if (w <= maxw || n <= 3) break;
        n--;
        while (n > 0 && ((unsigned char)t[n] & 0xC0) == 0x80) n--;
        snprintf(t + n, sizeof t - (size_t)n, "...");
    }
    ui_text_at(g_win, ID_VIEW, x, y, t, color);
}

static void paint(void) {
    int w = view_w(), h = view_h(), xs, xt, xm;
    columns(&xs, &xt, &xm);
    ui_fill(g_win, ID_VIEW, 0, 0, w, h, 0xFFFFFF);
    /* column headings: buttons */
    const char *heads[4] = { ui_t("Name"), ui_t("Size"), ui_t("Type"), ui_t("Modified") };
    int hx[5] = { 0, xs, xt, xm, w };
    for (int c = 0; c < 4; c++) {
        ui_fill(g_win, ID_VIEW, hx[c], 0, hx[c + 1] - hx[c], HEAD_H, 0xD4D0C8);
        ui_line(g_win, ID_VIEW, hx[c], 0, hx[c + 1] - 1, 0, 0xFFFFFF);
        ui_line(g_win, ID_VIEW, hx[c], 0, hx[c], HEAD_H - 1, 0xFFFFFF);
        ui_line(g_win, ID_VIEW, hx[c + 1] - 1, 0, hx[c + 1] - 1, HEAD_H - 1, 0x808080);
        ui_line(g_win, ID_VIEW, hx[c], HEAD_H - 1, hx[c + 1] - 1, HEAD_H - 1, 0x808080);
        char t[40];
        snprintf(t, sizeof t, "%s%s", heads[c], g_sort == c ? (g_desc ? "  v" : "  ^") : "");
        ui_text_at(g_win, ID_VIEW, hx[c] + 6, 3, t, 0);
    }
    int rows = rows_visible();
    for (int r = 0; r < rows && g_top + r < g_n; r++) {
        int i = g_top + r, y = HEAD_H + r * ROW_H;
        entry *e = &g_e[i];
        int fg = 0;
        if (e->sel) {
            int tw = ui_text_at(g_win, ID_VIEW, -10000, -10000, e->name, 0);
            if (tw > xs - 30) tw = xs - 30;
            ui_fill(g_win, ID_VIEW, 23, y + 1, tw + 4, ROW_H - 2, 0x0A246A);
            fg = 0xFFFFFF;
        }
        icon(4, y + 1, e->dir, e->name);
        text_clip(25, y + 2, e->name, xs - 32, fg);
        if (i == g_focus) { /* focus rectangle, dotted */
            int tw = ui_text_at(g_win, ID_VIEW, -10000, -10000, e->name, 0);
            if (tw > xs - 30) tw = xs - 30;
            for (int x = 23; x < 27 + tw; x += 2) {
                ui_fill(g_win, ID_VIEW, x, y + 1, 1, 1, 0x404040);
                ui_fill(g_win, ID_VIEW, x, y + ROW_H - 2, 1, 1, 0x404040);
            }
        }
        char t[64];
        if (!e->dir) { fmt_size(e->size, t, sizeof t); ui_text_at(g_win, ID_VIEW, xt - 10 - ui_text_at(g_win, ID_VIEW, -10000, -10000, t, 0), y + 2, t, 0); }
        text_clip(xt + 6, y + 2, type_of(e), xm - xt - 10, 0);
        fmt_time(e->mtime, t, sizeof t);
        ui_text_at(g_win, ID_VIEW, xm + 6, y + 2, t, 0);
    }
    if (!g_n) ui_text_at(g_win, ID_VIEW, 30, HEAD_H + 12, "This folder is empty.", 0x808080);
    /* scroll bar hint: where we are */
    if (g_n > rows) {
        int bh = h - HEAD_H, th = bh * rows / g_n;
        if (th < 12) th = 12;
        int ty = HEAD_H + (bh - th) * g_top / (g_n - rows);
        ui_fill(g_win, ID_VIEW, w - 6, HEAD_H, 6, bh, 0xEEEEEE);
        ui_fill(g_win, ID_VIEW, w - 6, ty, 6, th, 0xA0A0A0);
    }
}

static int nselected(void) {
    int n = 0;
    for (int i = 0; i < g_n; i++) n += g_e[i].sel;
    return n;
}

static void update_status(void) {
    int sel = 0, files = 0;
    int64_t bytes = 0;
    for (int i = 0; i < g_n; i++) if (g_e[i].sel) { sel++; if (!g_e[i].dir) bytes += g_e[i].size, files++; }
    char t[200], b[40] = "";
    if (files) { b[0] = ' '; b[1] = '('; fmt_size(bytes, b + 2, sizeof b - 3); strcat(b, ")"); }
    if (sel) snprintf(t, sizeof t, "  %d %s %d %s%s", sel, ui_t("of"), g_n, ui_t(g_n == 1 ? "item selected" : "items selected"), b);
    else snprintf(t, sizeof t, "  %d %s", g_n, ui_t(g_n == 1 ? "item" : "items"));
    if (g_nclip) {
        size_t l = strlen(t);
        snprintf(t + l, sizeof t - l, "   |   %d on the clipboard (%s)", g_nclip, g_clip_cut ? "cut" : "copied");
    }
    ui_set_text(g_win, ID_STATUS, t);
    ui_enable(g_win, CMD_RENAME, sel == 1);
    ui_enable(g_win, CMD_DELETE, sel > 0);
    ui_enable(g_win, CMD_CUT, sel > 0);
    ui_enable(g_win, CMD_COPY, sel > 0);
    ui_enable(g_win, CMD_PASTE, g_nclip > 0);
    ui_enable(g_win, CMD_OPEN, sel > 0);
}

static void ensure_visible(int i) {
    int rows = rows_visible();
    if (i < g_top) g_top = i;
    else if (i >= g_top + rows) g_top = i - rows + 1;
    if (g_top < 0) g_top = 0;
}

/* select only i (or the range anchor..i with shift, add with ctrl) */
static void select_to(int i, int mods) {
    if (i < 0 || i >= g_n) return;
    if (mods & UI_MOD_SHIFT && g_anchor >= 0) {
        if (!(mods & UI_MOD_CTRL)) for (int j = 0; j < g_n; j++) g_e[j].sel = 0;
        int a = g_anchor < i ? g_anchor : i, b = g_anchor < i ? i : g_anchor;
        for (int j = a; j <= b; j++) g_e[j].sel = 1;
    } else if (mods & UI_MOD_CTRL) {
        g_e[i].sel = !g_e[i].sel;
        g_anchor = i;
    } else {
        for (int j = 0; j < g_n; j++) g_e[j].sel = 0;
        g_e[i].sel = 1;
        g_anchor = i;
    }
    g_focus = i;
    ensure_visible(i);
}

/* ---- opening ---- */
static void spawn(const char *prog, const char *arg) {
    const char *argv[2] = { prog, arg };
    int p = k_spawn(argv, arg ? 2 : 1, NULL);
    if (p >= 0) k_release(p);
    if (p < 0) { error_msg("Cannot start", prog, p); return; }
    /* it runs on its own: we do not wait for it */
}

static void open_path(const char *path, int dir) {
    if (dir) { go(path, 1); return; }
    const char *x = ext_of(path);
    if (ieq(x, "kxe")) spawn(path, NULL);
    else if (ieq(x, "c") || ieq(x, "h") || ieq(x, "form")) spawn("ide", path);
    else if (ieq(x, "ppm") || ieq(x, "bmp")) spawn("imageview", path);
    else spawn("notes", path);
}

static void open_selected(void) {
    int n = 0;
    char p[1300];
    for (int i = 0; i < g_n; i++)
        if (g_e[i].sel && !g_e[i].dir) { join(g_cwd, g_e[i].name, p, sizeof p); open_path(p, 0); n++; }
    if (n) return;
    /* a folder: the focused or first selected one */
    for (int i = 0; i < g_n; i++)
        if (g_e[i].sel) { join(g_cwd, g_e[i].name, p, sizeof p); go(p, 1); return; }
}

static void open_ide(void) {
    char p[1300];
    for (int i = 0; i < g_n; i++)
        if (g_e[i].sel && g_e[i].dir) { join(g_cwd, g_e[i].name, p, sizeof p); spawn("ide", p); return; }
    spawn("ide", g_cwd); /* the folder shown */
}

/* ---- file operations ---- */
/* a folder's listing ("d name\n" lines), NULL if it cannot be read */
static char *list_of(const char *path) {
    int need = 16 * 1024;
    char *buf = NULL;
    for (;;) {
        buf = realloc(buf, (size_t)need + 1);
        int r = k_list(path, buf, need);
        if (r < 0) { free(buf); return NULL; }
        if (r <= need) { buf[r] = 0; return buf; }
        need = r;
    }
}
static int copy_file(const char *from, const char *to) {
    int in = k_open(from, K_O_READ);
    if (in < 0) return in;
    int out = k_open(to, K_O_WRITE | K_O_CREATE | K_O_TRUNC);
    if (out < 0) { k_close(in); return out; }
    static char buf[32768];
    int n, rc = 0;
    while ((n = k_read(in, buf, sizeof buf)) > 0)
        if (k_write(out, buf, n) != n) { rc = -28; break; }
    if (n < 0) rc = n;
    k_sync(out);
    k_close(in);
    k_close(out);
    return rc;
}

static int copy_tree(const char *from, const char *to) {
    k_stat_t st;
    int rc = k_stat(from, &st);
    if (rc < 0) return rc;
    if (st.type != K_FT_DIR) return copy_file(from, to);
    /* never into itself */
    size_t fl = strlen(from);
    if (!strncmp(to, from, fl) && (to[fl] == '/' || !to[fl])) return -22;
    rc = k_mkdir(to);
    if (rc < 0) return rc;
    char *buf = list_of(from);
    if (!buf) return -12;
    for (char *l = buf; *l && !rc;) {
        char *nl = strchr(l, '\n');
        if (nl) *nl = 0;
        if (l[0] && l[1] == ' ') {
            char a[1300], b[1300];
            join(from, l + 2, a, sizeof a);
            join(to, l + 2, b, sizeof b);
            rc = copy_tree(a, b);
        }
        if (!nl) break;
        l = nl + 1;
    }
    free(buf);
    return rc;
}

static int remove_tree(const char *path) {
    k_stat_t st;
    int rc = k_stat(path, &st);
    if (rc < 0) return rc;
    if (st.type == K_FT_DIR) {
        char *buf = list_of(path);
        if (!buf) return -12;
        for (char *l = buf; *l && !rc;) {
            char *nl = strchr(l, '\n');
            if (nl) *nl = 0;
            if (l[0] && l[1] == ' ') {
                char c[1300];
                join(path, l + 2, c, sizeof c);
                rc = remove_tree(c);
            }
            if (!nl) break;
            l = nl + 1;
        }
        free(buf);
        if (rc) return rc;
    }
    return k_remove(path);
}

static int exists(const char *p) { k_stat_t st; return k_stat(p, &st) == 0; }

/* a free name in the folder shown: "X", "Copy of X", "Copy (2) of X" */
static void free_name(const char *name, char *out, int cap) {
    join(g_cwd, name, out, cap);
    for (int n = 1; exists(out) && n < 100; n++) {
        char t[300];
        if (n == 1) snprintf(t, sizeof t, "Copy of %s", name);
        else snprintf(t, sizeof t, "Copy (%d) of %s", n, name);
        join(g_cwd, t, out, cap);
    }
}

static void clip_selection(int cut) {
    for (int i = 0; i < g_nclip; i++) free(g_clip[i]);
    free(g_clip);
    g_clip = malloc(sizeof *g_clip * (size_t)(g_n + 1));
    g_nclip = 0;
    g_clip_cut = cut;
    for (int i = 0; i < g_n; i++)
        if (g_e[i].sel) {
            char p[1300];
            join(g_cwd, g_e[i].name, p, sizeof p);
            g_clip[g_nclip++] = strdup(p);
        }
    update_status();
}

static void paste(void) {
    for (int i = 0; i < g_nclip; i++) {
        const char *from = g_clip[i];
        char to[1300];
        int rc;
        if (g_clip_cut) {
            join(g_cwd, base_name(from), to, sizeof to);
            if (!strcmp(from, to)) continue;
            if (exists(to)) { error_msg("There is already", to, -17); continue; }
            rc = k_rename(from, to);
            if (rc < 0) { /* another disk: copy, then remove */
                rc = copy_tree(from, to);
                if (!rc) rc = remove_tree(from);
            }
        } else {
            free_name(base_name(from), to, sizeof to);
            rc = copy_tree(from, to);
        }
        if (rc < 0) { error_msg(g_clip_cut ? "Cannot move" : "Cannot copy", from, rc); break; }
    }
    if (g_clip_cut) { for (int i = 0; i < g_nclip; i++) free(g_clip[i]); g_nclip = 0; }
    load(1);
    update_status();
    paint();
}

static void delete_selected(void) {
    int n = nselected();
    if (!n) return;
    char q[400];
    int first = -1;
    for (int i = 0; i < g_n && first < 0; i++) if (g_e[i].sel) first = i;
    if (n == 1) snprintf(q, sizeof q, "Are you sure you want to delete '%s'%s?", g_e[first].name,
                         g_e[first].dir ? " and everything in it" : "");
    else snprintf(q, sizeof q, "Are you sure you want to delete these %d items?", n);
    if (ui_msgbox(g_win, "Confirm Delete", q, UI_MB_YES_NO_CANCEL) != UI_YES) return;
    for (int i = 0; i < g_n; i++)
        if (g_e[i].sel) {
            char p[1300];
            join(g_cwd, g_e[i].name, p, sizeof p);
            int rc = remove_tree(p);
            if (rc < 0) { error_msg("Cannot delete", p, rc); break; }
        }
    int f = g_focus;
    load(0);
    if (g_n) { g_focus = g_anchor = f < g_n ? (f < 0 ? 0 : f) : g_n - 1; g_e[g_focus].sel = 1; ensure_visible(g_focus); }
    update_status();
    paint();
}

static int valid_name(const char *s) {
    if (!*s || !strcmp(s, ".") || !strcmp(s, "..")) return 0;
    for (; *s; s++) if (*s == '/') return 0;
    return 1;
}

static void select_name(const char *name) {
    for (int i = 0; i < g_n; i++) {
        g_e[i].sel = !strcmp(g_e[i].name, name);
        if (g_e[i].sel) { g_focus = g_anchor = i; ensure_visible(i); }
    }
}

/* File > Properties (KST-45): a program's General and Security tabs are
 * the Control Panel's (it may change permissions); for anything else its
 * facts in a message. */
static void properties_selected(void) {
    int i;
    for (i = 0; i < g_n && !g_e[i].sel; i++) {}
    char path[1300];
    if (i == g_n) snprintf(path, sizeof path, "%s", g_cwd);
    else join(g_cwd, g_e[i].name, path, sizeof path);
    size_t l = strlen(path);
    if (i < g_n && !g_e[i].dir && l > 4 && !strcmp(path + l - 4, ".kxe")) {
        const char *argv[] = { "settings", "security", path };
        int p = k_spawn(argv, 3, NULL);
        if (p < 0) error_msg("Cannot show the properties of", path, p);
        else k_release(p);
        return;
    }
    char text[1600], size[32] = "", when[32] = "";
    k_stat_t st;
    if (k_stat(path, &st) == 0) {
        kc_human(st.size, size, sizeof size);
        kc_tm t = kc_localtime(st.mtime_ms);
        snprintf(when, sizeof when, "%04d-%02d-%02d %02d:%02d", t.year, t.month, t.day, t.hour, t.min);
    }
    int dir = i == g_n || g_e[i].dir;
    snprintf(text, sizeof text, "%s\n\nType: %s\nLocation: %s\n%s%s%sModified: %s", i == g_n ? path : g_e[i].name,
             dir ? "Folder" : "File", g_cwd, dir ? "" : "Size: ", dir ? "" : size, dir ? "" : "\n", when);
    ui_msgbox(g_win, "Properties", text, UI_MB_OK);
}

static void rename_selected(void) {
    int i;
    for (i = 0; i < g_n && !g_e[i].sel; i++) {}
    if (i == g_n) return;
    char name[256];
    if (ui_inputbox(g_win, "Rename", "New name:", g_e[i].name, name, sizeof name) < 0) return;
    if (!strcmp(name, g_e[i].name)) return;
    if (!valid_name(name)) { message("A name cannot be empty or contain '/'."); return; }
    char a[1300], b[1300];
    join(g_cwd, g_e[i].name, a, sizeof a);
    join(g_cwd, name, b, sizeof b);
    if (exists(b)) { error_msg("There is already", b, -17); return; }
    int rc = k_rename(a, b);
    if (rc < 0) { error_msg("Cannot rename", a, rc); return; }
    load(0);
    select_name(name);
    update_status();
    paint();
}

static void new_item(int folder) {
    char name[256], p[1300];
    free_name(folder ? "New Folder" : "New Text Document.txt", p, sizeof p);
    if (ui_inputbox(g_win, folder ? "New Folder" : "New Text File", "Name:", base_name(p), name, sizeof name) < 0) return;
    if (!valid_name(name)) { message("A name cannot be empty or contain '/'."); return; }
    join(g_cwd, name, p, sizeof p);
    if (exists(p)) { error_msg("There is already", p, -17); return; }
    int rc;
    if (folder) rc = k_mkdir(p);
    else {
        rc = k_open(p, K_O_WRITE | K_O_CREATE | K_O_TRUNC);
        if (rc >= 0) { k_close(rc); rc = 0; }
    }
    if (rc < 0) { error_msg("Cannot create", p, rc); return; }
    load(0);
    select_name(name);
    update_status();
    paint();
}

/* ---- events ---- */
static void relayout(void) {
    ui_place(g_win, ID_ADDR, 84, 5, W - 84 - 140, 20);
    ui_place(g_win, ID_GO, W - 52, 4, 48, 22);
    ui_place(g_win, ID_IDE, W - 132, 4, 76, 22);
    ui_place(g_win, ID_PLACES, 4, TOOL_H, PLACES_W, view_h());
    ui_place(g_win, ID_VIEW, PLACES_W + 6, TOOL_H, view_w() - 2, view_h());
    ui_place(g_win, ID_STATUS, 0, H - STATUS_H, W, STATUS_H);
    int last = g_n - rows_visible();
    if (g_top > last) g_top = last > 0 ? last : 0;
    paint();
}

static void click(int x, int y, int extra) {
    int mods = extra >> 8, button = extra & 0xFF;
    ui_set_value(g_win, ID_VIEW, UI_CANVAS_MODS); /* focus */
    if (y < HEAD_H) { /* a column heading: sort */
        int xs, xt, xm, c = 0;
        columns(&xs, &xt, &xm);
        c = x < xs ? 0 : x < xt ? 1 : x < xm ? 2 : 3;
        if (g_sort == c) g_desc = !g_desc;
        else g_sort = c, g_desc = 0;
        load(1);
        paint();
        return;
    }
    int row = g_top + (y - HEAD_H) / ROW_H;
    if (row >= g_n) { /* empty space: nothing selected */
        if (!(mods & (UI_MOD_CTRL | UI_MOD_SHIFT))) for (int i = 0; i < g_n; i++) g_e[i].sel = 0;
        update_status();
        paint();
        return;
    }
    int64_t now = k_now_ms();
    int dbl = button == 1 && row == g_last_row && now - g_last_click < 500 && !mods;
    g_last_click = now;
    g_last_row = row;
    if (button == 3 && g_e[row].sel) { g_focus = row; paint(); return; }
    select_to(row, mods);
    update_status();
    paint();
    if (dbl) {
        g_last_row = -1;
        char p[1300];
        join(g_cwd, g_e[row].name, p, sizeof p);
        open_path(p, g_e[row].dir);
    }
}

static void key(int k, int mods) {
    int rows = rows_visible(), f = g_focus < 0 ? 0 : g_focus, to = -1;
    switch (k) {
    case UI_KEY_UP: to = g_focus < 0 ? 0 : f - 1; break;
    case UI_KEY_DOWN: to = g_focus < 0 ? 0 : f + 1; break;
    case UI_KEY_HOME: to = 0; break;
    case UI_KEY_END: to = g_n - 1; break;
    case UI_KEY_PAGE_UP: to = f - rows; if (to < 0) to = 0; break;
    case UI_KEY_PAGE_DOWN: to = f + rows; if (to >= g_n) to = g_n - 1; break;
    case UI_KEY_ENTER: if (mods & UI_MOD_ALT) properties_selected(); else open_selected(); return;
    case UI_KEY_BACKSPACE: go_up(); return;
    case UI_KEY_DELETE: delete_selected(); return;
    case UI_KEY_LEFT: if (mods & UI_MOD_ALT) go_back(); return;
    case UI_KEY_SPACE: if (g_focus >= 0) { g_e[g_focus].sel = !g_e[g_focus].sel; update_status(); paint(); } return;
    default:
        if (k < 0x80 && isalnum(k) && !(mods & (UI_MOD_CTRL | UI_MOD_ALT))) {
            for (int s = 1; s <= g_n; s++) { /* the next name starting with it */
                int i = (f + s) % g_n;
                if (tolower((unsigned char)g_e[i].name[0]) == tolower(k)) { to = i; break; }
            }
            if (to < 0) return;
            mods = 0;
        } else return;
    }
    if (to < 0 || to >= g_n) return;
    select_to(to, mods & UI_MOD_SHIFT);
    update_status();
    paint();
}

static void place(int i) {
    static const char *rel[] = { "", "Documents", "Projects", "Desktop" };
    char p[1300];
    if (i <= 3) {
        if (i == 0) snprintf(p, sizeof p, "%s", g_home);
        else join(g_home, rel[i], p, sizeof p);
        if (i && !exists(p)) k_mkdir(p);
    } else snprintf(p, sizeof p, "%s", i == 4 ? "/" : i == 5 ? "/system" : "/programs");
    go(p, 1);
}

static void command(int id) {
    switch (id) {
    case CMD_OPEN: open_selected(); break;
    case CMD_OPEN_IDE: case ID_IDE: open_ide(); break;
    case CMD_TERMINAL: { const char *argv[] = { "terminal" }; int p = k_spawn(argv, 1, NULL); if (p < 0) error_msg("Cannot start", "terminal", p); else k_release(p); break; }
    case CMD_NEW_FOLDER: new_item(1); break;
    case CMD_NEW_FILE: new_item(0); break;
    case CMD_RENAME: rename_selected(); break;
    case CMD_PROPERTIES: properties_selected(); break;
    case CMD_DELETE: delete_selected(); break;
    case CMD_CUT: clip_selection(1); break;
    case CMD_COPY: clip_selection(0); break;
    case CMD_PASTE: paste(); break;
    case CMD_SELECT_ALL: for (int i = 0; i < g_n; i++) g_e[i].sel = 1; update_status(); paint(); break;
    case CMD_UP: case ID_UP: go_up(); break;
    case CMD_BACK: case ID_BACK: go_back(); break;
    case CMD_REFRESH: load(1); update_status(); paint(); break;
    case CMD_HOME: place(0); break;
    case CMD_PROJECTS: place(2); break;
    case CMD_ROOT: place(4); break;
    case CMD_ABOUT: message("Kestrel Explorer\n\nA verified program like every other one: it may read\nthe whole disk and change only your own files."); break;
    case ID_GO: {
        char p[1024];
        ui_get_text(g_win, ID_ADDR, p, sizeof p);
        if (*p) go(p, 1);
        break;
    }
    }
}

int main(int argc, char **argv) {
    k_getcwd(g_home, sizeof g_home);
    g_win = ui_window("Explorer", W, H, UI_CLIENT_SIZE);
    if (g_win < 0) return 1;
    ui_menu(g_win, MENU);
    ui_control(g_win, UI_BUTTON, 4, 4, 36, 22, "<", ID_BACK);
    ui_control(g_win, UI_BUTTON, 42, 4, 36, 22, "Up", ID_UP);
    ui_control(g_win, UI_FIELD, 84, 5, W - 224, 20, "", ID_ADDR);
    ui_control(g_win, UI_BUTTON, W - 132, 4, 76, 22, "Open in IDE", ID_IDE);
    ui_control(g_win, UI_BUTTON, W - 52, 4, 48, 22, "Go", ID_GO);
    char places[512];
    ui_tr("Home\nDocuments\nProjects\nDesktop\nComputer (/)\nSystem\nPrograms", places, sizeof places);
    ui_control(g_win, UI_LIST, 4, TOOL_H, PLACES_W, view_h(), places, ID_PLACES);
    ui_control(g_win, UI_CANVAS, PLACES_W + 6, TOOL_H, view_w() - 2, view_h(), "", ID_VIEW);
    ui_control(g_win, UI_LABEL, 0, H - STATUS_H, W, STATUS_H, "", ID_STATUS);
    ui_set_value(g_win, ID_PLACES, -1);
    ui_set_value(g_win, ID_VIEW, UI_CANVAS_MODS);
    snprintf(g_cwd, sizeof g_cwd, "%s", g_home);
    if (go(argc > 1 ? argv[1] : g_home, 0) < 0 && argc > 1) go(g_home, 0);
    for (;;) {
        ui_event2 ev;
        if (ui_next(&ev, -1) <= 0) continue;
        switch (ev.type) {
        case UI_EV_CLOSE: ui_close(g_win); return 0;
        case UI_EV_RESIZE: W = ev.x, H = ev.y; relayout(); break;
        case UI_EV_COMMAND:
            if (ev.id == CMD_EXIT) { ui_close(g_win); return 0; }
            if (ev.id == ID_PLACES) { if (ev.x >= 0) place(ev.x); }
            else if (ev.id == ID_ADDR) { if (ev.y == 1) command(ID_GO); }
            else command(ev.id);
            break;
        case UI_EV_MOUSE_DOWN: if (ev.id == ID_VIEW) click(ev.x, ev.y, ev.extra); break;
        case UI_EV_WHEEL:
            if (ev.id == ID_VIEW) {
                int last = g_n - rows_visible();
                g_top -= ev.extra * 3;
                if (g_top > last) g_top = last;
                if (g_top < 0) g_top = 0;
                paint();
            }
            break;
        case UI_EV_KEY: if (ev.id == ID_VIEW) key(ev.x, ev.y); break;
        }
    }
}
