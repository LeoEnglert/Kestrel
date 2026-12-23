/* welcome: the window Kestrel greets you with (KST-161). A verified program
 * like every other: started from /system/config/startup, and from the Start
 * menu (welcome --show). "Show at startup" is kept in its own data folder.
 *
 *   welcome [--show]
 */
#include <kestrel.h>
#include <ui.h>
#include <stdio.h>
#include <string.h>

enum { ID_HEADER = 1, ID_TEXT, ID_EXPLORER, ID_SHELL, ID_IDE, ID_SETTINGS, ID_STARTUP, ID_CLOSE };
#define W 500
#define H 360

static const char TEXT[] =
    "Kestrel is a desktop operating system on the Linux kernel. Every program\n"
    "- this window too - is native code that Kestrel verified before it ran,\n"
    "and it may only do what its permissions allow.\n"
    "\n"
    "Windows: drag the title bar, resize at the border, double-click the title\n"
    "bar to maximise. Alt+Tab switches, Alt+F4 closes, Ctrl+Esc or the Win key\n"
    "opens the Start menu.\n"
    "\n"
    "German keyboard: ä ö ü ß, AltGr for @ € { [ ] } \\ ~ |, dead keys ´ ^ `.";

static void hidden_path(char *out, int n) {
    char dir[900];
    if (k_datadir(dir, sizeof dir) < 0) dir[0] = 0;
    snprintf(out, (size_t)n, "%s/hidden", dir);
}

static int is_hidden(void) {
    char p[1000];
    k_stat_t st;
    hidden_path(p, sizeof p);
    return k_stat(p, &st) == 0;
}

static void set_hidden(int on) {
    char p[1000];
    hidden_path(p, sizeof p);
    if (!on) { k_remove(p); return; }
    int h = k_open(p, K_O_WRITE | K_O_CREATE | K_O_TRUNC);
    if (h >= 0) k_close(h);
}

static int g_win;

static void start(const char *prog) {
    const char *argv[] = { prog };
    int p = k_spawn(argv, 1, NULL);
    if (p >= 0) k_release(p);
    if (p < 0) {
        char m[200];
        snprintf(m, sizeof m, "Cannot start %s: %s", prog, strerror(-p));
        ui_msgbox(g_win, "Welcome", m, UI_MB_OK);
    }
}

static void header(int win) {
    ui_fill(win, ID_HEADER, 0, 0, W, 56, 0xFFFFFF);
    /* the logo: a kestrel's wing in the Windows blue */
    ui_fill(win, ID_HEADER, 12, 12, 32, 32, 0x0A246A);
    for (int i = 0; i < 12; i++) ui_fill(win, ID_HEADER, 16 + i * 2, 36 - i * 2, 24 - i * 2, 2, 0xA6CAF0);
    ui_text_at(win, ID_HEADER, 56, 14, "Welcome to Kestrel OS", 0x000000);
    ui_text_at(win, ID_HEADER, 56, 30, "Everything here is a verified program.", 0x808080);
    ui_fill(win, ID_HEADER, 0, 54, W, 1, 0x808080);
    ui_fill(win, ID_HEADER, 0, 55, W, 1, 0xFFFFFF);
}

int main(int argc, char **argv) {
    int show = argc > 1 && !strcmp(argv[1], "--show");
    if (!show && is_hidden()) return 0;
    int win = ui_window("Welcome to Kestrel", W, H, UI_CLIENT_SIZE);
    if (win < 0) return 1;
    g_win = win;
    ui_control(win, UI_CANVAS, 0, 0, W, 56, "", ID_HEADER);
    header(win);
    ui_control(win, UI_LABEL, 12, 66, W - 24, 200, TEXT, ID_TEXT);
    int y = H - 76, x = 12;
    ui_control(win, UI_BUTTON, x, y, 110, 24, "&Explorer", ID_EXPLORER);
    ui_control(win, UI_BUTTON, x + 116, y, 110, 24, "&Shell", ID_SHELL);
    ui_control(win, UI_BUTTON, x + 232, y, 110, 24, "&IDE", ID_IDE);
    ui_control(win, UI_BUTTON, x + 348, y, 128, 24, "Se&ttings", ID_SETTINGS);
    ui_control(win, UI_CHECK, 12, H - 34, 260, 20, "Show this window at &startup", ID_STARTUP);
    ui_set_value(win, ID_STARTUP, !is_hidden());
    ui_control(win, UI_BUTTON, W - 87, H - 36, 75, 24, "&Close", ID_CLOSE);
    ui_event2 ev;
    while (ui_next(&ev, -1) > 0) {
        if (ev.type == UI_EV_CLOSE) break;
        if (ev.type != UI_EV_COMMAND) continue;
        if (ev.id == ID_CLOSE) break;
        if (ev.id == ID_STARTUP) set_hidden(!ui_get_value(win, ID_STARTUP));
        if (ev.id == ID_EXPLORER) start("explorer");
        if (ev.id == ID_SHELL) start("terminal");
        if (ev.id == ID_IDE) start("ide");
        if (ev.id == ID_SETTINGS) start("settings");
    }
    ui_close(win);
    return 0;
}
