/* Paint (KST-167): Windows 2000's Paint. Tools: pencil, brush, airbrush,
 * eraser, fill, pick colour, line, rectangle, filled rectangle, ellipse;
 * the left mouse button draws in the foreground colour, the right one in
 * the background colour (click a palette colour with the left or right
 * button to choose them). Line widths under the tools; Ctrl+Z / Ctrl+Y undo
 * and redo; View > Zoom; Image > Attributes, Flip, Invert Colours, Clear.
 * Saves PNG or BMP (by the name's ending), opens PNG, JPEG, BMP, GIF. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "kestrel.h"
#include "ui.h"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_SIMD
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_BMP
#define STBI_ONLY_GIF
#define STBI_MAX_DIMENSIONS 8192
#include "../../ports/stb/stb_image.h"
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBIW_ASSERT(x) ((void)0)
#include "../../ports/stb/stb_image_write.h"

enum { CANVAS = 1 };
enum { M_NEW = 1, M_OPEN, M_SAVE, M_SAVEAS, M_EXIT, M_UNDO, M_REDO, M_CLEAR, M_ATTR, M_FLIPH, M_FLIPV, M_INVERT,
       M_Z1, M_Z2, M_Z4, M_Z8, M_ABOUT };
enum { T_PENCIL, T_BRUSH, T_AIR, T_ERASER, T_FILL, T_PICK, T_LINE, T_RECT, T_FRECT, T_ELLIPSE, NTOOLS };
#define TOOLW 58     /* the toolbox's width */
#define PALH 50      /* the colour box's height */
#define BTN 25
#define FACE 0xD4D0C8
#define WORKBG 0x808080
#define UNDO_MAX 16

static int g_win, g_cw = 760, g_ch = 520;
static unsigned *g_frame;
static int g_frame_cap;
static unsigned *g_img;
static int g_iw = 640, g_ih = 400;
static int g_zoom = 1, g_sx, g_sy; /* zoom and scroll (view pixels) */
static int g_tool = T_PENCIL, g_prev_tool = T_PENCIL, g_width = 1;
static unsigned g_fg = 0x000000, g_bg = 0xFFFFFF;
static char g_path[1024];
static int g_modified;
static unsigned *g_undo[UNDO_MAX], *g_redo[UNDO_MAX];
static int g_undo_w[UNDO_MAX], g_undo_h[UNDO_MAX], g_redo_w[UNDO_MAX], g_redo_h[UNDO_MAX], g_nundo, g_nredo;

static const unsigned PALETTE[28] = {
    0x000000, 0x808080, 0x800000, 0x808000, 0x008000, 0x008080, 0x000080, 0x800080, 0x808040, 0x004040, 0x0080FF, 0x004080, 0x8000FF, 0x804000,
    0xFFFFFF, 0xC0C0C0, 0xFF0000, 0xFFFF00, 0x00FF00, 0x00FFFF, 0x0000FF, 0xFF00FF, 0xFFFF80, 0x00FF80, 0x80FFFF, 0x8080FF, 0xFF0080, 0xFF8040};

