/* Kestrel IDE: projects, C editing, a form designer, build and run inside
 * Kestrel (KST-31, KST-32, KST-33, KST-157).
 *
 *   ide [FILE | PROJECT-FOLDER]
 *
 * A verified program like any other ("log time fs:read:/ fs:write:~ ui
 * spawn"). A project is a folder: every .c file in it is built into
 * NAME.kxe (NAME = the folder's name). A form (NAME.form) is a window
 * designed with the mouse; the IDE turns it into NAME.h with the control
 * ids and NAME_create(), so main.c only handles the events. A double click
 * on a control in the designer adds its event handler to main.c. */
#include <kestrel.h>
#include <ui.h>
#include <open.h>
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "assist.h"

/* ---- layout: recomputed whenever the window changes size ---- */
#define TB_H 30                /* the toolbar */
#define FILES_W 190
#define MID_X (FILES_W + 4)
#define PANEL_W 220            /* designer: toolbox and properties */
#define TAB_H 24
#define OUT_H 150              /* the output pane (label + list) */
#define STATUS_H 22
static int W = 1180, H = 600;  /* the client area */
static int TOP_H = 420;        /* files, editor, designer (below the toolbar) */
static int DESIGN_W = 700, DESIGN_H = 400; /* the designer canvas */

#define MAX_FILE (4 << 20)
#define OUT_MAX (64 << 10)
#define MAX_BUFS 64
#define MAX_CTLS 64

enum {
    CMD_NEW_WIN_PROJECT = 1, CMD_NEW_CON_PROJECT, CMD_OPEN_PROJECT, CMD_CLOSE_PROJECT, CMD_NEW_FILE, CMD_OPEN,
    CMD_SAVE, CMD_SAVE_AS, CMD_SAVE_ALL, CMD_EXIT, CMD_BUILD, CMD_RUN, CMD_STOP, CMD_GOTO, CMD_ABOUT,
    CMD_EXAMPLE_HELLO, CMD_EXAMPLE_GREETER, CMD_EXAMPLE_PAINT, CMD_VIEW_CODE, CMD_DELETE_CTL, CMD_CLOSE_FILE,
    CMD_RENAME_FILE, CMD_DELETE_FILE, CMD_NEW_FOLDER, CMD_REFERENCE,
};
enum {
    ID_FILES_LABEL = 100, ID_FILES, ID_CODE, ID_DESIGN, ID_OUT_LABEL, ID_OUT,
    ID_TOOLS_LABEL, ID_TOOLS, ID_PROPS_LABEL,
    ID_L_NAME, ID_P_NAME, ID_L_TEXT, ID_P_TEXT, ID_L_X, ID_P_X, ID_L_Y, ID_P_Y, ID_L_W, ID_P_W, ID_L_H, ID_P_H,
    ID_P_APPLY, ID_P_DELETE, ID_P_CODE, ID_HINT, ID_TABS, ID_STATUS,
    ID_TB_NEW, ID_TB_OPEN, ID_TB_SAVE, ID_TB_SAVE_ALL, ID_TB_BUILD, ID_TB_RUN, ID_TB_STOP,
};

static const char MENU[] =
    "&File\n"
    "  New &Window Project...\tCtrl+Shift+N\t1\n"
    "  New &Console Project...\t\t2\n"
    "  Open &Project...\tCtrl+Shift+O\t3\n"
    "  &Close Project\t\t4\n"
    "  -\n"
    "  &New File...\tCtrl+N\t5\n"
    "  &Open File...\tCtrl+O\t6\n"
    "  &Save\tCtrl+S\t7\n"
    "  Save &As...\t\t8\n"
    "  Save A&ll\tCtrl+Shift+S\t9\n"
    "  C&lose File\tCtrl+W\t21\n"
    "  -\n"
    "  &Rename File...\tF2\t22\n"
    "  &Delete File...\tShift+Del\t23\n"
    "  New Fol&der...\t\t24\n"
    "  -\n"
    "  Example: &hello.c\t\t16\n"
    "  Example: &greeter.c\t\t17\n"
    "  Example: p&aint.c\t\t18\n"
    "  -\n"
    "  E&xit\t\t10\n"
    "&Edit\n"
    "  &Undo\tCtrl+Z\t0xE001\n"
    "  -\n"
    "  Cu&t\tCtrl+X\t0xE002\n"
    "  &Copy\tCtrl+C\t0xE003\n"
    "  &Paste\tCtrl+V\t0xE004\n"
    "  -\n"
    "  Select &All\tCtrl+A\t0xE006\n"
    "  -\n"
    "  &Go to Line...\tCtrl+G\t14\n"
    "&Build\n"
    "  &Build\tF7\t11\n"
    "  &Run\tF5\t12\n"
    "  &Stop\tShift+F5\t13\n"
    "&Help\n"
    "  &Library Reference\tF1\t25\n"
    "  -\n"
    "  &About Kestrel IDE\t\t15\n";

/* ---- forms ---- */
/* kinds 9-13 (KST-192): read-only output field, drop-down list, group box,
 * progress bar, password field */
#define NKINDS 13
static const char *const KIND_NAMES[] = { "", "label", "button", "field", "check", "radio", "list", "canvas", "text",
                                          "output", "combo", "group", "progress", "password" };
/* the generated call: ui_<short form>(win, ID, x, y, w, h, text) as in ui.h */
static const char *const KIND_FUNC[] = { "", "ui_label", "ui_button", "ui_field", "ui_check", "ui_radio", "ui_list",
                                         "ui_canvas", "ui_text", "ui_output", "ui_combo", "ui_group", "ui_progress",
                                         "ui_password" };
static const char *const TOOLBOX =
    "Pointer\nLabel\nButton\nText field\nCheck box\nRadio button\nList box\nCanvas\nText box\n"
    "Output (read-only)\nDrop-down list\nGroup box\nProgress bar\nPassword field\n";
static const int DEF_W[] = { 0, 80, 75, 120, 100, 100, 120, 160, 160, 160, 120, 200, 160, 120 };
static const int DEF_H[] = { 0, 18, 24, 22, 20, 20, 80, 100, 80, 22, 21, 100, 18, 22 };
static const char *const DEF_NAME[] = { "", "LABEL", "BUTTON", "FIELD", "CHECK", "RADIO", "LIST", "CANVAS", "TEXT",
                                        "OUTPUT", "COMBO", "GROUP", "PROGRESS", "PASSWORD" };

typedef struct { int kind, x, y, w, h; char name[48]; char text[200]; } fctl;
typedef struct {
    char title[120];
    int w, h;
    fctl c[MAX_CTLS];
    int n;
} form;

/* ---- open files ---- */
typedef struct {
    char path[1024];
    int is_form;
    char *text;  /* C: current text (while not shown) */
    char *saved; /* C: text on disk */
    form f;      /* form */
    int dirty;   /* form: changed since saved */
    int line;    /* caret line when switched away */
} buffer;

static int g_win;
static char g_home[1024];
static char g_project[1024]; /* "" = no project */
static buffer *g_buf[MAX_BUFS];
static int g_nbuf, g_cur = -1;
static char g_files[MAX_BUFS][1024]; /* the file list's paths, as shown */
static int g_nfiles;
static char g_log[1100];
static int g_proc = -1, g_proc_is_build, g_run_after;
static long g_log_read;
static char g_out[OUT_MAX];
static int g_out_len;
/* designer */
static int g_sel = -1;                 /* selected control, -1: the form */
static int g_tool;                     /* 0 pointer, else a kind */
static int g_drag;                     /* 0 none, 1 move, 2 resize, 3 form resize */
static int g_dx, g_dy;
static int64_t g_last_down;
static int g_last_down_sel = -2;
#define FORM_X 10
#define FORM_Y 10
#define CAPTION 18

/* ---- small helpers ---- */
static const char *base_name(const char *p) {
    const char *b = strrchr(p, '/');
    return b ? b + 1 : p;
}

static int ends_with(const char *s, const char *t) {
    size_t a = strlen(s), b = strlen(t);
    return a >= b && !strcmp(s + a - b, t);
}

static void abs_path(const char *p, char *out, size_t n) {
    if (p[0] == '/') { snprintf(out, n, "%s", p); return; }
    char cwd[1024];
    if (k_getcwd(cwd, sizeof cwd) < 0) strcpy(cwd, "/");
    snprintf(out, n, "%s%s%s", cwd, strcmp(cwd, "/") ? "/" : "", p);
}

static void message(const char *text) { ui_msgbox(g_win, "Kestrel IDE", text, UI_MB_OK); }

static int read_file(const char *path, char **out) {
    k_stat_t st;
    int r = k_stat(path, &st);
    if (r == 0 && st.size > MAX_FILE) r = -27;
    int h = r < 0 ? r : k_open(path, K_O_READ);
    if (h < 0) return h;
    char *buf = malloc((size_t)st.size + 1);
    int got = 0, n;
    while (got < st.size && (n = k_read(h, buf + got, (int)st.size - got)) > 0) got += n;
    k_close(h);
    buf[got] = 0;
    *out = buf;
    return got;
}

/* Saving is all or nothing: a temporary file, on the disk, then renamed
 * over the old one (a crash never leaves a half-written or empty file). */
static int write_file(const char *path, const char *text) {
    char tmp[1100];
    snprintf(tmp, sizeof tmp, "%s.saving", path);
    int h = k_open(tmp, K_O_WRITE | K_O_CREATE | K_O_TRUNC);
    if (h < 0) return h;
    int len = (int)strlen(text), done = 0, n;
    while (done < len && (n = k_write(h, text + done, len - done)) > 0) done += n;
    int r = done == len ? k_sync(h) : -5;
    k_close(h);
    if (r == 0) r = k_rename(tmp, path);
    if (r < 0) k_remove(tmp);
    return r;
}

static int file_exists(const char *path) {
    k_stat_t st;
    return k_stat(path, &st) == 0;
}

/* ---- output pane ---- */
static void out_set(void) {
    ui_set_text(g_win, ID_OUT, g_out);
    int lines = 0;
    for (int i = 0; i < g_out_len; i++) lines += g_out[i] == '\n';
    ui_set_value(g_win, ID_OUT, lines > 0 ? lines - 1 : -1);
}

static void out_clear(void) { g_out_len = 0; g_out[0] = 0; out_set(); }

static void out_add(const char *s, int n) {
    if (n > OUT_MAX / 2) s += n - OUT_MAX / 2, n = OUT_MAX / 2;
    if (g_out_len + n >= OUT_MAX) {
        int cut = g_out_len / 2;
        while (cut < g_out_len && g_out[cut - 1] != '\n') cut++;
        memmove(g_out, g_out + cut, (size_t)(g_out_len - cut));
        g_out_len -= cut;
    }
    memcpy(g_out + g_out_len, s, (size_t)n);
    g_out_len += n;
    g_out[g_out_len] = 0;
}

static void out_line(const char *s) { out_add(s, (int)strlen(s)); out_add("\n", 1); out_set(); }

