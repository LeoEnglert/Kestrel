/* Event Viewer (KST-73): the security log and every program's permissions.
 *
 *   Security Log: what concerns the computer's safety, newest first --
 *     programs refused (changed signature, the Verifier), permissions asked,
 *     given or refused, permission and account changes, sign-ins, programs
 *     installed or removed, programs stopped by the isolation.
 *   Permissions: each program and what it may do now, in words.
 *
 * Double-click (or Enter) on a line shows it whole. Read only: changing a
 * program's permissions is "allow" (or the Permission question), and the log
 * cannot be cleared from here. */
#include <kestrel.h>
#include <ui.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    ID_TABS = 1, ID_LOG, ID_PERMS, ID_FILTER, ID_STATUS,
    CMD_REFRESH = 100, CMD_EXIT, CMD_ALL, CMD_FAILURES, CMD_ABOUT, CMD_DETAILS,
};

static const char MENU[] =
    "&Action\n"
    "  &Properties\tEnter\t105\n"
    "  &Refresh\tF5\t100\n"
    "  -\n"
    "  E&xit\t\t101\n"
    "&View\n"
    "  &All Events\t\t102\n"
    "  &Failures Only\t\t103\n"
    "&Help\n"
    "  &About Event Viewer\t\t104\n";

static int g_win, g_w = 760, g_h = 480, g_page, g_failures_only;

/* ---- the security log ---- */
typedef struct { char *date, *time, *type, *cat, *prog, *what; } event;
static char *g_log;      /* the log's text, cut into fields in place */
static event *g_ev;      /* newest first, after the filter */
static int g_nev, g_total, g_failed;

static const char *type_word(const char *t) {
    return !strcmp(t, "success") ? "Success Audit" : !strcmp(t, "failure") ? "Failure Audit" : "Information";
}

static void load_log(void) {
    free(g_log), free(g_ev);
    g_log = NULL, g_ev = NULL, g_nev = g_total = g_failed = 0;
    int need = k_security_log(NULL, 0);
    if (need < 0) return;
    g_log = malloc((size_t)need + 1);
    if (!g_log) return;
    int n = k_security_log(g_log, need + 1);
    if (n > need) n = need;
    g_log[n < 0 ? 0 : n] = 0;
    int lines = 0;
    for (char *p = g_log; *p; p++) lines += *p == '\n';
    g_ev = calloc((size_t)lines + 1, sizeof *g_ev);
    if (!g_ev) return;
    event *all = calloc((size_t)lines + 1, sizeof *all);
    if (!all) return;
    int na = 0;
    for (char *l = g_log; *l;) {
        char *nl = strchr(l, '\n');
        if (nl) *nl = 0;
        char *f[5] = {0};
        int k = 0;
        f[k++] = l;
        for (char *c = l; *c && k < 5; c++)
            if (*c == '\t') *c = 0, f[k++] = c + 1;
        if (k == 5) {
            char *sp = strchr(f[0], ' ');
            if (sp) *sp = 0;
            all[na++] = (event){f[0], sp ? sp + 1 : "", f[1], f[2], f[3], f[4]};
        }
        if (!nl) break;
        l = nl + 1;
    }
    g_total = na;
    for (int i = na - 1; i >= 0; i--) { /* newest first */
        int failed = !strcmp(all[i].type, "failure");
        g_failed += failed;
        if (!g_failures_only || failed) g_ev[g_nev++] = all[i];
    }
    free(all);
}

static void show_log(void) {
    size_t cap = 200 + (size_t)g_nev * 600;
    char *t = malloc(cap);
    if (!t) return;
    size_t k = (size_t)snprintf(t, cap, "Type:110\tDate:84\tTime:66\tCategory:84\tProgram:100\tDescription:600\n");
    for (int i = 0; i < g_nev && k < cap; i++) {
        event *e = &g_ev[i];
        k += (size_t)snprintf(t + k, cap - k, "%s\t%s\t%s\t%s\t%s\t%s\n", type_word(e->type), e->date, e->time,
                              e->cat, e->prog, e->what);
    }
    ui_set_text(g_win, ID_LOG, t);
    free(t);
}

/* ---- permissions ---- */
typedef struct { char prog[160], grants[400]; int changed; } perm;
static perm *g_perm;
static int g_nperm;

