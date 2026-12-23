/* kestrel_icons.h: Kestrel's icon set for programs (KST-178): the pictures
 * (kestrel_iconart.h) and putting them on a canvas.
 *
 *   ki_put(win, canvas, KI_FOLDER, x, y, 32);   // or 16
 */
#ifndef KESTREL_ICONS_H
#define KESTREL_ICONS_H

#include <ui.h>
#include <kestrel_iconart.h>

/* Draws Kestrel icon id (KI_*) on canvas `canvas` of window win with its top-left corner at x, y, size 32 or 16 pixels (16 is scaled down from 32). */
static inline void ki_put(int win, int canvas, int id, int x, int y, int size) {
    unsigned big[KI_N * KI_N], small[16 * 16];
    ki_icon(id, big);
    if (size == 16) { ki_small(big, small); ui_pixels(win, canvas, x, y, 16, 16, small); }
    else ui_pixels(win, canvas, x, y, 32, 32, big);
}

/* a selected icon: Windows tints it with the selection colour */
static inline void ki_put_selected(int win, int canvas, int id, int x, int y, int size) {
    unsigned big[KI_N * KI_N], small[16 * 16];
    ki_icon(id, big);
    unsigned *p = big;
    int n = KI_N;
    if (size == 16) { ki_small(big, small); p = small, n = 16; }
    for (int i = 0; i < n * n; i++)
        if (p[i] != UI_PX_CLEAR && ((i / n + i % n) & 1))
            p[i] = 0x0A246A;
    ui_pixels(win, canvas, x, y, n, n, p);
}

#endif
