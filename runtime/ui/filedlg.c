/* The Open / Save As / Browse for Folder dialog (KST-156), Windows 2000
 * style: "Look in" with an Up button, the folder's contents (folders first),
 * a file name field, a type filter. It lists folders through the caller's
 * `list` function, so a program sees exactly what its permissions allow.
 * See dialog.h. */
#include "core/lang.h"
#include "ui/dialog.h"

#include "gfx/theme.h"
#include "ui/textedit.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CW 470
#define CH 330
#define LIST_X 12
#define LIST_Y 40
#define LIST_W (CW - 24)
#define LIST_H 196
#define ROW 16

typedef struct {
    wm_window *w;
    wm *m;
    int mode; /* UI_FD_OPEN, UI_FD_SAVE, UI_FD_FOLDER */
    char dir[1024];
    char filter[128]; /* "*.c *.h", "" = all */
    char **names;     /* entries: "d name" / "f name" */
    int n, sel, top;
    u64 last_click;
    ui_textedit *name;
    ui_button up, ok, cancel;
    int focus; /* 0 list, 1 name */
    ui_fd_list_fn list;
    void (*done)(const char *, void *);
    void *ud;
    bool finished, asking;
    char pending[1200]; /* the path waiting for "replace it?" */
} fdlg;

static const gfx_font *font(void) { return gfx_font_get(GFX_FONT_REGULAR); }

static bool matches(const fdlg *f, const char *name) {
    if (!f->filter[0]) return true;
    char pat[128];
    snprintf(pat, sizeof pat, "%s", f->filter);
    for (char *tok = strtok(pat, " ;"); tok; tok = strtok(NULL, " ;")) {
        if (!strcmp(tok, "*") || !strcmp(tok, "*.*")) return true;
        if (tok[0] == '*') {
            usize tl = strlen(tok + 1), nl = strlen(name);
            if (nl >= tl && !strcmp(name + nl - tl, tok + 1)) return true;
        } else if (!strcmp(tok, name)) return true;
    }
    return false;
}

static void free_names(fdlg *f) {
    for (int i = 0; i < f->n; i++) free(f->names[i]);
    free(f->names);
    f->names = NULL;
    f->n = 0;
}

static int name_order(const void *a, const void *b) {
    const char *x = *(char *const *)a, *y = *(char *const *)b;
    if (x[0] != y[0]) return x[0] == 'd' ? -1 : 1; /* folders first */
    return strcasecmp(x + 2, y + 2);
}

static void load(fdlg *f) {
    free_names(f);
    char *text = NULL;
    int64_t len = f->list(f->ud, f->dir, &text);
    if (len > 0 && text) {
        for (char *l = text; *l;) {
            char *nl = strchr(l, '\n');
            if (nl) *nl = 0;
            if (l[0] && l[1] == ' ' && l[2] != '.' && (l[0] == 'd' || (l[0] == 'f' && (f->mode == UI_FD_FOLDER || matches(f, l + 2))))) {
                f->names = k_xrealloc(f->names, (usize)(f->n + 1) * sizeof *f->names);
                f->names[f->n++] = k_xstrdup(l);
            }
            if (!nl) break;
            l = nl + 1;
        }
    }
    free(text);
    if (f->n) qsort(f->names, (usize)f->n, sizeof *f->names, name_order);
    f->sel = -1;
    f->top = 0;
}

static void join(const char *dir, const char *name, char *out, usize n) {
    if (name[0] == '/') snprintf(out, n, "%s", name);
    else snprintf(out, n, "%s%s%s", dir, strcmp(dir, "/") ? "/" : "", name);
}

static void go_up(fdlg *f) {
    char *s = strrchr(f->dir, '/');
    if (!s) return;
    if (s == f->dir) f->dir[1] = 0;
    else *s = 0;
    load(f);
}

static bool is_folder(fdlg *f, const char *name) {
    for (int i = 0; i < f->n; i++)
        if (f->names[i][0] == 'd' && !strcmp(f->names[i] + 2, name)) return true;
    return false;
}