/* ---- form files ---- */
static void form_default(form *f, const char *title) {
    memset(f, 0, sizeof *f);
    snprintf(f->title, sizeof f->title, "%s", title);
    f->w = 320, f->h = 200;
}

/* a quoted string: \" \\ \n */
static const char *parse_quoted(const char *p, char *out, size_t n) {
    size_t o = 0;
    while (*p == ' ') p++;
    if (*p != '"') { out[0] = 0; return p; }
    for (p++; *p && *p != '"'; p++) {
        char c = *p;
        if (c == '\\' && p[1]) { p++; c = *p == 'n' ? '\n' : *p; }
        if (o + 1 < n) out[o++] = c;
    }
    out[o] = 0;
    return *p ? p + 1 : p;
}

static void put_quoted(char *out, size_t n, const char *s) {
    size_t o = 0;
    if (o + 1 < n) out[o++] = '"';
    for (; *s && o + 3 < n; s++) {
        if (*s == '"' || *s == '\\') out[o++] = '\\', out[o++] = *s;
        else if (*s == '\n') out[o++] = '\\', out[o++] = 'n';
        else out[o++] = *s;
    }
    if (o + 1 < n) out[o++] = '"';
    out[o] = 0;
}

/* the next word (up to a blank) */
static const char *word_at(const char *p, char *out, size_t n) {
    while (*p == ' ' || *p == '\t') p++;
    size_t o = 0;
    while (*p && *p != ' ' && *p != '\t') { if (o + 1 < n) out[o++] = *p; p++; }
    out[o] = 0;
    return p;
}

static const char *int_at(const char *p, int *v) {
    char w[16];
    p = word_at(p, w, sizeof w);
    *v = atoi(w);
    return p;
}

static void form_parse(form *f, const char *text) {
    form_default(f, "Form");
    for (const char *l = text; *l;) {
        const char *nl = strchr(l, '\n');
        size_t len = nl ? (size_t)(nl - l) : strlen(l);
        char line[600];
        snprintf(line, sizeof line, "%.*s", (int)(len < sizeof line ? len : sizeof line - 1), l);
        char word[32];
        const char *p = word_at(line, word, sizeof word);
        if (word[0] && word[0] != '#') {
            if (!strcmp(word, "form")) {
                p = parse_quoted(p, f->title, sizeof f->title);
                p = int_at(p, &f->w);
                int_at(p, &f->h);
                if (f->w < 80) f->w = 80;
                if (f->h < 40) f->h = 40;
            } else {
                int kind = 0;
                for (int k = 1; k <= NKINDS; k++) if (!strcmp(word, KIND_NAMES[k])) kind = k;
                fctl c = { .kind = kind };
                if (kind && f->n < MAX_CTLS) {
                    p = word_at(p, c.name, sizeof c.name);
                    p = int_at(p, &c.x), p = int_at(p, &c.y), p = int_at(p, &c.w), p = int_at(p, &c.h);
                    parse_quoted(p, c.text, sizeof c.text);
                    if (c.name[0] && c.w > 0 && c.h > 0) f->c[f->n++] = c;
                }
            }
        }
        if (!nl) break;
        l = nl + 1;
    }
}

static char *form_text(const form *f) {
    size_t cap = 256 + (size_t)f->n * 400;
    char *t = malloc(cap), q[500];
    put_quoted(q, sizeof q, f->title);
    int o = snprintf(t, cap, "# Kestrel form: open it in the Kestrel IDE to design it\nform %s %d %d\n", q, f->w, f->h);
    for (int i = 0; i < f->n; i++) {
        put_quoted(q, sizeof q, f->c[i].text);
        o += snprintf(t + o, cap - (size_t)o, "%s %s %d %d %d %d %s\n", KIND_NAMES[f->c[i].kind], f->c[i].name,
                      f->c[i].x, f->c[i].y, f->c[i].w, f->c[i].h, q);
    }
    return t;
}

/* "dir/name.form" -> "name" */
static void form_stem(const char *path, char *out, size_t n) {
    const char *b = base_name(path);
    size_t l = strlen(b);
    if (l > 5 && !strcmp(b + l - 5, ".form")) l -= 5;
    snprintf(out, n, "%.*s", (int)l, b);
    for (char *p = out; *p; p++) if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9'))) *p = '_';
}

/* NAME.h: the ids and NAME_create() */
static char *form_header(const form *f, const char *path) {
    char stem[100], guard[120], q[500];
    form_stem(path, stem, sizeof stem);
    snprintf(guard, sizeof guard, "%s_FORM_H", stem);
    for (char *p = guard; *p; p++) if (*p >= 'a' && *p <= 'z') *p -= 32;
    size_t cap = 2048 + (size_t)f->n * 500;
    char *t = malloc(cap);
    int o = snprintf(t, cap,
        "/* Made by the Kestrel IDE from %s: do not change it here, open the form. */\n"
        "#ifndef %s\n#define %s\n\n#include <ui.h>\n\n", base_name(path), guard, guard);
    if (f->n) {
        o += snprintf(t + o, cap - (size_t)o, "enum {\n");
        for (int i = 0; i < f->n; i++)
            o += snprintf(t + o, cap - (size_t)o, "    %s = %d,\n", f->c[i].name, i + 1);
        o += snprintf(t + o, cap - (size_t)o, "};\n\n");
    }
    put_quoted(q, sizeof q, f->title);
    o += snprintf(t + o, cap - (size_t)o,
        "/* Opens the window with its controls; returns the window (or < 0). */\n"
        "static int %s_create(void)\n{\n"
        "    int win = ui_window(%s, %d, %d, UI_CLIENT_SIZE);\n"
        "    if (win < 0) return win;\n", stem, q, f->w, f->h);
    for (int i = 0; i < f->n; i++) {
        put_quoted(q, sizeof q, f->c[i].text);
        const fctl *c = &f->c[i];
        switch (c->kind) {
        case 4: /* check box: starts unticked */
            o += snprintf(t + o, cap - (size_t)o, "    ui_check(win, %s, %d, %d, %d, %d, %s, 0);\n", c->name, c->x, c->y, c->w, c->h, q);
            break;
        case 7: case 12: case 13: /* no text */
            o += snprintf(t + o, cap - (size_t)o, "    %s(win, %s, %d, %d, %d, %d);\n", KIND_FUNC[c->kind], c->name, c->x, c->y, c->w, c->h);
            break;
        case 10: /* drop-down list: fixed height */
            o += snprintf(t + o, cap - (size_t)o, "    ui_combo(win, %s, %d, %d, %d, %s);\n", c->name, c->x, c->y, c->w, q);
            break;
        default:
            o += snprintf(t + o, cap - (size_t)o, "    %s(win, %s, %d, %d, %d, %d, %s);\n", KIND_FUNC[c->kind], c->name,
                          c->x, c->y, c->w, c->h, q);
        }
    }
    o += snprintf(t + o, cap - (size_t)o, "    return win;\n}\n\n#endif\n");
    return t;
}

static int save_form(buffer *b) {
    char *t = form_text(&b->f);
    int r = write_file(b->path, t);
    free(t);
    if (r < 0) return r;
    char hp[1100];
    snprintf(hp, sizeof hp, "%.*s.h", (int)(strlen(b->path) - 5), b->path);
    t = form_header(&b->f, b->path);
    r = write_file(hp, t);
    free(t);
    if (r == 0) b->dirty = 0;
    return r;
}

/* ---- buffers ---- */
static buffer *cur(void) { return g_cur >= 0 ? g_buf[g_cur] : NULL; }

static void sync_cur(void) { /* the editor's text into the current buffer */
    buffer *b = cur();
    if (!b || b->is_form) return;
    int n = ui_get_text(g_win, ID_CODE, NULL, 0);
    if (n < 0) n = 0;
    free(b->text);
    b->text = malloc((size_t)n + 1);
    ui_get_text(g_win, ID_CODE, b->text, n + 1);
    b->text[n] = 0;
    b->line = ui_get_value(g_win, ID_CODE);
}

static int buf_modified(buffer *b) {
    if (b->is_form) return b->dirty;
    if (b == cur()) return UI_TS_MODIFIED(ui_text_state(g_win, ID_CODE, -1)); /* cheap: no copy */
    return strcmp(b->text ? b->text : "", b->saved ? b->saved : "") != 0;
}

static const char *buf_name(const buffer *b) { return b->path[0] ? base_name(b->path) : "Untitled"; }

/* ---- tabs and status bar ---- */
static int g_tab_x[MAX_BUFS + 1];  /* tab i spans g_tab_x[i] .. g_tab_x[i + 1] */
static int g_shown_mod[MAX_BUFS];  /* what the tabs show (repaint on change) */
static char g_status_msg[200];
static int64_t g_status_until;

static void tabs_paint(void) {
    int w = W - MID_X;
    ui_fill(g_win, ID_TABS, 0, 0, w, TAB_H, 0xD4D0C8);
    ui_fill(g_win, ID_TABS, 0, TAB_H - 1, w, 1, 0xFFFFFF);
    int x = 2;
    for (int i = 0; i < g_nbuf; i++) {
        char t[160];
        int mod = buf_modified(g_buf[i]);
        g_shown_mod[i] = mod;
        snprintf(t, sizeof t, "%s%s", buf_name(g_buf[i]), mod ? " *" : "");
        int tw = ui_text_at(g_win, ID_TABS, -10000, 0, t, 0); /* measure */
        int tabw = tw + 34, act = i == g_cur;
        int top = act ? 1 : 3;
        g_tab_x[i] = x;
        ui_fill(g_win, ID_TABS, x, top, tabw, TAB_H - top - (act ? 0 : 1), act ? 0xD4D0C8 : 0xC0BCB4);
        ui_fill(g_win, ID_TABS, x, top, tabw, 1, 0xFFFFFF);            /* raised edges */
        ui_fill(g_win, ID_TABS, x, top, 1, TAB_H - top - 1, 0xFFFFFF);
        ui_fill(g_win, ID_TABS, x + tabw - 1, top + 1, 1, TAB_H - top - 2, 0x404040);
        ui_fill(g_win, ID_TABS, x + tabw - 2, top + 1, 1, TAB_H - top - 2, 0x808080);
        if (act) ui_fill(g_win, ID_TABS, x + 1, TAB_H - 1, tabw - 3, 1, 0xD4D0C8); /* joins the page */
        ui_fill(g_win, ID_TABS, x + 6, top + 6, 8, 9, g_buf[i]->is_form ? 0x3A6EA5 : 0xFFFFFF); /* a tiny icon */
        if (!g_buf[i]->is_form) {
            ui_fill(g_win, ID_TABS, x + 6, top + 6, 8, 1, 0x808080);
            ui_fill(g_win, ID_TABS, x + 6, top + 14, 8, 1, 0x808080);
            ui_fill(g_win, ID_TABS, x + 6, top + 6, 1, 9, 0x808080);
            ui_fill(g_win, ID_TABS, x + 13, top + 6, 1, 9, 0x808080);
        }
        ui_text_at(g_win, ID_TABS, x + 18, top + 4, t, mod ? 0x800000 : 0x000000);
        x += tabw;
        if (x > w - 40) break;
    }
    g_tab_x[g_nbuf] = x;
}

