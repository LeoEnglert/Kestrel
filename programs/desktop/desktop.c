/* desktop: the desktop behind all windows (KST-169). Icons for My Computer,
 * your home folder, the shell and everything in ~/Desktop.
 *
 * Double-click (or Enter) opens: folders in the Explorer, programs run,
 * other files in the program that fits. Drag an icon to move it (the
 * places are kept), click selects, Ctrl+click adds. Right-click: a menu
 * (New Folder, New Text Document, Open, Rename, Delete, Refresh,
 * Arrange Icons). Del deletes, F2 renames, F5 refreshes. Changes made in
 * the Explorer or the shell show up by themselves. */
#include <cmd.h>
#include <ui.h>
#include <icons.h>
#include <ctype.h>

#define ID_DESK 1
#define CELL_W 76
#define CELL_H 74
#define MAX_ICONS 256
#define WHITE 0xFFFFFF
#define SEL_BLUE 0x0A246A

enum { K_COMPUTER, K_HOME, K_SHELL, K_FOLDER, K_FILE, K_PROGRAM, K_TEXT, K_SOURCE };

typedef struct {
    char name[128];   /* shown */
    char path[1024];  /* what it opens */
    int kind, x, y, sel, placed;
} icon;

static int g_win, W = 1280, H = 692, g_color = 0x3A6EA5;
static icon g_ic[MAX_ICONS];
static int g_n;
static char g_home[1024], g_desk[1024], g_places[1024], g_listing[16384];
/* mouse */
static int g_down = -1, g_down_x, g_down_y, g_dragging, g_last = -1;
static int64_t g_last_click;
/* context menu, drawn on the desktop itself */
typedef struct { const char *label; int cmd; } mitem;
static mitem g_menu[10];
static int g_nmenu, g_menu_x, g_menu_y, g_menu_open, g_menu_hot = -1;
enum { M_OPEN = 1, M_RENAME, M_DELETE, M_NEW_FOLDER, M_NEW_TEXT, M_REFRESH, M_ARRANGE, M_TERMINAL, M_EXPLORE };
#define MENU_W 170
#define MENU_ROW 20

/* ---- helpers ---- */
static int ieq(const char *a, const char *b) {
    while (*a && *b && tolower((unsigned char)*a) == tolower((unsigned char)*b)) a++, b++;
    return !*a && !*b;
}

static const char *ext_of(const char *n) {
    const char *d = strrchr(n, '.');
    return d && d != n ? d + 1 : "";
}

static int exists(const char *p) { k_stat_t st; return k_stat(p, &st) == 0; }

static void spawn2(const char *prog, const char *arg) {
    const char *argv[2] = { prog, arg };
    int p = k_spawn(argv, arg ? 2 : 1, NULL);
    if (p >= 0) k_release(p);
    if (p < 0) {
        char m[300];
        snprintf(m, sizeof m, "Cannot start %s: %s", prog, strerror(-p));
        ui_msgbox(g_win, "Desktop", m, UI_MB_OK);
    }
}

/* ---- icon places (~/appdata/desktop/places: "x y name" lines) ---- */
static void load_places(void) {
    FILE *f = fopen(g_places, "r");
    if (!f) return;
    char line[512];
    while (fgets(line, sizeof line, f)) {
        line[strcspn(line, "\n")] = 0;
        char *a = strchr(line, ' '), *b = a ? strchr(a + 1, ' ') : NULL;
        if (!b) continue;
        for (int i = 0; i < g_n; i++)
            if (!strcmp(g_ic[i].name, b + 1)) { g_ic[i].x = atoi(line), g_ic[i].y = atoi(a + 1), g_ic[i].placed = 1; }
    }
    fclose(f);
}

static void save_places(void) {
    char tmp[1100];
    snprintf(tmp, sizeof tmp, "%s.new", g_places);
    FILE *f = fopen(tmp, "w");
    if (!f) return;
    for (int i = 0; i < g_n; i++) fprintf(f, "%d %d %s\n", g_ic[i].x, g_ic[i].y, g_ic[i].name);
    fclose(f);
    k_rename(tmp, g_places);
}

static int cell_free(int x, int y, int self) {
    for (int i = 0; i < g_n; i++)
        if (i != self && g_ic[i].placed && abs(g_ic[i].x - x) < CELL_W / 2 && abs(g_ic[i].y - y) < CELL_H / 2) return 0;
    return 1;
}

