/* Compiled by cc inside Kestrel during tests/ui/test_kapi_ui.c: prints every
 * event of its controls. */
#include <stdio.h>
#include <kestrel_ui.h>

int main(void)
{
    int w = ui_window("Controls", 300, 200, UI_CLIENT_SIZE);
    if (w < 0) return 1;
    ui_menu(w, "&File\n  &Quit\t\t9\n");
    ui_control(w, UI_FIELD, 10, 10, 100, 22, "abc", 1);
    ui_control(w, UI_BUTTON, 120, 10, 75, 23, "&Go", 2);
    ui_control(w, UI_CHECK, 10, 40, 100, 18, "Check", 3);
    ui_control(w, UI_RADIO, 10, 60, 100, 18, "A", 4);
    ui_control(w, UI_RADIO, 10, 80, 100, 18, "B", 5);
    ui_control(w, UI_LIST, 120, 40, 100, 60, "x\ny\nz", 6);
    ui_control(w, UI_CANVAS, 10, 110, 100, 50, "", 7);
    ui_fill(w, 7, 0, 0, 100, 50, 0xFF0000);
    printf("ready\n");
    fflush(stdout);
    ui_event2 e;
    while (ui_next(&e, -1) > 0) {
        char t[64] = "";
        if (e.id != 7) ui_get_text(w, e.id, t, sizeof t);
        printf("%d %d %d %d %d %s\n", e.type, e.id, e.x, e.y, e.extra, t);
        fflush(stdout);
        if (e.type == UI_EV_CLOSE || e.id == 9) break;
    }
    printf("radio %d %d check %d list %d\n", ui_get_value(w, 4), ui_get_value(w, 5), ui_get_value(w, 3), ui_get_value(w, 6));
    return 0;
}