static bool is_file(fdlg *f, const char *name) {
    for (int i = 0; i < f->n; i++)
        if (f->names[i][0] == 'f' && !strcmp(f->names[i] + 2, name)) return true;
    return false;
}

static void finish(fdlg *f, const char *path) {
    if (f->finished) return;
    f->finished = true;
    void (*done)(const char *, void *) = f->done;
    void *ud = f->ud;
    char *p = path ? k_xstrdup(path) : NULL;
    wm_window_destroy(f->w);
    done(p, ud);
    free(p);
}

static void replace_answer(int result, void *ud) {
    fdlg *f = ud;
    f->asking = false;
    if (result == UI_ID_YES) finish(f, f->pending);
    else wm_window_activate(f->w);
}

/* Enter / the OK button */
/* true when the dialog is gone (f freed) */
static bool accept(fdlg *f) {
    const char *typed = ui_textedit_text(f->name, NULL);
    char path[1200];
    if (f->mode == UI_FD_FOLDER) {
        if (typed[0] && is_folder(f, typed)) join(f->dir, typed, path, sizeof path);
        else snprintf(path, sizeof path, "%s", f->dir);
        finish(f, path);
        return true;
    }
    if (!typed[0]) {
        if (f->sel >= 0 && f->names[f->sel][0] == 'd') { join(f->dir, f->names[f->sel] + 2, f->dir, sizeof f->dir); load(f); }
        return false;
    }
    if (!strcmp(typed, "..")) { go_up(f); ui_textedit_set_text(f->name, "", 0); return false; }
    if (typed[0] != '/' && is_folder(f, typed)) { /* into the folder */
        char nd[1024];
        join(f->dir, typed, nd, sizeof nd);
        snprintf(f->dir, sizeof f->dir, "%s", nd);
        ui_textedit_set_text(f->name, "", 0);
        load(f);
        return false;
    }
    join(f->dir, typed, path, sizeof path);
    if (f->mode == UI_FD_OPEN && typed[0] != '/' && !is_file(f, typed)) {
        /* maybe the filter's extension was left out */
        char alt[300];
        const char *ext = f->filter[0] == '*' && f->filter[1] == '.' ? f->filter + 1 : NULL;
        if (ext) {
            usize el = strcspn(ext, " ;");
            snprintf(alt, sizeof alt, "%s%.*s", typed, (int)el, ext);
            if (is_file(f, alt)) { join(f->dir, alt, path, sizeof path); finish(f, path); return true; }
        }
        snprintf(f->pending, sizeof f->pending, "%s\nThe file was not found. Check the name.", typed);
        f->asking = true;
        ui_msgbox(f->m, f->w, "Open", f->pending, UI_MB_OK, replace_answer, f);
        return false;
    }
    if (f->mode == UI_FD_SAVE && typed[0] != '/' && is_file(f, typed)) {
        snprintf(f->pending, sizeof f->pending, "%s", path);
        char q[1300];
        snprintf(q, sizeof q, "%s already exists.\nDo you want to replace it?", typed);
        f->asking = true;
        ui_msgbox(f->m, f->w, "Save As", q, UI_MB_YES_NO_CANCEL, replace_answer, f);
        return false;
    }
    finish(f, path);
    return true;
}

static gfx_rect list_rect(void) { return (gfx_rect){LIST_X, LIST_Y, LIST_W, LIST_H}; }
static int rows(void) { return (LIST_H - 4) / ROW; }

static void show_sel(fdlg *f) {
    if (f->sel < 0) return;
    if (f->sel < f->top) f->top = f->sel;
    if (f->sel >= f->top + rows()) f->top = f->sel - rows() + 1;
}

static void pick(fdlg *f, int i) {
    if (i >= 0 && f->mode == UI_FD_FOLDER && f->names[i][0] == 'f') return; /* shown, not chosen */
    f->sel = i;
    show_sel(f);
    if (i >= 0 && (f->names[i][0] == 'f' || f->mode == UI_FD_FOLDER)) {
        ui_textedit_set_text(f->name, f->names[i] + 2, strlen(f->names[i] + 2));
        ui_textedit_select_all(f->name);
    }
}