/* the first free grid cell, top to bottom, left to right */
static void place_free(int i) {
    int rows = (H - 8) / CELL_H;
    if (rows < 1) rows = 1;
    for (int c = 0;; c++)
        for (int r = 0; r < rows; r++) {
            int x = 4 + c * CELL_W, y = 6 + r * CELL_H;
            if (cell_free(x, y, i) || c > 40) { g_ic[i].x = x, g_ic[i].y = y, g_ic[i].placed = 1; return; }
        }
}

static void arrange(void) {
    for (int i = 0; i < g_n; i++) g_ic[i].placed = 0;
    for (int i = 0; i < g_n; i++) place_free(i);
    save_places();
}

/* ---- reading ~/Desktop ---- */
static void add(const char *name, const char *path, int kind) {
    if (g_n == MAX_ICONS) return;
    icon *c = &g_ic[g_n++];
    memset(c, 0, sizeof *c);
    snprintf(c->name, sizeof c->name, "%s", name);
    snprintf(c->path, sizeof c->path, "%s", path);
    c->kind = kind;
}

static int kind_of(const char *name, char type) {
    if (type == 'd') return K_FOLDER;
    const char *x = ext_of(name);
    if (ieq(x, "kxe")) return K_PROGRAM;
    if (ieq(x, "c") || ieq(x, "h")) return K_SOURCE;
    if (ieq(x, "txt") || ieq(x, "md") || ieq(x, "log")) return K_TEXT;
    return K_FILE;
}

/* the colour chosen in Settings (~/.settings: desktop_color=RRGGBB) */
static int read_color(void) {
    char p[1100], line[128];
    kc_join(g_home, ".settings", p, sizeof p);
    FILE *f = fopen(p, "r");
    int c = 0x3A6EA5;
    if (f) {
        while (fgets(line, sizeof line, f))
            if (!strncmp(line, "desktop_color=", 14)) c = (int)strtol(line + 14, NULL, 16);
        fclose(f);
    }
    if (c == g_color) return 0;
    g_color = c;
    return 1;
}

/* reload when the folder changed (or `force`); keeps selection and places */
static int reload(int force) {
    int changed = read_color();
    if (changed) force = 1;
    int err = 0;
    char *list = kc_list(g_desk, &err);
    if (!list) list = strdup("");
    if (!force && !strncmp(list, g_listing, sizeof g_listing - 1) && strlen(list) < sizeof g_listing - 1) { free(list); return 0; }
    snprintf(g_listing, sizeof g_listing, "%s", list);
    icon old[MAX_ICONS];
    int nold = g_n;
    memcpy(old, g_ic, sizeof *old * (size_t)g_n);
    g_n = 0;
    add(ui_t("My Computer"), "/", K_COMPUTER);
    add(ui_t("Home"), g_home, K_HOME);
    add(ui_t("Kestrel Shell"), "terminal", K_SHELL);
    int pos = 0;
    char type, *name;
    while ((name = kc_next(list, &pos, &type))) {
        if (name[0] == '.') continue;
        char p[1024];
        kc_join(g_desk, name, p, sizeof p);
        add(name, p, kind_of(name, type));
    }
    free(list);
    for (int i = 0; i < g_n; i++)
        for (int j = 0; j < nold; j++)
            if (!strcmp(g_ic[i].name, old[j].name)) { g_ic[i].x = old[j].x, g_ic[i].y = old[j].y, g_ic[i].placed = old[j].placed, g_ic[i].sel = old[j].sel; }
    if (!nold) load_places();
    for (int i = 0; i < g_n; i++) if (!g_ic[i].placed) place_free(i);
    return 1;
}

/* ---- drawing ---- */
static void box(int x, int y, int w, int h, int c) { ui_fill(g_win, ID_DESK, x, y, w, h, c); }


/* 32x32 pictures at x, y */
/* 32x32 pictures at x, y: Kestrel's icon set (kestrel_iconart.h) */
static int icon_id(const icon *c) {
    switch (c->kind) {
    case K_COMPUTER: return KI_COMPUTER;
    case K_HOME: return KI_HOME;
    case K_SHELL: return KI_SHELL;
    case K_FOLDER: return KI_FOLDER;
    case K_PROGRAM: return KI_PROGRAM;
    case K_SOURCE: return KI_SOURCE;
    case K_TEXT: return KI_TEXT;
    default: {
        const char *x = ext_of(c->path);
        if (ieq(x, "ppm") || ieq(x, "bmp") || ieq(x, "png")) return KI_PICTURE;
        if (ieq(x, "htm") || ieq(x, "html")) return KI_BROWSER;
        return KI_FILE;
    }
    }
}

