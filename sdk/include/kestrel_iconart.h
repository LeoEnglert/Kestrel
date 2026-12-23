/* kestrel_iconart.h: Kestrel's icon set (KST-178, KST-182), the pictures only:
 * plain C, used by programs (kestrel_icons.h) and by the window manager.
 * Formerly kestrel_icons.h, original art in the
 * Windows 2000 manner: 32x32, dark outlines, light from the top left.
 *
 *   unsigned px[32 * 32];
 *   ki_icon(KI_FOLDER, px);              // UI_PX_CLEAR where nothing is
 *   ui_pixels(win, canvas, x, y, 32, 32, px);
 *   ki_put(win, canvas, KI_FOLDER, x, y, 16);   // or 32; 16 is scaled down
 */
#ifndef KESTREL_ICONART_H
#define KESTREL_ICONART_H

#ifndef UI_PX_CLEAR
#define UI_PX_CLEAR 0x01000000u /* a transparent pixel */
#endif

enum {
    KI_COMPUTER, KI_FOLDER, KI_FOLDER_OPEN, KI_FILE, KI_TEXT, KI_SOURCE, KI_PROGRAM, KI_SHELL, KI_HOME,
    KI_CONTROL_PANEL, KI_DRIVE, KI_DISPLAY, KI_MOUSE, KI_KEYBOARD, KI_DATETIME, KI_REGIONAL, KI_USERS,
    KI_ADDREMOVE, KI_SYSTEM, KI_NETWORK, KI_FOLDER_OPTIONS, KI_FONTS, KI_ADMIN_TOOLS, KI_SECURITY, KI_POWER,
    KI_USER, KI_INFO, KI_WARNING, KI_ERROR, KI_PICTURE, KI_RECYCLE, KI_TERMINAL_SETTINGS,
    KI_NOTES, KI_IDE, KI_CALC, KI_PAINT, KI_BROWSER, KI_HELP, KI_SEARCH, KI_RUN, KI_TASKMGR, KI_DOCUMENTS,
    KI_LOGOFF, KI_SHUTDOWN, KI_WELCOME, KI_COUNT
};

/* ---- the painter ---- */
#define KI_N 32
#define KI_BLACK 0x000000
#define KI_DARK 0x404040
#define KI_GRAY 0x808080
#define KI_SILVER 0xC0C0C0
#define KI_FACE 0xD4D0C8
#define KI_WHITE 0xFFFFFF
#define KI_NONE 0xFFFFFFFFu /* ki_ellipse2/ki_disc: leave the inside */

