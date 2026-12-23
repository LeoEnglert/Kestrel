/* Image Viewer (KST-167): shows PNG, JPEG, BMP, GIF (first frame), TGA and
 * PPM/PGM pictures. Big pictures are fitted into the window; + / - or
 * the mouse wheel zoom, 1 shows the real size, 0 fits again; drag with
 * the mouse or use the arrow keys to move a big picture; Left / Right (or
 * Page Up / Page Down) show the folder's previous /
 * next picture. File > Open..., or "imageview PATH". */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "kestrel.h"
#include "ui.h"

#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_SIMD /* x86 intrinsics: not in verified code */
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_BMP
#define STBI_ONLY_GIF
#define STBI_ONLY_TGA
#define STBI_ONLY_PNM
#define STBI_MAX_DIMENSIONS 16384
#include "../../ports/stb/stb_image.h"

enum { VIEW = 1, M_OPEN = 1, M_EXIT, M_PREV, M_NEXT, M_ZIN, M_ZOUT, M_REAL, M_FIT, M_ABOUT };
#define BG 0x808080

static int g_win, g_vw = 640, g_vh = 440;
static unsigned *g_img;          /* 0xRRGGBB, w * h */
static int g_w, g_h;
static double g_zoom = 1;
static int g_fit = 1;
static double g_cx, g_cy;        /* the picture point at the middle of the view */
static char g_path[1024], g_error[160];
static unsigned *g_frame;        /* the view's pixels */
static int g_frame_cap;

static int is_picture(const char *name) {
    const char *x = strrchr(name, '.');
    if (!x) return 0;
    static const char *const EXT[] = {".png", ".jpg", ".jpeg", ".bmp", ".gif", ".tga", ".ppm", ".pgm", ".pnm"};
    for (unsigned i = 0; i < sizeof EXT / sizeof EXT[0]; i++) {
        const char *a = x, *b = EXT[i];
        while (*a && *b && (*a | 32) == *b) a++, b++;
        if (!*a && !*b) return 1;
    }
    return 0;
}

static void set_title(void) {
    char t[1100];
    const char *name = strrchr(g_path, '/');
    name = name ? name + 1 : g_path;
    if (!g_img) snprintf(t, sizeof t, "%s%sImage Viewer", g_path[0] ? name : "", g_path[0] ? " - " : "");
    else snprintf(t, sizeof t, "%s (%d x %d, %d%%) - Image Viewer", name, g_w, g_h, (int)(g_zoom * 100 + 0.5));
    ui_set_title(g_win, t);
}

static double fit_zoom(void) {
    if (!g_img) return 1;
    double zx = (double)g_vw / g_w, zy = (double)g_vh / g_h, z = zx < zy ? zx : zy;
    return z < 1 ? z : 1; /* small pictures keep their size */
}

static void clamp_centre(void) {
    double hw = g_vw / g_zoom / 2, hh = g_vh / g_zoom / 2;
    if (hw * 2 >= g_w) g_cx = g_w / 2.0; else if (g_cx < hw) g_cx = hw; else if (g_cx > g_w - hw) g_cx = g_w - hw;
    if (hh * 2 >= g_h) g_cy = g_h / 2.0; else if (g_cy < hh) g_cy = hh; else if (g_cy > g_h - hh) g_cy = g_h - hh;
}

static void paint(void) {
    if (g_vw <= 0 || g_vh <= 0) return;
    if (g_vw * g_vh > g_frame_cap) {
        free(g_frame);
        g_frame_cap = g_vw * g_vh;
        g_frame = malloc((size_t)g_frame_cap * 4);
        if (!g_frame) { g_frame_cap = 0; return; }
    }
    if (!g_img) {
        ui_fill(g_win, VIEW, 0, 0, g_vw, g_vh, BG);
        const char *msg = g_error[0] ? g_error : "File > Open... shows a picture.";
        int w = ui_text_at(g_win, VIEW, -4000, 0, msg, 0);
        ui_text_at(g_win, VIEW, (g_vw - w) / 2, g_vh / 2 - 8, msg, 0xFFFFFF);
        return;
    }
    if (g_fit) g_zoom = fit_zoom();
    clamp_centre();
    double z = g_zoom, inv = 1 / z;
    double x0 = g_cx - g_vw / 2.0 / z, y0 = g_cy - g_vh / 2.0 / z; /* picture point at the view's top left */
    int box = z < 1;  /* shrinking: average the pixels a view pixel covers (no moiré); enlarging: square pixels */
    for (int vy = 0; vy < g_vh; vy++) {
        unsigned *row = g_frame + (size_t)vy * g_vw;
        double sy0 = y0 + vy * inv;
        int iy0 = (int)sy0, iy1 = box ? (int)(sy0 + inv) : iy0;
        if (sy0 < 0 || iy0 >= g_h) { for (int vx = 0; vx < g_vw; vx++) row[vx] = BG; continue; }
        if (iy1 >= g_h) iy1 = g_h - 1;
        if (iy1 < iy0) iy1 = iy0;
        for (int vx = 0; vx < g_vw; vx++) {
            double sx0 = x0 + vx * inv;
            int ix0 = (int)sx0;
            if (sx0 < 0 || ix0 >= g_w) { row[vx] = BG; continue; }
            if (!box) { row[vx] = g_img[(size_t)iy0 * g_w + ix0]; continue; }
            int ix1 = (int)(sx0 + inv);
            if (ix1 >= g_w) ix1 = g_w - 1;
            if (ix1 < ix0) ix1 = ix0;
            /* at most 4 x 4 samples per view pixel: fast and smooth enough */
            int sx = (ix1 - ix0) / 4 + 1, sy = (iy1 - iy0) / 4 + 1;
            unsigned r = 0, g = 0, b = 0, n = 0;
            for (int y = iy0; y <= iy1; y += sy) {
                const unsigned *s = g_img + (size_t)y * g_w;
                for (int x = ix0; x <= ix1; x += sx) {
                    unsigned p = s[x];
                    r += p >> 16, g += (p >> 8) & 255, b += p & 255, n++;
                }
            }
            row[vx] = (r / n) << 16 | (g / n) << 8 | (b / n);
        }
    }
    ui_pixels(g_win, VIEW, 0, 0, g_vw, g_vh, g_frame);
}

