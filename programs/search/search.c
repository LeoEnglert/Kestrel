/* search: Start > Search > For Files or Folders (KST-181).
 *
 *   search [FOLDER]
 *
 * Name (with * and ?), text the file contains, where to look; the results in
 * a table (Name, In Folder, Size, Modified): double-click opens a result in
 * its program, its folder in Explorer. Stop ends a search; the window stays
 * usable while it searches. */
#include <cmd.h>
#include <icons.h>
#include <open.h>
#include <ui.h>

enum { ID_ICON = 1, ID_L_NAME, ID_NAME, ID_L_TEXT, ID_TEXT, ID_L_IN, ID_IN, ID_BROWSE, ID_GO, ID_STOP, ID_RESULTS, ID_STATUS };
#define W 640
#define H 440
#define MAX_RESULTS 2000

static int g_win;
static char g_paths[MAX_RESULTS][300];
static int g_n, g_stop, g_seen;
static char *g_table;
static size_t g_table_len, g_table_cap;

static void table_add(const char *row) {
    size_t l = strlen(row);
    if (g_table_len + l + 2 > g_table_cap) {
        g_table_cap = (g_table_cap + l + 2) * 2;
        g_table = realloc(g_table, g_table_cap);
    }
    memcpy(g_table + g_table_len, row, l);
    g_table_len += l;
    g_table[g_table_len++] = '\n';
    g_table[g_table_len] = 0;
}

static void table_reset(void) {
    g_table_len = 0;
    table_add("Name:200\tIn Folder:220\tSize:70\tModified");
}

/* keep the window alive: Stop, moving, closing */
static int poll_ui(void) {
    ui_event2 ev;
    while (ui_next(&ev, 0) > 0) {
        if (ev.win != g_win) continue;
        if (ev.type == UI_EV_CLOSE) return -1;
        if (ev.type == UI_EV_COMMAND && ev.id == ID_STOP) g_stop = 1;
    }
    return 0;
}

static int contains(const char *path, const char *text) {
    if (!*text) return 1;
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    int len = 0;
    char *data = kc_slurp(f, &len);
    fclose(f);
    if (!data) return 0;
    int found = 0;
    size_t tl = strlen(text);
    for (int i = 0; i + (int)tl <= len && !found; i++) {
        size_t j = 0;
        while (j < tl && ((data[i + (int)j] | 32) == (text[j] | 32))) j++;
        found = j == tl;
    }
    free(data);
    return found;
}

static void walk(const char *dir, const char *pattern, const char *text, int depth) {
    if (g_stop || g_n >= MAX_RESULTS || depth > 24) return;
    int err = 0, pos = 0;
    char type, *name, *list = kc_list(dir, &err);
    if (!list) return;
    while (!g_stop && g_n < MAX_RESULTS && (name = kc_next(list, &pos, &type))) {
        if (!strcmp(name, ".") || !strcmp(name, "..")) continue;
        char path[1100];
        kc_join(dir, name, path, sizeof path);
        if (++g_seen % 200 == 0) {
            char m[160];
            snprintf(m, sizeof m, "Searching %.120s ...", dir);
            ui_set_text(g_win, ID_STATUS, m);
            if (poll_ui() < 0) g_stop = 2;
        }
        if (kc_match(pattern, name) && (type == 'd' ? !*text : contains(path, text))) {
            k_stat_t st;
            char row[600], size[32] = "", when[32] = "";
            if (k_stat(path, &st) == 0) {
                if (st.type != K_FT_DIR) kc_human(st.size, size, sizeof size);
                kc_fmt_time(st.mtime_ms, when, sizeof when);
            }
            snprintf(row, sizeof row, "%s%s\t%s\t%s\t%s", name, type == 'd' ? "/" : "", dir, size, when);
            table_add(row);
            snprintf(g_paths[g_n++], sizeof g_paths[0], "%s", path);
        }
        if (type == 'd') walk(path, pattern, text, depth + 1);
    }
    free(list);
}