/* 16 x 16 tool icons: '#' black, 'o' grey, 'w' white, 'r' red, 'b' blue, 'y' yellow */
static const char *const ICONS[NTOOLS][16] = {
    {"                ", "           ##   ", "          #rr#  ", "         #wrr#  ", "        #yw##   ", "       #yyw#    ", "      #yyw#     ", "     #yyw#      ",
     "    #yyw#       ", "   #yyw#        ", "   #ow#         ", "  #oo#          ", "  ###           ", "  #             ", "                ", "                "},
    {"                ", "            ##  ", "           #oo# ", "          #oo#  ", "         #oo#   ", "        #oo#    ", "       #oo#     ", "      #oo#      ",
     "     ####       ", "    ##bb#       ", "   #bbbb#       ", "   #bbb#        ", "  #bbb#         ", "  ###           ", "                ", "                "},
    {"                ", "  #     ##      ", " # #   #oo#     ", "  #   #oooo#    ", "    # ##oo##    ", "  #   #oooo#    ", "     #oooooo#   ", "     #oooooo#   ",
     "     #oooooo#   ", "     #oooooo#   ", "     #oooooo#   ", "     #oooooo#   ", "     #oooooo#   ", "      ######    ", "                ", "                "},
    {"                ", "                ", "                ", "       ######## ", "      #wwwwww## ", "     #wwwwww#o# ", "    #wwwwww#oo# ", "   #wwwwww#oo#  ",
     "  #wwwwww#oo#   ", "  ########o#    ", "  #oooooo##     ", "  ########      ", "                ", "                ", "                ", "                "},
    {"                ", "      #         ", "     #w#        ", "    #wow#       ", "   #wwoww#      ", "  #wwwowww#bb   ", " #wwwwowwww#bb  ", "#wwwww#wwwww#b  ",
     " #wwwwwwwww#bb  ", "  #wwwwwww# bb  ", "   #wwwww#  bb  ", "    #www#   bb  ", "     #w#     b  ", "      #         ", "                ", "                "},
    {"                ", "           ###  ", "          #####  ", "         ###### ", "        #####   ", "       #ww##    ", "      #ww#      ", "     #ww#       ",
     "    #ww#        ", "   #ww#         ", "  #ww#          ", " #ww#           ", " ##             ", "                ", "                ", "                "},
    {"                ", "                ", "             #  ", "            #   ", "           #    ", "          #     ", "         #      ", "        #       ",
     "       #        ", "      #         ", "     #          ", "    #           ", "   #            ", "                ", "                ", "                "},
    {"                ", "                ", "                ", "  ############  ", "  #          #  ", "  #          #  ", "  #          #  ", "  #          #  ",
     "  #          #  ", "  #          #  ", "  #          #  ", "  ############  ", "                ", "                ", "                ", "                "},
    {"                ", "                ", "                ", "  ############  ", "  #oooooooooo#  ", "  #oooooooooo#  ", "  #oooooooooo#  ", "  #oooooooooo#  ",
     "  #oooooooooo#  ", "  #oooooooooo#  ", "  #oooooooooo#  ", "  ############  ", "                ", "                ", "                ", "                "},
    {"                ", "                ", "                ", "     ######     ", "   ##      ##   ", "  #          #  ", " #            # ", " #            # ",
     " #            # ", "  #          #  ", "   ##      ##   ", "     ######     ", "                ", "                ", "                ", "                "},
};
static const char *const TOOL_NAMES[NTOOLS] = {"Pencil", "Brush", "Airbrush", "Eraser", "Fill With Colour", "Pick Colour",
                                               "Line", "Rectangle", "Filled Rectangle", "Ellipse"};

/* ---- frame drawing ---- */
static void fr_fill(int x, int y, int w, int h, unsigned c) {
    if (x < 0) w += x, x = 0;
    if (y < 0) h += y, y = 0;
    if (x + w > g_cw) w = g_cw - x;
    if (y + h > g_ch) h = g_ch - y;
    for (int j = 0; j < h; j++)
        for (int i = 0; i < w; i++) g_frame[(size_t)(y + j) * g_cw + x + i] = c;
}

static void fr_bevel(int x, int y, int w, int h, int sunken) {
    unsigned hi = sunken ? 0x808080 : 0xFFFFFF, lo = sunken ? 0xFFFFFF : 0x404040;
    fr_fill(x, y, w, 1, hi), fr_fill(x, y, 1, h, hi);
    fr_fill(x, y + h - 1, w, 1, lo), fr_fill(x + w - 1, y, 1, h, lo);
    if (!sunken) fr_fill(x + 1, y + h - 2, w - 2, 1, 0x808080), fr_fill(x + w - 2, y + 1, 1, h - 2, 0x808080);
}

static void tool_rect(int t, int *x, int *y) { *x = 3 + (t % 2) * (BTN + 1), *y = 4 + (t / 2) * (BTN + 1); }
static const int WIDTHS[4] = {1, 3, 5, 8};
static int width_y0(void) { return 4 + ((NTOOLS + 1) / 2) * (BTN + 1) + 8; }

