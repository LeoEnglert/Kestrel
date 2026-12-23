/* Notes: the Kestrel text editor, a verified program with the permissions
 * "log time fs:read:/ fs:write:~ ui": it can read files, write only in your
 * folder and open windows. notes [FILE] */
#include <kestrel.h>
#include <ui.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_FILE (16 << 20)

enum { CMD_NEW = 1, CMD_OPEN, CMD_SAVE, CMD_SAVE_AS, CMD_EXIT, CMD_ABOUT };

static const char MENU[] =
    "&File\n"
    "  &New\tCtrl+N\t1\n"
    "  &Open...\tCtrl+O\t2\n"
    "  &Save\tCtrl+S\t3\n"
    "  Save &As...\t\t4\n"
    "  -\n"
    "  E&xit\t\t5\n"
    "&Edit\n"
    "  &Undo\tCtrl+Z\t0xE001\n"
    "  -\n"
    "  Cu&t\tCtrl+X\t0xE002\n"
    "  &Copy\tCtrl+C\t0xE003\n"
    "  &Paste\tCtrl+V\t0xE004\n"
    "  De&lete\tDel\t0xE005\n"
    "  -\n"
    "  Select &All\tCtrl+A\t0xE006\n"
    "&Help\n"
    "  &About Notes\t\t6\n";

static int g_win;
static char g_path[1024]; /* "" = Untitled */

static const char *base_name(void) {
    if (!g_path[0]) return "Untitled";
    const char *b = strrchr(g_path, '/');
    return b ? b + 1 : g_path;
}

static void update_title(void) {
    char t[300];
    snprintf(t, sizeof t, "%.200s - Notes", base_name());
    ui_set_title(g_win, t);
}

static void error_box(const char *what, const char *path, int err) {
    char msg[700];
    snprintf(msg, sizeof msg, "%s %s:\n%s", what, path, strerror(err));
    ui_msgbox(g_win, "Notes", msg, UI_MB_OK);
}

static int load_file(const char *path) {
    k_stat_t st;
    int r = k_stat(path, &st);
    if (r == 0 && st.size > MAX_FILE) r = -27; /* EFBIG */
    int h = r < 0 ? r : k_open(path, K_O_READ);
    if (h < 0) { error_box("Cannot open", path, -h); return 0; }
    char *buf = malloc((size_t)st.size + 1);
    int n = 0, got;
    while (buf && n < st.size && (got = k_read(h, buf + n, (int)st.size - n)) > 0) n += got;
    k_close(h);
    if (!buf) { error_box("Not enough memory for", path, 12); return 0; }
    ui_edit_set(g_win, buf, n);
    free(buf);
    snprintf(g_path, sizeof g_path, "%s", path);
    update_title();
    return 1;
}

/* Atomic save: write NAME.tmp, then rename over NAME. */
static int save_file(const char *path) {
    int n = ui_edit_get(g_win, NULL, 0);
    char *text = malloc((size_t)n + 1);
    if (!text) { error_box("Not enough memory to save", path, 12); return 0; }
    ui_edit_get(g_win, text, n);
    char tmp[1100];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    int h = k_open(tmp, K_O_WRITE | K_O_CREATE | K_O_TRUNC), r = h;
    if (h >= 0) {
        int off = 0;
        while (off < n && (r = k_write(h, text + off, n - off)) > 0) off += r;
        if (off == n) r = k_sync(h); /* on the disk before it replaces the old file */
        k_close(h);
        if (off == n && r == 0) r = k_rename(tmp, path);
        if (r < 0) k_remove(tmp);
    }
    free(text);
    if (r < 0) { error_box("Cannot save", path, -r); return 0; }
    if (path != g_path) snprintf(g_path, sizeof g_path, "%s", path);
    ui_edit_modified(g_win, 0);
    update_title();
    return 1;
}

/* the Open / Save As dialog, in the current file's folder */
static int ask_name(const char *title, const char *initial, char *out, int cap) {
    char dir[1024] = "";
    const char *name = initial;
    const char *slash = strrchr(initial, '/');
    if (slash) {
        snprintf(dir, sizeof dir, "%.*s", slash == initial ? 1 : (int)(slash - initial), initial);
        name = slash + 1;
    }
    return ui_file_dialog(g_win, strcmp(title, "Open") ? UI_FILE_SAVE : UI_FILE_OPEN, title, dir[0] ? dir : NULL, name,
                          NULL, out, cap) >= 0;
}

static int save(void) {
    if (g_path[0]) return save_file(g_path);
    char name[1024];
    if (!ask_name("Save As", "Untitled.txt", name, sizeof name)) return 0;
    return save_file(name);
}

/* Unsaved changes: 1 = go on, 0 = stay. */
static int may_discard(void) {
    if (ui_edit_modified(g_win, -1) <= 0) return 1;
    char q[400];
    snprintf(q, sizeof q, "The text in %.200s has changed.\n\nDo you want to save the changes?", base_name());
    int r = ui_msgbox(g_win, "Notes", q, UI_MB_YES_NO_CANCEL);
    if (r == UI_YES) return save();
    return r == UI_NO;
}

int main(int argc, char **argv) {
    g_win = ui_window("Untitled - Notes", 560, 400, 0);
    if (g_win < 0) { fprintf(stderr, "notes: no window (%s)\n", strerror(-g_win)); return 1; }
    ui_menu(g_win, MENU);
    ui_edit(g_win);
    if (argc > 1) load_file(argv[1]);
    for (;;) {
        ui_event ev;
        if (ui_wait(&ev, -1) <= 0) continue;
        if (ev.type == UI_EV_CLOSE) {
            if (may_discard()) break;
            continue;
        }
        char name[1024];
        switch (ev.id) {
        case CMD_NEW:
            if (may_discard()) { ui_edit_set(g_win, "", 0); g_path[0] = 0; update_title(); }
            break;
        case CMD_OPEN:
            if (may_discard() && ask_name("Open", "", name, sizeof name)) load_file(name);
            break;
        case CMD_SAVE: save(); break;
        case CMD_SAVE_AS:
            if (ask_name("Save As", g_path[0] ? g_path : "Untitled.txt", name, sizeof name)) save_file(name);
            break;
        case CMD_EXIT:
            if (may_discard()) { ui_close(g_win); return 0; }
            break;
        case CMD_ABOUT:
            ui_msgbox(g_win, "About Notes",
                      "Notes - the Kestrel text editor.\nVersion 0.3\n\n"
                      "A verified program: it may read files, write in your folder and open windows.",
                      UI_MB_OK);
            break;
        }
    }
    ui_close(g_win);
    return 0;
}
