/* settings: the Control Panel window (KST-166): an icon for each part of
 * the settings, as in Windows 2000. Double-click or Enter opens a part in a
 * window of its own; "settings PART" opens one directly (cpl.h). */
#include "cpl.h"

enum { ID_VIEW = 1, ID_INFO };
#define W 560
#define H 400
#define CELL_W 104
#define CELL_H 80

typedef struct { const char *key, *name, *about; int icon; int (*open)(void); } part;

static const part PARTS[] = {
    {"programs", "Add/Remove Programs", "Install programs and remove them.", KI_ADDREMOVE, cpl_programs},
    {"time", "Date/Time", "Set the date, the time and the time zone.", KI_DATETIME, cpl_time},
    {"display", "Display", "Desktop background, screen saver, colours and the size of everything.", KI_DISPLAY, cpl_display},
    {"keyboard", "Keyboard", "Keyboard layout, how fast keys repeat.", KI_KEYBOARD, cpl_keyboard},
    {"mouse", "Mouse", "Buttons, double-click speed, pointer speed, touchpad.", KI_MOUSE, cpl_mouse},
    {"network", "Network", "The network connection and its addresses.", KI_NETWORK, cpl_network},
    {"permissions", "Permissions", "What each program may do; take permissions away.", KI_SECURITY, cpl_permissions},
    {"power", "Power Options", "When the screen turns off; the battery, its health and history.", KI_POWER, cpl_power},
    {"regional", "Regional Options", "How numbers, times and dates are shown.", KI_REGIONAL, cpl_regional},
    {"system", "System", "This computer: Kestrel, processor, memory, devices, its name.", KI_SYSTEM, cpl_system},
    {"users", "Users and Passwords", "Add and remove users, passwords, administrators.", KI_USERS, cpl_users},
};
#define NPARTS (int)(sizeof PARTS / sizeof PARTS[0])

static int g_win, g_w = W, g_h = H, g_sel = -1;
static unsigned long long g_last_click;

static int cols(void) { return g_w / CELL_W > 0 ? g_w / CELL_W : 1; }
static int cell_x(int i) { return 8 + (i % cols()) * CELL_W; }
static int cell_y(int i) { return 8 + (i / cols()) * CELL_H; }

static void paint(void) {
    ui_fill(g_win, ID_VIEW, 0, 0, g_w, g_h, 0xFFFFFF);
    for (int i = 0; i < NPARTS; i++) {
        int x = cell_x(i), y = cell_y(i);
        if (i == g_sel) ki_put_selected(g_win, ID_VIEW, PARTS[i].icon, x + (CELL_W - 32) / 2, y + 4, 32);
        else ki_put(g_win, ID_VIEW, PARTS[i].icon, x + (CELL_W - 32) / 2, y + 4, 32);
        /* the name under the icon, in up to two lines, centred */
        char a[48], b[48] = "";
        snprintf(a, sizeof a, "%s", PARTS[i].name);
        int wa = ui_text_at(g_win, ID_VIEW, -10000, -10000, a, 0);
        if (wa > CELL_W - 8) { /* break at the last blank that fits */
            char *sp = NULL;
            for (char *p = strchr(a, ' '); p; p = strchr(p + 1, ' ')) {
                *p = 0;
                int w = ui_text_at(g_win, ID_VIEW, -10000, -10000, a, 0);
                *p = ' ';
                if (w <= CELL_W - 8) sp = p;
            }
            if (sp) { snprintf(b, sizeof b, "%s", sp + 1); *sp = 0; }
            wa = ui_text_at(g_win, ID_VIEW, -10000, -10000, a, 0);
        }
        int wb = *b ? ui_text_at(g_win, ID_VIEW, -10000, -10000, b, 0) : 0;
        int fg = i == g_sel ? 0xFFFFFF : 0x000000;
        int tw = wa > wb ? wa : wb;
        if (i == g_sel) ui_fill(g_win, ID_VIEW, x + (CELL_W - tw) / 2 - 2, y + 40, tw + 4, *b ? 28 : 15, 0x0A246A);
        ui_text_at(g_win, ID_VIEW, x + (CELL_W - wa) / 2, y + 41, a, fg);
        if (*b) ui_text_at(g_win, ID_VIEW, x + (CELL_W - wb) / 2, y + 54, b, fg);
    }
    ui_set_text(g_win, ID_INFO, g_sel >= 0 ? PARTS[g_sel].about : "Choose a part of the settings: double-click it to open it.");
}