/* one grant in words */
static void grant_words(const char *g, char *out, size_t n) {
    static const struct { const char *g, *w; } W[] = {
        {"ui", "windows"}, {"log", "write to the system log"}, {"time", "the clock"},
        {"net", "the network"}, {"spawn", "start programs"}, {"procs", "see and end programs"},
        {"policy", "change permissions"}, {"install", "install programs"}, {"syslog", "read the system log"},
        {"users", "manage users"}, {"session", "sign users in"}, {"settings", "change settings"},
        {"fs:read:/", "read all files"}, {"fs:write:/", "change all files"},
        {"fs:read:~", "read your files"}, {"fs:write:~", "change your files"},
    };
    for (size_t i = 0; i < sizeof W / sizeof *W; i++)
        if (!strcmp(g, W[i].g)) { snprintf(out, n, "%s", W[i].w); return; }
    if (!strncmp(g, "fs:read:", 8)) snprintf(out, n, "read %s", g + 8);
    else if (!strncmp(g, "fs:write:", 9)) snprintf(out, n, "change %s", g + 9);
    else snprintf(out, n, "%s", g);
}

static void words_of(const char *grants, char *out, size_t n) {
    char copy[400], w[80];
    snprintf(copy, sizeof copy, "%s", grants);
    size_t k = 0;
    out[0] = 0;
    for (char *s = strtok(copy, " ,"); s && k < n; s = strtok(NULL, " ,")) {
        grant_words(s, w, sizeof w);
        k += (size_t)snprintf(out + k, n - k, "%s%s", k ? ", " : "", w);
    }
    if (!out[0]) snprintf(out, n, "nothing (only its own work)");
}

static void add_perm(const char *prog, const char *grants) {
    for (int i = 0; i < g_nperm; i++)
        if (!strcmp(g_perm[i].prog, prog)) return;
    perm *p = realloc(g_perm, (size_t)(g_nperm + 1) * sizeof *p);
    if (!p) return;
    g_perm = p;
    perm *x = &g_perm[g_nperm++];
    snprintf(x->prog, sizeof x->prog, "%s", prog);
    x->changed = grants[0] == '*';
    snprintf(x->grants, sizeof x->grants, "%s", grants + (x->changed ? 2 : 0));
}

static int perm_cmp(const void *a, const void *b) { return strcmp(((const perm *)a)->prog, ((const perm *)b)->prog); }

static void load_perms(void) {
    free(g_perm);
    g_perm = NULL, g_nperm = 0;
    static char list[64 * 1024], saved[64 * 1024];
    char grants[400];
    /* the system's programs (/system/programs/NAME.kxe) and the installed
     * ones (/programs/NAME/NAME.kxe) */
    static const char *const DIRS[] = {"/system/programs", "/programs"};
    int n;
    for (int dir = 0; dir < 2; dir++) {
        n = k_list(DIRS[dir], list, sizeof list - 1);
        if (n <= 0) continue;
        list[n < (int)sizeof list - 1 ? n : (int)sizeof list - 1] = 0;
        char *save = NULL;
        for (char *l = strtok_r(list, "\n", &save); l; l = strtok_r(NULL, "\n", &save)) {
            char name[100];
            snprintf(name, sizeof name, "%s", l + 2);
            char *dot = strrchr(name, '.');
            if (dir == 0) {
                if (l[0] != 'f' || !dot || strcmp(dot, ".kxe")) continue;
                *dot = 0;
            } else if (l[0] != 'd') continue;
            if (k_policy_effective(name, grants, sizeof grants) >= 0) add_perm(name, grants);
        }
    }
    /* what was allowed for single files and signing keys */
    n = k_policy_list(saved, sizeof saved - 1);
    if (n > 0) {
        saved[n < (int)sizeof saved - 1 ? n : (int)sizeof saved - 1] = 0;
        for (char *l = strtok(saved, "\n"); l; l = strtok(NULL, "\n")) {
            char *sp = strchr(l, ' ');
            if (sp) *sp = 0;
            if (!strncmp(l, "sha256:", 7) || !strncmp(l, "key:", 4)) {
                snprintf(grants, sizeof grants, "* %s", sp ? sp + 1 : "");
                add_perm(l, grants);
            }
        }
    }
    qsort(g_perm, (size_t)g_nperm, sizeof *g_perm, perm_cmp);
}

static void show_perms(void) {
    size_t cap = 200 + (size_t)g_nperm * 900;
    char *t = malloc(cap), w[700];
    if (!t) return;
    size_t k = (size_t)snprintf(t, cap, "Program:150\tMay:470\tSet by:110\n");
    for (int i = 0; i < g_nperm && k < cap; i++) {
        words_of(g_perm[i].grants, w, sizeof w);
        const char *by = !strncmp(g_perm[i].prog, "sha256:", 7) ? "allowed (one file)"
                         : !strncmp(g_perm[i].prog, "key:", 4) ? "allowed (signing key)"
                         : g_perm[i].changed ? "an administrator" : "Kestrel (default)";
        char name[40];
        snprintf(name, sizeof name, "%.24s%s", g_perm[i].prog, strlen(g_perm[i].prog) > 24 ? "..." : "");
        k += (size_t)snprintf(t + k, cap - k, "%s\t%s\t%s\n", name, w, by);
    }
    ui_set_text(g_win, ID_PERMS, t);
    free(t);
}