static void folder_icon(gfx_fb *fb, int x, int y) {
    gfx_fill_rect(fb, (gfx_rect){x, y + 3, 14, 10}, GFX_RGB(240, 200, 80));
    gfx_fill_rect(fb, (gfx_rect){x, y + 1, 6, 3}, GFX_RGB(240, 200, 80));
    gfx_hline(fb, x, y + 13, 14, GFX_RGB(128, 96, 0));
}

static void file_icon(gfx_fb *fb, int x, int y) {
    gfx_fill_rect(fb, (gfx_rect){x + 2, y + 1, 10, 13}, THEME_WINDOW);
    gfx_hline(fb, x + 2, y + 1, 10, GFX_RGB(96, 96, 96));
    gfx_hline(fb, x + 2, y + 13, 10, GFX_RGB(96, 96, 96));
    gfx_vline(fb, x + 2, y + 1, 13, GFX_RGB(96, 96, 96));
    gfx_vline(fb, x + 11, y + 1, 13, GFX_RGB(96, 96, 96));
    for (int i = 0; i < 4; i++) gfx_hline(fb, x + 4, y + 4 + 2 * i, 6, GFX_RGB(128, 128, 160));
}

static void paint(wm_window *w, gfx_fb *fb, gfx_rect c, void *user) {
    fdlg *f = user;
    bool active = wm_window_is_active(w);
    gfx_draw_text(fb, font(), c.x + 12, c.y + 14, k_tr(f->mode == UI_FD_FOLDER ? "Folder:" : "Look in:"), THEME_TEXT);
    gfx_rect pr = {c.x + 70, c.y + 10, CW - 70 - 12 - 30, 21};
    gfx_rect inner = theme_draw_edge_fill(fb, pr, THEME_EDGE_SUNKEN, THEME_WINDOW);
    folder_icon(fb, inner.x + 3, inner.y + 1);
    gfx_push_clip(fb, inner);
    gfx_draw_text(fb, font(), inner.x + 22, inner.y + 3, f->dir, THEME_TEXT);
    gfx_pop_clip(fb);
    ui_button_paint(&f->up, fb, c, 0);
    gfx_rect lr = list_rect();
    lr.x += c.x, lr.y += c.y;
    gfx_rect li = theme_draw_edge_fill(fb, lr, THEME_EDGE_SUNKEN, THEME_WINDOW);
    li.w -= THEME_SCROLLBAR_W;
    gfx_push_clip(fb, li);
    for (int r = 0; r < rows() + 1 && f->top + r < f->n; r++) {
        int i = f->top + r, y = li.y + 1 + r * ROW;
        const char *e = f->names[i];
        bool hot = i == f->sel;
        int tw = gfx_text_width(font(), e + 2);
        if (hot) gfx_fill_rect(fb, (gfx_rect){li.x + 22, y, tw + 4, ROW}, f->focus == 0 && active ? THEME_SELECTION : GFX_RGB(192, 192, 192));
        if (e[0] == 'd') folder_icon(fb, li.x + 4, y + 1);
        else file_icon(fb, li.x + 4, y + 1);
        bool dim = f->mode == UI_FD_FOLDER && e[0] == 'f'; /* a folder's files: to see where you are */
        gfx_draw_text(fb, font(), li.x + 24, y + 2, e + 2,
                      dim ? GFX_RGB(128, 128, 128) : hot && f->focus == 0 && active ? THEME_SELECTION_TEXT : THEME_TEXT);
    }
    if (!f->n) gfx_draw_text(fb, font(), li.x + 8, li.y + 6, k_tr("(empty)"), GFX_RGB(128, 128, 128));
    gfx_pop_clip(fb);
    theme_draw_vscrollbar(fb, (gfx_rect){li.x + li.w, li.y, THEME_SCROLLBAR_W, li.h}, f->top, rows(), K_MAX(f->n, rows()));
    gfx_draw_text(fb, font(), c.x + 12, c.y + LIST_Y + LIST_H + 16,
                  k_tr(f->mode == UI_FD_FOLDER ? "Folder name:" : "File name:"), THEME_TEXT);
    ui_textedit_paint(f->name, fb, c.x, c.y, active && f->focus == 1);
    if (f->mode != UI_FD_FOLDER) {
        char t[160];
        snprintf(t, sizeof t, "%s  %s", k_tr("Files of type:"), f->filter[0] ? f->filter : k_tr("All files (*.*)"));
        gfx_draw_text(fb, font(), c.x + 12, c.y + LIST_Y + LIST_H + 46, t, THEME_TEXT);
    }
    ui_button_paint(&f->ok, fb, c, THEME_BTN_DEFAULT);
    ui_button_paint(&f->cancel, fb, c, 0);
}

