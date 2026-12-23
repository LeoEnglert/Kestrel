/* kestrel_sheet.h: Windows 2000 property sheets (KST-166) - a window with
 * tabs, the pages' controls, and OK / Cancel / Apply.
 *
 *   ks_sheet s;
 *   ks_open(&s, "Mouse Properties", 404, 420, "Buttons\nMotion");
 *   ks_on(&s, 0); ks_add(&s, UI_CHECK, 0, 0, 200, 20, "&Swap", ID_SWAP);
 *   ks_on(&s, 1); ...
 *   ks_show(&s, 0);
 *   for (;;) { ui_event2 ev; ui_next(&ev, -1);
 *       switch (ks_event(&s, &ev)) {
 *       case KS_APPLY: apply(); break;           // Apply: stays open
 *       case KS_OK: apply(); return 0;           // OK: apply and close
 *       case KS_CANCEL: return 0;
 *       case KS_NONE: if (ev.type == UI_EV_COMMAND) { ...; ks_changed(&s); }
 *       } }
 *
 * Page coordinates start inside the tab's page (7 px margins).
 */
#ifndef KESTREL_SHEET_H
#define KESTREL_SHEET_H

#include <kestrel.h>
#include <icons.h>
#include <ui.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { KS_ID_TABS = 9001, KS_ID_OK, KS_ID_CANCEL, KS_ID_APPLY }; /* control ids */
enum { KS_NONE = 0, KS_PAGE, KS_APPLIED_OK, KS_OK, KS_CANCEL, KS_APPLY };
#define KS_MAX_PAGES 10
#define KS_MAX_IDS 80
#define KS_X 17 /* page origin in the window */
#define KS_Y 37

typedef struct {
    int win, w, h, page, on, npages, dirty, has_apply;
    int ids[KS_MAX_PAGES][KS_MAX_IDS], nids[KS_MAX_PAGES];
} ks_sheet;

/* a system colour of the user's scheme ("face", "window", "selection", ...) */
static inline int ks_color(const char *name, int def) {
    char s[1024];
    if (k_setting_get("scheme", s, sizeof s) < 0) return def;
    size_t n = strlen(name);
    for (char *p = s; (p = strstr(p, name)); p += n)
        if ((p == s || p[-1] == ' ' || p[-1] == ';') && p[n] == '=') return (int)strtol(p + n + 1, NULL, 16);
    return def;
}
/* The colour of dialog faces in the user's colour scheme (0xD4D0C8 by default). */
static inline int ks_face(void) { return ks_color("face", 0xD4D0C8); }

/* the controls' page: ks_add puts them there */
static inline void ks_on(ks_sheet *s, int page) { s->on = page; }

/* Adds a control (UI_BUTTON, UI_CHECK, ...) to the current page (ks_on); x, y are relative to the page area. Controls of other pages start hidden. 0 or -errno. */
static inline int ks_add(ks_sheet *s, int kind, int x, int y, int w, int h, const char *text, int id) {
    int rc = ui_control(s->win, kind, KS_X + x, KS_Y + y, w, h, text, id);
    if (rc == 0 && s->on >= 0 && s->nids[s->on] < KS_MAX_IDS) {
        s->ids[s->on][s->nids[s->on]++] = id;
        if (s->on != s->page) ui_show(s->win, id, 0);
    }
    return rc;
}

/* a 32x32 icon on the page (a canvas id) */
static inline void ks_icon(ks_sheet *s, int x, int y, int icon, int id) {
    ks_add(s, UI_CANVAS, x, y, 32, 32, "", id);
    ui_fill(s->win, id, 0, 0, 32, 32, ks_face());
    ki_put(s->win, id, icon, 0, 0, 32);
}

/* tabs: "General\nAdvanced"; apply: 0 for OK / Cancel only (a page that
 * changes things at once), else OK / Cancel / Apply */
static inline int ks_open_ex(ks_sheet *s, const char *title, int w, int h, const char *tabs, int apply) {
    memset(s, 0, sizeof *s);
    s->w = w, s->h = h, s->has_apply = apply;
    s->win = ui_window(title, w, h, UI_CLIENT_SIZE);
    if (s->win < 0) return s->win;
    s->npages = 1;
    for (const char *p = tabs; *p; p++) s->npages += *p == '\n' && p[1];
    ui_control(s->win, UI_TABS, 7, 7, w - 14, h - 50, tabs, KS_ID_TABS);
    int bx = w - 7 - (apply ? 3 : 2) * 81 + 6;
    ui_control(s->win, UI_BUTTON, bx, h - 32, 75, 23, "OK", KS_ID_OK);
    ui_control(s->win, UI_BUTTON, bx + 81, h - 32, 75, 23, "Cancel", KS_ID_CANCEL);
    if (apply) {
        ui_control(s->win, UI_BUTTON, bx + 162, h - 32, 75, 23, "&Apply", KS_ID_APPLY);
        ui_enable(s->win, KS_ID_APPLY, 0);
    }
    ui_set_value(s->win, KS_ID_OK, 1); /* Enter = OK */
    return s->win;
}
/* Opens a property sheet window: title, size w x h, tabs "General\nAdvanced" (one page per line), with OK, Cancel and Apply. Returns the window. */
static inline int ks_open(ks_sheet *s, const char *title, int w, int h, const char *tabs) {
    return ks_open_ex(s, title, w, h, tabs, 1);
}

