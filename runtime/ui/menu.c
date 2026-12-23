/* Menu bar and drop-down menus: see menu.h. */
#include "core/lang.h"
#include "ui/menu.h"

#include "gfx/theme.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#define ITEM_H 17
#define SEP_H 9
#define TITLE_PAD 7
#define MENU_MIN_W 120

struct ui_menubar {
    wm_window *w;
    const ui_menu *menus;
    int n;
    void (*command)(int id, void *ud);
    bool (*enabled)(int id, void *ud);
    void *ud;
    int open;       /* open menu, -1 = none */
    int hot;        /* item under the pointer / keyboard selection, -1 = none */
    bool keyboard;  /* opened with the keyboard (F10 without a menu: title focus) */
};

static const gfx_font *font(void) { return gfx_font_get(GFX_FONT_REGULAR); }

/* Label without '&'; *mn = index of the mnemonic char in the result or -1. */
static void strip(const char *label, char *out, usize n, int *mn) {
    label = k_tr(label); /* the user's language (KST-56) */
    usize o = 0;
    *mn = -1;
    for (const char *p = label; *p && o + 1 < n; p++) {
        if (*p == '&' && p[1] && p[1] != '&') {
            *mn = (int)o;
            continue;
        }
        if (*p == '&' && p[1] == '&') p++;
        out[o++] = *p;
    }
    out[o] = 0;
}

static char mnemonic(const char *label) {
    const char *a = strchr(k_tr(label), '&');
    return a && a[1] ? (char)tolower((unsigned char)a[1]) : 0;
}

static void draw_label(gfx_fb *fb, int x, int y, const char *label, gfx_color c, bool disabled) {
    char s[256];
    int mn;
    strip(label, s, sizeof s, &mn);
    const gfx_font *f = font();
    if (disabled) theme_draw_text_disabled(fb, f, x, y, s);
    else gfx_draw_text(fb, f, x, y, s, c);
    if (mn >= 0) {
        int ux = x + gfx_text_width_n(f, s, (usize)mn);
        int uw = gfx_text_width_n(f, s + mn, 1);
        gfx_hline(fb, ux, y + GFX_FONT_HEIGHT - 1, uw, disabled ? THEME_SHADOW : c);
    }
}

void ui_draw_mnemonic_text(gfx_fb *fb, int x, int y, const char *label, gfx_color c, bool disabled) {
    draw_label(fb, x, y, label, c, disabled);
}

char ui_mnemonic(const char *label) { return mnemonic(label); }

static int label_width(const char *label) {
    char s[256];
    int mn;
    strip(label, s, sizeof s, &mn);
    return gfx_text_width(font(), s);
}

int ui_mnemonic_text_width(const char *label) { return label_width(label); }

gfx_rect ui_menubar_title_rect(const ui_menubar *mb, int i) {
    int x = 0;
    for (int k = 0; k < i; k++) x += label_width(mb->menus[k].label) + 2 * TITLE_PAD;
    return (gfx_rect){x, 0, label_width(mb->menus[i].label) + 2 * TITLE_PAD, UI_MENUBAR_H};
}

static int title_at(const ui_menubar *mb, int x, int y) {
    if (y < 0 || y >= UI_MENUBAR_H) return -1;
    for (int i = 0; i < mb->n; i++) {
        gfx_rect r = ui_menubar_title_rect(mb, i);
        if (x >= r.x && x < r.x + r.w) return i;
    }
    return -1;
}

static bool item_enabled(const ui_menubar *mb, const ui_menu_item *it) {
    return it->label && (!mb->enabled || mb->enabled(it->id, mb->ud));
}

