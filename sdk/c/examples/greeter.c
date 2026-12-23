/* A small window with controls.
 *
 *     cc greeter.c
 *     install greeter.kxe       (programs with windows must be installed)
 *     allow greeter ui
 *     greeter
 */
#include <stdio.h>
#include <string.h>
#include <ui.h>

enum { ID_NAME = 1, ID_HELLO, ID_LOUD, ID_LIST, ID_OUT, ID_QUIT, ID_ABOUT = 100 };

int main(void)
{
    int win = ui_window("Greeter", 330, 230, UI_CLIENT_SIZE);
    if (win < 0) {
        printf("greeter: no window (%d). Allow your programs windows: allow -k greeter.kxe log time ui\n", win);
        return 1;
    }
    ui_set_icon(win, "user");                   /* the caption and taskbar icon */
    ui_menu(win, "&Help\n  &About Greeter\t\t100\n");
    ui_label(win, 0, 10, 12, 80, 16, "Your name:");
    ui_field(win, ID_NAME, 90, 8, 140, 22, "");
    ui_button(win, ID_HELLO, 240, 8, 80, 23, "&Hello");
    ui_check(win, ID_LOUD, 10, 40, 150, 18, "Shout", 0);
    ui_list(win, ID_LIST, 10, 64, 150, 120, "Guten Morgen\nGuten Tag\nGuten Abend\nGute Nacht");
    ui_set_value(win, ID_LIST, 1);
    ui_output(win, ID_OUT, 170, 70, 150, 22, "");  /* shows text; can be copied, not changed */
    ui_button(win, ID_QUIT, 240, 195, 80, 23, "Close");
    ui_event2 ev;
    while (ui_next(&ev, -1) > 0) {
        if (ev.type == UI_EV_CLOSE || ui_clicked(&ev, ID_QUIT)) break;
        if (ev.type != UI_EV_COMMAND) continue;
        if (ui_clicked(&ev, ID_ABOUT)) {
            ui_msgbox(win, "About Greeter", "An example program for Kestrel.\nSource: /system/sdk/examples/greeter.c", UI_MB_OK);
            continue;
        }
        if (ev.id == ID_HELLO || ev.id == ID_NAME || ev.id == ID_LIST || ev.id == ID_LOUD) {
            char name[64], greeting[64], out[160];
            ui_get_text(win, ID_NAME, name, sizeof name);
            ui_get_text(win, ID_LIST, greeting, sizeof greeting);
            snprintf(out, sizeof out, "%s, %s%s", greeting, name[0] ? name : "Fremder",
                     ui_get_value(win, ID_LOUD) ? "!!!" : ".");
            if (ui_get_value(win, ID_LOUD))
                for (char *p = out; *p; p++)
                    if (*p >= 'a' && *p <= 'z') *p -= 32;
            ui_set_text(win, ID_OUT, out);
        }
    }
    ui_close(win);
    return 0;
}