static void picture(const icon *c, int x, int y, int sel) {
    if (sel) ki_put_selected(g_win, ID_DESK, icon_id(c), x, y, 32); /* tinted like Windows */
    else ki_put(g_win, ID_DESK, icon_id(c), x, y, 32);
}

/* the label: up to two lines centred under the picture */
static void label(const icon *c, int sel) {
    char t[2][64] = { "", "" };
    const char *s = c->name;
    int line = 0;
    while (*s && line < 2) {
        int n = 0, last_space = -1;
        char buf[64];
        while (s[n] && n < 63) {
            buf[n] = s[n];
            buf[n + 1] = 0;
            if (ui_text_at(g_win, ID_DESK, -10000, -10000, buf, 0) > CELL_W - 6) break;
            if (s[n] == ' ') last_space = n;
            n++;
        }
        if (s[n] && last_space > 0 && line == 0) n = last_space + 1;
        if (line == 1 && s[n]) { /* shorten the second line with "..." */
            while (n > 0) {
                snprintf(buf, sizeof buf, "%.*s...", n, s);
                if (ui_text_at(g_win, ID_DESK, -10000, -10000, buf, 0) <= CELL_W - 6) break;
                n--;
            }
            snprintf(t[line++], 64, "%.*s...", n, s);
            break;
        }
        snprintf(t[line++], 64, "%.*s", n, s);
        s += n;
        while (*s == ' ') s++;
    }
    for (int l = 0; l < line; l++) {
        int w = ui_text_at(g_win, ID_DESK, -10000, -10000, t[l], 0);
        int x = c->x + (CELL_W - w) / 2, y = c->y + 36 + l * 13;
        if (sel) box(x - 2, y, w + 4, 13, SEL_BLUE);
        else ui_text_at(g_win, ID_DESK, x + 1, y + 1, t[l], 0x000000); /* shadow */
        ui_text_at(g_win, ID_DESK, x, y, t[l], WHITE);
    }
}

static void paint(void) {
    box(0, 0, W, H, g_color);
    for (int i = 0; i < g_n; i++) {
        icon *c = &g_ic[i];
        picture(c, c->x + (CELL_W - 32) / 2, c->y, c->sel);
        label(c, c->sel);
    }
    if (g_menu_open) {
        int h = g_nmenu * MENU_ROW + 6, x = g_menu_x, y = g_menu_y;
        box(x, y, MENU_W, h, 0xD4D0C8);
        box(x, y, MENU_W, 1, 0xD4D0C8); box(x + 1, y + 1, MENU_W - 2, 1, WHITE); box(x + 1, y + 1, 1, h - 2, WHITE);
        box(x, y + h - 1, MENU_W, 1, 0x404040); box(x + MENU_W - 1, y, 1, h, 0x404040);
        box(x + 1, y + h - 2, MENU_W - 2, 1, 0x808080); box(x + MENU_W - 2, y + 1, 1, h - 2, 0x808080);
        for (int i = 0; i < g_nmenu; i++) {
            int ry = y + 3 + i * MENU_ROW;
            if (!g_menu[i].cmd) { box(x + 3, ry + MENU_ROW / 2 - 1, MENU_W - 6, 1, 0x808080); box(x + 3, ry + MENU_ROW / 2, MENU_W - 6, 1, WHITE); continue; }
            int hot = i == g_menu_hot;
            if (hot) box(x + 3, ry, MENU_W - 6, MENU_ROW, SEL_BLUE);
            ui_text_font(g_win, ID_DESK, x + 20, ry + 3, g_menu[i].label, hot ? WHITE : 0, i == 0 && g_menu[0].cmd == M_OPEN ? UI_FONT_BOLD : UI_FONT_REGULAR);
        }
    }
}

static int icon_at(int x, int y) {
    for (int i = g_n - 1; i >= 0; i--) {
        icon *c = &g_ic[i];
        if (x >= c->x + 8 && x < c->x + CELL_W - 8 && y >= c->y && y < c->y + 34) return i;
        if (x >= c->x && x < c->x + CELL_W && y >= c->y + 34 && y < c->y + 62) return i;
    }
    return -1;
}