/* ---- the drop-down (WM popup) ----------------------------------------------- */
static gfx_rect popup_rect(const ui_menubar *mb, int m) {
    const ui_menu *menu = &mb->menus[m];
    int w = MENU_MIN_W, h = 6;
    for (int i = 0; i < menu->nitems; i++) {
        const ui_menu_item *it = &menu->items[i];
        h += it->label ? ITEM_H : SEP_H;
        if (it->label) {
            int iw = 20 + label_width(it->label) + 24 +
                     (it->shortcut ? gfx_text_width(font(), it->shortcut) + 20 : 0);
            if (iw > w) w = iw;
        }
    }
    gfx_rect c = wm_window_client_rect(mb->w);
    gfx_rect t = ui_menubar_title_rect(mb, m);
    gfx_rect r = {c.x + t.x, c.y + UI_MENUBAR_H, w, h};
    wm *wmgr = wm_window_wm(mb->w);
    int sw = wm_screen_width(wmgr), sh = wm_screen_height(wmgr) - WM_TASKBAR_H;
    if (r.x + r.w > sw) r.x = sw - r.w;
    if (r.y + r.h > sh) r.y = c.y - r.h; /* no room below: open upwards */
    return r;
}

gfx_rect ui_menubar_item_rect(const ui_menubar *mb, int j) {
    if (mb->open < 0) return (gfx_rect){0, 0, 0, 0};
    gfx_rect r = popup_rect(mb, mb->open);
    int y = r.y + 3;
    const ui_menu *menu = &mb->menus[mb->open];
    for (int i = 0; i < menu->nitems && i < j; i++) y += menu->items[i].label ? ITEM_H : SEP_H;
    return (gfx_rect){r.x + 3, y, r.w - 6, menu->items[j].label ? ITEM_H : SEP_H};
}

static int item_at(const ui_menubar *mb, int x, int y) {
    if (mb->open < 0) return -1;
    const ui_menu *menu = &mb->menus[mb->open];
    for (int i = 0; i < menu->nitems; i++) {
        gfx_rect r = ui_menubar_item_rect(mb, i);
        if (gfx_rect_contains(r, x, y)) return menu->items[i].label ? i : -1;
    }
    return -1;
}

static void popup_paint(wm *m, gfx_fb *fb, gfx_rect r, void *ud) {
    (void)m;
    ui_menubar *mb = ud;
    gfx_fill_rect(fb, r, THEME_FACE);
    theme_draw_edge(fb, r, THEME_EDGE_WINDOW);
    const ui_menu *menu = &mb->menus[mb->open];
    const gfx_font *f = font();
    for (int i = 0; i < menu->nitems; i++) {
        const ui_menu_item *it = &menu->items[i];
        gfx_rect ir = ui_menubar_item_rect(mb, i);
        if (!it->label) {
            theme_draw_etched_hline(fb, ir.x + 1, ir.y + SEP_H / 2 - 1, ir.w - 2);
            continue;
        }
        bool en = item_enabled(mb, it);
        bool hot = i == mb->hot;
        if (hot) gfx_fill_rect(fb, ir, THEME_SELECTION);
        gfx_color c = hot ? THEME_SELECTION_TEXT : THEME_TEXT;
        int ty = ir.y + (ITEM_H - GFX_FONT_HEIGHT) / 2;
        if (!en && hot) {
            draw_label(fb, ir.x + 18, ty, it->label, THEME_SHADOW, false);
        } else {
            draw_label(fb, ir.x + 18, ty, it->label, c, !en);
        }
        if (it->shortcut) {
            int sx = ir.x + ir.w - 12 - gfx_text_width(f, it->shortcut);
            if (!en && !hot) theme_draw_text_disabled(fb, f, sx, ty, it->shortcut);
            else gfx_draw_text(fb, f, sx, ty, it->shortcut, en ? c : THEME_SHADOW);
        }
    }
}

static void invalidate_bar(ui_menubar *mb) {
    gfx_rect r = {0, 0, wm_window_client_rect(mb->w).w, UI_MENUBAR_H};
    wm_window_invalidate(mb->w, &r);
}

static bool popup_event(wm *m, const plat_event *ev, void *ud);
static void popup_dismiss(wm *m, void *ud);