static void paint_chrome(void) {
    int ah = g_ch - PALH;
    fr_fill(0, 0, TOOLW, ah, FACE);
    for (int t = 0; t < NTOOLS; t++) {
        int x, y;
        tool_rect(t, &x, &y);
        int on = t == g_tool;
        if (on) {
            for (int j = 1; j < BTN - 1; j++) /* a pressed button: dithered face */
                for (int i = 1; i < BTN - 1; i++) g_frame[(size_t)(y + j) * g_cw + x + i] = (i + j) & 1 ? 0xFFFFFF : FACE;
        }
        fr_bevel(x, y, BTN, BTN, on);
        for (int j = 0; j < 16; j++)
            for (int i = 0; i < 16; i++) {
                char c = ICONS[t][j][i];
                unsigned col = c == '#' ? 0x000000 : c == 'o' ? 0x808080 : c == 'w' ? 0xFFFFFF : c == 'r' ? 0xC00000 : c == 'b' ? 0x0000C0 : c == 'y' ? 0xE0C000 : 1;
                if (col != 1) g_frame[(size_t)(y + 4 + on + j) * g_cw + x + 4 + on + i] = col;
            }
    }
    int wy = width_y0();
    fr_fill(5, wy, TOOLW - 10, 4 * 14 + 6, FACE);
    fr_bevel(5, wy, TOOLW - 10, 4 * 14 + 6, 1);
    for (int k = 0; k < 4; k++) {
        int y = wy + 3 + k * 14;
        unsigned c = 0x000000;
        if (WIDTHS[k] == g_width) fr_fill(7, y, TOOLW - 14, 14, 0x000080), c = 0xFFFFFF;
        fr_fill(11, y + 7 - WIDTHS[k] / 2, TOOLW - 22, WIDTHS[k], c);
    }
    /* the colour box */
    int py = g_ch - PALH;
    fr_fill(0, py, g_cw, PALH, FACE);
    fr_fill(0, py, g_cw, 1, 0xFFFFFF);
    fr_bevel(4, py + 6, 38, 38, 1);
    for (int j = 0; j < 36; j++) /* dithered, as Windows 2000 */
        for (int i = 0; i < 36; i++) g_frame[(size_t)(py + 7 + j) * g_cw + 5 + i] = (i + j) & 1 ? 0xFFFFFF : FACE;
    fr_fill(18, py + 20, 18, 18, g_bg), fr_bevel(17, py + 19, 20, 20, 0);
    fr_fill(9, py + 11, 18, 18, g_fg), fr_bevel(8, py + 10, 20, 20, 0);
    for (int k = 0; k < 28; k++) {
        int x = 48 + (k % 14) * 17, y = py + 7 + (k / 14) * 17;
        fr_bevel(x, y, 17, 17, 1);
        fr_fill(x + 1, y + 1, 15, 15, PALETTE[k]);
    }
}

static int area_w(void) { return g_cw - TOOLW; }
static int area_h(void) { return g_ch - PALH; }

static void clamp_scroll(void) {
    int maxx = g_iw * g_zoom + 8 - area_w(), maxy = g_ih * g_zoom + 8 - area_h();
    if (g_sx > maxx) g_sx = maxx;
    if (g_sy > maxy) g_sy = maxy;
    if (g_sx < 0) g_sx = 0;
    if (g_sy < 0) g_sy = 0;
}

static void paint(void) {
    if (g_cw <= 0 || g_ch <= 0) return;
    if (g_cw * g_ch > g_frame_cap) {
        free(g_frame);
        g_frame_cap = g_cw * g_ch;
        if (!(g_frame = malloc((size_t)g_frame_cap * 4))) { g_frame_cap = 0; return; }
    }
    clamp_scroll();
    paint_chrome();
    int ax = TOOLW, aw = area_w(), ah = area_h();
    int ox = ax + 4 - g_sx, oy = 4 - g_sy; /* where the picture's top left is */
    for (int y = 0; y < ah; y++) {
        unsigned *row = g_frame + (size_t)y * g_cw + ax;
        int iy = (y - oy) / g_zoom;
        int in_y = y >= oy && iy < g_ih;
        for (int x = 0; x < aw; x++) {
            int vx = ax + x, ix = (vx - ox) / g_zoom;
            row[x] = in_y && vx >= ox && ix < g_iw ? g_img[(size_t)iy * g_iw + ix] : WORKBG;
        }
    }
    ui_pixels(g_win, CANVAS, 0, 0, g_cw, g_ch, g_frame);
}

static void set_title(void) {
    char t[1100];
    const char *n = strrchr(g_path, '/');
    snprintf(t, sizeof t, "%s%s - Paint", g_path[0] ? (n ? n + 1 : g_path) : "untitled", g_modified ? " *" : "");
    ui_set_title(g_win, t);
}