static void open_part(int i) {
    const char *argv[] = { "settings", PARTS[i].key };
    int p = k_spawn(argv, 2, NULL); /* a window of its own: several can be open */
    if (p >= 0) k_release(p);
    else PARTS[i].open(); /* (no "spawn" permission: open it here) */
}

static int hit(int x, int y) {
    for (int i = 0; i < NPARTS; i++)
        if (x >= cell_x(i) && x < cell_x(i) + CELL_W && y >= cell_y(i) && y < cell_y(i) + CELL_H - 8) return i;
    return -1;
}

int main(int argc, char **argv) {
    if (argc > 1) { /* one part */
        const char *k = argv[1];
        if (!strcmp(k, "desktop")) k = "display";
        if (!strcmp(k, "about")) k = "system";
        if (!strcmp(k, "security") && argc > 2) return cpl_security(argv[2]);
        for (int i = 0; i < NPARTS; i++)
            if (!strcmp(k, PARTS[i].key)) return PARTS[i].open();
    }
    g_win = ui_window("Control Panel", W, H, UI_CLIENT_SIZE);
    if (g_win < 0) return 1;
    ui_control(g_win, UI_CANVAS, 0, 0, W, H - 22, "", ID_VIEW);
    ui_control(g_win, UI_LABEL, 6, H - 18, W - 12, 16, "", ID_INFO);
    ui_anchor(g_win, ID_VIEW, UI_ANCHOR_LEFT | UI_ANCHOR_TOP | UI_ANCHOR_RIGHT | UI_ANCHOR_BOTTOM);
    ui_anchor(g_win, ID_INFO, UI_ANCHOR_LEFT | UI_ANCHOR_BOTTOM | UI_ANCHOR_RIGHT);
    ui_set_value(g_win, ID_VIEW, 0); /* keys go to the icons */
    paint();
    for (;;) {
        ui_event2 ev;
        if (ui_next(&ev, -1) <= 0 || ev.win != g_win) continue;
        if (ev.type == UI_EV_CLOSE) break;
        if (ev.type == UI_EV_RESIZE) { g_w = ev.x, g_h = ev.y - 22; paint(); continue; }
        if (ev.id != ID_VIEW) continue;
        if (ev.type == UI_EV_MOUSE_DOWN && (ev.extra & 0xFF) == 1) {
            int i = hit(ev.x, ev.y);
            unsigned long long now = (unsigned long long)k_now_ms();
            if (i >= 0 && i == g_sel && now - g_last_click < 500) open_part(i);
            g_last_click = now;
            g_sel = i;
            paint();
        } else if (ev.type == UI_EV_KEY) {
            int c = cols();
            if (ev.x == UI_KEY_RIGHT) g_sel = g_sel < NPARTS - 1 ? g_sel + 1 : g_sel;
            else if (ev.x == UI_KEY_LEFT) g_sel = g_sel > 0 ? g_sel - 1 : 0;
            else if (ev.x == UI_KEY_DOWN) g_sel = g_sel + c < NPARTS ? g_sel + c : g_sel;
            else if (ev.x == UI_KEY_UP) g_sel = g_sel - c >= 0 ? g_sel - c : g_sel;
            else if (ev.x == UI_KEY_ENTER && g_sel >= 0) open_part(g_sel);
            else continue;
            if (g_sel < 0) g_sel = 0;
            paint();
        }
    }
    ui_close(g_win);
    return 0;
}