static bool event(wm_window *w, const plat_event *ev, void *user) {
    fdlg *f = user;
    if (f->asking) return true;
    if (ev->type == PLAT_EV_KEY_DOWN) {
        switch (ev->keysym) {
        case KSYM_RETURN: case KSYM_KP_ENTER: if (!accept(f)) wm_window_invalidate(w, NULL); return true;
        case KSYM_ESCAPE: finish(f, NULL); return true;
        case KSYM_TAB: case KSYM_ISO_LEFT_TAB: f->focus ^= 1; wm_window_invalidate(w, NULL); return true;
        case KSYM_BACKSPACE:
            if (f->focus == 0) { go_up(f); wm_window_invalidate(w, NULL); return true; }
            break;
        case KSYM_UP: case KSYM_DOWN:
            if (f->n) {
                int i = f->sel < 0 ? 0 : K_CLAMP(f->sel + (ev->keysym == KSYM_UP ? -1 : 1), 0, f->n - 1);
                pick(f, i);
                f->focus = 0;
                wm_window_invalidate(w, NULL);
            }
            return true;
        default:
            break;
        }
    }
    if (ev->type == PLAT_EV_WHEEL) {
        f->top = K_CLAMP(f->top - ev->wheel_dy * 3, 0, K_MAX(0, f->n - rows()));
        wm_window_invalidate(w, NULL);
        return true;
    }
    if (ev->type == PLAT_EV_MOUSE_DOWN && gfx_rect_contains(list_rect(), ev->x, ev->y)) {
        int r = (ev->y - LIST_Y - 2) / ROW, i = f->top + r;
        f->focus = 0;
        if (i >= 0 && i < f->n) {
            bool dbl = i == f->sel && ev->time_ms - f->last_click < (u64)plat_input.dblclick_ms;
            f->last_click = ev->time_ms;
            pick(f, i);
            if (dbl) {
                if (f->names[i][0] == 'd' && f->mode != UI_FD_FOLDER) {
                    char nd[1024];
                    join(f->dir, f->names[i] + 2, nd, sizeof nd);
                    snprintf(f->dir, sizeof f->dir, "%s", nd);
                    ui_textedit_set_text(f->name, "", 0);
                    load(f);
                } else if (f->names[i][0] == 'd') { /* folder mode: into it */
                    char nd[1024];
                    join(f->dir, f->names[i] + 2, nd, sizeof nd);
                    snprintf(f->dir, sizeof f->dir, "%s", nd);
                    ui_textedit_set_text(f->name, "", 0);
                    load(f);
                } else if (accept(f)) return true;
            }
        }
        wm_window_invalidate(w, NULL);
        return true;
    }
    if (ev->type == PLAT_EV_MOUSE_DOWN && gfx_rect_contains(ui_textedit_rect(f->name), ev->x, ev->y)) f->focus = 1;
    if (ui_button_event(&f->up, w, ev)) { go_up(f); wm_window_invalidate(w, NULL); return true; }
    if (ui_button_event(&f->ok, w, ev)) { if (!accept(f)) wm_window_invalidate(w, NULL); return true; }
    if (ui_button_event(&f->cancel, w, ev)) { finish(f, NULL); return true; }
    if ((ev->type == PLAT_EV_KEY_DOWN || ev->type == PLAT_EV_TEXT || ev->type == PLAT_EV_MOUSE_DOWN ||
         ev->type == PLAT_EV_MOUSE_MOVE || ev->type == PLAT_EV_MOUSE_UP) &&
        (f->focus == 1 || ev->type != PLAT_EV_KEY_DOWN)) {
        if (ev->type == PLAT_EV_TEXT) f->focus = 1;
        if (ui_textedit_event(f->name, ev)) wm_window_invalidate(w, NULL);
    }
    return true;
}