/* ---- undo ---- */
static unsigned *copy_img(void) {
    unsigned *c = malloc((size_t)g_iw * g_ih * 4);
    if (c) memcpy(c, g_img, (size_t)g_iw * g_ih * 4);
    return c;
}

static void push(unsigned **st, int *sw, int *sh, int *n, unsigned *img, int w, int h) {
    if (!img) return;
    if (*n == UNDO_MAX) {
        free(st[0]);
        memmove(st, st + 1, sizeof st[0] * (UNDO_MAX - 1)), memmove(sw, sw + 1, sizeof sw[0] * (UNDO_MAX - 1)), memmove(sh, sh + 1, sizeof sh[0] * (UNDO_MAX - 1));
        (*n)--;
    }
    st[*n] = img, sw[*n] = w, sh[*n] = h, (*n)++;
}

static void save_undo(void) {
    push(g_undo, g_undo_w, g_undo_h, &g_nundo, copy_img(), g_iw, g_ih);
    while (g_nredo) free(g_redo[--g_nredo]);
    g_modified = 1;
    set_title();
}

static void undo_redo(int redo) {
    unsigned **from = redo ? g_redo : g_undo, **to = redo ? g_undo : g_redo;
    int *fw = redo ? g_redo_w : g_undo_w, *fh = redo ? g_redo_h : g_undo_h, *tw = redo ? g_undo_w : g_redo_w, *th = redo ? g_undo_h : g_redo_h;
    int *fn = redo ? &g_nredo : &g_nundo, *tn = redo ? &g_nundo : &g_nredo;
    if (!*fn) return;
    push(to, tw, th, tn, g_img, g_iw, g_ih);
    (*fn)--;
    g_img = from[*fn], g_iw = fw[*fn], g_ih = fh[*fn];
    g_modified = 1;
    set_title();
    paint();
}

/* ---- drawing on the picture ---- */
static void put(int x, int y, unsigned c) {
    if ((unsigned)x < (unsigned)g_iw && (unsigned)y < (unsigned)g_ih) g_img[(size_t)y * g_iw + x] = c;
}

static void dot(int x, int y, int w, unsigned c, int square) {
    if (w <= 1) { put(x, y, c); return; }
    int r = w / 2;
    for (int j = -r; j <= w - 1 - r; j++)
        for (int i = -r; i <= w - 1 - r; i++)
            if (square || i * i + j * j <= r * r + r) put(x + i, y + j, c);
}

static void line(int x0, int y0, int x1, int y1, int w, unsigned c, int square) {
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1, dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1, err = dx + dy;
    for (;;) {
        dot(x0, y0, w, c, square);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) err += dy, x0 += sx;
        if (e2 <= dx) err += dx, y0 += sy;
    }
}

static void rect(int x0, int y0, int x1, int y1, int w, unsigned c, int filled, unsigned fill) {
    if (x0 > x1) { int t = x0; x0 = x1, x1 = t; }
    if (y0 > y1) { int t = y0; y0 = y1, y1 = t; }
    if (filled)
        for (int y = y0; y <= y1; y++)
            for (int x = x0; x <= x1; x++) put(x, y, fill);
    for (int k = 0; k < w; k++) {
        for (int x = x0; x <= x1; x++) put(x, y0 + k, c), put(x, y1 - k, c);
        for (int y = y0; y <= y1; y++) put(x0 + k, y, c), put(x1 - k, y, c);
    }
}

static void ellipse(int x0, int y0, int x1, int y1, int w, unsigned c) {
    if (x0 > x1) { int t = x0; x0 = x1, x1 = t; }
    if (y0 > y1) { int t = y0; y0 = y1, y1 = t; }
    double cx = (x0 + x1) / 2.0, cy = (y0 + y1) / 2.0, rx = (x1 - x0) / 2.0, ry = (y1 - y0) / 2.0;
    if (rx < 0.5 || ry < 0.5) { line(x0, y0, x1, y1, w, c, 0); return; }
    /* every pixel of the bounding box whose distance from the ellipse is under the width */
    double ri = 1 - (w + 0.5) / (rx < ry ? rx : ry);
    for (int y = y0; y <= y1; y++)
        for (int x = x0; x <= x1; x++) {
            double u = (x - cx) / (rx + 0.5), v = (y - cy) / (ry + 0.5), d = u * u + v * v;
            if (d <= 1 && (ri <= 0 || d >= ri * ri)) put(x, y, c);
        }
}