/* Sets one pixel of a KI_N x KI_N icon buffer to colour c (0xRRGGBB); outside the buffer: nothing. */
static inline void ki_px(unsigned *b, int x, int y, unsigned c) {
    if (x >= 0 && y >= 0 && x < KI_N && y < KI_N) b[y * KI_N + x] = c;
}
/* Fills a w x h rectangle at x, y with colour c (clipped to the icon). */
static inline void ki_rect(unsigned *b, int x, int y, int w, int h, unsigned c) {
    for (int j = y; j < y + h; j++)
        for (int i = x; i < x + w; i++) ki_px(b, i, j, c);
}
/* A 1 pixel outline of a w x h rectangle at x, y in colour c; the inside stays. */
static inline void ki_frame(unsigned *b, int x, int y, int w, int h, unsigned c) {
    ki_rect(b, x, y, w, 1, c); ki_rect(b, x, y + h - 1, w, 1, c);
    ki_rect(b, x, y, 1, h, c); ki_rect(b, x + w - 1, y, 1, h, c);
}
/* filled box with a 1 px outline */
static inline void ki_box(unsigned *b, int x, int y, int w, int h, unsigned fill, unsigned line) {
    ki_rect(b, x, y, w, h, fill);
    ki_frame(b, x, y, w, h, line);
}
/* raised: white top/left inside, grey bottom/right inside, black outline */
static inline void ki_bevel(unsigned *b, int x, int y, int w, int h, unsigned fill) {
    ki_box(b, x, y, w, h, fill, KI_BLACK);
    ki_rect(b, x + 1, y + 1, w - 2, 1, KI_WHITE); ki_rect(b, x + 1, y + 1, 1, h - 2, KI_WHITE);
    ki_rect(b, x + 1, y + h - 2, w - 2, 1, KI_GRAY); ki_rect(b, x + w - 2, y + 1, 1, h - 2, KI_GRAY);
}
/* A 1 pixel line from x0, y0 to x1, y1 (both ends included) in colour c. */
static inline void ki_line(unsigned *b, int x0, int y0, int x1, int y1, unsigned c) {
    int dx = x1 > x0 ? x1 - x0 : x0 - x1, dy = y1 > y0 ? y0 - y1 : y1 - y0;
    int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1, e = dx + dy;
    for (;;) {
        ki_px(b, x0, y0, c);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * e;
        if (e2 >= dy) { e += dy; x0 += sx; }
        if (e2 <= dx) { e += dx; y0 += sy; }
    }
}
/* ellipse centred at (cx, cy) (half pixels allowed: pass doubled values) */
static inline void ki_ellipse2(unsigned *b, int cx2, int cy2, int rx2, int ry2, unsigned fill, unsigned line) {
    for (int y = 0; y < KI_N; y++)
        for (int x = 0; x < KI_N; x++) {
            long dx = 2 * x + 1 - cx2, dy = 2 * y + 1 - cy2;
            long v = dx * dx * ry2 * ry2 + dy * dy * rx2 * rx2, r = (long)rx2 * rx2 * ry2 * ry2;
            if (v > r) continue;
            long ix = rx2 - 2, iy = ry2 - 2; /* 1 px inside */
            long vi = ix > 0 && iy > 0 ? dx * dx * iy * iy + dy * dy * ix * ix : 0, ri = ix * ix * iy * iy;
            unsigned c = ix > 0 && iy > 0 && vi <= ri ? fill : line;
            if (c != KI_NONE) ki_px(b, x, y, c);
        }
}
/* A circle of radius r around cx, cy: filled with fill (KI_NONE: hollow), outlined with line. */
static inline void ki_disc(unsigned *b, int cx, int cy, int r, unsigned fill, unsigned line) {
    ki_ellipse2(b, 2 * cx + 1, 2 * cy + 1, 2 * r + 1, 2 * r + 1, fill, line);
}
/* Fills a w x h rectangle with a vertical gradient from c0 at the top to c1 at the bottom. */
static inline void ki_vgrad(unsigned *b, int x, int y, int w, int h, unsigned c0, unsigned c1) {
    for (int j = 0; j < h; j++) {
        unsigned c = 0;
        for (int s = 0; s < 24; s += 8) {
            int a = (int)(c0 >> s & 255), z = (int)(c1 >> s & 255);
            c |= (unsigned)(a + (z - a) * j / (h > 1 ? h - 1 : 1)) << s;
        }
        ki_rect(b, x, y + j, w, 1, c);
    }
}

/* ---- parts ---- */
static inline void ki_folder_at(unsigned *b, int x, int y, int w, int h) {
    unsigned back = 0xC8A040, front = 0xFFE080, line = 0x7F6010;
    ki_box(b, x, y + 2, w * 2 / 5, 4, back, line);                /* tab */
    ki_box(b, x, y + 4, w, h - 4, back, line);                     /* back */
    ki_box(b, x, y + 8, w, h - 8, front, line);                    /* front */
    ki_rect(b, x + 1, y + 9, w - 2, 1, 0xFFF4C0);                  /* light edge */
    ki_rect(b, x + 1, y + h - 2, w - 2, 1, 0xE0B850);
}
/* A screen part (bevelled monitor with a stand) in a w x h box at x, y; screen: the colour of its display. */
static inline void ki_monitor_at(unsigned *b, int x, int y, int w, int h, unsigned screen) {
    ki_bevel(b, x, y, w, h, KI_FACE);
    ki_box(b, x + 3, y + 3, w - 6, h - 7, screen, KI_DARK);
    ki_px(b, x + w - 5, y + h - 3, 0x00C000);
    int sw = w / 3;
    ki_box(b, x + (w - sw) / 2, y + h, sw, 2, KI_GRAY, KI_BLACK);
    ki_bevel(b, x + (w - sw * 2) / 2, y + h + 2, sw * 2, 3, KI_FACE);
}
/* A sheet of paper with a folded top-right corner in a w x h box at x, y. */
static inline void ki_sheet_at(unsigned *b, int x, int y, int w, int h) {
    ki_box(b, x, y, w, h, KI_WHITE, KI_GRAY);
    for (int i = 0; i < 6; i++) ki_line(b, x + w - 6 + i, y, x + w - 1, y + 5 - i, i == 0 ? KI_GRAY : KI_FACE); /* corner */
    ki_line(b, x + w - 6, y, x + w - 6, y + 5, KI_GRAY);
    ki_line(b, x + w - 6, y + 5, x + w - 1, y + 5, KI_GRAY);
    ki_px(b, x + w - 1, y, 0x01000000u);
}
/* A small window (blue title bar, body colour inside) in a w x h box at x, y. */
static inline void ki_window_at(unsigned *b, int x, int y, int w, int h, unsigned body) {
    ki_bevel(b, x, y, w, h, KI_FACE);
    ki_vgrad(b, x + 2, y + 2, w - 4, 4, 0x0A246A, 0xA6CAF0);
    ki_box(b, x + 2, y + 7, w - 4, h - 9, body, KI_GRAY);
}
/* A person (head and shoulders) centred on cx with the head's top at top; shirt: the shoulders' colour. */
static inline void ki_person(unsigned *b, int cx, int top, unsigned shirt) {
    ki_ellipse2(b, 2 * cx + 1, 2 * (top + 16) + 1, 19, 15, shirt, KI_BLACK);       /* shoulders */
    ki_rect(b, cx - 10, top + 18, 21, 8, UI_PX_CLEAR);
    ki_disc(b, cx, top + 5, 5, 0xF2C79A, KI_BLACK);                                /* head */
    ki_rect(b, cx - 3, top + 1, 7, 2, 0x704020);                                   /* hair */
    ki_px(b, cx - 4, top + 3, 0x704020); ki_px(b, cx + 4, top + 3, 0x704020);
}
/* Makes the whole icon buffer transparent (UI_PX_CLEAR). */
static inline void ki_clear(unsigned *b) {
    for (int i = 0; i < KI_N * KI_N; i++) b[i] = UI_PX_CLEAR;
}