static void status_message(const char *m) {
    snprintf(g_status_msg, sizeof g_status_msg, "%s", m);
    g_status_until = k_now_ms() + 4000;
}

static char g_status_shown[300];

static void update_status(void) {
    char t[300];
    buffer *b = cur();
    char where[60] = "";
    if (b && !b->is_form) {
        int st = ui_text_state(g_win, ID_CODE, -1);
        if (st >= 0) snprintf(where, sizeof where, "Ln %d, Col %d", UI_TS_LINE(st), UI_TS_COL(st));
    } else if (b) snprintf(where, sizeof where, "Form designer");
    const char *problem = b && !b->is_form ? assist_status(UI_TS_LINE(ui_text_state(g_win, ID_CODE, -1))) : "";
    const char *msg = g_status_msg[0] && k_now_ms() < g_status_until ? g_status_msg
                      : g_proc >= 0                                   ? (g_proc_is_build ? "Building..." : "Running...")
                      : problem[0]                                    ? problem
                                                                       : "Ready";
    snprintf(t, sizeof t, "%-50.200s     %s", msg, where);
    if (strcmp(t, g_status_shown)) {
        snprintf(g_status_shown, sizeof g_status_shown, "%s", t);
        ui_set_text(g_win, ID_STATUS, t);
    }
    for (int i = 0; i < g_nbuf; i++) /* a tab's star follows the editor */
        if (buf_modified(g_buf[i]) != g_shown_mod[i]) { tabs_paint(); break; }
}

static void update_title(void) {
    char t[400];
    buffer *b = cur();
    const char *f = b ? buf_name(b) : "";
    if (g_project[0]) snprintf(t, sizeof t, "%s - %.150s - Kestrel IDE", base_name(g_project), f);
    else snprintf(t, sizeof t, "%.150s - Kestrel IDE", b ? f : "Kestrel IDE");
    ui_set_title(g_win, t);
    tabs_paint();
}

static void show_designer(int on) {
    ui_show(g_win, ID_CODE, !on);
    static const int panel[] = { ID_DESIGN, ID_TOOLS_LABEL, ID_TOOLS, ID_PROPS_LABEL, ID_L_NAME, ID_P_NAME, ID_L_TEXT,
                                 ID_P_TEXT, ID_L_X, ID_P_X, ID_L_Y, ID_P_Y, ID_L_W, ID_P_W, ID_L_H, ID_P_H,
                                 ID_P_APPLY, ID_P_DELETE, ID_P_CODE, ID_HINT };
    for (size_t i = 0; i < sizeof panel / sizeof *panel; i++) ui_show(g_win, panel[i], on);
}

static void design_paint(void);
static void props_load(void);

static void show_buffer(int i) {
    assist_changed();
    sync_cur();
    g_cur = i;
    buffer *b = cur();
    if (!b) return;
    if (b->is_form) {
        g_sel = -1;
        g_tool = 0;
        ui_set_value(g_win, ID_TOOLS, 0);
        show_designer(1);
        design_paint();
        props_load();
    } else {
        show_designer(0);
        ui_set_text(g_win, ID_CODE, b->text ? b->text : "");
        ui_text_state(g_win, ID_CODE, strcmp(b->text ? b->text : "", b->saved ? b->saved : "") != 0);
        ui_set_value(g_win, ID_CODE, b->line > 0 ? b->line : 1);
    }
    /* select it in the file list */
    for (int k = 0; k < g_nfiles; k++)
        if (!strcmp(g_files[k], b->path)) ui_set_value(g_win, ID_FILES, k);
    update_title();
}

static int find_buffer(const char *path) {
    for (int i = 0; i < g_nbuf; i++)
        if (!strcmp(g_buf[i]->path, path)) return i;
    return -1;
}

/* open (or switch to) a file; returns its buffer index or -1 */
static int open_file(const char *p) {
    char path[1024];
    abs_path(p, path, sizeof path);
    int i = find_buffer(path);
    if (i >= 0) { show_buffer(i); return i; }
    if (g_nbuf == MAX_BUFS) { message("Too many open files."); return -1; }
    char *text;
    int r = read_file(path, &text);
    if (r < 0) {
        char m[1200];
        snprintf(m, sizeof m, "Cannot open %s:\n%s", path, strerror(-r));
        message(m);
        return -1;
    }
    buffer *b = calloc(1, sizeof *b);
    snprintf(b->path, sizeof b->path, "%s", path);
    b->is_form = ends_with(path, ".form");
    if (b->is_form) { form_parse(&b->f, text); free(text); }
    else { b->text = text; b->saved = strdup(text); }
    b->line = 1;
    g_buf[g_nbuf++] = b;
    show_buffer(g_nbuf - 1);
    return g_nbuf - 1;
}

static void new_untitled(const char *text) {
    if (g_nbuf == MAX_BUFS) return;
    buffer *b = calloc(1, sizeof *b);
    b->text = strdup(text);
    b->saved = strdup("");
    b->line = 1;
    g_buf[g_nbuf++] = b;
    show_buffer(g_nbuf - 1);
}

/* ---- the file list ---- */
static int file_order(const void *a, const void *b) {
    const char *x = a, *y = b;
    int fx = ends_with(x, ".form"), fy = ends_with(y, ".form");
    if (fx != fy) return fy - fx; /* forms first */
    return strcmp(x, y);
}

static int g_list_projects; /* the file list shows ~/Projects (no project open) */

static void refresh_files(void) {
    g_nfiles = 0;
    g_list_projects = 0;
    if (!g_project[0]) { /* the projects to open with a double click */
        static char buf[65536];
        char dir[1100];
        snprintf(dir, sizeof dir, "%s/Projects", g_home);
        int n = k_list(dir, buf, sizeof buf - 1);
        if (n > 0 && n < (int)sizeof buf) {
            buf[n] = 0;
            for (char *l = buf; *l && g_nfiles < MAX_BUFS;) {
                char *nl = strchr(l, '\n');
                if (nl) *nl = 0;
                if (l[0] == 'd') snprintf(g_files[g_nfiles++], 1024, "%s/%s", dir, l + 2);
                if (!nl) break;
                l = nl + 1;
            }
        }
        if (g_nfiles) {
            g_list_projects = 1;
            static char list[MAX_BUFS * 80];
            int o = 0;
            for (int i = 0; i < g_nfiles; i++)
                o += snprintf(list + o, sizeof list - (size_t)o, "[%s]\n", base_name(g_files[i]));
            ui_set_text(g_win, ID_FILES, list);
            ui_set_text(g_win, ID_FILES_LABEL, "Projects (double-click opens)");
            return;
        }
    }
    if (g_project[0]) {
        static char buf[65536];
        int n = k_list(g_project, buf, sizeof buf - 1);
        if (n > 0) {
            buf[n] = 0;
            for (char *l = buf; *l && g_nfiles < MAX_BUFS;) {
                char *nl = strchr(l, '\n');
                if (nl) *nl = 0;
                if ((l[0] == 'f' || l[0] == 'd') && l[2] != '.') /* every file and folder, not hidden ones */
                    snprintf(g_files[g_nfiles++], 1024, "%s/%s%s", g_project, l + 2, l[0] == 'd' ? "/" : "");
                if (!nl) break;
                l = nl + 1;
            }
        }
        qsort(g_files, (size_t)g_nfiles, sizeof g_files[0], file_order);
    }
    for (int i = 0; i < g_nbuf && g_nfiles < MAX_BUFS; i++) { /* open files outside the project */
        int known = 0;
        for (int k = 0; k < g_nfiles; k++) known |= !strcmp(g_files[k], g_buf[i]->path);
        if (!known && g_buf[i]->path[0]) snprintf(g_files[g_nfiles++], 1024, "%s", g_buf[i]->path);
    }
    static char list[MAX_BUFS * 120];
    int o = 0;
    for (int i = 0; i < g_nfiles; i++) {
        const char *bn = base_name(g_files[i]);
        int gen = 0; /* NAME.h made from NAME.form */
        if (ends_with(bn, ".h")) {
            char fp[1100];
            snprintf(fp, sizeof fp, "%.*s.form", (int)(strlen(g_files[i]) - 2), g_files[i]);
            gen = file_exists(fp);
        }
        o += snprintf(list + o, sizeof list - (size_t)o, "%s%s\n", bn, gen ? "  (from the form)" : "");
    }
    ui_set_text(g_win, ID_FILES, list);
    ui_set_text(g_win, ID_FILES_LABEL, g_project[0] ? base_name(g_project) : "Files");
    buffer *b = cur();
    for (int k = 0; b && k < g_nfiles; k++)
        if (!strcmp(g_files[k], b->path)) ui_set_value(g_win, ID_FILES, k);
}

/* ---- saving ---- */
static void props_apply(void);

static int save_buffer(buffer *b, int ask_name) {
    if (b == cur()) sync_cur();
    if (b == cur() && b->is_form) props_apply(); /* what is typed in the properties counts */
    if (!b->path[0] || ask_name) {
        char p[1024];
        const char *start = g_project[0] ? g_project : g_home;
        if (ui_file_dialog(g_win, UI_FILE_SAVE, "Save As", start, b->path[0] ? base_name(b->path) : "program.c",
                           b->is_form ? "*.form" : "*.c *.h", p, sizeof p) < 0) return 0;
        snprintf(b->path, sizeof b->path, "%s", p);
    }
    int r;
    if (b->is_form) r = save_form(b);
    else {
        r = write_file(b->path, b->text ? b->text : "");
        if (r == 0) {
            free(b->saved);
            b->saved = strdup(b->text ? b->text : "");
            if (b == cur()) ui_text_state(g_win, ID_CODE, 0);
        }
    }
    if (r < 0) {
        char m[1200];
        snprintf(m, sizeof m, "Cannot save %s:\n%s", b->path, strerror(-r));
        message(m);
        return 0;
    }
    char m[1200];
    snprintf(m, sizeof m, "Saved %s", b->path);
    status_message(m);
    refresh_files();
    update_title();
    return 1;
}

static int save_all(void) {
    sync_cur();
    for (int i = 0; i < g_nbuf; i++)
        if (buf_modified(g_buf[i]) && !save_buffer(g_buf[i], 0)) return 0;
    return 1;
}

/* 1 go on, 0 cancel */
static int ask_save_all(void) {
    sync_cur();
    int n = 0;
    for (int i = 0; i < g_nbuf; i++) n += buf_modified(g_buf[i]);
    if (!n) return 1;
    int r = ui_msgbox(g_win, "Kestrel IDE", "Do you want to save your changes?", UI_MB_YES_NO_CANCEL);
    if (r == UI_YES) return save_all();
    return r == UI_NO;
}

static void focus_editor(void) {
    buffer *b = cur();
    if (b && !b->is_form) ui_set_value(g_win, ID_CODE, UI_TS_LINE(ui_text_state(g_win, ID_CODE, -1)));
}

