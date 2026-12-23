/* Paint with the mouse on a canvas.
 *
 *     cc paint.c
 *     install paint.kxe
 *     allow paint ui
 *     paint
 */
#include <ui.h>

enum { ID_CANVAS = 1, ID_BLACK, ID_RED, ID_BLUE, ID_GREEN, ID_THICK, ID_CLEAR };

#define W 400
#define H 280

int main(void)
{
    int win = ui_window("Paint", W + 100, H + 20, UI_CLIENT_SIZE);
    if (win < 0) return 1; /* no permission "ui": Kestrel tells the user how to allow it */
    ui_control(win, UI_CANVAS, 10, 10, W, H, "", ID_CANVAS);
    ui_control(win, UI_RADIO, W + 20, 10, 80, 18, "Black", ID_BLACK);
    ui_control(win, UI_RADIO, W + 20, 30, 80, 18, "Red", ID_RED);
    ui_control(win, UI_RADIO, W + 20, 50, 80, 18, "Blue", ID_BLUE);
    ui_control(win, UI_RADIO, W + 20, 70, 80, 18, "Green", ID_GREEN);
    ui_control(win, UI_CHECK, W + 20, 100, 80, 18, "Thick", ID_THICK);
    ui_control(win, UI_BUTTON, W + 20, 130, 70, 23, "Clear", ID_CLEAR);
    ui_text_at(win, ID_CANVAS, 8, 8, "Draw with the left mouse button.", 0x808080);

    static const int colors[] = { 0x000000, 0xD00000, 0x0030D0, 0x008000 };
    int color = colors[0], down = 0, lx = 0, ly = 0;
    ui_event2 ev;
    while (ui_next(&ev, -1) > 0) {
        if (ev.type == UI_EV_CLOSE) break;
        if (ev.type == UI_EV_COMMAND && ev.id >= ID_BLACK && ev.id <= ID_GREEN) color = colors[ev.id - ID_BLACK];
        if (ev.type == UI_EV_COMMAND && ev.id == ID_CLEAR) ui_fill(win, ID_CANVAS, 0, 0, W, H, 0xFFFFFF);
        if (ev.id != ID_CANVAS) continue;
        if (ev.type == UI_EV_MOUSE_DOWN && ev.extra == 1) { down = 1; lx = ev.x; ly = ev.y; }
        if (ev.type == UI_EV_MOUSE_UP) down = 0;
        if ((ev.type == UI_EV_MOUSE_MOVE || ev.type == UI_EV_MOUSE_DOWN) && down) {
            if (ui_get_value(win, ID_THICK))
                for (int d = -1; d <= 1; d++) {
                    ui_line(win, ID_CANVAS, lx + d, ly, ev.x + d, ev.y, color);
                    ui_line(win, ID_CANVAS, lx, ly + d, ev.x, ev.y + d, color);
                }
            else ui_line(win, ID_CANVAS, lx, ly, ev.x, ev.y, color);
            lx = ev.x;
            ly = ev.y;
        }
    }
    ui_close(win);
    return 0;
}