static void select_none(void) { for (int i = 0; i < g_n; i++) g_ic[i].sel = 0; }

/* ---- actions ---- */
static void open_icon(icon *c) {
    switch (c->kind) {
    case K_COMPUTER: spawn2("explorer", "/"); break;
    case K_HOME: case K_FOLDER: spawn2("explorer", c->path); break;
    case K_SHELL: spawn2("terminal", NULL); break;
    case K_PROGRAM: spawn2(c->path, NULL); break;
    case K_SOURCE: spawn2("ide", c->path); break;
    default: {
        const char *x = ext_of(c->path);
        if (ieq(x, "ppm") || ieq(x, "bmp")) spawn2("imageview", c->path);
        else spawn2("notes", c->path);
    }
    }
}

static int is_file_icon(const icon *c) { return c->kind >= K_FOLDER; }

static int remove_tree(const char *path) {
    if (kc_is_dir(path)) {
        int err = 0, pos = 0, rc = 0;
        char *buf = kc_list(path, &err), t, *name;
        if (!buf) return err;
        while (!rc && (name = kc_next(buf, &pos, &t))) {
            char full[1024];
            kc_join(path, name, full, sizeof full);
            rc = remove_tree(full);
        }
        free(buf);
        if (rc) return rc;
    }
    return k_remove(path);
}

static void delete_selected(void) {
    int n = 0, first = -1;
    for (int i = 0; i < g_n; i++) if (g_ic[i].sel && is_file_icon(&g_ic[i])) { n++; if (first < 0) first = i; }
    if (!n) return;
    char q[300];
    if (n == 1) snprintf(q, sizeof q, "Are you sure you want to delete '%s'%s?", g_ic[first].name, g_ic[first].kind == K_FOLDER ? " and everything in it" : "");
    else snprintf(q, sizeof q, "Are you sure you want to delete these %d items?", n);
    if (ui_msgbox(g_win, "Confirm Delete", q, UI_MB_YES_NO_CANCEL) != UI_YES) return;
    for (int i = 0; i < g_n; i++)
        if (g_ic[i].sel && is_file_icon(&g_ic[i])) {
            int rc = remove_tree(g_ic[i].path);
            if (rc < 0) {
                char m[1200];
                snprintf(m, sizeof m, "Cannot delete %s:\n%s", g_ic[i].name, strerror(-rc));
                ui_msgbox(g_win, "Desktop", m, UI_MB_OK);
                break;
            }
        }
    reload(1);
}

static int valid_name(const char *s) {
    if (!*s || !strcmp(s, ".") || !strcmp(s, "..")) return 0;
    return !strchr(s, '/');
}

static void rename_icon(icon *c) {
    if (!is_file_icon(c)) return;
    char name[128], to[1024];
    if (ui_inputbox(g_win, "Rename", "New name:", c->name, name, sizeof name) < 0 || !strcmp(name, c->name)) return;
    if (!valid_name(name)) { ui_msgbox(g_win, "Desktop", "A name cannot be empty or contain '/'.", UI_MB_OK); return; }
    kc_join(g_desk, name, to, sizeof to);
    if (exists(to)) { ui_msgbox(g_win, "Desktop", "There is already something with that name.", UI_MB_OK); return; }
    int rc = k_rename(c->path, to);
    if (rc < 0) { ui_msgbox(g_win, "Desktop", strerror(-rc), UI_MB_OK); return; }
    snprintf(c->name, sizeof c->name, "%s", name); /* keeps its place */
    reload(1);
    save_places();
}

static void new_item(int folder, int x, int y) {
    char name[128], p[1024];
    const char *base = folder ? "New Folder" : "New Text Document.txt";
    snprintf(name, sizeof name, "%s", base);
    kc_join(g_desk, name, p, sizeof p);
    for (int n = 2; exists(p) && n < 100; n++) {
        if (folder) snprintf(name, sizeof name, "New Folder (%d)", n);
        else snprintf(name, sizeof name, "New Text Document (%d).txt", n);
        kc_join(g_desk, name, p, sizeof p);
    }
    char chosen[128];
    if (ui_inputbox(g_win, folder ? "New Folder" : "New Text Document", "Name:", name, chosen, sizeof chosen) < 0) return;
    if (!valid_name(chosen)) return;
    kc_join(g_desk, chosen, p, sizeof p);
    int rc = folder ? k_mkdir(p) : k_open(p, K_O_WRITE | K_O_CREATE);
    if (rc < 0) { ui_msgbox(g_win, "Desktop", strerror(-rc), UI_MB_OK); return; }
    if (!folder) k_close(rc);
    reload(1);
    for (int i = 0; i < g_n; i++)
        if (!strcmp(g_ic[i].name, chosen)) { /* where the menu was opened */
            g_ic[i].x = x, g_ic[i].y = y;
            if (!cell_free(x, y, i)) place_free(i);
            select_none();
            g_ic[i].sel = 1;
        }
    save_places();
}