static int save_buffer(buffer *b, int ask_name);

/* close buffer i (asks about changes); 0 when cancelled */
static int close_buffer(int i) {
    if (i < 0 || i >= g_nbuf) return 0;
    if (i == g_cur) sync_cur();
    buffer *b = g_buf[i];
    if (buf_modified(b)) {
        char q[300];
        snprintf(q, sizeof q, "Save the changes to %s?", buf_name(b));
        int r = ui_msgbox(g_win, "Kestrel IDE", q, UI_MB_YES_NO_CANCEL);
        if (r == UI_CANCEL || (r == UI_YES && !save_buffer(b, 0))) return 0;
    }
    free(b->text);
    free(b->saved);
    free(b);
    memmove(&g_buf[i], &g_buf[i + 1], (size_t)(g_nbuf - i - 1) * sizeof *g_buf);
    g_nbuf--;
    int was = g_cur;
    g_cur = -1; /* nothing to sync from */
    if (!g_nbuf) new_untitled("");
    else {
        int next = was > i ? was - 1 : was == i ? (i < g_nbuf ? i : g_nbuf - 1) : was;
        show_buffer(next);
    }
    refresh_files();
    return 1;
}

/* ---- deleting and renaming files (KST-192) ---- */
static void close_all(void);
/* the open buffer of `path` is closed without asking (the file is gone) */
static void forget_buffer(const char *path) {
    int i = find_buffer(path);
    if (i < 0) return;
    if (i == g_cur) sync_cur();
    buffer *b = g_buf[i];
    free(b->text);
    free(b->saved);
    free(b);
    memmove(&g_buf[i], &g_buf[i + 1], (size_t)(g_nbuf - i - 1) * sizeof *g_buf);
    g_nbuf--;
    int was = g_cur;
    g_cur = -1;
    if (!g_nbuf) new_untitled("");
    else show_buffer(was > i ? was - 1 : was == i ? (i < g_nbuf ? i : g_nbuf - 1) : was);
}

/* a folder and everything in it */
static int remove_tree(const char *path) {
    k_stat_t st;
    if (k_stat(path, &st) == 0 && st.type == K_FT_DIR) {
        static char buf[65536];
        int n = k_list(path, buf, sizeof buf - 1);
        if (n < 0) return n;
        buf[n] = 0;
        char *copy = strdup(buf);
        for (char *l = copy, *nl; l && *l; l = nl) {
            nl = strchr(l, '\n');
            if (nl) *nl++ = 0;
            if (strlen(l) < 3) continue;
            char sub[1100];
            snprintf(sub, sizeof sub, "%s/%s", path, l + 2);
            int r = remove_tree(sub);
            if (r < 0) { free(copy); return r; }
        }
        free(copy);
    }
    return k_remove(path);
}

/* the file (or project) selected in the file list; NULL: none */
static const char *selected_file(char *out, int cap) {
    int i = ui_get_value(g_win, ID_FILES);
    if (i < 0 || i >= g_nfiles) {
        ui_msgbox(g_win, "Kestrel IDE", "Select a file in the list on the left first.", UI_MB_OK);
        return NULL;
    }
    snprintf(out, (size_t)cap, "%s", g_files[i]);
    size_t n = strlen(out);
    if (n > 1 && out[n - 1] == '/') out[n - 1] = 0; /* a folder */
    return out;
}

static void delete_file(void) {
    char path[1024], q[1300];
    if (!selected_file(path, sizeof path)) return;
    k_stat_t st;
    int dir = k_stat(path, &st) == 0 && st.type == K_FT_DIR;
    snprintf(q, sizeof q, dir ? "Delete the folder '%s' and everything in it?" : "Delete '%s'?", base_name(path));
    if (ui_msgbox(g_win, "Confirm Delete", q, UI_MB_YES_NO_CANCEL) != UI_YES) return;
    if (dir && g_project[0] && !strcmp(path, g_project)) { close_all(); g_project[0] = 0; new_untitled(""); }
    for (int i = g_nbuf - 1; i >= 0; i--) /* open files inside it */
        if (!strncmp(g_buf[i]->path, path, strlen(path)) &&
            (g_buf[i]->path[strlen(path)] == 0 || g_buf[i]->path[strlen(path)] == '/'))
            forget_buffer(g_buf[i]->path);
    int r = dir ? remove_tree(path) : k_remove(path);
    if (r < 0) {
        snprintf(q, sizeof q, "Cannot delete %s: %s", base_name(path), strerror(-r));
        ui_msgbox(g_win, "Kestrel IDE", q, UI_MB_OK);
    }
    refresh_files();
}

static void rename_file(void) {
    char path[1024], name[256], to[1300], m[1400];
    if (!selected_file(path, sizeof path)) return;
    if (ui_inputbox(g_win, "Rename", "New name:", base_name(path), name, sizeof name) < 0 || !name[0]) return;
    if (strchr(name, '/') || !strcmp(name, ".") || !strcmp(name, "..")) {
        ui_msgbox(g_win, "Rename", "A name cannot contain '/'.", UI_MB_OK);
        return;
    }
    const char *slash = strrchr(path, '/');
    snprintf(to, sizeof to, "%.*s/%s", slash ? (int)(slash - path) : 0, path, name);
    if (file_exists(to)) { ui_msgbox(g_win, "Rename", "There is already a file with that name.", UI_MB_OK); return; }
    int r = k_rename(path, to);
    if (r < 0) {
        snprintf(m, sizeof m, "Cannot rename %s: %s", base_name(path), strerror(-r));
        ui_msgbox(g_win, "Kestrel IDE", m, UI_MB_OK);
        return;
    }
    int i = find_buffer(path); /* an open file keeps its window, with the new name */
    if (i >= 0) snprintf(g_buf[i]->path, sizeof g_buf[i]->path, "%s", to);
    if (g_project[0] && !strcmp(path, g_project)) snprintf(g_project, sizeof g_project, "%s", to);
    refresh_files();
}

static void new_folder(void) {
    char name[256], p[1300], m[1400];
    const char *base = g_project[0] ? g_project : NULL;
    char projects[1100];
    if (!base) { snprintf(projects, sizeof projects, "%s/Projects", g_home); base = projects; }
    if (ui_inputbox(g_win, "New Folder", "Name:", "New Folder", name, sizeof name) < 0 || !name[0]) return;
    if (strchr(name, '/')) { ui_msgbox(g_win, "New Folder", "A name cannot contain '/'.", UI_MB_OK); return; }
    snprintf(p, sizeof p, "%s/%s", base, name);
    int r = k_mkdir(p);
    if (r < 0) { snprintf(m, sizeof m, "Cannot create %s: %s", name, strerror(-r)); ui_msgbox(g_win, "Kestrel IDE", m, UI_MB_OK); }
    refresh_files();
}

static void close_all(void) {
    for (int i = 0; i < g_nbuf; i++) { free(g_buf[i]->text); free(g_buf[i]->saved); free(g_buf[i]); }
    g_nbuf = 0;
    g_cur = -1;
}

/* ---- projects ---- */
static const char WIN_MAIN[] =
    "/* %s: a program with a window.\n"
    " * The window and its controls are in form.form: open it to design them\n"
    " * with the mouse. form.h is made from it; a double click on a control in\n"
    " * the designer adds its event handler below. F5 builds and runs. */\n"
    "#include <ui.h>\n"
    "#include <stdio.h>\n"
    "#include \"form.h\"\n"
    "\n"
    "int main(void)\n"
    "{\n"
    "    int win = form_create();\n"
    "    if (win < 0) return 1;\n"
    "    for (;;) {\n"
    "        ui_event2 ev;\n"
    "        if (ui_next(&ev, -1) < 0) break;\n"
    "        if (ev.type == UI_EV_CLOSE) break;\n"
    "        if (ev.type != UI_EV_COMMAND) continue;\n"
    "        switch (ev.id) {\n"
    "        case ID_HELLO: { /* button \"&Hello\" */\n"
    "            char name[64], text[100];\n"
    "            ui_get_text(win, ID_NAME, name, sizeof name);\n"
    "            snprintf(text, sizeof text, \"Hello, %%s!\", name[0] ? name : \"Kestrel\");\n"
    "            ui_set_text(win, ID_OUT, text);\n"
    "            break;\n"
    "        }\n"
    "        /* the designer adds event handlers here */\n"
    "        }\n"
    "    }\n"
    "    ui_close(win);\n"
    "    return 0;\n"
    "}\n";

static const char WIN_FORM[] =
    "# Kestrel form: open it in the Kestrel IDE to design it\n"
    "form \"%s\" 320 110\n"
    "label LABEL1 12 14 50 18 \"&Name:\"\n"
    "field ID_NAME 64 12 150 22 \"\"\n"
    "button ID_HELLO 228 11 80 24 \"&Hello\"\n"
    "label ID_OUT 12 56 296 18 \"\"\n";

static const char CON_MAIN[] =
    "/* %s: a program for the Kestrel Shell. F5 builds and runs it; its\n"
    " * output appears below. */\n"
    "#include <stdio.h>\n"
    "\n"
    "int main(int argc, char **argv)\n"
    "{\n"
    "    printf(\"Hello from %s!\\n\");\n"
    "    for (int i = 1; i < argc; i++) printf(\"argument %%d: %%s\\n\", i, argv[i]);\n"
    "    return 0;\n"
    "}\n";