static void load(const char *path) {
    free(g_img);
    g_img = NULL, g_error[0] = 0;
    snprintf(g_path, sizeof g_path, "%s", path);
    int n;
    unsigned char *px = stbi_load(path, &g_w, &g_h, &n, 4);
    if (!px) {
        snprintf(g_error, sizeof g_error, "This picture cannot be shown (not a PNG, JPEG, BMP, GIF, TGA or PPM picture).");
    } else {
        g_img = malloc((size_t)g_w * g_h * 4);
        if (!g_img) snprintf(g_error, sizeof g_error, "The picture is too big for the memory.");
        else
            for (size_t i = 0, e = (size_t)g_w * g_h; i < e; i++) {
                unsigned char *p = px + i * 4;
                unsigned a = p[3], bg = ((i % g_w) / 8 + (i / g_w) / 8) & 1 ? 0xCC : 0xFF; /* transparency: a checkerboard */
                unsigned r = (p[0] * a + bg * (255 - a)) / 255, g = (p[1] * a + bg * (255 - a)) / 255, b = (p[2] * a + bg * (255 - a)) / 255;
                g_img[i] = r << 16 | g << 8 | b;
            }
        stbi_image_free(px);
    }
    g_fit = 1, g_zoom = fit_zoom(), g_cx = g_w / 2.0, g_cy = g_h / 2.0;
    set_title();
    paint();
}

/* the folder's previous (-1) or next (+1) picture, by name */
static void step(int dir) {
    if (!g_path[0]) return;
    char folder[1024];
    snprintf(folder, sizeof folder, "%s", g_path);
    char *slash = strrchr(folder, '/');
    const char *name = slash ? slash + 1 : g_path;
    if (slash) *slash = 0; else strcpy(folder, ".");
    if (!folder[0]) strcpy(folder, "/");
    int cap = 1 << 16;
    char *list = NULL;
    for (;;) {
        char *nl = realloc(list, (size_t)cap + 1);
        if (!nl) { free(list); return; }
        list = nl;
        int need = k_list(folder, list, cap);
        if (need < 0) { free(list); return; }
        if (need <= cap) { list[need] = 0; break; }
        cap = need;
    }
    char best[512] = "", first[512] = "", last[512] = "";
    for (char *l = list; *l;) {
        char *e = strchr(l, '\n');
        if (e) *e = 0;
        if (l[0] == 'f' && l[1] == ' ' && is_picture(l + 2)) {
            const char *f = l + 2;
            if (!first[0]) snprintf(first, sizeof first, "%s", f);
            snprintf(last, sizeof last, "%s", f);
            int c = strcmp(f, name);
            if (dir > 0 && c > 0 && !best[0]) snprintf(best, sizeof best, "%s", f);
            if (dir < 0 && c < 0) snprintf(best, sizeof best, "%s", f);
        }
        if (!e) break;
        l = e + 1;
    }
    free(list);
    if (!best[0]) snprintf(best, sizeof best, "%s", dir > 0 ? first : last); /* wraps round */
    if (!best[0] || !strcmp(best, name)) return;
    char path[1100];
    snprintf(path, sizeof path, "%s/%s", strcmp(folder, "/") ? folder : "", best);
    load(path);
}

static void zoom_by(double f) {
    if (!g_img) return;
    double z = g_zoom * f;
    if (z < 0.02) z = 0.02;
    if (z > 32) z = 32;
    if (z > 0.97 && z < 1.03) z = 1; /* lands on the real size on the way */
    g_zoom = z, g_fit = 0;
    set_title();
    paint();
}