static void open_menu(int x, int y, int on_icon) {
    g_nmenu = 0;
    if (on_icon >= 0) {
        g_menu[g_nmenu++] = (mitem){ "Open", M_OPEN };
        if (g_ic[on_icon].kind == K_FOLDER || g_ic[on_icon].kind == K_HOME) g_menu[g_nmenu++] = (mitem){ "Open in IDE as project", M_EXPLORE };
        if (is_file_icon(&g_ic[on_icon])) {
            g_menu[g_nmenu++] = (mitem){ "", 0 };
            g_menu[g_nmenu++] = (mitem){ "Rename", M_RENAME };
            g_menu[g_nmenu++] = (mitem){ "Delete", M_DELETE };
        }
    } else {
        g_menu[g_nmenu++] = (mitem){ "Arrange Icons", M_ARRANGE };
        g_menu[g_nmenu++] = (mitem){ "Refresh", M_REFRESH };
        g_menu[g_nmenu++] = (mitem){ "", 0 };
        g_menu[g_nmenu++] = (mitem){ "New Folder", M_NEW_FOLDER };
        g_menu[g_nmenu++] = (mitem){ "New Text Document", M_NEW_TEXT };
        g_menu[g_nmenu++] = (mitem){ "", 0 };
        g_menu[g_nmenu++] = (mitem){ "Open Shell here", M_TERMINAL };
    }
    int h = g_nmenu * MENU_ROW + 6;
    g_menu_x = x + MENU_W > W ? W - MENU_W : x;
    g_menu_y = y + h > H ? H - h : y;
    g_menu_open = 1;
    g_menu_hot = -1;
}

static void menu_command(int cmd) {
    int sel = -1;
    for (int i = 0; i < g_n && sel < 0; i++) if (g_ic[i].sel) sel = i;
    switch (cmd) {
    case M_OPEN: for (int i = 0; i < g_n; i++) if (g_ic[i].sel) open_icon(&g_ic[i]); break;
    case M_EXPLORE: if (sel >= 0) spawn2("ide", g_ic[sel].path); break;
    case M_RENAME: if (sel >= 0) rename_icon(&g_ic[sel]); break;
    case M_DELETE: delete_selected(); break;
    case M_NEW_FOLDER: new_item(1, g_menu_x - (g_menu_x - 4) % CELL_W, g_menu_y - (g_menu_y - 6) % CELL_H); break;
    case M_NEW_TEXT: new_item(0, g_menu_x - (g_menu_x - 4) % CELL_W, g_menu_y - (g_menu_y - 6) % CELL_H); break;
    case M_REFRESH: reload(1); break;
    case M_ARRANGE: arrange(); break;
    case M_TERMINAL: {
        k_chdir(g_desk);
        spawn2("terminal", NULL);
        k_chdir(g_home);
        break;
    }
    }
}

static int menu_row_at(int x, int y) {
    if (x < g_menu_x || x >= g_menu_x + MENU_W || y < g_menu_y + 3) return -1;
    int r = (y - g_menu_y - 3) / MENU_ROW;
    return r < g_nmenu ? r : -1;
}

/* ---- events ---- */
static void mouse_down(int x, int y, int extra) {
    int button = extra & 0xFF, mods = extra >> 8;
    if (g_menu_open) {
        int r = menu_row_at(x, y);
        g_menu_open = 0;
        if (r >= 0 && g_menu[r].cmd) { paint(); menu_command(g_menu[r].cmd); }
        return;
    }
    int i = icon_at(x, y);
    if (button == 3) {
        if (i >= 0 && !g_ic[i].sel) { select_none(); g_ic[i].sel = 1; }
        if (i < 0) select_none();
        open_menu(x, y, i);
        return;
    }
    if (i < 0) { select_none(); return; }
    int64_t now = k_now_ms();
    int dbl = i == g_last && now - g_last_click < 500 && !mods;
    g_last_click = now, g_last = i;
    if (mods & UI_MOD_CTRL) { g_ic[i].sel = !g_ic[i].sel; return; }
    if (!g_ic[i].sel) { select_none(); g_ic[i].sel = 1; }
    if (dbl) { g_last = -1; paint(); open_icon(&g_ic[i]); return; }
    g_down = i, g_down_x = x, g_down_y = y, g_dragging = 0;
}

