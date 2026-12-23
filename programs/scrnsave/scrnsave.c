/* scrnsave: the screen savers (Display Properties > Screen Saver, KST-166).
 * Kestrel starts it after the minutes set there without input; it covers
 * the whole screen and ends at a key press or when the mouse moves.
 *
 *   scrnsave blank | stars | kestrel
 */
#include <kestrel.h>
#include <ui.h>
#include <stdlib.h>
#include <string.h>

enum { ID_SCREEN = 1 };
#define NSTARS 160

static unsigned g_seed = 12345;
static int rnd(int n) { g_seed = g_seed * 1103515245u + 12345u; return (int)((g_seed >> 8) % (unsigned)n); }

int main(int argc, char **argv) {
    const char *mode = argc > 1 ? argv[1] : "blank";
    int win = ui_window("Screen Saver", 100, 100, UI_FULLSCREEN);
    if (win < 0) return 1;
    int w = 1280, h = 720;
    ui_event2 ev;
    /* the real size arrives first */
    while (ui_next(&ev, 200) > 0)
        if (ev.type == UI_EV_RESIZE) { w = ev.x, h = ev.y; break; }
    ui_control(win, UI_CANVAS, 0, 0, w, h, "", ID_SCREEN);
    ui_set_value(win, ID_SCREEN, 1); /* every key comes here */
    ui_fill(win, ID_SCREEN, 0, 0, w, h, 0);
    g_seed ^= (unsigned)k_now_ms();
    int sx[NSTARS], sy[NSTARS], sz[NSTARS];
    for (int i = 0; i < NSTARS; i++) sx[i] = rnd(2000) - 1000, sy[i] = rnd(2000) - 1000, sz[i] = rnd(900) + 100;
    int lx = w / 3, ly = h / 3, dx = 2, dy = 1, mx = -1, my = -1;
    for (;;) {
        int blank = strcmp(mode, "stars") && strcmp(mode, "kestrel"); /* "blank": black only (Turn off monitor) */
        int r = ui_next(&ev, blank ? 1000 : 40);
        if (r > 0) {
            if (ev.type == UI_EV_KEY || ev.type == UI_EV_CHAR || ev.type == UI_EV_MOUSE_DOWN || ev.type == UI_EV_CLOSE) break;
            if (ev.type == UI_EV_MOUSE_MOVE) {
                if (mx >= 0 && (abs(ev.x - mx) > 4 || abs(ev.y - my) > 4)) break; /* the mouse moved */
                mx = ev.x, my = ev.y;
            }
            continue;
        }
        if (!strcmp(mode, "stars")) { /* flying through the stars */
            for (int i = 0; i < NSTARS; i++) {
                int px = w / 2 + sx[i] * 300 / sz[i], py = h / 2 + sy[i] * 300 / sz[i];
                ui_fill(win, ID_SCREEN, px, py, 2, 2, 0);
                sz[i] -= 8;
                if (sz[i] < 20) sx[i] = rnd(2000) - 1000, sy[i] = rnd(2000) - 1000, sz[i] = 1000;
                px = w / 2 + sx[i] * 300 / sz[i], py = h / 2 + sy[i] * 300 / sz[i];
                int b = 255 - sz[i] / 4;
                if (b < 60) b = 60;
                int size = sz[i] < 300 ? 2 : 1;
                ui_fill(win, ID_SCREEN, px, py, size, size, b << 16 | b << 8 | b);
            }
        } else if (!strcmp(mode, "kestrel")) { /* the name wandering over the screen */
            ui_fill(win, ID_SCREEN, lx, ly, 120, 20, 0);
            lx += dx, ly += dy;
            if (lx < 0 || lx > w - 120) dx = -dx;
            if (ly < 0 || ly > h - 20) dy = -dy;
            ui_text_font(win, ID_SCREEN, lx, ly, "Kestrel", 0xA6CAF0, UI_FONT_BOLD);
        }
    }
    ui_close(win);
    return 0;
}