/* Shows page `page` (0 = first tab) and hides the controls of the others. */
static inline void ks_show(ks_sheet *s, int page) {
    if (page < 0 || page >= s->npages) return;
    for (int p = 0; p < s->npages; p++)
        for (int i = 0; i < s->nids[p]; i++) ui_show(s->win, s->ids[p][i], p == page);
    s->page = page;
    ui_set_value(s->win, KS_ID_TABS, page);
}

/* something on a page changed: Apply becomes available */
static inline void ks_changed(ks_sheet *s) {
    if (!s->dirty && s->has_apply) ui_enable(s->win, KS_ID_APPLY, 1);
    s->dirty = 1;
}
/* The changes were saved: Apply is greyed out again until the next ks_changed. */
static inline void ks_applied(ks_sheet *s) {
    s->dirty = 0;
    if (s->has_apply) ui_enable(s->win, KS_ID_APPLY, 0);
}

/* Handles an event of the sheet: KS_OK, KS_CANCEL (also the close box), KS_APPLY (only with changes), KS_PAGE (tab switched), or KS_NONE for anything else (handle it yourself). */
static inline int ks_event(ks_sheet *s, const ui_event2 *ev) {
    if (ev->win != s->win) return KS_NONE;
    if (ev->type == UI_EV_CLOSE) return KS_CANCEL;
    if (ev->type != UI_EV_COMMAND) return KS_NONE;
    switch (ev->id) {
    case KS_ID_TABS: ks_show(s, ev->x); return KS_PAGE;
    case KS_ID_OK: return KS_OK;
    case KS_ID_CANCEL: return KS_CANCEL;
    case KS_ID_APPLY: return s->dirty ? KS_APPLY : KS_PAGE;
    }
    return KS_NONE;
}

/* "settings" failed: a message in the Windows manner */
static inline void ks_error(int win, const char *title, const char *what, int rc) {
    char m[300];
    if (rc == -1) snprintf(m, sizeof m, "%s\n\nOnly an administrator can change this.", what);
    else snprintf(m, sizeof m, "%s\n\n%s", what, strerror(-rc));
    ui_msgbox(win, title, m, UI_MB_OK);
}

/* the start of a value in "key=value\n" lines */
static inline const char *ks_info(const char *info, const char *key, char *out, int n) {
    size_t kl = strlen(key);
    out[0] = 0;
    for (const char *l = info; *l;) {
        if (!strncmp(l, key, kl) && l[kl] == '=') {
            snprintf(out, (size_t)n, "%.*s", (int)strcspn(l + kl + 1, "\n"), l + kl + 1);
            break;
        }
        l += strcspn(l, "\n");
        if (*l) l++;
    }
    return out;
}

/* am I an administrator? */
static inline int ks_admin(void) {
    char me[64];
    return k_whoami(me, sizeof me) == 1;
}

/* ~/.settings: a user's choices for programs ("key=value" lines) */
static inline void ks_user_file(char *out, int n) {
    char home[1024];
    k_getcwd(home, sizeof home);
    char me[64];
    k_whoami(me, sizeof me);
    snprintf(out, (size_t)n, "/users/%s/.settings", me);
    (void)home;
}

/* A value of the user's ~/.settings ("key=value" lines) into out (n bytes); def when it is not there. 1 if found, 0 if not. */
static inline int ks_get(const char *key, char *out, int n, const char *def) {
    char path[1100], line[512];
    ks_user_file(path, sizeof path);
    snprintf(out, (size_t)n, "%s", def);
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    size_t kl = strlen(key);
    int found = 0;
    while (fgets(line, sizeof line, f))
        if (!strncmp(line, key, kl) && line[kl] == '=') {
            line[strcspn(line, "\n")] = 0;
            snprintf(out, (size_t)n, "%s", line + kl + 1);
            found = 1;
        }
    fclose(f);
    return found;
}

/* Saves key=value in the user's ~/.settings (replaced if present; written to a new file and renamed). 0 or -1. */
static inline int ks_set(const char *key, const char *value) {
    char path[1100], tmp[1200], line[512];
    ks_user_file(path, sizeof path);
    snprintf(tmp, sizeof tmp, "%s.new", path);
    FILE *in = fopen(path, "r"), *out = fopen(tmp, "w");
    if (!out) { if (in) fclose(in); return -1; }
    size_t kl = strlen(key);
    if (in) {
        while (fgets(line, sizeof line, in))
            if (!(!strncmp(line, key, kl) && line[kl] == '=')) fputs(line, out);
        fclose(in);
    }
    fprintf(out, "%s=%s\n", key, value);
    fclose(out);
    return k_rename(tmp, path);
}

#endif