void ui_filedlg_abandon(wm_window *w) {
    if (!w) return;
    fdlg *f = wm_window_user(w);
    f->finished = true;
    wm_window_destroy(w);
}

static bool close_req(wm_window *w, void *user) {
    (void)w;
    fdlg *f = user;
    if (!f->finished) { finish(f, NULL); return false; }
    return true;
}

static void destroy(wm_window *w, void *user) {
    (void)w;
    fdlg *f = user;
    free_names(f);
    ui_textedit_destroy(f->name);
    free(f);
}

wm_window *ui_filedlg(wm *m, wm_window *owner, int mode, const char *title, const char *dir, const char *name,
                      const char *filter, ui_fd_list_fn list, void (*done)(const char *path, void *ud), void *ud) {
    fdlg *f = K_NEW(fdlg);
    f->m = m;
    f->mode = mode;
    snprintf(f->dir, sizeof f->dir, "%s", dir && dir[0] == '/' ? dir : "/");
    usize dl = strlen(f->dir);
    if (dl > 1 && f->dir[dl - 1] == '/') f->dir[dl - 1] = 0;
    snprintf(f->filter, sizeof f->filter, "%s", filter ? filter : "");
    f->list = list;
    f->done = done;
    f->ud = ud;
    f->name = ui_textedit_create(false);
    ui_textedit_set_rect(f->name, (gfx_rect){90, LIST_Y + LIST_H + 12, CW - 90 - 12 - THEME_BUTTON_W - 8, 21});
    if (name && *name) {
        ui_textedit_set_text(f->name, name, strlen(name));
        ui_textedit_select_all(f->name);
    }
    f->focus = 1;
    f->up = (ui_button){.r = {CW - 12 - 26, 9, 26, 23}, .label = "Up"};
    int bx = CW - 12 - THEME_BUTTON_W;
    f->ok = (ui_button){.r = {bx, LIST_Y + LIST_H + 10, THEME_BUTTON_W, THEME_BUTTON_H},
                        .label = mode == UI_FD_SAVE ? "Save" : mode == UI_FD_FOLDER ? "OK" : "Open"};
    f->cancel = (ui_button){.r = {bx, LIST_Y + LIST_H + 40, THEME_BUTTON_W, THEME_BUTTON_H}, .label = "Cancel"};
    load(f);
    int fw = CW + 6, fh = CH + 6 + THEME_CAPTION_H + 1;
    gfx_rect area = owner ? wm_window_rect(owner) : wm_work_area(m);
    gfx_rect wa = wm_work_area(m);
    gfx_rect r = {area.x + (area.w - fw) / 2, area.y + (area.h - fh) / 2, fw, fh};
    r.x = K_CLAMP(r.x, 0, K_MAX(0, wa.w - fw));
    r.y = K_CLAMP(r.y, 0, K_MAX(0, wa.h - fh));
    wm_window_desc desc = {.title = title, .rect = r, .style = WM_STYLE_DIALOG | WM_STYLE_NO_TASKBAR,
                           .paint = paint, .event = event, .close = close_req, .destroy = destroy, .user = f};
    f->w = wm_window_create(m, &desc);
    return f->w;
}