static void mouse_move(int x, int y, int held) {
    if (g_menu_open) {
        int r = menu_row_at(x, y);
        if (r >= 0 && !g_menu[r].cmd) r = -1;
        if (r != g_menu_hot) { g_menu_hot = r; paint(); }
        return;
    }
    if (!held || g_down < 0) return;
    if (!g_dragging && abs(x - g_down_x) + abs(y - g_down_y) < 5) return;
    g_dragging = 1;
    int dx = x - g_down_x, dy = y - g_down_y;
    for (int i = 0; i < g_n; i++)
        if (g_ic[i].sel) g_ic[i].x += dx, g_ic[i].y += dy;
    g_down_x = x, g_down_y = y;
    paint();
}

static void mouse_up(void) {
    if (g_dragging) { /* snap to the grid, keep inside the screen */
        for (int i = 0; i < g_n; i++)
            if (g_ic[i].sel) {
                icon *c = &g_ic[i];
                int col = (c->x - 4 + CELL_W / 2) / CELL_W, row = (c->y - 6 + CELL_H / 2) / CELL_H;
                if (col < 0) col = 0;
                if (row < 0) row = 0;
                if (4 + col * CELL_W + CELL_W > W) col = (W - 4) / CELL_W - 1;
                if (6 + row * CELL_H + CELL_H > H) row = (H - 6) / CELL_H - 1;
                c->x = 4 + col * CELL_W, c->y = 6 + row * CELL_H;
                if (!cell_free(c->x, c->y, i)) place_free(i);
            }
        save_places();
    }
    g_down = -1, g_dragging = 0;
}

static void key(int k, int mods) {
    if (g_menu_open && k == UI_KEY_ESCAPE) { g_menu_open = 0; return; }
    switch (k) {
    case UI_KEY_ENTER: menu_command(M_OPEN); break;
    case UI_KEY_DELETE: delete_selected(); break;
    case UI_KEY_F1 + 1: menu_command(M_RENAME); break;  /* F2 */
    case UI_KEY_F1 + 4: reload(1); break;              /* F5 */
    default:
        if ((mods & UI_MOD_CTRL) && k == 'a') for (int i = 0; i < g_n; i++) g_ic[i].sel = 1;
    }
}

int main(void) {
    k_getcwd(g_home, sizeof g_home);
    kc_join(g_home, "Desktop", g_desk, sizeof g_desk);
    if (!exists(g_desk)) k_mkdir(g_desk);
    char data[1024];
    if (k_datadir(data, sizeof data) > 0) kc_join(data, "places", g_places, sizeof g_places);
    g_win = ui_window("Desktop", 640, 480, UI_DESKTOP);
    if (g_win < 0) return 1;
    ui_control(g_win, UI_CANVAS, 0, 0, W, H, "", ID_DESK);
    ui_set_value(g_win, ID_DESK, UI_CANVAS_MODS);
    reload(1);
    int64_t next_check = k_now_ms() + 2000;
    int dirty = 1;
    for (;;) {
        if (dirty) paint();
        ui_event2 ev;
        int r = ui_next(&ev, 1000);
        dirty = 0;
        if (k_now_ms() >= next_check) { dirty = reload(0); next_check = k_now_ms() + 2000; }
        if (r <= 0) continue;
        /* a plain mouse move changes nothing (mouse_move paints a drag or the menu itself) */
        dirty = ev.type != UI_EV_MOUSE_MOVE;
        switch (ev.type) {
        case UI_EV_RESIZE:
            W = ev.x, H = ev.y;
            ui_place(g_win, ID_DESK, 0, 0, W, H);
            break;
        case UI_EV_MOUSE_DOWN: mouse_down(ev.x, ev.y, ev.extra); break;
        case UI_EV_MOUSE_MOVE: mouse_move(ev.x, ev.y, ev.extra); break;
        case UI_EV_MOUSE_UP: mouse_up(); break;
        case UI_EV_KEY: key(ev.x, ev.y); break;
        case UI_EV_CLOSE: break; /* the desktop stays */
        }
    }
}