/* ---- the window ---- */
static void status(void) {
    char s[200];
    if (g_page == 0)
        snprintf(s, sizeof s, "Security Log: %d event(s) shown, %d in all, %d failure(s)", g_nev, g_total, g_failed);
    else
        snprintf(s, sizeof s, "Permissions: %d program(s) and allowed files", g_nperm);
    ui_set_text(g_win, ID_STATUS, s);
}

static void layout(int w, int h) {
    g_w = w, g_h = h;
    int tx = 6, ty = 6, tw = w - 12, th = h - 30;
    ui_place(g_win, ID_TABS, tx, ty, tw, th);
    ui_place(g_win, ID_LOG, tx + 8, ty + 28, tw - 16, th - 36);
    ui_place(g_win, ID_PERMS, tx + 8, ty + 28, tw - 16, th - 36);
    ui_place(g_win, ID_STATUS, 6, h - 20, w - 12, 16);
}

static void show_page(int page) {
    g_page = page;
    ui_show(g_win, ID_LOG, page == 0);
    ui_show(g_win, ID_PERMS, page == 1);
    ui_set_value(g_win, ID_TABS, page);
    status();
}

static void refresh(void) {
    load_log(), show_log();
    load_perms(), show_perms();
    status();
}

static void details(void) {
    char m[1600], w[700];
    if (g_page == 0) {
        int i = ui_get_value(g_win, ID_LOG);
        if (i < 0 || i >= g_nev) return;
        event *e = &g_ev[i];
        snprintf(m, sizeof m, "Date: %s   Time: %s\nType: %s\nCategory: %s\nProgram: %s\n\n%s", e->date, e->time,
                 type_word(e->type), e->cat, e->prog, e->what);
        ui_msgbox(g_win, "Event Properties", m, UI_MB_OK);
    } else {
        int i = ui_get_value(g_win, ID_PERMS);
        if (i < 0 || i >= g_nperm) return;
        words_of(g_perm[i].grants, w, sizeof w);
        snprintf(m, sizeof m, "%s\n\nIt may: %s.\n\nPermissions: %s\n\nTo change them, an administrator types in the Shell:\n"
                 "allow %s PERMISSIONS", g_perm[i].prog, w, g_perm[i].grants[0] ? g_perm[i].grants : "(none)",
                 g_perm[i].prog);
        ui_msgbox(g_win, "Program Permissions", m, UI_MB_OK);
    }
}

int main(void) {
    g_win = ui_window("Event Viewer", g_w, g_h, UI_CLIENT_SIZE);
    if (g_win < 0) return 1;
    ui_set_icon(g_win, "settings");
    ui_menu(g_win, MENU);
    ui_control(g_win, UI_TABS, 0, 0, 10, 10, "Security Log\nPermissions", ID_TABS);
    ui_control(g_win, UI_TABLE, 0, 0, 10, 10, "Type\n", ID_LOG);
    ui_control(g_win, UI_TABLE, 0, 0, 10, 10, "Program\n", ID_PERMS);
    ui_label(g_win, ID_STATUS, 0, 0, 10, 10, "");
    layout(g_w, g_h);
    refresh();
    show_page(0);

    ui_event2 ev;
    for (;;) {
        if (ui_next(&ev, -1) < 0) break;
        if (ev.type == UI_EV_CLOSE || ui_clicked(&ev, CMD_EXIT)) break;
        if (ev.type == UI_EV_RESIZE) { layout(ev.x, ev.y); continue; }
        if (ev.type != UI_EV_COMMAND) continue;
        switch (ev.id) {
        case ID_TABS: show_page(ev.x); break;
        case ID_LOG: case ID_PERMS: if (ev.y == 1) details(); break;
        case CMD_DETAILS: details(); break;
        case CMD_REFRESH: refresh(); break;
        case CMD_ALL: g_failures_only = 0; refresh(); break;
        case CMD_FAILURES: g_failures_only = 1; refresh(); break;
        case CMD_ABOUT:
            ui_msgbox(g_win, "About Event Viewer",
                      "Kestrel Event Viewer\n\nThe security log (/system/logs/security.log) and what each program may do.",
                      UI_MB_OK);
            break;
        }
    }
    ui_close(g_win);
    return 0;
}