int main(int argc, char **argv) {
    char start[1024];
    if (argc > 1) snprintf(start, sizeof start, "%s", argv[1]);
    else k_getcwd(start, sizeof start);
    g_win = ui_window("Search Results", W, H, UI_CLIENT_SIZE);
    if (g_win < 0) return 1;
    ui_control(g_win, UI_CANVAS, 10, 10, 32, 32, "", ID_ICON);
    ui_fill(g_win, ID_ICON, 0, 0, 32, 32, 0xD4D0C8);
    ki_put(g_win, ID_ICON, KI_SEARCH, 0, 0, 32);
    ui_control(g_win, UI_LABEL, 54, 8, 300, 18, "Search for files or folders &named:", ID_L_NAME);
    ui_control(g_win, UI_FIELD, 54, 26, 250, 22, "*", ID_NAME);
    ui_control(g_win, UI_LABEL, 54, 54, 300, 18, "Containing &text:", ID_L_TEXT);
    ui_control(g_win, UI_FIELD, 54, 72, 250, 22, "", ID_TEXT);
    ui_control(g_win, UI_LABEL, 330, 8, 200, 18, "&Look in:", ID_L_IN);
    ui_control(g_win, UI_FIELD, 330, 26, 220, 22, start, ID_IN);
    ui_control(g_win, UI_BUTTON, 556, 25, 75, 23, "&Browse...", ID_BROWSE);
    ui_control(g_win, UI_BUTTON, 330, 71, 100, 23, "Search &Now", ID_GO);
    ui_control(g_win, UI_BUTTON, 436, 71, 75, 23, "&Stop", ID_STOP);
    table_reset();
    ui_control(g_win, UI_TABLE, 10, 104, W - 20, H - 134, g_table, ID_RESULTS);
    ui_control(g_win, UI_LABEL, 10, H - 24, W - 20, 18, "Type what to look for and press Search Now.", ID_STATUS);
    ui_anchor(g_win, ID_RESULTS, UI_ANCHOR_LEFT | UI_ANCHOR_TOP | UI_ANCHOR_RIGHT | UI_ANCHOR_BOTTOM);
    ui_anchor(g_win, ID_STATUS, UI_ANCHOR_LEFT | UI_ANCHOR_BOTTOM);
    ui_enable(g_win, ID_STOP, 0);
    ui_set_value(g_win, ID_GO, 1);
    for (;;) {
        ui_event2 ev;
        if (ui_next(&ev, -1) <= 0 || ev.win != g_win) continue;
        if (ev.type == UI_EV_CLOSE) break;
        if (ev.type != UI_EV_COMMAND) continue;
        if (ev.id == ID_BROWSE) {
            char dir[1024];
            ui_get_text(g_win, ID_IN, dir, sizeof dir);
            if (ui_file_dialog(g_win, UI_FILE_FOLDER, "Look in", dir, "", NULL, dir, sizeof dir) > 0) ui_set_text(g_win, ID_IN, dir);
        } else if (ev.id == ID_GO || ((ev.id == ID_NAME || ev.id == ID_TEXT || ev.id == ID_IN) && ev.y == 1)) {
            char pattern[200], text[200], dir[1024], m[200];
            ui_get_text(g_win, ID_NAME, pattern, sizeof pattern);
            ui_get_text(g_win, ID_TEXT, text, sizeof text);
            ui_get_text(g_win, ID_IN, dir, sizeof dir);
            if (!*pattern) snprintf(pattern, sizeof pattern, "*");
            if (!strchr(pattern, '*') && !strchr(pattern, '?')) { /* a part of the name */
                char p2[210];
                snprintf(p2, sizeof p2, "*%s*", pattern);
                snprintf(pattern, sizeof pattern, "%s", p2);
            }
            g_n = g_seen = g_stop = 0;
            table_reset();
            ui_set_text(g_win, ID_RESULTS, g_table);
            ui_enable(g_win, ID_GO, 0), ui_enable(g_win, ID_STOP, 1);
            walk(dir, pattern, text, 0);
            if (g_stop == 2) break;
            ui_set_text(g_win, ID_RESULTS, g_table);
            ui_enable(g_win, ID_GO, 1), ui_enable(g_win, ID_STOP, 0);
            snprintf(m, sizeof m, "%d file(s) found%s.", g_n, g_stop ? " (stopped)" : g_n >= MAX_RESULTS ? " (the first ones)" : "");
            ui_set_text(g_win, ID_STATUS, m);
        } else if (ev.id == ID_RESULTS && ev.y == 1 && ev.x >= 0 && ev.x < g_n) {
            int rc = ko_open(g_paths[ev.x]);
            if (rc < 0) ui_msgbox(g_win, "Search", strerror(-rc), UI_MB_OK);
        }
    }
    ui_close(g_win);
    return 0;
}
