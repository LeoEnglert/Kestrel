/* login: "Log On to Kestrel" (KST-165). Shown when Kestrel starts with
 * more than one user or a password, and after Log Off. Only this program
 * may sign users in (its "session" permission); after that the desktop of
 * the user starts. */
#include <kestrel.h>
#include <ui.h>
#include <stdio.h>
#include <string.h>

enum { ID_BANNER = 1, ID_NAME, ID_PASS, ID_OK, ID_MSG, ID_USERS, ID_L1, ID_L2, ID_SHUTDOWN };
#define W 400
#define H 250

static void banner(int win) {
    ui_fill(win, ID_BANNER, 0, 0, W, 64, 0x0A246A);
    for (int i = 0; i < W; i++) ui_fill(win, ID_BANNER, i, 60, 1, 4, 0x0A246A + ((i * 0x90 / W) << 8) + (i * 0xC0 / W));
    ui_fill(win, ID_BANNER, 20, 12, 36, 36, 0xFFFFFF);
    ui_fill(win, ID_BANNER, 24, 16, 28, 28, 0x0A246A);
    for (int y = 0; y < 22; y++) ui_fill(win, ID_BANNER, 48 - y, 21 + y, y + 1, 1, 0xA6CAF0);
    ui_text_font(win, ID_BANNER, 70, 14, "Kestrel", 0xFFFFFF, UI_FONT_BOLD);
    ui_text_at(win, ID_BANNER, 70, 32, "Every program verified. Every user private.", 0xD0E0FF);
}

int main(void) {
    int win = ui_window("Log On to Kestrel", W, H, UI_CLIENT_SIZE);
    if (win < 0) return 1;
    ui_control(win, UI_CANVAS, 0, 0, W, 64, "", ID_BANNER);
    banner(win);
    ui_control(win, UI_LABEL, 20, 84, 90, 20, "&User name:", ID_L1);
    ui_control(win, UI_FIELD, 120, 82, 260, 22, "", ID_NAME);
    ui_control(win, UI_LABEL, 20, 116, 90, 20, "&Password:", ID_L2);
    ui_control(win, UI_PASSWORD, 120, 114, 260, 22, "", ID_PASS);
    ui_control(win, UI_LABEL, 20, 146, 360, 40, "", ID_MSG);
    ui_control(win, UI_BUTTON, 194, 210, 90, 24, "OK", ID_OK);
    ui_control(win, UI_BUTTON, 290, 210, 90, 24, "Sh&ut Down...", ID_SHUTDOWN); /* the Start menu is locked here (KST-238) */
    ui_set_value(win, ID_OK, 1);
    /* who can sign in */
    char users[4096] = "", hint[600] = "Users: ";
    int n = k_users(users, sizeof users);
    int count = 0;
    for (char *l = users; n > 0 && *l;) {
        char *nl = strchr(l, '\n');
        if (nl) *nl = 0;
        char name[40];
        snprintf(name, sizeof name, "%.*s", (int)strcspn(l, " "), l);
        if (count++ < 8) { strncat(hint, count > 1 ? ", " : "", sizeof hint - strlen(hint) - 1); strncat(hint, name, sizeof hint - strlen(hint) - 1); }
        if (count == 1) ui_set_text(win, ID_NAME, name); /* the first one */
        if (!nl) break;
        l = nl + 1;
    }
    ui_control(win, UI_LABEL, 20, 186, 260, 20, count ? hint : "", ID_USERS);
    ui_focus(win, ID_PASS);
    for (;;) {
        ui_event2 ev;
        if (ui_next(&ev, -1) <= 0) continue;
        if (ev.type == UI_EV_CLOSE) continue; /* someone must sign in (or Start > Shut Down) */
        if (ev.type != UI_EV_COMMAND) continue;
        if (ev.id == ID_NAME && ev.y == 1) { ui_focus(win, ID_PASS); continue; }
        if (ev.id == ID_SHUTDOWN) {
            if (ui_msgbox(win, "Shut Down Kestrel", "Do you want to shut down the computer?", UI_MB_YES_NO_CANCEL) == UI_YES) ui_shutdown();
            continue;
        }
        if (ev.id != ID_OK && !(ev.id == ID_PASS && ev.y == 1)) continue;
        char name[64], pw[256];
        ui_get_text(win, ID_NAME, name, sizeof name);
        ui_get_text(win, ID_PASS, pw, sizeof pw);
        ui_set_text(win, ID_MSG, "Signing in...");
        int rc = k_login(name, pw);
        memset(pw, 0, sizeof pw);
        if (rc == 0) { ui_close(win); return 0; }
        ui_set_text(win, ID_PASS, "");
        ui_set_text(win, ID_MSG, rc == -13 ? "The user name or password is incorrect.\nLetters in passwords must be typed using the correct case."
                                           : "Cannot sign in now.");
    }
}