static void flood(int x, int y, unsigned c) {
    if ((unsigned)x >= (unsigned)g_iw || (unsigned)y >= (unsigned)g_ih) return;
    unsigned old = g_img[(size_t)y * g_iw + x];
    if (old == c) return;
    int cap = 4096, n = 0;
    int *st = malloc(sizeof(int) * 2 * cap);
    if (!st) return;
    st[n++] = x, st[n++] = y;
    while (n) {
        int py = st[--n], px = st[--n];
        unsigned *row = g_img + (size_t)py * g_iw;
        if (row[px] != old) continue;
        int l = px, r = px;
        while (l > 0 && row[l - 1] == old) l--;
        while (r < g_iw - 1 && row[r + 1] == old) r++;
        for (int i = l; i <= r; i++) row[i] = c;
        for (int dy = -1; dy <= 1; dy += 2) {
            int ny = py + dy;
            if (ny < 0 || ny >= g_ih) continue;
            unsigned *nr = g_img + (size_t)ny * g_iw;
            for (int i = l; i <= r; i++) {
                if (nr[i] != old || (i > l && nr[i - 1] == old)) continue; /* one seed per run */
                if (n + 2 > cap * 2) {
                    int *ns = realloc(st, sizeof(int) * 4 * cap);
                    if (!ns) { free(st); return; }
                    st = ns, cap *= 2;
                }
                st[n++] = i, st[n++] = ny;
            }
        }
    }
    free(st);
}

static unsigned g_rng = 12345;
static void spray(int x, int y, unsigned c) {
    int r = 4 + g_width * 2;
    for (int k = 0; k < 6 + g_width * 2; k++) {
        g_rng = g_rng * 1103515245 + 12345;
        int i = (int)((g_rng >> 8) % (2 * r + 1)) - r;
        g_rng = g_rng * 1103515245 + 12345;
        int j = (int)((g_rng >> 8) % (2 * r + 1)) - r;
        if (i * i + j * j <= r * r) put(x + i, y + j, c);
    }
}

/* ---- files ---- */
static int new_image(int w, int h) {
    unsigned *n = malloc((size_t)w * h * 4);
    if (!n) return -1;
    for (size_t i = 0, e = (size_t)w * h; i < e; i++) n[i] = 0xFFFFFF;
    free(g_img);
    g_img = n, g_iw = w, g_ih = h;
    return 0;
}

static void clear_history(void) {
    while (g_nundo) free(g_undo[--g_nundo]);
    while (g_nredo) free(g_redo[--g_nredo]);
}

static int ends_with(const char *s, const char *e) {
    size_t a = strlen(s), b = strlen(e);
    if (a < b) return 0;
    for (size_t i = 0; i < b; i++) if ((s[a - b + i] | 32) != e[i]) return 0;
    return 1;
}

static int save_to(const char *path) {
    unsigned char *rgb = malloc((size_t)g_iw * g_ih * 3);
    if (!rgb) return 0;
    for (size_t i = 0, e = (size_t)g_iw * g_ih; i < e; i++)
        rgb[i * 3] = (unsigned char)(g_img[i] >> 16), rgb[i * 3 + 1] = (unsigned char)(g_img[i] >> 8), rgb[i * 3 + 2] = (unsigned char)g_img[i];
    int ok = ends_with(path, ".bmp") ? stbi_write_bmp(path, g_iw, g_ih, 3, rgb) : stbi_write_png(path, g_iw, g_ih, 3, rgb, g_iw * 3);
    free(rgb);
    if (!ok) { ui_msgbox(g_win, "Paint", "The picture could not be saved there.", UI_MB_OK); return 0; }
    if (path != g_path) snprintf(g_path, sizeof g_path, "%s", path);
    g_modified = 0;
    set_title();
    return 1;
}

static int save_as(void) {
    char out[1024];
    int n = ui_file_dialog(g_win, UI_FILE_SAVE, "Save As", g_path[0] ? NULL : "~", g_path[0] ? strrchr(g_path, '/') + 1 : "untitled.png",
                           "*.png *.bmp", out, sizeof out - 8);
    if (n <= 0) return 0;
    if (!ends_with(out, ".png") && !ends_with(out, ".bmp")) strcat(out, ".png");
    return save_to(out);
}