static int valid_name(const char *s) {
    if (!*s) return 0;
    for (; *s; s++)
        if (!((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || (*s >= '0' && *s <= '9') || *s == '-' || *s == '_')) return 0;
    return 1;
}

static void open_project(const char *dir) {
    if (!ask_save_all()) return;
    close_all();
    abs_path(dir, g_project, sizeof g_project);
    k_chdir(g_project);
    refresh_files();
    /* open the form (window projects) and main.c */
    char p[1100];
    int opened = 0;
    for (int i = 0; i < g_nfiles; i++)
        if (ends_with(g_files[i], ".form")) { open_file(g_files[i]); opened = 1; break; }
    snprintf(p, sizeof p, "%s/main.c", g_project);
    if (file_exists(p)) { open_file(p); opened = 1; }
    else if (!opened && g_nfiles) open_file(g_files[0]);
    if (!g_nbuf) new_untitled("");
    refresh_files();
    char m[1200];
    snprintf(m, sizeof m, "Project %s (%s). F5 builds and runs it.", base_name(g_project), g_project);
    out_clear();
    out_line(m);
}

static void new_project(int window) {
    char name[64];
    if (ui_inputbox(g_win, window ? "New Window Project" : "New Console Project",
                    "Name of the program (letters, digits, - and _):", "myprogram", name, sizeof name) <= 0) return;
    if (!valid_name(name)) { message("A program name has letters, digits, - and _ only."); return; }
    char parent[1024], dir[1100], p[1200];
    snprintf(parent, sizeof parent, "%s/Projects", g_home);
    k_mkdir(parent);
    snprintf(dir, sizeof dir, "%s/%s", parent, name);
    if (file_exists(dir)) { message("A project of that name exists already: File > Open Project."); return; }
    int r = k_mkdir(dir);
    if (r < 0) { char m[1300]; snprintf(m, sizeof m, "Cannot make %s: %s", dir, strerror(-r)); message(m); return; }
    static char text[4096];
    if (window) {
        snprintf(text, sizeof text, WIN_FORM, name);
        snprintf(p, sizeof p, "%s/form.form", dir);
        write_file(p, text);
        form f;
        form_parse(&f, text);
        char *h = form_header(&f, p);
        snprintf(p, sizeof p, "%s/form.h", dir);
        write_file(p, h);
        free(h);
        snprintf(text, sizeof text, WIN_MAIN, name);
    } else snprintf(text, sizeof text, CON_MAIN, name, name);
    snprintf(p, sizeof p, "%s/main.c", dir);
    write_file(p, text);
    open_project(dir);
}

/* ---- build and run ---- */
static int start(const char *const *argv, int argc) {
    int h = k_open(g_log, K_O_WRITE | K_O_CREATE | K_O_TRUNC);
    if (h < 0) { out_line("ide: cannot write the output file"); return -1; }
    int io[3] = { -1, h, h };
    int p = k_spawn(argv, argc, io);
    k_close(h);
    g_log_read = 0;
    if (p < 0) {
        char m[300];
        snprintf(m, sizeof m, "cannot start %s: %s", argv[0], strerror(-p));
        out_line(m);
        return -1;
    }
    g_proc = p;
    ui_enable(g_win, CMD_STOP, 1);
    ui_enable(g_win, ID_TB_STOP, 1);
    return 0;
}

static void pump_output(void) {
    int h = k_open(g_log, K_O_READ);
    if (h < 0) return;
    static char buf[8192];
    long pos = 0;
    int n, changed = 0;
    while ((n = k_read(h, buf, sizeof buf)) > 0) {
        if (pos + n > g_log_read) {
            int skip = g_log_read > pos ? (int)(g_log_read - pos) : 0;
            out_add(buf + skip, n - skip);
            changed = 1;
        }
        pos += n;
    }
    g_log_read = pos;
    k_close(h);
    if (changed) out_set();
}

/* what to build: the project's .c files, else the current file */
static char g_target_dir[1024], g_target[200];

static void build(int then_run) {
    if (g_proc >= 0) { message("A program is still running (Build > Stop ends it)."); return; }
    if (!save_all()) return;
    static const char *argv[MAX_BUFS + 4];
    static char names[MAX_BUFS][256];
    int argc = 0;
    argv[argc++] = "cc";
    if (g_project[0]) {
        snprintf(g_target_dir, sizeof g_target_dir, "%s", g_project);
        snprintf(g_target, sizeof g_target, "%s", base_name(g_project));
        argv[argc++] = "-o";
        static char out[260];
        snprintf(out, sizeof out, "%s.kxe", g_target);
        argv[argc++] = out;
        int nsrc = 0;
        for (int i = 0; i < g_nfiles && argc < MAX_BUFS + 3; i++)
            if (ends_with(g_files[i], ".c") && !strncmp(g_files[i], g_project, strlen(g_project))) {
                snprintf(names[nsrc], sizeof names[nsrc], "%s", base_name(g_files[i]));
                argv[argc++] = names[nsrc++];
            }
        if (!nsrc) { message("The project has no .c file."); return; }
    } else {
        buffer *b = cur();
        if (!b || b->is_form || !ends_with(b->path, ".c")) { message("Build needs a C file (name.c) or a project."); return; }
        snprintf(g_target_dir, sizeof g_target_dir, "%.*s", (int)(base_name(b->path) - b->path - 1), b->path);
        if (!g_target_dir[0]) strcpy(g_target_dir, "/");
        snprintf(g_target, sizeof g_target, "%.*s", (int)strlen(base_name(b->path)) - 2, base_name(b->path));
        snprintf(names[0], sizeof names[0], "%s", base_name(b->path));
        argv[argc++] = names[0];
    }
    out_clear();
    char m[1400];
    snprintf(m, sizeof m, "Building %s in %s ...", g_target, g_target_dir);
    out_line(m);
    k_chdir(g_target_dir);
    g_proc_is_build = 1;
    g_run_after = then_run;
    start(argv, argc);
}

static void run_built(void) {
    char rel[300], m[1400];
    snprintf(rel, sizeof rel, "./%s.kxe", g_target);
    snprintf(m, sizeof m, "Running %s/%s.kxe ...", g_target_dir, g_target);
    out_line(m);
    k_chdir(g_target_dir);
    const char *argv[] = { rel };
    g_proc_is_build = 0;
    start(argv, 1);
}

/* A compiler message: wcc's "name.c(12): ..." or GCC's "name.c:12:5: error: ..."
 * (warnings too, not GCC's notes). Returns the line number, *name_len the
 * length of the file name; 0 for any other line. */
static int message_line(const char *line, size_t *name_len) {
    const char *e = strchr(line, '\n');
    size_t len = e ? (size_t)(e - line) : strlen(line);
    for (size_t i = 1; i < len; i++) {
        if (line[i] == '(' && isdigit((unsigned char)line[i + 1])) {
            const char *q = line + i + 1;
            while (isdigit((unsigned char)*q)) q++;
            if (q[0] == ')' && q[1] == ':') { *name_len = i; return atoi(line + i + 1); }
        }
        if (line[i] == ':' && isdigit((unsigned char)line[i + 1])) {
            const char *q = line + i + 1;
            while (isdigit((unsigned char)*q)) q++;
            if (*q == ':' && isdigit((unsigned char)q[1])) { q++; while (isdigit((unsigned char)*q)) q++; }
            if (*q != ':') continue;
            q++;
            while (*q == ' ') q++;
            if (strncmp(q, "error", 5) && strncmp(q, "warning", 7) && strncmp(q, "fatal error", 11)) continue;
            *name_len = i;
            return atoi(line + i + 1);
        }
    }
    return 0;
}

static int count_messages(void) {
    int n = 0;
    size_t nl;
    for (const char *p = g_out; p && *p; p = strchr(p, '\n'), p = p ? p + 1 : NULL)
        if (message_line(p, &nl) > 0) n++;
    return n;
}

static void finished(int code) {
    g_proc = -1;
    ui_enable(g_win, CMD_STOP, 0);
    ui_enable(g_win, ID_TB_STOP, 0);
    pump_output();
    char m[200];
    if (g_proc_is_build) {
        if (code == 0) {
            out_line("Build succeeded.");
            if (g_run_after) run_built();
        } else {
            snprintf(m, sizeof m, "Build failed: %d message(s). Double-click a message to go to its line.", count_messages());
            out_line(m);
        }
    } else {
        snprintf(m, sizeof m, "The program ended (exit code %d).", code);
        out_line(m);
    }
}

/* "name.c(12): ..." or "name.c:12:5: error: ..." -> open name.c, line 12 */
static void goto_message(void) {
    char line[600];
    if (ui_get_text(g_win, ID_OUT, line, sizeof line) <= 0) return;
    size_t nl;
    int n = message_line(line, &nl);
    if (n <= 0) return;
    line[nl] = 0;
    char path[1200];
    if (line[0] == '/') snprintf(path, sizeof path, "%s", line);
    else snprintf(path, sizeof path, "%s/%s", g_target_dir, line);
    if (open_file(path) < 0) return;
    if (!cur()->is_form) ui_set_value(g_win, ID_CODE, n);
}

/* ---- designer ---- */
#define DESIGN_BG 0x808080
#define FACE 0xD4D0C8
#define WHITE 0xFFFFFF
#define DARK 0x808080
#define BLACK 0x000000

static void frame(int x, int y, int w, int h, int tl, int br) {
    ui_fill(g_win, ID_DESIGN, x, y, w, 1, tl);
    ui_fill(g_win, ID_DESIGN, x, y, 1, h, tl);
    ui_fill(g_win, ID_DESIGN, x, y + h - 1, w, 1, br);
    ui_fill(g_win, ID_DESIGN, x + w - 1, y, 1, h, br);
}

static void text_mn(int x, int y, const char *s, int color) { /* without the & */
    char t[200];
    size_t o = 0;
    for (; *s && o + 1 < sizeof t; s++) {
        if (*s == '&' && s[1] && s[1] != '&') continue;
        t[o++] = *s == '\n' ? ' ' : *s;
    }
    t[o] = 0;
    ui_text_at(g_win, ID_DESIGN, x, y, t, color);
}

static void draw_ctl(const fctl *c, int ox, int oy) {
    int x = ox + c->x, y = oy + c->y;
    switch (c->kind) {
    case 1: text_mn(x, y + 2, c->text[0] ? c->text : c->name, c->text[0] ? BLACK : DARK); break;
    case 2:
        ui_fill(g_win, ID_DESIGN, x, y, c->w, c->h, FACE);
        frame(x, y, c->w, c->h, WHITE, BLACK);
        frame(x + 1, y + 1, c->w - 2, c->h - 2, FACE, DARK);
        text_mn(x + 8, y + (c->h - 13) / 2, c->text, BLACK);
        break;
    case 3: case 6: case 8: case 7:
        ui_fill(g_win, ID_DESIGN, x, y, c->w, c->h, WHITE);
        frame(x, y, c->w, c->h, DARK, WHITE);
        frame(x + 1, y + 1, c->w - 2, c->h - 2, BLACK, FACE);
        if (c->kind == 6) { /* list items */
            int yy = y + 3;
            const char *s = c->text;
            while (*s && yy + 13 < y + c->h) {
                const char *nl = strchr(s, '\n');
                char item[120];
                snprintf(item, sizeof item, "%.*s", (int)(nl ? nl - s : (long)strlen(s)), s);
                ui_text_at(g_win, ID_DESIGN, x + 4, yy, item, BLACK);
                yy += 13;
                if (!nl) break;
                s = nl + 1;
            }
        } else if (c->kind == 7) text_mn(x + 4, y + 4, "(canvas)", DARK);
        else text_mn(x + 4, y + 4, c->text, BLACK);
        break;
    case 9: case 13: /* output (grey), password (stars) */
        ui_fill(g_win, ID_DESIGN, x, y, c->w, c->h, c->kind == 9 ? FACE : WHITE);
        frame(x, y, c->w, c->h, DARK, WHITE);
        frame(x + 1, y + 1, c->w - 2, c->h - 2, BLACK, FACE);
        text_mn(x + 4, y + 4, c->kind == 13 ? "******" : c->text, BLACK);
        break;
    case 10: { /* drop-down: the first line and the arrow button */
        ui_fill(g_win, ID_DESIGN, x, y, c->w, c->h, WHITE);
        frame(x, y, c->w, c->h, DARK, WHITE);
        frame(x + 1, y + 1, c->w - 2, c->h - 2, BLACK, FACE);
        char first[120];
        const char *nl = strchr(c->text, '\n');
        snprintf(first, sizeof first, "%.*s", (int)(nl ? nl - c->text : (long)strlen(c->text)), c->text);
        ui_text_at(g_win, ID_DESIGN, x + 4, y + 4, first, BLACK);
        int bx = x + c->w - 18;
        ui_fill(g_win, ID_DESIGN, bx, y + 2, 16, c->h - 4, FACE);
        frame(bx, y + 2, 16, c->h - 4, WHITE, BLACK);
        ui_text_at(g_win, ID_DESIGN, bx + 5, y + 4, "v", BLACK);
        break;
    }
    case 11: /* group box: an etched frame with the title */
        frame(x, y + 6, c->w, c->h - 6, DARK, WHITE);
        frame(x + 1, y + 7, c->w - 2, c->h - 8, WHITE, DARK);
        ui_fill(g_win, ID_DESIGN, x + 6, y, (int)strlen(c->text) * 7 + 6, 13, FACE);
        text_mn(x + 9, y, c->text, BLACK);
        break;
    case 12: /* progress bar, a third full */
        frame(x, y, c->w, c->h, DARK, WHITE);
        ui_fill(g_win, ID_DESIGN, x + 2, y + 2, (c->w - 4) / 3, c->h - 4, 0x0A246A);
        break;
    case 4: case 5:
        ui_fill(g_win, ID_DESIGN, x, y + (c->h - 13) / 2, 13, 13, WHITE);
        frame(x, y + (c->h - 13) / 2, 13, 13, DARK, WHITE);
        text_mn(x + 18, y + (c->h - 13) / 2, c->text, BLACK);
        break;
    }
}

static void handles(int x, int y, int w, int h) {
    int pts[8][2] = { {x, y}, {x + w / 2, y}, {x + w, y}, {x, y + h / 2}, {x + w, y + h / 2}, {x, y + h}, {x + w / 2, y + h}, {x + w, y + h} };
    for (int i = 0; i < 8; i++) ui_fill(g_win, ID_DESIGN, pts[i][0] - 2, pts[i][1] - 2, 5, 5, i == 7 ? 0x0000C0 : BLACK);
}

static void design_paint(void) {
    buffer *b = cur();
    if (!b || !b->is_form) return;
    form *f = &b->f;
    ui_fill(g_win, ID_DESIGN, 0, 0, DESIGN_W, DESIGN_H, DESIGN_BG);
    int ox = FORM_X, oy = FORM_Y + CAPTION;
    /* the window: caption and client area */
    ui_fill(g_win, ID_DESIGN, FORM_X - 3, FORM_Y - 3, f->w + 6, f->h + CAPTION + 6, FACE);
    frame(FORM_X - 3, FORM_Y - 3, f->w + 6, f->h + CAPTION + 6, WHITE, BLACK);
    ui_fill(g_win, ID_DESIGN, FORM_X, FORM_Y, f->w, CAPTION - 1, 0x0A246A);
    ui_text_at(g_win, ID_DESIGN, FORM_X + 4, FORM_Y + 2, f->title, WHITE);
    for (int y = 0; y < f->h; y += 8) /* a light grid */
        for (int x = 0; x < f->w; x += 8) ui_fill(g_win, ID_DESIGN, ox + x, oy + y, 1, 1, 0xA0A0A0);
    for (int i = 0; i < f->n; i++) draw_ctl(&f->c[i], ox, oy);
    if (g_sel >= 0 && g_sel < f->n) handles(ox + f->c[g_sel].x - 1, oy + f->c[g_sel].y - 1, f->c[g_sel].w + 1, f->c[g_sel].h + 1);
    else handles(ox - 1, oy - 1, f->w + 1, f->h + 1);
}

static void set_num(int id, int v) {
    char t[16];
    snprintf(t, sizeof t, "%d", v);
    ui_set_text(g_win, id, t);
}

static void props_load(void) {
    buffer *b = cur();
    if (!b || !b->is_form) return;
    form *f = &b->f;
    if (g_sel >= 0 && g_sel < f->n) {
        fctl *c = &f->c[g_sel];
        ui_set_text(g_win, ID_P_NAME, c->name);
        ui_set_text(g_win, ID_P_TEXT, c->text);
        set_num(ID_P_X, c->x), set_num(ID_P_Y, c->y), set_num(ID_P_W, c->w), set_num(ID_P_H, c->h);
        ui_set_text(g_win, ID_L_TEXT, c->kind == 6 ? "Items (a,b):" : "Text:");
        ui_set_text(g_win, ID_PROPS_LABEL, KIND_NAMES[c->kind]);
        ui_enable(g_win, ID_P_DELETE, 1);
        ui_enable(g_win, ID_P_CODE, 1);
        ui_enable(g_win, ID_P_NAME, 1), ui_enable(g_win, ID_P_X, 1), ui_enable(g_win, ID_P_Y, 1);
    } else {
        ui_set_text(g_win, ID_P_NAME, "(the window)");
        ui_set_text(g_win, ID_P_TEXT, f->title);
        set_num(ID_P_X, 0), set_num(ID_P_Y, 0), set_num(ID_P_W, f->w), set_num(ID_P_H, f->h);
        ui_set_text(g_win, ID_L_TEXT, "Title:");
        ui_set_text(g_win, ID_PROPS_LABEL, "window");
        ui_enable(g_win, ID_P_DELETE, 0);
        ui_enable(g_win, ID_P_CODE, 0);
        ui_enable(g_win, ID_P_NAME, 0), ui_enable(g_win, ID_P_X, 0), ui_enable(g_win, ID_P_Y, 0);
    }
}

static int get_num(int id, int def) {
    char t[32];
    ui_get_text(g_win, id, t, sizeof t);
    return t[0] ? atoi(t) : def;
}

static int c_ident(const char *s) {
    if (!*s || (*s >= '0' && *s <= '9')) return 0;
    for (; *s; s++)
        if (!((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || (*s >= '0' && *s <= '9') || *s == '_')) return 0;
    return 1;
}

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

static void props_apply(void) {
    buffer *b = cur();
    if (!b || !b->is_form) return;
    form *f = &b->f;
    static form before;
    before = *f;
    char text[200];
    ui_get_text(g_win, ID_P_TEXT, text, sizeof text);
    /* "a,b,c" in a list's items -> lines */
    if (g_sel >= 0 && g_sel < f->n) {
        fctl *c = &f->c[g_sel];
        char name[48];
        ui_get_text(g_win, ID_P_NAME, name, sizeof name);
        if (strcmp(name, c->name)) {
            int dup = 0;
            for (int i = 0; i < f->n; i++) dup |= i != g_sel && !strcmp(f->c[i].name, name);
            if (!c_ident(name)) message("A name is a C name: letters, digits and _ (e.g. ID_OK).");
            else if (dup) message("Another control has that name.");
            else snprintf(c->name, sizeof c->name, "%s", name);
        }
        if (c->kind == 6) for (char *p = text; *p; p++) if (*p == ',') *p = '\n';
        snprintf(c->text, sizeof c->text, "%s", text);
        c->x = clampi(get_num(ID_P_X, c->x), 0, f->w - 4);
        c->y = clampi(get_num(ID_P_Y, c->y), 0, f->h - 4);
        c->w = clampi(get_num(ID_P_W, c->w), 4, f->w);
        c->h = clampi(get_num(ID_P_H, c->h), 4, f->h);
    } else {
        snprintf(f->title, sizeof f->title, "%s", text);
        f->w = clampi(get_num(ID_P_W, f->w), 80, DESIGN_W - FORM_X - 10);
        f->h = clampi(get_num(ID_P_H, f->h), 40, DESIGN_H - FORM_Y - CAPTION - 10);
    }
    if (memcmp(&before, f, sizeof *f)) b->dirty = 1;
    update_title();
    design_paint();
    props_load();
}

/* list items shown as "a,b" in the Text field */
static void props_text_for_list(void) {
    buffer *b = cur();
    if (!b || !b->is_form || g_sel < 0 || g_sel >= b->f.n || b->f.c[g_sel].kind != 6) return;
    char t[200];
    snprintf(t, sizeof t, "%s", b->f.c[g_sel].text);
    for (char *p = t; *p; p++) if (*p == '\n') *p = ',';
    ui_set_text(g_win, ID_P_TEXT, t);
}

static void new_ctl_name(form *f, int kind, char *out, size_t n) {
    for (int k = 1;; k++) {
        snprintf(out, n, "ID_%s%d", DEF_NAME[kind], k);
        int used = 0;
        for (int i = 0; i < f->n; i++) used |= !strcmp(f->c[i].name, out);
        if (!used) return;
    }
}

static int hit(form *f, int x, int y) {
    for (int i = f->n - 1; i >= 0; i--)
        if (x >= f->c[i].x && x < f->c[i].x + f->c[i].w && y >= f->c[i].y && y < f->c[i].y + f->c[i].h) return i;
    return -1;
}

static void add_handler(void);

static void design_mouse(const ui_event2 *ev) {
    buffer *b = cur();
    if (!b || !b->is_form) return;
    form *f = &b->f;
    int x = ev->x - FORM_X, y = ev->y - FORM_Y - CAPTION; /* in the form's client area */
    if (ev->type == UI_EV_MOUSE_DOWN && ev->extra == 1) {
        if (g_tool) { /* place a new control */
            if (f->n == MAX_CTLS) { message("A form holds at most 64 controls."); return; }
            if (x < 0 || y < 0 || x >= f->w || y >= f->h) return;
            fctl c = { .kind = g_tool, .x = x / 4 * 4, .y = y / 4 * 4, .w = DEF_W[g_tool], .h = DEF_H[g_tool] };
            new_ctl_name(f, g_tool, c.name, sizeof c.name);
            static const char *const deftext[] = { "", "Label", "&Button", "", "Check", "Option", "One\nTwo\nThree", "", "" };
            snprintf(c.text, sizeof c.text, "%s", deftext[g_tool]);
            if (c.x + c.w > f->w) c.x = f->w - c.w > 0 ? f->w - c.w : 0;
            if (c.y + c.h > f->h) c.y = f->h - c.h > 0 ? f->h - c.h : 0;
            f->c[f->n++] = c;
            g_sel = f->n - 1;
            g_tool = 0;
            ui_set_value(g_win, ID_TOOLS, 0);
            b->dirty = 1;
            update_title();
        } else {
            int64_t now = k_now_ms();
            int sel;
            if (g_sel >= 0 && g_sel < f->n && abs(x - (f->c[g_sel].x + f->c[g_sel].w)) <= 4 &&
                abs(y - (f->c[g_sel].y + f->c[g_sel].h)) <= 4) {
                sel = g_sel, g_drag = 2; /* the blue corner: resize */
            } else if (g_sel < 0 && abs(x - f->w) <= 5 && abs(y - f->h) <= 5) {
                sel = -1, g_drag = 3; /* the window's corner */
            } else {
                sel = hit(f, x, y);
                g_drag = sel >= 0 ? 1 : 0;
                if (sel >= 0) g_dx = x - f->c[sel].x, g_dy = y - f->c[sel].y;
            }
            int dbl = sel >= 0 && sel == g_last_down_sel && now - g_last_down < 450;
            g_last_down = now, g_last_down_sel = sel;
            g_sel = sel;
            if (dbl) { g_drag = 0; design_paint(); props_load(); props_text_for_list(); add_handler(); return; }
        }
        design_paint();
        props_load();
        props_text_for_list();
    } else if (ev->type == UI_EV_MOUSE_MOVE && ev->extra && g_drag) {
        if (g_drag == 1 && g_sel >= 0) {
            fctl *c = &f->c[g_sel];
            c->x = clampi((x - g_dx) / 4 * 4, 0, f->w - c->w > 0 ? f->w - c->w : 0);
            c->y = clampi((y - g_dy) / 4 * 4, 0, f->h - c->h > 0 ? f->h - c->h : 0);
        } else if (g_drag == 2 && g_sel >= 0) {
            fctl *c = &f->c[g_sel];
            c->w = clampi(x - c->x, 8, f->w - c->x);
            c->h = clampi(y - c->y, 8, f->h - c->y);
        } else if (g_drag == 3) {
            f->w = clampi(x / 4 * 4, 80, DESIGN_W - FORM_X - 10);
            f->h = clampi(y / 4 * 4, 40, DESIGN_H - FORM_Y - CAPTION - 10);
        }
        b->dirty = 1;
        design_paint();
    } else if (ev->type == UI_EV_MOUSE_UP && g_drag) {
        g_drag = 0;
        update_title();
        props_load();
        props_text_for_list();
    }
}

static void delete_ctl(void) {
    buffer *b = cur();
    if (!b || !b->is_form || g_sel < 0 || g_sel >= b->f.n) return;
    memmove(&b->f.c[g_sel], &b->f.c[g_sel + 1], (size_t)(b->f.n - g_sel - 1) * sizeof(fctl));
    b->f.n--;
    g_sel = -1;
    b->dirty = 1;
    update_title();
    design_paint();
    props_load();
}

static void design_key(const ui_event2 *ev) {
    buffer *b = cur();
    if (!b || !b->is_form) return;
    if (ev->type != UI_EV_KEY) return;
    if (ev->x == UI_KEY_DELETE) { delete_ctl(); return; }
    if (g_sel < 0 || g_sel >= b->f.n) return;
    fctl *c = &b->f.c[g_sel];
    int d = ev->y & UI_MOD_CTRL ? 4 : 1;
    if (ev->x == UI_KEY_LEFT) c->x = clampi(c->x - d, 0, b->f.w - c->w);
    else if (ev->x == UI_KEY_RIGHT) c->x = clampi(c->x + d, 0, b->f.w - c->w);
    else if (ev->x == UI_KEY_UP) c->y = clampi(c->y - d, 0, b->f.h - c->h);
    else if (ev->x == UI_KEY_DOWN) c->y = clampi(c->y + d, 0, b->f.h - c->h);
    else return;
    b->dirty = 1;
    design_paint();
    props_load();
}

/* the event handler of the selected control in main.c (made if missing) */
static void add_handler(void) {
    buffer *fb = cur();
    if (!fb || !fb->is_form || g_sel < 0 || g_sel >= fb->f.n) return;
    fctl c = fb->f.c[g_sel];
    if (c.kind == 1) { message("A label has no events. Give the control a name and use it from the code."); return; }
    if (fb->dirty && !save_buffer(fb, 0)) return; /* the header must know the name */
    char main_c[1100];
    snprintf(main_c, sizeof main_c, "%.*s/main.c", (int)(base_name(fb->path) - fb->path - 1), fb->path);
    if (open_file(main_c) < 0) return;
    buffer *b = cur();
    sync_cur();
    char needle[100];
    snprintf(needle, sizeof needle, "case %s:", c.name);
    char *at = strstr(b->text, needle);
    int line = 1;
    if (!at) {
        const char *marker = "/* the designer adds event handlers here */";
        char *m = strstr(b->text, marker);
        if (!m) {
            message("main.c has no line \"/* the designer adds event handlers here */\" inside its switch (ev.id): "
                    "add it where the handlers belong.");
            return;
        }
        while (m > b->text && m[-1] != '\n') m--; /* the marker's line */
        static const char *const what[] = { "", "", "clicked", "Enter pressed", "clicked (ui_get_value: 0/1)",
                                            "chosen", "item chosen (ev.x: the line, ev.y = 1: double click)",
                                            "clicked", "", "", "chosen (ui_get_value: the line)", "", "", "" };
        char add[600], q[260];
        put_quoted(q, sizeof q, c.text);
        snprintf(add, sizeof add, "        case %s: /* %s %s %s */\n            \n            break;\n", c.name,
                 KIND_NAMES[c.kind], q, what[c.kind]);
        size_t off = (size_t)(m - b->text), al = strlen(add), tl = strlen(b->text);
        char *t = malloc(tl + al + 1);
        memcpy(t, b->text, off);
        memcpy(t + off, add, al);
        memcpy(t + off + al, b->text + off, tl - off + 1);
        free(b->text);
        b->text = t;
        at = t + off;
        ui_set_text(g_win, ID_CODE, t);
    }
    for (const char *p = b->text; p < at; p++) line += *p == '\n';
    ui_set_value(g_win, ID_CODE, line + 1);
    update_title();
}

/* ---- the window ---- */
static const int TB_IDS[] = { ID_TB_NEW, ID_TB_OPEN, ID_TB_SAVE, ID_TB_SAVE_ALL, ID_TB_BUILD, ID_TB_RUN, ID_TB_STOP };
static const char *const TB_TEXT[] = { "New", "Open", "Save", "Save All", "Build (F7)", "Run (F5)", "Stop" };
static const int TB_W[] = { 50, 54, 50, 70, 80, 74, 50 };
static const int PANEL_LABELS[] = { ID_L_NAME, ID_L_TEXT, ID_L_X, ID_L_Y, ID_L_W, ID_L_H };
static const int PANEL_FIELDS[] = { ID_P_NAME, ID_P_TEXT, ID_P_X, ID_P_Y, ID_P_W, ID_P_H };

static void tabs_paint(void);

/* everything's place for a client area of W x H */
static void relayout(void) {
    if (W < 500) W = 500;
    if (H < 360) H = 360;
    TOP_H = H - TB_H - OUT_H - STATUS_H;
    int y0 = TB_H;
    ui_place(g_win, ID_FILES_LABEL, 6, y0 + 3, FILES_W - 6, 16);
    ui_place(g_win, ID_FILES, 0, y0 + 20, FILES_W, TOP_H - 20);
    ui_place(g_win, ID_TABS, MID_X, y0, W - MID_X, TAB_H);
    ui_place(g_win, ID_CODE, MID_X, y0 + TAB_H, W - MID_X, TOP_H - TAB_H);
    DESIGN_W = W - MID_X - PANEL_W - 4;
    DESIGN_H = TOP_H - TAB_H;
    ui_place(g_win, ID_DESIGN, MID_X, y0 + TAB_H, DESIGN_W, DESIGN_H);
    int px = W - PANEL_W, y = y0 + TAB_H + 2;
    ui_place(g_win, ID_TOOLS_LABEL, px, y, PANEL_W, 16);
    ui_place(g_win, ID_TOOLS, px, y + 16, PANEL_W, 200); /* the 14 tools without scrolling */
    y += 224;
    ui_place(g_win, ID_PROPS_LABEL, px, y, PANEL_W, 16);
    y += 20;
    for (int i = 0; i < 6; i++) {
        ui_place(g_win, PANEL_LABELS[i], px, y + 3, 64, 16);
        ui_place(g_win, PANEL_FIELDS[i], px + 66, y, PANEL_W - 66, 22);
        y += 26;
    }
    ui_place(g_win, ID_P_APPLY, px, y + 2, 70, 24);
    ui_place(g_win, ID_P_DELETE, px + 74, y + 2, 70, 24);
    ui_place(g_win, ID_P_CODE, px + 148, y + 2, 72, 24);
    ui_place(g_win, ID_HINT, px, y + 32, PANEL_W, 16);
    int oy = y0 + TOP_H;
    ui_place(g_win, ID_OUT_LABEL, 6, oy + 3, W - 12, 16);
    ui_place(g_win, ID_OUT, 0, oy + 20, W, OUT_H - 20);
    ui_place(g_win, ID_STATUS, 6, H - STATUS_H + 4, W - 12, 16);
    tabs_paint();
    design_paint();
}

static void make_window(void) {
    g_win = ui_window("Kestrel IDE", W, H, UI_CLIENT_SIZE | UI_MAXIMIZED);
    if (g_win < 0) k_exit(1);
    ui_menu(g_win, MENU);
    int x = 4;
    for (int i = 0; i < 7; i++) {
        ui_control(g_win, UI_BUTTON, x, 3, TB_W[i], 24, TB_TEXT[i], TB_IDS[i]);
        x += TB_W[i] + (i == 3 ? 16 : 4); /* a gap between files and build */
    }
    ui_control(g_win, UI_LABEL, 6, 0, FILES_W - 6, 16, "Files", ID_FILES_LABEL);
    ui_control(g_win, UI_LIST, 0, 0, FILES_W, 100, "", ID_FILES);
    ui_control(g_win, UI_CANVAS, MID_X, 0, 400, TAB_H, "", ID_TABS);
    ui_control(g_win, UI_CODE, MID_X, 0, 400, 100, "", ID_CODE);
    ui_control(g_win, UI_CANVAS, MID_X, 0, 400, 100, "", ID_DESIGN);
    ui_control(g_win, UI_LABEL, 0, 0, PANEL_W, 16, "Toolbox: pick one, click into the form", ID_TOOLS_LABEL);
    ui_control(g_win, UI_LIST, 0, 0, PANEL_W, 126, TOOLBOX, ID_TOOLS);
    ui_control(g_win, UI_LABEL, 0, 0, PANEL_W, 16, "window", ID_PROPS_LABEL);
    static const char *const names[] = { "Name:", "Text:", "Left:", "Top:", "Width:", "Height:" };
    for (int i = 0; i < 6; i++) {
        ui_control(g_win, UI_LABEL, 0, 0, 64, 16, names[i], PANEL_LABELS[i]);
        ui_control(g_win, UI_FIELD, 0, 0, PANEL_W - 66, 22, "", PANEL_FIELDS[i]);
    }
    ui_control(g_win, UI_BUTTON, 0, 0, 70, 24, "&Apply", ID_P_APPLY);
    ui_control(g_win, UI_BUTTON, 0, 0, 70, 24, "&Delete", ID_P_DELETE);
    ui_control(g_win, UI_BUTTON, 0, 0, 72, 24, "&Code", ID_P_CODE);
    ui_control(g_win, UI_LABEL, 0, 0, PANEL_W, 16, "Drag: move; blue corner: size", ID_HINT);
    ui_control(g_win, UI_LABEL, 0, 0, 400, 16, "Output (double-click a message to go to its line):", ID_OUT_LABEL);
    ui_control(g_win, UI_LIST, 0, 0, W, 100, "", ID_OUT);
    ui_control(g_win, UI_LABEL, 0, 0, W, 16, "Ready", ID_STATUS);
    ui_enable(g_win, CMD_STOP, 0);
    ui_enable(g_win, ID_TB_STOP, 0);
    show_designer(0);
    relayout();
}

static void open_example(const char *name) {
    char src[300], dst[1100], *text;
    snprintf(src, sizeof src, "/system/sdk/examples/%s", name);
    if (read_file(src, &text) < 0) { message("The example is missing."); return; }
    snprintf(dst, sizeof dst, "%s/%s", g_home, name); /* a copy to change */
    if (!file_exists(dst)) write_file(dst, text);
    free(text);
    open_file(dst);
    refresh_files();
}

static void open_any(void) {
    char p[1024];
    const char *start = g_project[0] ? g_project : g_home;
    if (ui_file_dialog(g_win, UI_FILE_OPEN, "Open File", start, "", "*.c *.h *.form *.txt", p, sizeof p) < 0) return;
    char projects[1100];
    size_t pl = (size_t)snprintf(projects, sizeof projects, "%s/Projects/", g_home);
    const char *rest = !strncmp(p, projects, pl) ? p + pl : NULL;
    const char *slash = rest ? strchr(rest, '/') : NULL;
    if (slash && (!g_project[0] || strncmp(p, g_project, strlen(g_project)))) { /* a file of a project: open it */
        char dir[1100];
        snprintf(dir, sizeof dir, "%.*s", (int)(slash - p), p);
        open_project(dir);
        if (strcmp(g_project, dir)) return; /* cancelled */
    }
    open_file(p);
    refresh_files();
}

static void new_file(void) {
    char p[1024];
    const char *start = g_project[0] ? g_project : g_home;
    if (ui_file_dialog(g_win, UI_FILE_SAVE, "New File (name.c, name.h or name.form)", start, "new.c", "*.c *.h *.form", p,
                       sizeof p) < 0) return;
    if (file_exists(p)) { open_file(p); return; }
    if (ends_with(p, ".form")) {
        form f;
        form_default(&f, "Window");
        char *t = form_text(&f);
        write_file(p, t);
        free(t);
        char hp[1100];
        snprintf(hp, sizeof hp, "%.*s.h", (int)(strlen(p) - 5), p);
        t = form_header(&f, p);
        write_file(hp, t);
        free(t);
    } else write_file(p, ends_with(p, ".h") ? "#pragma once\n\n" : "#include <stdio.h>\n\n");
    open_file(p);
    refresh_files();
}

/* the name the caret is in or behind (F1) */
static void word_at_caret(char *out, size_t cap) {
    int st = ui_text_state(g_win, ID_CODE, -1), line = UI_TS_LINE(st), col = UI_TS_COL(st);
    int n = ui_get_text(g_win, ID_CODE, NULL, 0);
    if (st < 0 || n < 0) return;
    char *t = malloc((size_t)n + 1);
    ui_get_text(g_win, ID_CODE, t, n + 1);
    char *p = t;
    for (int l = 1; l < line && p; l++) { p = strchr(p, '\n'); if (p) p++; }
    if (p) {
        char *c = p;
        for (int k = 1; k < col && *c && *c != '\n'; k++) c++; /* col counts characters: fine for names */
#define ID_CH(ch) ((ch) == '_' || isalnum((unsigned char)(ch)))
        char *b = c, *e = c;
        while (b > p && ID_CH(b[-1])) b--;
        while (ID_CH(*e)) e++;
        snprintf(out, cap, "%.*s", (int)(e - b), b);
#undef ID_CH
    }
    free(t);
}

int main(int argc, char **argv) {
    if (k_getcwd(g_home, sizeof g_home) < 0) strcpy(g_home, "/");
    make_window();
    char dd[900];
    if (k_datadir(dd, sizeof dd) < 0) strcpy(dd, ".");
    snprintf(g_log, sizeof g_log, "%s/output.txt", dd);
    k_stat_t st;
    if (argc > 1 && k_stat(argv[1], &st) == 0 && st.type == K_FT_DIR) open_project(argv[1]);
    else if (argc > 1) open_file(argv[1]);
    else {
        new_untitled("");
        out_line("Welcome! File > New Window Project makes a program with a window you design with the mouse;");
        out_line("File > New Console Project one for the shell. F5 builds and runs, F7 only builds.");
    }
    refresh_files();
    assist_init(g_win, ID_CODE, g_home);
    for (;;) {
        ui_event2 ev;
        int r = ui_next(&ev, 100);
        {
            buffer *b = cur();
            int is_c = b && !b->is_form && (!b->path[0] || ends_with(b->path, ".c") || ends_with(b->path, ".h"));
            assist_tick(b ? b->path : "", g_project, is_c);
            assist_event(NULL);
        }
        if (r > 0 && assist_event(&ev)) continue;
        if (g_proc >= 0) {
            int code = k_poll(g_proc);
            if (code != -11) finished(code);
            else pump_output();
        }
        update_status();
        if (r <= 0) continue;
        if (ev.type == UI_EV_RESIZE) {
            W = ev.x, H = ev.y;
            relayout();
            continue;
        }
        if (ev.type == UI_EV_CLOSE) {
            if (ask_save_all()) break;
            continue;
        }
        if (ev.id == ID_DESIGN) {
            if (ev.type == UI_EV_MOUSE_DOWN) props_apply(); /* typed but not applied yet */
            if (ev.type == UI_EV_KEY) design_key(&ev);
            else design_mouse(&ev);
            continue;
        }
        if (ev.id == ID_TABS) {
            if (ev.type == UI_EV_MOUSE_DOWN)
                for (int i = 0; i < g_nbuf; i++)
                    if (ev.x >= g_tab_x[i] && ev.x < g_tab_x[i + 1]) {
                        if (ev.extra == 2) close_buffer(i); /* middle button */
                        else if (i != g_cur) { show_buffer(i); focus_editor(); }
                        break;
                    }
            continue;
        }
        if (ev.type != UI_EV_COMMAND) continue;
        int tb = 0; /* toolbar buttons are the menu's commands */
        static const int tb_cmd[] = { CMD_NEW_FILE, CMD_OPEN, CMD_SAVE, CMD_SAVE_ALL, CMD_BUILD, CMD_RUN, CMD_STOP };
        for (int i = 0; i < 7; i++)
            if (ev.id == TB_IDS[i]) ev.id = tb_cmd[i], tb = 1;
        switch (ev.id) {
        case CMD_NEW_WIN_PROJECT: if (ask_save_all()) new_project(1); break;
        case CMD_NEW_CON_PROJECT: if (ask_save_all()) new_project(0); break;
        case CMD_OPEN_PROJECT: {
            char p[1024];
            char start[1100];
            snprintf(start, sizeof start, "%s/Projects", g_home);
            if (!file_exists(start)) snprintf(start, sizeof start, "%s", g_home);
            int r = ui_file_dialog(g_win, UI_FILE_FOLDER, "Open Project (choose its folder)", start, "", NULL, p, sizeof p);
            if (r >= 0) open_project(p);
            break;
        }
        case CMD_CLOSE_PROJECT:
            if (!ask_save_all()) break;
            close_all();
            g_project[0] = 0;
            new_untitled("");
            refresh_files();
            break;
        case CMD_NEW_FILE: new_file(); break;
        case CMD_OPEN: open_any(); break;
        case CMD_SAVE: if (cur()) save_buffer(cur(), 0); break;
        case CMD_SAVE_AS: if (cur()) save_buffer(cur(), 1); break;
        case CMD_SAVE_ALL: save_all(); break;
        case CMD_EXIT: if (ask_save_all()) goto out; break;
        case CMD_BUILD: build(0); break;
        case CMD_RUN: build(1); break;
        case CMD_STOP:
            if (g_proc >= 0) { k_kill(g_proc); finished(k_wait(g_proc)); out_line("Stopped."); }
            break;
        case CMD_GOTO:
            if (cur() && !cur()->is_form) {
                char ans[32], now[32];
                snprintf(now, sizeof now, "%d", ui_get_value(g_win, ID_CODE));
                if (ui_inputbox(g_win, "Go to Line", "Line number:", now, ans, sizeof ans) > 0 && atoi(ans) > 0)
                    ui_set_value(g_win, ID_CODE, atoi(ans));
            }
            break;
        case CMD_EXAMPLE_HELLO: open_example("hello.c"); break;
        case CMD_EXAMPLE_GREETER: open_example("greeter.c"); break;
        case CMD_EXAMPLE_PAINT: open_example("paint.c"); break;
        case CMD_REFERENCE: {
            char w[80] = "";
            buffer *b = cur();
            if (b && !b->is_form) word_at_caret(w, sizeof w);
            assist_reference(w);
            break;
        }
        case CMD_ABOUT:
            message("Kestrel IDE\n\n"
                    "Projects: a folder; all its .c files make NAME.kxe.\n"
                    "Forms: design a window with the mouse; NAME.form becomes NAME.h\n"
                    "(the control ids and NAME_create()). Double-click a control for its code.\n"
                    "F7 builds, F5 builds and runs. Programs are signed with your key; the\n"
                    "first time one needs a permission, Kestrel asks you.\n\n"
                    "While you type: errors are underlined in red (the mouse over one shows\n"
                    "why), names are completed (Ctrl+Space shows the list) and a function's\n"
                    "parameters are shown after '('. F1: the Library Reference.\n\n"
                    "Headers: /system/sdk/c/include (ui.h: windows and controls).");
            break;
        case ID_FILES:
            if (ev.y == 1 && ev.x >= 0 && ev.x < g_nfiles) { /* double click / Enter */
                if (g_list_projects) {
                    char dir[1024];
                    snprintf(dir, sizeof dir, "%s", g_files[ev.x]);
                    open_project(dir);
                } else if (g_files[ev.x][0] && g_files[ev.x][strlen(g_files[ev.x]) - 1] == '/') {
                    ko_open(g_files[ev.x]); /* a folder: in Explorer */
                } else open_file(g_files[ev.x]);
            }
            break;
        case ID_OUT:
            if (ev.y == 1) goto_message();
            break;
        case ID_TOOLS: g_tool = ev.x > 0 ? ev.x : 0; break;
        case ID_P_NAME: case ID_P_TEXT: case ID_P_X: case ID_P_Y: case ID_P_W: case ID_P_H: case ID_P_APPLY:
            props_apply();
            break;
        case ID_P_DELETE: delete_ctl(); break;
        case CMD_CLOSE_FILE: close_buffer(g_cur); break;
        case CMD_RENAME_FILE: rename_file(); break;
        case CMD_DELETE_FILE: delete_file(); break;
        case CMD_NEW_FOLDER: new_folder(); break;
        case ID_P_CODE: add_handler(); break;
        }
        if (tb) focus_editor();
    }
out:
    if (g_proc >= 0) k_kill(g_proc);
    assist_quit();
    ui_close(g_win);
    return 0;
}