static void open_menu(ui_menubar *mb, int i, bool keyboard) {
    wm *m = wm_window_wm(mb->w);
    if (mb->open == i) return;
    if (wm_popup_is_open(m) && wm_popup_user(m) == mb) wm_popup_close(m);
    mb->open = i;
    mb->hot = -1;
    if (keyboard) { /* select the first enabled item */
        const ui_menu *menu = &mb->menus[i];
        for (int k = 0; k < menu->nitems; k++)
            if (item_enabled(mb, &menu->items[k])) { mb->hot = k; break; }
    }
    wm_popup_desc d = {.rect = popup_rect(mb, i), .owner = mb->w, .paint = popup_paint,
                       .event = popup_event, .dismiss = popup_dismiss, .user = mb};
    wm_popup_open(m, &d);
    invalidate_bar(mb);
}

static void close_menu(ui_menubar *mb) {
    wm *m = wm_window_wm(mb->w);
    if (wm_popup_is_open(m) && wm_popup_user(m) == mb) wm_popup_close(m);
    mb->open = -1;
    mb->hot = -1;
    invalidate_bar(mb);
}

static void popup_dismiss(wm *m, void *ud) {
    (void)m;
    ui_menubar *mb = ud;
    mb->open = -1;
    mb->hot = -1;
    invalidate_bar(mb);
}

static void activate(ui_menubar *mb, int i) {
    const ui_menu_item *it = &mb->menus[mb->open].items[i];
    if (!item_enabled(mb, it)) return;
    int id = it->id;
    close_menu(mb);
    if (mb->command) mb->command(id, mb->ud);
}

static void move_hot(ui_menubar *mb, int dir) {
    const ui_menu *menu = &mb->menus[mb->open];
    int i = mb->hot;
    for (int step = 0; step < menu->nitems; step++) {
        i = i < 0 ? (dir > 0 ? 0 : menu->nitems - 1) : (i + dir + menu->nitems) % menu->nitems;
        if (menu->items[i].label) {
            mb->hot = i;
            return;
        }
    }
}

static bool popup_event(wm *m, const plat_event *ev, void *ud) {
    ui_menubar *mb = ud;
    gfx_rect c = wm_window_client_rect(mb->w);
    switch (ev->type) {
    case PLAT_EV_MOUSE_MOVE: {
        int t = title_at(mb, ev->x - c.x, ev->y - c.y);
        if (t >= 0 && t != mb->open) {
            open_menu(mb, t, false); /* slide across the bar */
            return true;
        }
        int h = item_at(mb, ev->x, ev->y);
        if (h != mb->hot && (h >= 0 || gfx_rect_contains(popup_rect(mb, mb->open), ev->x, ev->y))) {
            mb->hot = h;
            wm_popup_invalidate(m);
        }
        return true;
    }
    case PLAT_EV_MOUSE_DOWN: {
        int t = title_at(mb, ev->x - c.x, ev->y - c.y);
        if (t == mb->open) { /* the open title again: close */
            close_menu(mb);
            return true;
        }
        if (t >= 0) {
            open_menu(mb, t, false);
            return true;
        }
        return gfx_rect_contains(popup_rect(mb, mb->open), ev->x, ev->y); /* outside: WM dismisses */
    }
    case PLAT_EV_MOUSE_UP: {
        int h = item_at(mb, ev->x, ev->y);
        if (h >= 0) activate(mb, h);
        return true;
    }
    case PLAT_EV_KEY_DOWN:
        switch (ev->keysym) {
        case KSYM_DOWN: case KSYM_KP_DOWN: move_hot(mb, 1); wm_popup_invalidate(m); return true;
        case KSYM_UP: case KSYM_KP_UP: move_hot(mb, -1); wm_popup_invalidate(m); return true;
        case KSYM_LEFT: case KSYM_KP_LEFT: open_menu(mb, (mb->open + mb->n - 1) % mb->n, true); return true;
        case KSYM_RIGHT: case KSYM_KP_RIGHT: open_menu(mb, (mb->open + 1) % mb->n, true); return true;
        case KSYM_RETURN: case KSYM_KP_ENTER:
            if (mb->hot >= 0) activate(mb, mb->hot);
            return true;
        case KSYM_F1 + 9: /* F10 */
        case KSYM_ALT_L:
            close_menu(mb);
            return true;
        default:
            break;
        }
        return ev->keysym != KSYM_ESCAPE; /* Esc: the WM dismisses */
    case PLAT_EV_TEXT: {
        char ch = (char)tolower((unsigned char)ev->text[0]);
        const ui_menu *menu = &mb->menus[mb->open];
        for (int i = 0; i < menu->nitems; i++)
            if (menu->items[i].label && mnemonic(menu->items[i].label) == ch) {
                activate(mb, i);
                return true;
            }
        return true;
    }
    default:
        return false;
    }
}