static int save(void) { return g_path[0] && !ends_with(g_path, ".jpg") && !ends_with(g_path, ".jpeg") && !ends_with(g_path, ".gif") ? save_to(g_path) : save_as(); }

/* 1: go on (saved or not wanted), 0: cancelled */
static int ask_save(void) {
    if (!g_modified) return 1;
    char q[1200];
    const char *n = strrchr(g_path, '/');
    snprintf(q, sizeof q, "Save changes to %s?", g_path[0] ? (n ? n + 1 : g_path) : "untitled");
    int r = ui_msgbox(g_win, "Paint", q, UI_MB_YES_NO_CANCEL);
    return r == UI_NO || (r == UI_YES && save());
}

static void load(const char *path) {
    int w, h, n;
    unsigned char *px = stbi_load(path, &w, &h, &n, 3);
    if (!px) { ui_msgbox(g_win, "Paint", "Paint cannot read this file.", UI_MB_OK); return; }
    if (new_image(w, h) == 0) {
        for (size_t i = 0, e = (size_t)w * h; i < e; i++) g_img[i] = (unsigned)px[i * 3] << 16 | (unsigned)px[i * 3 + 1] << 8 | px[i * 3 + 2];
        snprintf(g_path, sizeof g_path, "%s", path);
        g_modified = 0, g_sx = g_sy = 0;
        clear_history();
    }
    stbi_image_free(px);
    set_title();
    paint();
}

static void attributes(void) {
    char in[64], out[64];
    snprintf(in, sizeof in, "%d x %d", g_iw, g_ih);
    if (ui_inputbox(g_win, "Attributes", "Width x height in pixels:", in, out, sizeof out) <= 0) return;
    int w = 0, h = 0;
    if (sscanf(out, "%d %*[xX*] %d", &w, &h) != 2 || w < 1 || h < 1 || w > 8192 || h > 8192) {
        ui_msgbox(g_win, "Attributes", "Please type a size such as 800 x 600 (at most 8192 x 8192).", UI_MB_OK);
        return;
    }
    save_undo();
    unsigned *old = copy_img();
    int ow = g_iw, oh = g_ih;
    if (!old || new_image(w, h)) { free(old); return; }
    for (int y = 0; y < h && y < oh; y++) /* the picture keeps its top left; new parts are white */
        memcpy(g_img + (size_t)y * w, old + (size_t)y * ow, (size_t)(w < ow ? w : ow) * 4);
    free(old);
    paint();
}

/* ---- the mouse ---- */
static int g_down, g_bx, g_by, g_lx, g_ly; /* button held (1 left, 3 right), start, last picture point */
static unsigned *g_before;                  /* the picture when a shape began (its preview restores it) */

static void to_image(int vx, int vy, int *ix, int *iy) {
    int ox = TOOLW + 4 - g_sx, oy = 4 - g_sy;
    int dx = vx - ox, dy = vy - oy;
    *ix = dx >= 0 ? dx / g_zoom : -1 - (-dx - 1) / g_zoom;
    *iy = dy >= 0 ? dy / g_zoom : -1 - (-dy - 1) / g_zoom;
}

static void stroke(int x, int y) {
    unsigned c = g_down == 3 ? g_bg : g_fg;
    switch (g_tool) {
    case T_PENCIL: line(g_lx, g_ly, x, y, 1, c, 1); break;
    case T_BRUSH: line(g_lx, g_ly, x, y, g_width + 1, c, 0); break;
    case T_ERASER: line(g_lx, g_ly, x, y, 4 + g_width * 2, g_down == 3 ? g_fg : g_bg, 1); break;
    case T_AIR: spray(x, y, c); break;
    case T_LINE: case T_RECT: case T_FRECT: case T_ELLIPSE:
        if (g_before) memcpy(g_img, g_before, (size_t)g_iw * g_ih * 4);
        if (g_tool == T_LINE) line(g_bx, g_by, x, y, g_width, c, 0);
        else if (g_tool == T_ELLIPSE) ellipse(g_bx, g_by, x, y, g_width, c);
        else rect(g_bx, g_by, x, y, g_width, c, g_tool == T_FRECT, g_down == 3 ? g_fg : g_bg);
        break;
    }
    g_lx = x, g_ly = y;
}