static void open_dialog(void) {
    char out[1024];
    int n = ui_file_dialog(g_win, UI_FILE_OPEN, "Open Picture", g_path[0] ? NULL : "~", NULL,
                           "*.png *.jpg *.jpeg *.bmp *.gif *.tga *.ppm *.pgm", out, sizeof out);
    if (n > 0) load(out);
}

int main(int argc, char **argv) {
    g_win = ui_window("Image Viewer", g_vw, g_vh, UI_CLIENT_SIZE);
    if (g_win < 0) return 1;
    ui_set_icon(g_win, "picture");
    ui_menu(g_win, "&File\n  &Open...\tCtrl+O\t1\n  -\n  E&xit\t\t2\n"
                   "&View\n  &Previous Picture\tLeft\t3\n  &Next Picture\tRight\t4\n  -\n"
                   "  Zoom &In\t+\t5\n  Zoom &Out\t-\t6\n  &Real Size\t1\t7\n  &Fit in Window\t0\t8\n"
                   "&Help\n  &About Image Viewer\t\t9\n");
    ui_canvas(g_win, VIEW, 0, 0, g_vw, g_vh);
    ui_anchor(g_win, VIEW, UI_ANCHOR_LEFT | UI_ANCHOR_TOP | UI_ANCHOR_RIGHT | UI_ANCHOR_BOTTOM);
    ui_set_value(g_win, VIEW, UI_CANVAS_KEYS);
    ui_focus(g_win, VIEW);
    if (argc > 1) load(argv[1]);
    else set_title(), paint();
    int drag = 0, dx = 0, dy = 0;
    double dcx = 0, dcy = 0;
    ui_event2 ev;
    while (ui_next(&ev, -1) > 0) {
        switch (ev.type) {
        case UI_EV_CLOSE: goto out;
        case UI_EV_RESIZE:
            g_vw = ev.x, g_vh = ev.y;
            ui_place(g_win, VIEW, 0, 0, g_vw, g_vh);
            paint();
            break;
        case UI_EV_COMMAND:
            switch (ev.id) {
            case M_OPEN: open_dialog(); break;
            case M_EXIT: goto out;
            case M_PREV: step(-1); break;
            case M_NEXT: step(1); break;
            case M_ZIN: zoom_by(1.25); break;
            case M_ZOUT: zoom_by(0.8); break;
            case M_REAL: if (g_img) g_zoom = 1, g_fit = 0, set_title(), paint(); break;
            case M_FIT: if (g_img) g_fit = 1, g_zoom = fit_zoom(), set_title(), paint(); break;
            case M_ABOUT: ui_msgbox(g_win, "About Image Viewer", "Kestrel Image Viewer\n\nPictures are decoded with stb_image (public domain).", UI_MB_OK); break;
            }
            ui_focus(g_win, VIEW);
            break;
        case UI_EV_CHAR:
            if (ev.x == '+') zoom_by(1.25);
            else if (ev.x == '-') zoom_by(0.8);
            else if (ev.x == '1' && g_img) g_zoom = 1, g_fit = 0, set_title(), paint();
            else if (ev.x == '0' && g_img) g_fit = 1, g_zoom = fit_zoom(), set_title(), paint();
            break;
        case UI_EV_KEY: {
            int big = g_img && (g_w * g_zoom > g_vw + 1 || g_h * g_zoom > g_vh + 1);
            double s = 48 / g_zoom;
            if (ev.y & UI_MOD_CTRL) { if (ev.x == 'o') open_dialog(); break; }
            if (ev.x == UI_KEY_PAGE_UP || (ev.x == UI_KEY_LEFT && !big)) step(-1);
            else if (ev.x == UI_KEY_PAGE_DOWN || (ev.x == UI_KEY_RIGHT && !big)) step(1);
            else if (big && (ev.x == UI_KEY_LEFT || ev.x == UI_KEY_RIGHT || ev.x == UI_KEY_UP || ev.x == UI_KEY_DOWN)) {
                g_cx += ev.x == UI_KEY_LEFT ? -s : ev.x == UI_KEY_RIGHT ? s : 0;
                g_cy += ev.x == UI_KEY_UP ? -s : ev.x == UI_KEY_DOWN ? s : 0;
                paint();
            }
            break;
        }
        case UI_EV_WHEEL: /* zooms */
            if (ev.extra) zoom_by(ev.extra > 0 ? 1.25 : 0.8);
            break;
        case UI_EV_MOUSE_DOWN:
            ui_focus(g_win, VIEW);
            drag = 1, dx = ev.x, dy = ev.y, dcx = g_cx, dcy = g_cy;
            break;
        case UI_EV_MOUSE_MOVE:
            if (drag && ev.extra) { g_cx = dcx - (ev.x - dx) / g_zoom, g_cy = dcy - (ev.y - dy) / g_zoom; paint(); }
            break;
        case UI_EV_MOUSE_UP: drag = 0; break;
        }
    }
out:
    ui_close(g_win);
    return 0;
}
