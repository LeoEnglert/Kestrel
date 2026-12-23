/* Push button, message box and input box: see dialog.h. */
#include "ui/dialog.h"

#include "gfx/theme.h"
#include "ui/textedit.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- push button ---------------------------------------------------------------- */
void ui_button_paint(const ui_button *b, gfx_fb *fb, gfx_rect c, unsigned flags) {
    gfx_rect r = {c.x + b->r.x, c.y + b->r.y, b->r.w, b->r.h};
    theme_draw_button(fb, r, b->label, (b->down ? THEME_BTN_PRESSED : 0) | flags);
}

bool ui_button_event(ui_button *b, wm_window *w, const plat_event *ev) {
    bool inside = gfx_rect_contains(b->r, ev->x, ev->y);
    bool was = b->down, clicked = false;
    switch (ev->type) {
    case PLAT_EV_MOUSE_DOWN:
        if (ev->button == PLAT_BTN_LEFT && inside) b->held = b->down = true;
        break;
    case PLAT_EV_MOUSE_MOVE:
        if (b->held) b->down = inside;
        break;
    case PLAT_EV_MOUSE_UP:
        if (b->held && ev->button == PLAT_BTN_LEFT) {
            clicked = b->down;
            b->held = b->down = false;
        }
        break;
    default:
        break;
    }
    if (was != b->down) wm_window_invalidate(w, &b->r);
    return clicked;
}

/* ---- dialogs ---------------------------------------------------------------------- */
#define MAX_BTN 3

typedef struct {
    wm_window *w;
    char text[512];
    ui_button btn[MAX_BTN];
    int btn_id[MAX_BTN];
    int nbtn;
    int focus;                /* default / focused button */
    ui_textedit *edit;        /* input box only */
    void (*done_mb)(int, void *);
    void (*done_in)(const char *, void *);
    void *ud;
    bool finished;
} dlg;

static const gfx_font *font(void) { return gfx_font_get(GFX_FONT_REGULAR); }

static void finish(dlg *d, int id) {
    if (d->finished) return;
    d->finished = true;
    /* callbacks may open another dialog: run them after taking ours down */
    void (*mb)(int, void *) = d->done_mb;
    void (*in)(const char *, void *) = d->done_in;
    void *ud = d->ud;
    char *text = NULL;
    if (in && id == UI_ID_OK) text = k_xstrdup(ui_textedit_text(d->edit, NULL));
    wm_window_destroy(d->w);
    if (mb) mb(id, ud);
    if (in) in(id == UI_ID_OK ? text : NULL, ud);
    free(text);
}

static void dlg_paint(wm_window *w, gfx_fb *fb, gfx_rect c, void *user) {
    dlg *d = user;
    if (d->edit) {
        gfx_draw_text(fb, font(), c.x + 12, c.y + 12, d->text, THEME_TEXT);
        ui_textedit_paint(d->edit, fb, c.x, c.y, wm_window_is_active(w));
    } else {
        gfx_draw_text_wrapped(fb, font(), (gfx_rect){c.x + 16, c.y + 16, c.w - 32, c.h - 60}, d->text,
                              THEME_TEXT);
    }
    for (int i = 0; i < d->nbtn; i++)
        ui_button_paint(&d->btn[i], fb, c, i == d->focus && wm_window_is_active(w) ? THEME_BTN_DEFAULT | THEME_BTN_FOCUSED : 0);
}

static bool dlg_event(wm_window *w, const plat_event *ev, void *user) {
    dlg *d = user;
    if (ev->type == PLAT_EV_KEY_DOWN) {
        switch (ev->keysym) {
        case KSYM_RETURN: case KSYM_KP_ENTER: finish(d, d->btn_id[d->focus]); return true;
        case KSYM_ESCAPE: finish(d, d->nbtn > 1 || d->edit ? UI_ID_CANCEL : UI_ID_OK); return true;
        case KSYM_TAB: case KSYM_RIGHT:
            if (!d->edit || ev->keysym == KSYM_TAB) {
                d->focus = (d->focus + 1) % d->nbtn;
                wm_window_invalidate(w, NULL);
                return true;
            }
            break;
        case KSYM_LEFT:
            if (!d->edit) {
                d->focus = (d->focus + d->nbtn - 1) % d->nbtn;
                wm_window_invalidate(w, NULL);
                return true;
            }
            break;
        default:
            break;
        }
        if (!d->edit && !(ev->mods & (PLAT_MOD_CTRL | PLAT_MOD_ALT))) {
            /* Y / N answer a Yes/No/Cancel question */
            for (int i = 0; i < d->nbtn; i++)
                if (d->btn[i].label[0] == (char)(ev->keysym & 0xFF) - 32) {
                    finish(d, d->btn_id[i]);
                    return true;
                }
        }
    }
    if (d->edit && ui_textedit_event(d->edit, ev)) {
        wm_window_invalidate(w, NULL);
        return true;
    }
    for (int i = 0; i < d->nbtn; i++)
        if (ui_button_event(&d->btn[i], w, ev)) {
            finish(d, d->btn_id[i]);
            return true;
        }
    return true;
}