static void mouse_down(int vx, int vy, int button) {
    int py = g_ch - PALH;
    if (vy >= py) { /* the palette */
        for (int k = 0; k < 28; k++) {
            int x = 48 + (k % 14) * 17, y = py + 7 + (k / 14) * 17;
            if (vx >= x && vx < x + 17 && vy >= y && vy < y + 17) {
                if (button == 3) g_bg = PALETTE[k]; else g_fg = PALETTE[k];
                paint();
            }
        }
        return;
    }
    if (vx < TOOLW) { /* the toolbox */
        for (int t = 0; t < NTOOLS; t++) {
            int x, y;
            tool_rect(t, &x, &y);
            if (vx >= x && vx < x + BTN && vy >= y && vy < y + BTN) { g_prev_tool = g_tool, g_tool = t; paint(); }
        }
        int wy = width_y0();
        for (int k = 0; k < 4; k++)
            if (vy >= wy + 3 + k * 14 && vy < wy + 17 + k * 14) { g_width = WIDTHS[k]; paint(); }
        return;
    }
    int x, y;
    to_image(vx, vy, &x, &y);
    if (g_tool == T_PICK) {
        if ((unsigned)x < (unsigned)g_iw && (unsigned)y < (unsigned)g_ih) {
            if (button == 3) g_bg = g_img[(size_t)y * g_iw + x]; else g_fg = g_img[(size_t)y * g_iw + x];
            g_tool = g_prev_tool == T_PICK ? T_PENCIL : g_prev_tool;
            paint();
        }
        return;
    }
    if (g_tool == T_FILL) {
        if ((unsigned)x < (unsigned)g_iw && (unsigned)y < (unsigned)g_ih) save_undo(), flood(x, y, button == 3 ? g_bg : g_fg), paint();
        return;
    }
    save_undo();
    g_down = button == 3 ? 3 : 1, g_bx = g_lx = x, g_by = g_ly = y;
    free(g_before);
    g_before = g_tool >= T_LINE ? copy_img() : NULL;
    stroke(x, y);
    paint();
}