/* ---- the bar --------------------------------------------------------------------- */
ui_menubar *ui_menubar_create(wm_window *w, const ui_menu *menus, int n,
                              void (*command)(int id, void *ud),
                              bool (*enabled)(int id, void *ud), void *ud) {
    ui_menubar *mb = K_NEW(ui_menubar);
    *mb = (ui_menubar){w, menus, n, command, enabled, ud, -1, -1, false};
    return mb;
}

void ui_menubar_destroy(ui_menubar *mb) {
    if (!mb) return;
    wm *m = wm_window_wm(mb->w);
    if (wm_popup_is_open(m) && wm_popup_user(m) == mb) wm_popup_close(m);
    free(mb);
}

int ui_menubar_open_index(const ui_menubar *mb) { return mb->open; }

void ui_menubar_paint(ui_menubar *mb, gfx_fb *fb, gfx_rect client) {
    gfx_rect bar = {client.x, client.y, client.w, UI_MENUBAR_H};
    gfx_fill_rect(fb, bar, THEME_FACE);
    for (int i = 0; i < mb->n; i++) {
        gfx_rect t = ui_menubar_title_rect(mb, i);
        t.x += client.x, t.y += client.y;
        if (i == mb->open) {
            /* pressed title: thin sunken border (Win2000 flat menus off) */
            gfx_hline(fb, t.x, t.y + 1, t.w, THEME_SHADOW);
            gfx_vline(fb, t.x, t.y + 1, t.h - 2, THEME_SHADOW);
            gfx_hline(fb, t.x, t.y + t.h - 2, t.w, THEME_HIGHLIGHT);
            gfx_vline(fb, t.x + t.w - 1, t.y + 1, t.h - 2, THEME_HIGHLIGHT);
        }
        int off = i == mb->open ? 1 : 0;
        draw_label(fb, t.x + TITLE_PAD + off, t.y + 3 + off, mb->menus[i].label, THEME_TEXT, false);
    }
}

bool ui_menubar_event(ui_menubar *mb, const plat_event *ev) {
    switch (ev->type) {
    case PLAT_EV_MOUSE_DOWN: {
        if (ev->button != PLAT_BTN_LEFT) return false;
        int t = title_at(mb, ev->x, ev->y);
        if (t < 0) return ev->y >= 0 && ev->y < UI_MENUBAR_H; /* empty bar space */
        open_menu(mb, t, false);
        return true;
    }
    case PLAT_EV_KEY_DOWN: {
        u32 mods = ev->mods & (PLAT_MOD_SHIFT | PLAT_MOD_CTRL | PLAT_MOD_ALT | PLAT_MOD_ALTGR);
        if (ev->keysym == KSYM_F1 + 9 && !mods) { /* F10 */
            open_menu(mb, 0, true);
            return true;
        }
        if (mods == PLAT_MOD_ALT && ev->keysym < 0x80) {
            char ch = (char)tolower((int)ev->keysym);
            for (int i = 0; i < mb->n; i++)
                if (mnemonic(mb->menus[i].label) == ch) {
                    open_menu(mb, i, true);
                    return true;
                }
        }
        return false;
    }
    default:
        return false;
    }
}
