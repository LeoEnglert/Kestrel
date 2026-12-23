/* run: Start > Run... (KST-181), as in Windows 2000.
 *
 * Type the name of a program, a folder, a document or a web address and
 * Kestrel opens it: folders in Explorer, files in their program, web
 * addresses in the browser, programs with windows start, other commands run
 * in a Kestrel Shell window. The last commands are kept (drop-down list).
 *
 * run --open TEXT: what was typed in the Start menu (KST-237): opened at
 * once; only when Kestrel cannot find it does the dialog come, with the text
 * and the message. */
#include <kestrel.h>
#include <icons.h>
#include <open.h>
#include <ui.h>
#include <stdio.h>
#include <string.h>

enum { ID_ICON = 1, ID_TEXT, ID_LABEL, ID_OPEN, ID_OK, ID_CANCEL, ID_BROWSE };
#define W 350
#define H 150
#define HISTORY 10

static int g_win;
static char g_hist[HISTORY][256];
static int g_nhist;

static void hist_path(char *out, int n) {
    char dir[900];
    if (k_datadir(dir, sizeof dir) < 0) dir[0] = 0;
    snprintf(out, (size_t)n, "%s/history", dir);
}

static void hist_load(void) {
    char p[1000], line[256];
    hist_path(p, sizeof p);
    FILE *f = fopen(p, "r");
    if (!f) return;
    while (g_nhist < HISTORY && fgets(line, sizeof line, f)) {
        line[strcspn(line, "\n")] = 0;
        if (*line) snprintf(g_hist[g_nhist++], sizeof g_hist[0], "%s", line);
    }
    fclose(f);
}

static void hist_save(const char *cmd) {
    char p[1000];
    hist_path(p, sizeof p);
    FILE *f = fopen(p, "w");
    if (!f) return;
    fprintf(f, "%s\n", cmd);
    for (int i = 0, n = 1; i < g_nhist && n < HISTORY; i++)
        if (strcmp(g_hist[i], cmd)) fprintf(f, "%s\n", g_hist[i]), n++;
    fclose(f);
}

int main(int argc, char **argv) {
    hist_load();
    char typed[512] = "";
    if (argc >= 3 && !strcmp(argv[1], "--open")) {
        for (int i = 2; i < argc; i++)
            snprintf(typed + strlen(typed), sizeof typed - strlen(typed), "%s%s", i > 2 ? " " : "", argv[i]);
        if (ko_run(typed) >= 0) {
            hist_save(typed);
            return 0;
        }
    }
    g_win = ui_window("Run", W, H, UI_CLIENT_SIZE);
    if (g_win < 0) return 1;
    ui_control(g_win, UI_CANVAS, 12, 14, 32, 32, "", ID_ICON);
    ui_fill(g_win, ID_ICON, 0, 0, 32, 32, 0xD4D0C8);
    ki_put(g_win, ID_ICON, KI_RUN, 0, 0, 32);
    ui_control(g_win, UI_LABEL, 56, 14, W - 66, 36,
               "Type the name of a program, folder, document, or\nweb address, and Kestrel will open it for you.", ID_TEXT);
    ui_control(g_win, UI_LABEL, 12, 64, 40, 20, "&Open:", ID_LABEL);
    ui_control(g_win, UI_FIELD, 56, 61, W - 68, 22, typed[0] ? typed : g_nhist ? g_hist[0] : "", ID_OPEN);
    ui_control(g_win, UI_BUTTON, W - 3 * 81 - 6, H - 34, 75, 23, "OK", ID_OK);
    ui_control(g_win, UI_BUTTON, W - 2 * 81 - 6, H - 34, 75, 23, "Cancel", ID_CANCEL);
    ui_control(g_win, UI_BUTTON, W - 81 - 6, H - 34, 75, 23, "&Browse...", ID_BROWSE);
    ui_set_value(g_win, ID_OK, 1);
    if (typed[0]) {
        char m[700];
        snprintf(m, sizeof m, "Kestrel cannot find '%s'. Make sure you typed the name correctly,\nand then try again.", typed);
        ui_msgbox(g_win, typed, m, UI_MB_OK);
    }
    for (;;) {
        ui_event2 ev;
        if (ui_next(&ev, -1) <= 0 || ev.win != g_win) continue;
        if (ev.type == UI_EV_CLOSE || (ev.type == UI_EV_COMMAND && ev.id == ID_CANCEL)) break;
        if (ev.type != UI_EV_COMMAND) continue;
        if (ev.id == ID_BROWSE) {
            char path[1024];
            if (ui_file_dialog(g_win, UI_FILE_OPEN, "Browse", "/system/programs", "", NULL, path, sizeof path) > 0)
                ui_set_text(g_win, ID_OPEN, path);
            continue;
        }
        if (ev.id == ID_OK || (ev.id == ID_OPEN && ev.y == 1)) {
            char cmd[512];
            ui_get_text(g_win, ID_OPEN, cmd, sizeof cmd);
            int rc = ko_run(cmd);
            if (rc < 0) {
                char m[700];
                snprintf(m, sizeof m, "Kestrel cannot find '%s'. Make sure you typed the name correctly,\nand then try again.", cmd);
                ui_msgbox(g_win, cmd, m, UI_MB_OK);
                continue;
            }
            hist_save(cmd);
            break;
        }
    }
    ui_close(g_win);
    return 0;
}