int main(int argc, char **argv) {
    g_win = ui_window("untitled - Paint", g_cw, g_ch, UI_CLIENT_SIZE);
    if (g_win < 0) return 1;
    ui_set_icon(g_win, "paint");
    ui_menu(g_win, "&File\n  &New\tCtrl+N\t1\n  &Open...\tCtrl+O\t2\n  &Save\tCtrl+S\t3\n  Save &As...\t\t4\n  -\n  E&xit\t\t5\n"
                   "&Edit\n  &Undo\tCtrl+Z\t6\n  &Redo\tCtrl+Y\t7\n"
                   "&View\n  &Normal Size\tCtrl+1\t13\n  &Large Size (2x)\tCtrl+2\t14\n  4x\tCtrl+4\t15\n  8x\tCtrl+8\t16\n"
                   "&Image\n  &Flip Horizontal\t\t10\n  Flip &Vertical\t\t11\n  &Invert Colours\tCtrl+I\t12\n  &Attributes...\tCtrl+E\t9\n  &Clear Image\tCtrl+Shift+N\t8\n"
                   "&Help\n  &About Paint\t\t17\n");
    ui_canvas(g_win, CANVAS, 0, 0, g_cw, g_ch);
    ui_anchor(g_win, CANVAS, UI_ANCHOR_LEFT | UI_ANCHOR_TOP | UI_ANCHOR_RIGHT | UI_ANCHOR_BOTTOM);
    ui_set_value(g_win, CANVAS, UI_CANVAS_KEYS);
    ui_focus(g_win, CANVAS);
    if (new_image(g_iw, g_ih)) return 1;
    if (argc > 1) load(argv[1]);
    set_title();
    paint();
    ui_event2 ev;
    for (;;) {
        int r = ui_next(&ev, g_down && g_tool == T_AIR ? 40 : -1);
        if (r < 0) break;
        if (r == 0) { /* the airbrush keeps spraying while the button is held */
            if (g_down) spray(g_lx, g_ly, g_down == 3 ? g_bg : g_fg), paint();
            continue;
        }
        switch (ev.type) {
        case UI_EV_CLOSE:
            if (ask_save()) goto out;
            break;
        case UI_EV_RESIZE:
            g_cw = ev.x, g_ch = ev.y;
            ui_place(g_win, CANVAS, 0, 0, g_cw, g_ch);
            paint();
            break;
        case UI_EV_MOUSE_DOWN: mouse_down(ev.x, ev.y, ev.extra & 0xFF); break;
        case UI_EV_MOUSE_MOVE:
            if (g_down && ev.extra) {
                int x, y;
                to_image(ev.x, ev.y, &x, &y);
                stroke(x, y);
                paint();
            }
            break;
        case UI_EV_MOUSE_UP:
            g_down = 0;
            free(g_before), g_before = NULL;
            break;
        case UI_EV_WHEEL: g_sy -= ev.extra * 40; paint(); break;
        case UI_EV_KEY:
            if (ev.y & UI_MOD_CTRL) {
                int id = ev.x == 'n' ? (ev.y & UI_MOD_SHIFT ? M_CLEAR : M_NEW) : ev.x == 'o' ? M_OPEN : ev.x == 's' ? M_SAVE : ev.x == 'z' ? M_UNDO : ev.x == 'y' ? M_REDO
                       : ev.x == 'i' ? M_INVERT : ev.x == 'e' ? M_ATTR : ev.x == '1' ? M_Z1 : ev.x == '2' ? M_Z2 : ev.x == '4' ? M_Z4 : ev.x == '8' ? M_Z8 : 0;
                if (!id) break;
                ev.type = UI_EV_COMMAND, ev.id = id;
            } else {
                if (ev.x == UI_KEY_LEFT) g_sx -= 40; else if (ev.x == UI_KEY_RIGHT) g_sx += 40;
                else if (ev.x == UI_KEY_UP) g_sy -= 40; else if (ev.x == UI_KEY_DOWN) g_sy += 40;
                else break;
                paint();
                break;
            }
            /* fall through: a shortcut */
        case UI_EV_COMMAND:
            switch (ev.id) {
            case M_NEW: if (ask_save() && new_image(640, 400) == 0) g_path[0] = 0, g_modified = 0, clear_history(), set_title(), paint(); break;
            case M_OPEN: {
                if (!ask_save()) break;
                char out[1024];
                if (ui_file_dialog(g_win, UI_FILE_OPEN, "Open", g_path[0] ? NULL : "~", NULL, "*.png *.bmp *.jpg *.jpeg *.gif", out, sizeof out) > 0) load(out);
                break;
            }
            case M_SAVE: save(); break;
            case M_SAVEAS: save_as(); break;
            case M_EXIT: if (ask_save()) goto out; break;
            case M_UNDO: undo_redo(0); break;
            case M_REDO: undo_redo(1); break;
            case M_CLEAR: save_undo(); for (size_t i = 0, e = (size_t)g_iw * g_ih; i < e; i++) g_img[i] = g_bg; paint(); break;
            case M_ATTR: attributes(); break;
            case M_FLIPH: save_undo();
                for (int y = 0; y < g_ih; y++) for (int x = 0; x < g_iw / 2; x++) {
                    unsigned *a = g_img + (size_t)y * g_iw + x, *b = g_img + (size_t)y * g_iw + g_iw - 1 - x, t = *a; *a = *b, *b = t; }
                paint(); break;
            case M_FLIPV: save_undo();
                for (int y = 0; y < g_ih / 2; y++) for (int x = 0; x < g_iw; x++) {
                    unsigned *a = g_img + (size_t)y * g_iw + x, *b = g_img + (size_t)(g_ih - 1 - y) * g_iw + x, t = *a; *a = *b, *b = t; }
                paint(); break;
            case M_INVERT: save_undo(); for (size_t i = 0, e = (size_t)g_iw * g_ih; i < e; i++) g_img[i] ^= 0xFFFFFF; paint(); break;
            case M_Z1: case M_Z2: case M_Z4: case M_Z8: g_zoom = ev.id == M_Z1 ? 1 : ev.id == M_Z2 ? 2 : ev.id == M_Z4 ? 4 : 8; paint(); break;
            case M_ABOUT: ui_msgbox(g_win, "About Paint", "Kestrel Paint\n\nPictures are read and written with stb_image (public domain).", UI_MB_OK); break;
            }
            ui_focus(g_win, CANVAS);
            break;
        }
    }
out:
    ui_close(g_win);
    return 0;
}