static bool dlg_close(wm_window *w, void *user) {
    (void)w;
    dlg *d = user;
    /* the caption's close button = Cancel (OK for a plain message) */
    if (!d->finished) {
        finish(d, d->nbtn > 1 || d->edit ? UI_ID_CANCEL : UI_ID_OK);
        return false; /* finish destroyed it already */
    }
    return true;
}

static void dlg_destroy(wm_window *w, void *user) {
    (void)w;
    dlg *d = user;
    ui_textedit_destroy(d->edit);
    free(d);
}

void ui_dialog_abandon(wm_window *dlgw) {
    if (!dlgw) return;
    dlg *d = wm_window_user(dlgw);
    d->finished = true;
    wm_window_destroy(dlgw);
}

static wm_window *open_dialog(wm *m, wm_window *owner, const char *title, dlg *d, int cw, int ch) {
    int fw = cw + 2 * 3, fh = ch + 2 * 3 + THEME_CAPTION_H + 1;
    gfx_rect area = owner ? wm_window_rect(owner) : wm_work_area(m);
    gfx_rect wa = wm_work_area(m);
    gfx_rect r = {area.x + (area.w - fw) / 2, area.y + (area.h - fh) / 2, fw, fh};
    r.x = K_CLAMP(r.x, 0, K_MAX(0, wa.w - fw));
    r.y = K_CLAMP(r.y, 0, K_MAX(0, wa.h - fh));
    wm_window_desc desc = {.title = title, .rect = r, .style = WM_STYLE_DIALOG | WM_STYLE_NO_TASKBAR,
                           .paint = dlg_paint, .event = dlg_event, .close = dlg_close,
                           .destroy = dlg_destroy, .user = d};
    d->w = wm_window_create(m, &desc);
    return d->w;
}

static void place_buttons(dlg *d, int cw, int y) {
    int total = d->nbtn * THEME_BUTTON_W + (d->nbtn - 1) * 6;
    int x = (cw - total) / 2;
    for (int i = 0; i < d->nbtn; i++) {
        d->btn[i].r = (gfx_rect){x, y, THEME_BUTTON_W, THEME_BUTTON_H};
        x += THEME_BUTTON_W + 6;
    }
}

wm_window *ui_msgbox(wm *m, wm_window *owner, const char *title, const char *text, ui_mb_kind kind,
                     void (*done)(int result, void *ud), void *ud) {
    dlg *d = K_NEW(dlg);
    snprintf(d->text, sizeof d->text, "%s", text);
    d->done_mb = done;
    d->ud = ud;
    if (kind == UI_MB_YES_NO_CANCEL) {
        static const char *L[] = {"Yes", "No", "Cancel"};
        static const int I[] = {UI_ID_YES, UI_ID_NO, UI_ID_CANCEL};
        d->nbtn = 3;
        for (int i = 0; i < 3; i++) d->btn[i].label = L[i], d->btn_id[i] = I[i];
    } else if (kind == UI_MB_ALLOW_DENY) {
        d->nbtn = 2;
        d->btn[0].label = "Allow", d->btn_id[0] = UI_ID_ALLOW;
        d->btn[1].label = "Deny", d->btn_id[1] = UI_ID_DENY;
        d->focus = 1; /* Enter denies: only a deliberate choice grants */
    } else {
        d->nbtn = 1;
        d->btn[0].label = "OK";
        d->btn_id[0] = UI_ID_OK;
    }
    int cw = K_MAX(300, K_MIN(kind == UI_MB_ALLOW_DENY ? 460 : 420, gfx_text_width(font(), text) + 40));
    /* height: wrapped text lines */
    int lines = gfx_text_width(font(), text) / (cw - 32) + 1;
    for (const char *p = text; *p; p++) if (*p == '\n') lines++;
    int ch = 16 + lines * GFX_FONT_HEIGHT + 16 + THEME_BUTTON_H + 12;
    place_buttons(d, cw, ch - THEME_BUTTON_H - 12);
    return open_dialog(m, owner, title, d, cw, ch);
}

wm_window *ui_inputbox(wm *m, wm_window *owner, const char *title, const char *prompt,
                       const char *initial, void (*done)(const char *text, void *ud), void *ud) {
    dlg *d = K_NEW(dlg);
    snprintf(d->text, sizeof d->text, "%s", prompt);
    d->done_in = done;
    d->ud = ud;
    d->nbtn = 2;
    d->btn[0].label = "OK", d->btn_id[0] = UI_ID_OK;
    d->btn[1].label = "Cancel", d->btn_id[1] = UI_ID_CANCEL;
    int cw = 360, ch = 100;
    d->edit = ui_textedit_create(false);
    ui_textedit_set_rect(d->edit, (gfx_rect){12, 30, cw - 24, 21});
    if (initial) {
        ui_textedit_set_text(d->edit, initial, strlen(initial));
        ui_textedit_select_all(d->edit);
    }
    place_buttons(d, cw, ch - THEME_BUTTON_H - 12);
    return open_dialog(m, owner, title, d, cw, ch);
}