/* ---- the icons ---- */
static inline void ki_icon(int id, unsigned *b) {
    ki_clear(b);
    switch (id) {
    case KI_COMPUTER: case KI_SYSTEM:
        ki_monitor_at(b, 5, 1, 22, 18, 0x008080);
        ki_rect(b, 9, 6, 9, 6, 0x00A0A0);
        ki_bevel(b, 1, 22, 30, 8, KI_FACE);
        ki_rect(b, 17, 25, 10, 1, KI_DARK);
        ki_px(b, 4, 26, 0x00C000); ki_px(b, 5, 26, 0x00C000);
        if (id == KI_SYSTEM) { /* a check sheet in front */
            ki_sheet_at(b, 20, 10, 11, 14);
            ki_line(b, 22, 17, 24, 19, 0x008000); ki_line(b, 24, 19, 28, 14, 0x008000);
            ki_line(b, 22, 18, 24, 20, 0x008000); ki_line(b, 24, 20, 28, 15, 0x008000);
        }
        break;
    case KI_FOLDER: ki_folder_at(b, 2, 4, 28, 24); break;
    case KI_FOLDER_OPEN:
        ki_box(b, 2, 6, 11, 4, 0xC8A040, 0x7F6010);
        ki_box(b, 2, 8, 24, 20, 0xC8A040, 0x7F6010);
        ki_sheet_at(b, 6, 4, 16, 14);
        for (int j = 0; j < 14; j++) ki_rect(b, 7 + (13 - j) / 2, 14 + j, 23 - (13 - j) / 2 - 1, 1, j == 0 ? 0xFFF4C0 : 0xFFE080);
        ki_line(b, 13, 13, 31, 13, 0x7F6010); ki_line(b, 13, 13, 6, 27, 0x7F6010);
        ki_line(b, 31, 13, 25, 27, 0x7F6010); ki_line(b, 6, 27, 25, 27, 0x7F6010);
        break;
    case KI_FILE: case KI_TEXT: case KI_SOURCE: case KI_PICTURE:
        ki_sheet_at(b, 6, 1, 20, 30);
        if (id == KI_TEXT) for (int l = 0; l < 8; l++) ki_rect(b, 9, 9 + l * 3, l % 3 == 2 ? 9 : 14, 1, KI_GRAY);
        if (id == KI_SOURCE) {
            static const int ind[] = { 0, 2, 2, 4, 4, 2, 0, 0 }, len[] = { 10, 8, 11, 7, 9, 6, 3, 9 };
            static const unsigned col[] = { 0x0000C0, 0x000000, 0x008000, 0x000000, 0xA00000, 0x000000, 0x0000C0, 0x008000 };
            for (int l = 0; l < 8; l++) ki_rect(b, 9 + ind[l], 8 + l * 3, len[l], 1, col[l]);
        }
        if (id == KI_PICTURE) {
            ki_vgrad(b, 9, 9, 14, 16, 0x6090E0, 0xC0E0FF);
            ki_disc(b, 19, 12, 2, 0xFFE040, 0xFFE040);
            for (int i = 0; i < 7; i++) ki_line(b, 9 + i, 24, 9 + i + 3, 24 - 3 - i / 2, 0x208020);
            ki_line(b, 13, 18, 22, 24, 0x307030); ki_line(b, 13, 18, 9, 23, 0x307030);
            ki_frame(b, 9, 9, 14, 16, KI_DARK);
        }
        break;
    case KI_PROGRAM: ki_window_at(b, 1, 4, 30, 24, KI_WHITE); ki_rect(b, 5, 14, 9, 7, KI_FACE); ki_rect(b, 16, 14, 11, 2, KI_GRAY); ki_rect(b, 16, 18, 8, 2, KI_GRAY); break;
    case KI_SHELL: case KI_TERMINAL_SETTINGS:
        ki_window_at(b, 1, 4, 30, 24, KI_BLACK);
        ki_line(b, 5, 13, 8, 16, KI_SILVER); ki_line(b, 5, 19, 8, 16, KI_SILVER);
        ki_rect(b, 10, 19, 7, 2, KI_SILVER);
        break;
    case KI_HOME:
        ki_folder_at(b, 2, 6, 28, 23);
        ki_sheet_at(b, 8, 2, 16, 14);
        ki_rect(b, 3, 14, 26, 14, 0xFFE080); ki_frame(b, 2, 14, 28, 15, 0x7F6010);
        /* a small house on the folder */
        for (int i = 0; i < 6; i++) ki_rect(b, 16 - i, 16 + i, 2 * i + 1, 1, 0xC03020);
        ki_box(b, 12, 21, 9, 6, KI_WHITE, 0x7F3010);
        ki_rect(b, 15, 23, 3, 4, 0x7F3010);
        break;
    case KI_CONTROL_PANEL:
        ki_folder_at(b, 2, 4, 28, 24);
        ki_bevel(b, 8, 13, 18, 13, KI_FACE);
        for (int i = 0; i < 3; i++) { ki_rect(b, 11 + i * 5, 15, 1, 9, KI_DARK); ki_bevel(b, 9 + i * 5, 16 + (i * 3) % 6, 5, 3, 0x4060C0); }
        break;
    case KI_DRIVE:
        ki_bevel(b, 1, 11, 30, 11, KI_FACE);
        ki_rect(b, 3, 13, 26, 1, KI_WHITE);
        ki_rect(b, 4, 17, 14, 1, KI_DARK);
        ki_rect(b, 24, 17, 3, 2, 0x00D000);
        break;
    case KI_DISPLAY:
        ki_monitor_at(b, 2, 2, 28, 21, 0x3A6EA5);
        ki_box(b, 8, 8, 13, 9, KI_FACE, KI_BLACK);
        ki_rect(b, 9, 9, 11, 2, 0x0A246A);
        ki_rect(b, 6, 6, 2, 2, 0xFFE080); ki_rect(b, 6, 10, 2, 2, KI_WHITE);
        ki_rect(b, 5, 18, 22, 2, KI_FACE);
        break;
    case KI_MOUSE:
        ki_line(b, 16, 5, 16, 3, KI_DARK); ki_line(b, 16, 3, 19, 0, KI_DARK); ki_line(b, 19, 0, 27, 0, KI_DARK);
        ki_ellipse2(b, 33, 35, 21, 29, 0xECECEC, KI_BLACK);
        ki_rect(b, 7, 15, 19, 1, KI_DARK);
        ki_rect(b, 16, 5, 1, 10, KI_DARK);
        ki_rect(b, 10, 8, 5, 5, KI_WHITE);
        ki_rect(b, 20, 19, 3, 8, 0xC8C8C8);
        break;
    case KI_KEYBOARD:
        ki_bevel(b, 0, 9, 32, 16, KI_FACE);
        for (int r = 0; r < 3; r++)
            for (int k = 0; k < 9; k++) ki_box(b, 3 + r % 2 + k * 3, 12 + r * 3, 3, 3, KI_WHITE, KI_GRAY);
        ki_box(b, 9, 21, 14, 2, KI_WHITE, KI_GRAY);
        ki_rect(b, 25, 21, 4, 2, 0x00C000);
        break;
    case KI_DATETIME:
        ki_box(b, 1, 3, 19, 22, KI_WHITE, KI_BLACK);
        ki_rect(b, 2, 4, 17, 5, 0xC02020);
        ki_rect(b, 5, 2, 2, 4, KI_DARK); ki_rect(b, 13, 2, 2, 4, KI_DARK);
        for (int r = 0; r < 4; r++) for (int c2 = 0; c2 < 4; c2++) ki_rect(b, 4 + c2 * 4, 11 + r * 3, 2, 1, KI_GRAY);
        ki_disc(b, 21, 21, 9, 0x2050A0, KI_BLACK);
        ki_disc(b, 21, 21, 7, KI_WHITE, 0x2050A0);
        ki_line(b, 21, 21, 21, 15, KI_BLACK); ki_line(b, 21, 21, 25, 23, KI_BLACK);
        for (int i = 0; i < 4; i++) ki_px(b, i == 0 ? 21 : i == 1 ? 27 : i == 2 ? 21 : 15, i == 0 ? 15 : i == 1 ? 21 : i == 2 ? 27 : 21, KI_DARK);
        ki_px(b, 21, 21, 0xC00000);
        break;
    case KI_REGIONAL: case KI_NETWORK: {
        int cx = id == KI_NETWORK ? 20 : 16, cy = id == KI_NETWORK ? 11 : 16, r = id == KI_NETWORK ? 10 : 14;
        ki_disc(b, cx, cy, r, 0x3070D0, 0x102060);
        /* land */
        ki_ellipse2(b, 2 * cx - r, 2 * cy - r / 2, r, r * 2 / 3 + 1, 0x30A040, 0x30A040);
        ki_ellipse2(b, 2 * cx + r, 2 * cy + r, r * 2 / 3 + 1, r, 0x30A040, 0x30A040);
        ki_ellipse2(b, 2 * cx + 1, 2 * cy + 1, r, 2 * r + 1, KI_NONE, 0x80B0F0);
        ki_rect(b, cx - r + 1, cy, 2 * r - 1, 1, 0x80B0F0);
        ki_disc(b, cx, cy, r, KI_NONE, 0x102060);
        ki_px(b, cx - r / 2, cy - r / 2, KI_WHITE); ki_px(b, cx - r / 2 + 1, cy - r / 2, KI_WHITE);
        if (id == KI_NETWORK) {
            ki_monitor_at(b, 1, 13, 16, 12, 0x008080);
            ki_line(b, 9, 30, 9, 31, 0xE0C000);
            ki_line(b, 17, 27, 26, 27, 0xE0C000); ki_line(b, 26, 27, 26, 22, 0xE0C000);
        }
        break;
    }
    case KI_USERS: ki_person(b, 21, 3, 0x3050B0); ki_person(b, 11, 8, 0x30A040); break;
    case KI_USER: ki_person(b, 16, 5, 0x3050B0); break;
    case KI_ADDREMOVE:
        ki_box(b, 3, 15, 22, 14, 0xC89650, 0x603810);
        ki_line(b, 3, 15, 8, 9, 0x603810); ki_line(b, 25, 15, 29, 10, 0x603810);
        ki_rect(b, 4, 16, 20, 2, 0xE0B070);
        ki_rect(b, 12, 15, 4, 14, 0xE8D8A0);
        ki_disc(b, 22, 11, 8, 0xD8D8E0, KI_DARK);
        ki_disc(b, 22, 11, 2, KI_WHITE, KI_GRAY);
        ki_line(b, 17, 7, 20, 5, 0xF0A0F0); ki_line(b, 25, 16, 28, 13, 0xA0E0F0);
        break;
    case KI_FOLDER_OPTIONS:
        ki_folder_at(b, 2, 4, 28, 24);
        ki_sheet_at(b, 11, 11, 12, 15);
        ki_line(b, 13, 18, 15, 21, 0x008000); ki_line(b, 15, 21, 20, 15, 0x008000);
        ki_line(b, 13, 19, 15, 22, 0x008000); ki_line(b, 15, 22, 20, 16, 0x008000);
        break;
    case KI_FONTS:
        ki_folder_at(b, 2, 4, 28, 24);
        ki_line(b, 10, 25, 16, 11, 0x0A246A); ki_line(b, 11, 25, 17, 11, 0x0A246A);
        ki_line(b, 16, 11, 22, 25, 0x0A246A); ki_line(b, 17, 11, 23, 25, 0x0A246A);
        ki_rect(b, 13, 20, 7, 2, 0x0A246A);
        ki_rect(b, 8, 25, 5, 1, 0x0A246A); ki_rect(b, 20, 25, 5, 1, 0x0A246A);
        break;
    case KI_ADMIN_TOOLS:
        ki_folder_at(b, 2, 4, 28, 24);
        /* a hammer and a screwdriver */
        ki_line(b, 9, 26, 21, 14, 0x804010); ki_line(b, 10, 26, 22, 14, 0x804010);
        ki_box(b, 18, 9, 10, 5, KI_SILVER, KI_DARK);
        ki_line(b, 24, 26, 15, 17, KI_DARK); ki_line(b, 25, 26, 16, 17, KI_GRAY);
        ki_box(b, 22, 22, 5, 5, 0xD02020, 0x600000);
        break;
    case KI_SECURITY:
        ki_rect(b, 6, 3, 20, 14, 0x2050B0);
        for (int j = 0; j < 12; j++) ki_rect(b, 6 + j * 10 / 12, 17 + j, 20 - j * 20 / 12, 1, 0x2050B0);
        ki_rect(b, 16, 3, 10, 14, 0xF0C020);
        for (int j = 0; j < 12; j++) ki_rect(b, 16, 17 + j, 10 - j * 10 / 12, 1, j < 1 ? 0xF0C020 : 0x2050B0);
        for (int j = 0; j < 12; j++) ki_rect(b, 6 + j * 10 / 12, 17 + j, 10 - j * 10 / 12, 1, 0xF0C020);
        ki_frame(b, 6, 3, 20, 14, KI_BLACK);
        ki_rect(b, 6, 16, 1, 1, KI_BLACK);
        for (int j = 0; j < 12; j++) { ki_px(b, 6 + j * 10 / 12, 17 + j, KI_BLACK); ki_px(b, 25 - j * 10 / 12, 17 + j, KI_BLACK); }
        ki_rect(b, 7, 3, 18, 1, KI_BLACK);
        ki_rect(b, 7, 16, 9, 1, 0x2050B0);
        ki_rect(b, 16, 16, 9, 1, 0xF0C020);
        break;
    case KI_POWER:
        ki_box(b, 9, 5, 14, 24, 0x404040, KI_BLACK);
        ki_rect(b, 13, 2, 6, 3, KI_DARK);
        ki_rect(b, 11, 15, 10, 12, 0x20C040);
        ki_rect(b, 11, 15, 10, 1, 0x80F0A0);
        ki_line(b, 17, 7, 14, 12, 0xFFE040); ki_line(b, 14, 12, 18, 12, 0xFFE040); ki_line(b, 18, 12, 15, 17, 0xFFE040);
        break;
    case KI_INFO:
        ki_disc(b, 15, 15, 13, KI_WHITE, KI_BLACK);
        ki_disc(b, 15, 15, 12, 0x2050D0, 0x2050D0);
        ki_rect(b, 14, 7, 3, 3, KI_WHITE); ki_rect(b, 14, 12, 3, 11, KI_WHITE); ki_rect(b, 12, 22, 7, 1, KI_WHITE);
        break;
    case KI_WARNING:
        for (int j = 0; j < 26; j++) ki_rect(b, 16 - j / 2 - 1, 3 + j, j + 2, 1, 0xFFE000);
        ki_line(b, 15, 2, 2, 28, KI_BLACK); ki_line(b, 16, 2, 29, 28, KI_BLACK); ki_rect(b, 2, 29, 28, 1, KI_BLACK);
        ki_rect(b, 15, 10, 2, 11, KI_BLACK); ki_rect(b, 15, 24, 2, 2, KI_BLACK);
        break;
    case KI_ERROR:
        ki_disc(b, 15, 15, 13, 0xE02020, 0x700000);
        ki_line(b, 10, 10, 20, 20, KI_WHITE); ki_line(b, 11, 10, 21, 20, KI_WHITE); ki_line(b, 10, 11, 20, 21, KI_WHITE);
        ki_line(b, 20, 10, 10, 20, KI_WHITE); ki_line(b, 21, 10, 11, 20, KI_WHITE); ki_line(b, 20, 11, 10, 21, KI_WHITE);
        break;
    case KI_RECYCLE:
        ki_box(b, 7, 8, 18, 21, 0xA0C0A0, 0x204020);
        ki_rect(b, 5, 6, 22, 3, 0x80A080); ki_frame(b, 5, 6, 22, 3, 0x204020);
        for (int i = 0; i < 3; i++) ki_rect(b, 11 + i * 4, 11, 1, 15, 0x608060);
        break;
    case KI_NOTES: /* a notepad with a spiral binding */
        ki_box(b, 6, 3, 20, 27, KI_WHITE, KI_DARK);
        ki_rect(b, 7, 4, 18, 4, 0x4060C0);
        for (int i = 0; i < 4; i++) ki_box(b, 9 + i * 4, 1, 2, 5, KI_SILVER, KI_DARK);
        for (int l = 0; l < 6; l++) ki_rect(b, 9, 11 + l * 3, l == 5 ? 8 : 14, 1, KI_GRAY);
        break;
    case KI_IDE: /* a window with source code and a gear */
        ki_window_at(b, 1, 3, 30, 24, KI_WHITE);
        ki_rect(b, 5, 13, 8, 1, 0x0000C0); ki_rect(b, 7, 16, 10, 1, 0x008000); ki_rect(b, 7, 19, 6, 1, 0xA00000);
        ki_rect(b, 5, 22, 4, 1, 0x0000C0);
        ki_disc(b, 23, 20, 5, KI_SILVER, KI_DARK); ki_disc(b, 23, 20, 1, KI_WHITE, KI_DARK);
        for (int t = 0; t < 4; t++) ki_rect(b, t < 2 ? 22 : (t == 2 ? 16 : 28), t < 2 ? (t ? 26 : 13) : 19, 3, 3, KI_DARK);
        break;
    case KI_CALC:
        ki_bevel(b, 6, 2, 20, 28, KI_FACE);
        ki_box(b, 9, 5, 14, 6, 0xC8E0C8, KI_DARK);
        ki_rect(b, 17, 7, 4, 2, KI_DARK);
        for (int r = 0; r < 4; r++)
            for (int c2 = 0; c2 < 3; c2++) ki_bevel(b, 9 + c2 * 5, 13 + r * 4, 4, 3, r == 3 && c2 == 2 ? 0xD04040 : KI_WHITE);
        break;
    case KI_PAINT: /* a palette and a brush */
        ki_ellipse2(b, 30, 34, 27, 21, 0xE8C890, 0x7F5020);
        ki_disc(b, 9, 14, 2, 0xD02020, 0xD02020); ki_disc(b, 15, 10, 2, 0x2040D0, 0x2040D0);
        ki_disc(b, 22, 12, 2, 0x20A040, 0x20A040); ki_disc(b, 10, 21, 2, 0xF0D020, 0xF0D020);
        ki_disc(b, 18, 21, 2, 0xE8E8E8, 0x7F5020);
        ki_line(b, 30, 2, 20, 18, 0x804010); ki_line(b, 31, 3, 21, 19, 0x804010);
        ki_rect(b, 18, 18, 4, 4, KI_DARK);
        break;
    case KI_BROWSER: /* a globe in a window */
        ki_window_at(b, 1, 3, 30, 26, KI_WHITE);
        ki_disc(b, 16, 18, 8, 0x3070D0, 0x102060);
        ki_ellipse2(b, 29, 33, 9, 7, 0x30A040, 0x30A040);
        ki_ellipse2(b, 37, 41, 6, 5, 0x30A040, 0x30A040);
        ki_ellipse2(b, 33, 37, 8, 17, KI_NONE, 0x80B0F0);
        ki_disc(b, 16, 18, 8, KI_NONE, 0x102060);
        break;
    case KI_HELP: /* a book with a question mark */
        ki_box(b, 5, 3, 22, 26, 0x2050B0, 0x102060);
        ki_rect(b, 6, 26, 20, 2, KI_WHITE);
        ki_rect(b, 7, 4, 2, 22, 0x183C80);
        ki_rect(b, 13, 8, 8, 2, KI_WHITE); ki_rect(b, 19, 10, 2, 4, KI_WHITE); ki_rect(b, 15, 14, 5, 2, KI_WHITE);
        ki_rect(b, 15, 16, 2, 3, KI_WHITE); ki_rect(b, 15, 21, 2, 2, KI_WHITE);
        break;
    case KI_SEARCH: /* a magnifying glass over a sheet */
        ki_sheet_at(b, 3, 2, 18, 24);
        for (int l = 0; l < 5; l++) ki_rect(b, 6, 8 + l * 3, 11, 1, KI_GRAY);
        ki_disc(b, 18, 16, 7, 0xC0E0F8, KI_BLACK);
        ki_disc(b, 18, 16, 6, KI_NONE, KI_SILVER);
        for (int i = 0; i < 7; i++) ki_rect(b, 23 + i, 21 + i, 3, 3, 0x7F5020);
        break;
    case KI_RUN: /* a window with an arrow going in */
        ki_window_at(b, 6, 6, 24, 22, KI_WHITE);
        for (int i = 0; i < 6; i++) ki_rect(b, 2 + i, 14 - i / 2, 1, 1 + i, 0x008000);
        ki_rect(b, 1, 15, 10, 3, 0x008000);
        for (int i = 0; i < 5; i++) ki_rect(b, 11 + i, 12 + i, 1, 9 - 2 * i, 0x008000);
        ki_rect(b, 17, 16, 9, 2, KI_SILVER); ki_rect(b, 17, 20, 7, 2, KI_SILVER);
        break;
    case KI_TASKMGR: /* a window with a graph */
        ki_window_at(b, 1, 3, 30, 24, KI_BLACK);
        for (int i = 0; i < 24; i++) {
            static const int v[24] = {3, 4, 6, 5, 8, 10, 9, 7, 6, 8, 11, 13, 12, 9, 7, 6, 9, 12, 14, 12, 10, 8, 7, 6};
            ki_rect(b, 4 + i, 25 - v[i], 1, v[i], 0x00C000);
            ki_px(b, 4 + i, 25 - v[i], 0x80FF80);
        }
        break;
    case KI_DOCUMENTS: /* a folder with a sheet */
        ki_folder_at(b, 2, 6, 28, 23);
        ki_sheet_at(b, 9, 2, 15, 16);
        for (int l = 0; l < 3; l++) ki_rect(b, 12, 7 + l * 3, 8, 1, KI_GRAY);
        ki_rect(b, 3, 14, 26, 14, 0xFFE080); ki_frame(b, 2, 14, 28, 15, 0x7F6010);
        break;
    case KI_LOGOFF: /* a key */
        ki_disc(b, 9, 16, 6, 0xE0B020, 0x705000);
        ki_disc(b, 9, 16, 2, KI_NONE, 0x705000);
        ki_box(b, 14, 14, 16, 5, 0xE0B020, 0x705000);
        ki_rect(b, 24, 19, 3, 5, 0xE0B020); ki_rect(b, 28, 19, 2, 4, 0xE0B020);
        ki_frame(b, 24, 19, 3, 5, 0x705000);
        break;
    case KI_SHUTDOWN: /* the power sign */
        ki_disc(b, 15, 16, 12, 0xD03020, 0x701010);
        ki_disc(b, 15, 16, 7, KI_NONE, KI_WHITE);
        ki_disc(b, 15, 16, 6, KI_NONE, KI_WHITE);
        ki_rect(b, 12, 4, 7, 6, 0xD03020);
        ki_rect(b, 14, 5, 3, 12, KI_WHITE);
        break;
    case KI_WELCOME: /* the Kestrel sign: a light wedge on dark blue */
        ki_box(b, 2, 2, 28, 28, 0x0A246A, 0x061440);
        for (int j = 0; j < 20; j++) ki_rect(b, 26 - j, 6 + j, j + 1, 1, 0xA6CAF0);
        break;
    }
}

/* 32 -> 16: the average of each 2x2 block (transparent if most are) */
static inline void ki_small(const unsigned *big, unsigned *small) {
    for (int y = 0; y < 16; y++)
        for (int x = 0; x < 16; x++) {
            unsigned r = 0, g = 0, bl = 0, n = 0;
            for (int j = 0; j < 2; j++)
                for (int i = 0; i < 2; i++) {
                    unsigned v = big[(2 * y + j) * KI_N + 2 * x + i];
                    if (v == UI_PX_CLEAR) continue;
                    r += v >> 16 & 255, g += v >> 8 & 255, bl += v & 255, n++;
                }
            small[y * 16 + x] = n < 2 ? UI_PX_CLEAR : (r / n) << 16 | (g / n) << 8 | bl / n;
        }
}


#endif
