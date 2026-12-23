#include "ktest.h"
#include "ui/dialog.h"
#include "ui/menu.h"
#include "ui/textedit.h"
#include "wm/wm.h"
#include "gfx/font.h"

#include <stdio.h>

#include <string.h>

/* ---- edit control ------------------------------------------------------------ */
static void key(ui_textedit *t, u32 ksym, u32 mods) {
    plat_event ev = {.type = PLAT_EV_KEY_DOWN, .keysym = ksym, .mods = mods};
    ui_textedit_event(t, &ev);
}

static void type(ui_textedit *t, const char *s) {
    plat_event ev = {.type = PLAT_EV_TEXT};
    snprintf(ev.text, sizeof ev.text, "%s", s);
    ui_textedit_event(t, &ev);
}

static const char *text(ui_textedit *t) { return ui_textedit_text(t, NULL); }

KTEST(typing_and_utf8_backspace) {
    ui_textedit *t = ui_textedit_create(true);
    ui_textedit_set_rect(t, (gfx_rect){0, 0, 300, 200});
    type(t, "G"), type(t, "r"), type(t, "ü"), type(t, "ß");
    KCHECK_STR(text(t), "Grüß");
    key(t, KSYM_BACKSPACE, 0);
    KCHECK_STR(text(t), "Grü");
    key(t, KSYM_LEFT, 0);
    key(t, KSYM_BACKSPACE, 0);
    KCHECK_STR(text(t), "Gü"); /* the 'r' before the caret */
    key(t, KSYM_DELETE, 0);
    KCHECK_STR(text(t), "G");
    KCHECK(ui_textedit_modified(t));
    ui_textedit_destroy(t);
}

KTEST(lines_and_vertical_movement) {
    ui_textedit *t = ui_textedit_create(true);
    ui_textedit_set_rect(t, (gfx_rect){0, 0, 300, 200});
    ui_textedit_set_text(t, "abcdef\nxy\r\nlong line", 19);
    KCHECK_EQ(ui_textedit_line_count(t), 3);
    KCHECK(!ui_textedit_modified(t));
    key(t, KSYM_END, 0);                      /* end of "abcdef" */
    key(t, KSYM_DOWN, 0);                     /* "xy\r": short line, caret at its end */
    int l, c;
    ui_textedit_caret_line_col(t, &l, &c);
    KCHECK_EQ(l, 1);
    key(t, KSYM_DOWN, 0);                     /* remembers the wider column */
    ui_textedit_caret_line_col(t, &l, &c);
    KCHECK_EQ(l, 2);
    KCHECK(c >= 5);
    key(t, KSYM_HOME, PLAT_MOD_CTRL);
    KCHECK_EQ(ui_textedit_caret(t), 0u);
    key(t, KSYM_END, PLAT_MOD_CTRL);
    KCHECK_EQ(ui_textedit_caret(t), 19u);
    key(t, KSYM_RETURN, 0);
    KCHECK_EQ(ui_textedit_line_count(t), 4);
    ui_textedit_destroy(t);
}

KTEST(selection_clipboard_and_undo) {
    ui_textedit *t = ui_textedit_create(true);
    ui_textedit_set_rect(t, (gfx_rect){0, 0, 300, 200});
    ui_textedit_set_text(t, "hello world", 11);
    key(t, KSYM_RIGHT, PLAT_MOD_SHIFT);
    key(t, KSYM_RIGHT, PLAT_MOD_SHIFT);
    usize a, b;
    ui_textedit_selection(t, &a, &b);
    KCHECK_EQ(a, 0u);
    KCHECK_EQ(b, 2u);
    key(t, 'x', PLAT_MOD_CTRL);               /* cut "he" */
    KCHECK_STR(text(t), "llo world");
    usize n;
    KCHECK_STR(ui_clipboard_get(&n), "he");
    key(t, KSYM_END, 0);
    key(t, 'v', PLAT_MOD_CTRL);               /* paste at the end */
    KCHECK_STR(text(t), "llo worldhe");
    key(t, 'z', PLAT_MOD_CTRL);               /* undo the paste */
    KCHECK_STR(text(t), "llo world");
    key(t, 'z', PLAT_MOD_CTRL);               /* undo again = redo */
    KCHECK_STR(text(t), "llo worldhe");
    key(t, 'a', PLAT_MOD_CTRL);
    type(t, "X");                             /* typing replaces the selection */
    KCHECK_STR(text(t), "X");
    type(t, "Y"), type(t, "Z");
    key(t, 'z', PLAT_MOD_CTRL);               /* a typing run undoes at once */
    KCHECK_STR(text(t), "llo worldhe");
    /* AltGr+Q (@) arrives as text with Ctrl+Alt reported as AltGr: it types */
    plat_event ev = {.type = PLAT_EV_TEXT, .mods = PLAT_MOD_ALTGR | PLAT_MOD_CTRL};
    snprintf(ev.text, sizeof ev.text, "@");
    ui_textedit_event(t, &ev);
    KCHECK(strchr(text(t), '@') != NULL);
    ui_textedit_destroy(t);
}

KTEST(single_line_field) {
    ui_textedit *t = ui_textedit_create(false);
    ui_textedit_set_rect(t, (gfx_rect){0, 0, 100, 21});
    ui_textedit_set_text(t, "a\nb", 3);
    KCHECK_STR(text(t), "a b");
    ui_textedit_insert(t, "c\nd", 3);         /* paste: stops at the line break */
    KCHECK_EQ(ui_textedit_line_count(t), 1);
    plat_event ev = {.type = PLAT_EV_KEY_DOWN, .keysym = KSYM_RETURN};
    KCHECK(!ui_textedit_event(t, &ev));      /* Enter is for the dialog */
    /* long text scrolls; painting works into a framebuffer */
    for (int i = 0; i < 100; i++) type(t, "w");
    gfx_fb *fb = gfx_fb_create(200, 50);
    ui_textedit_paint(t, fb, 10, 10, true);
    gfx_fb_destroy(fb);
    ui_textedit_destroy(t);
}

KTEST(mouse_places_caret) {
    ui_textedit *t = ui_textedit_create(true);
    ui_textedit_set_rect(t, (gfx_rect){0, 0, 300, 200});
    ui_textedit_set_text(t, "first\nsecond", 12);
    plat_event down = {.type = PLAT_EV_MOUSE_DOWN, .button = PLAT_BTN_LEFT, .x = 250, .y = 4 + GFX_FONT_HEIGHT + 3};
    ui_textedit_event(t, &down);
    KCHECK_EQ(ui_textedit_caret(t), 12u);    /* right of the 2nd line: its end */
    plat_event drag = {.type = PLAT_EV_MOUSE_MOVE, .x = 0, .y = 5};
    ui_textedit_event(t, &drag);
    usize a, b;
    ui_textedit_selection(t, &a, &b);
    KCHECK_EQ(a, 0u);
    KCHECK_EQ(b, 12u);
    ui_textedit_destroy(t);
}

/* ---- menus and popups -------------------------------------------------------------- */
static int g_cmd;
static void on_cmd(int id, void *ud) { (void)ud; g_cmd = id; }
static bool on_enabled(int id, void *ud) { (void)ud; return id != 3; }

static const ui_menu_item ITEMS[] = {{"&Open", 1, "Ctrl+O"}, {NULL, 0, NULL}, {"&Save", 2, NULL}, {"&Gone", 3, NULL}};
static const ui_menu MENUS[] = {{"&File", ITEMS, 4}, {"&Edit", ITEMS, 1}};

typedef struct { ui_menubar *mb; } win_state;

static bool win_event(wm_window *w, const plat_event *ev, void *user) {
    (void)w;
    return ui_menubar_event(((win_state *)user)->mb, ev);
}

static void send(wm *m, plat_event_type t, int x, int y) {
    plat_event ev = {.type = t, .x = x, .y = y, .button = PLAT_BTN_LEFT};
    wm_handle_event(m, &ev);
}

static void click(wm *m, int x, int y) {
    send(m, PLAT_EV_MOUSE_MOVE, x, y);
    send(m, PLAT_EV_MOUSE_DOWN, x, y);
    send(m, PLAT_EV_MOUSE_UP, x, y);
}

static void center(gfx_rect r, int *x, int *y) { *x = r.x + r.w / 2, *y = r.y + r.h / 2; }

KTEST(menubar_opens_runs_and_closes) {
    wm *m = wm_create(800, 600);
    win_state st;
    wm_window *w = wm_window_create(m, &(wm_window_desc){.title = "T", .rect = {100, 100, 400, 300},
                                                          .style = WM_STYLE_MAIN, .event = win_event, .user = &st});
    st.mb = ui_menubar_create(w, MENUS, 2, on_cmd, on_enabled, NULL);
    gfx_rect c = wm_window_client_rect(w);
    gfx_rect t0 = ui_menubar_title_rect(st.mb, 0), t1 = ui_menubar_title_rect(st.mb, 1);
    click(m, c.x + t0.x + 5, c.y + 5);
    KCHECK(wm_popup_is_open(m));
    KCHECK_EQ(ui_menubar_open_index(st.mb), 0);
    /* sliding onto "Edit" switches menus */
    send(m, PLAT_EV_MOUSE_MOVE, c.x + t1.x + 5, c.y + 5);
    KCHECK_EQ(ui_menubar_open_index(st.mb), 1);
    send(m, PLAT_EV_MOUSE_MOVE, c.x + t0.x + 5, c.y + 5);
    KCHECK_EQ(ui_menubar_open_index(st.mb), 0);
    /* a disabled item does nothing, an enabled one runs and closes the menu */
    int x, y;
    center(ui_menubar_item_rect(st.mb, 3), &x, &y);
    g_cmd = 0;
    click(m, x, y);
    KCHECK_EQ(g_cmd, 0);
    KCHECK(wm_popup_is_open(m));
    center(ui_menubar_item_rect(st.mb, 2), &x, &y);
    click(m, x, y);
    KCHECK_EQ(g_cmd, 2);
    KCHECK(!wm_popup_is_open(m));
    KCHECK_EQ(ui_menubar_open_index(st.mb), -1);
    /* keyboard: Alt+F, Down, Enter */
    plat_event k = {.type = PLAT_EV_KEY_DOWN, .keysym = 'f', .mods = PLAT_MOD_ALT};
    wm_handle_event(m, &k);
    KCHECK_EQ(ui_menubar_open_index(st.mb), 0);
    k = (plat_event){.type = PLAT_EV_KEY_DOWN, .keysym = KSYM_DOWN};
    wm_handle_event(m, &k);                   /* Open -> Save (separator skipped) */
    k.keysym = KSYM_RETURN;
    wm_handle_event(m, &k);
    KCHECK_EQ(g_cmd, 2);
    /* Esc and a click outside close it */
    click(m, c.x + t0.x + 5, c.y + 5);
    k.keysym = KSYM_ESCAPE;
    wm_handle_event(m, &k);
    KCHECK(!wm_popup_is_open(m));
    KCHECK_EQ(ui_menubar_open_index(st.mb), -1);
    click(m, c.x + t0.x + 5, c.y + 5);
    g_cmd = 0;
    click(m, 700, 550);                       /* the desktop */
    KCHECK(!wm_popup_is_open(m));
    KCHECK_EQ(g_cmd, 0);
    /* destroying the owner closes its popup */
    click(m, c.x + t0.x + 5, c.y + 5);
    KCHECK(wm_popup_is_open(m));
    ui_menubar_destroy(st.mb);
    KCHECK(!wm_popup_is_open(m));
    wm_window_destroy(w);
    gfx_fb *fb = gfx_fb_create(800, 600);
    wm_render(m, fb, NULL);
    gfx_fb_destroy(fb);
    wm_destroy(m);
}

static int g_res = -99;
static char g_in[64];
static void mb_done(int r, void *ud) { (void)ud; g_res = r; }
static void in_done(const char *s, void *ud) { (void)ud; snprintf(g_in, sizeof g_in, "%s", s ? s : "(cancel)"); }

KTEST(dialogs_report_once) {
    wm *m = wm_create(800, 600);
    wm_window *d = ui_msgbox(m, NULL, "Q", "Save?", UI_MB_YES_NO_CANCEL, mb_done, NULL);
    KCHECK(d != NULL);
    plat_event k = {.type = PLAT_EV_KEY_DOWN, .keysym = KSYM_TAB};
    wm_handle_event(m, &k);                    /* focus "No" */
    k.keysym = KSYM_RETURN;
    wm_handle_event(m, &k);
    KCHECK_EQ(g_res, UI_ID_NO);
    KCHECK_EQ(wm_window_count(m), 0);
    ui_inputbox(m, NULL, "Open", "Name:", "old", in_done, NULL);
    plat_event t = {.type = PLAT_EV_TEXT};
    snprintf(t.text, sizeof t.text, "new.txt");  /* replaces the selected initial text */
    wm_handle_event(m, &t);
    k.keysym = KSYM_RETURN;
    wm_handle_event(m, &k);
    KCHECK_STR(g_in, "new.txt");
    d = ui_inputbox(m, NULL, "Open", "Name:", "", in_done, NULL);
    wm_window_close(d);                          /* the caption's X = Cancel */
    KCHECK_STR(g_in, "(cancel)");
    g_res = -99;
    d = ui_msgbox(m, NULL, "Q", "x", UI_MB_OK, mb_done, NULL);
    ui_dialog_abandon(d);                        /* no callback */
    KCHECK_EQ(g_res, -99);
    wm_destroy(m);
}

/* KST-156: the file dialog: Enter on a folder's name goes into it, a typed
 * name is joined to the folder, an existing file asks before replacing,
 * Backspace in the list goes up, the filter hides other files. */
static char g_fd[256];
static void fd_done(const char *p, void *ud) { (void)ud; snprintf(g_fd, sizeof g_fd, "%s", p ? p : "(cancel)"); }
static long long fd_list(void *ud, const char *dir, char **out) {
    (void)ud;
    if (!strcmp(dir, "/home")) *out = k_xstrdup("d src\nf a.c\nf notes.txt\n");
    else if (!strcmp(dir, "/home/src")) *out = k_xstrdup("f main.c\n");
    else *out = k_xstrdup("d home\n");
    return (long long)strlen(*out);
}
static void wkey(wm *m, u32 ks) {
    plat_event k = {.type = PLAT_EV_KEY_DOWN, .keysym = ks};
    wm_handle_event(m, &k);
}
static void wtext(wm *m, const char *s) {
    plat_event t = {.type = PLAT_EV_TEXT};
    snprintf(t.text, sizeof t.text, "%s", s);
    wm_handle_event(m, &t);
}

KTEST(file_dialog_picks_paths) {
    wm *m = wm_create(800, 600);
    ui_filedlg(m, NULL, UI_FD_SAVE, "Save As", "/home", "x.c", "*.c", fd_list, fd_done, NULL);
    wtext(m, "src");                     /* replaces the selected name */
    wkey(m, KSYM_RETURN);                /* into the folder */
    wtext(m, "new.c");
    wkey(m, KSYM_RETURN);
    KCHECK_STR(g_fd, "/home/src/new.c");
    KCHECK_EQ(wm_window_count(m), 0);
    /* an existing file: Yes replaces it */
    ui_filedlg(m, NULL, UI_FD_SAVE, "Save As", "/home", "a.c", "*.c", fd_list, fd_done, NULL);
    snprintf(g_fd, sizeof g_fd, "-");
    wkey(m, KSYM_RETURN);
    KCHECK_STR(g_fd, "-");              /* the question is open */
    wkey(m, KSYM_RETURN);                /* Yes */
    KCHECK_STR(g_fd, "/home/a.c");
    /* open: Tab to the list, Backspace goes up, Escape cancels */
    ui_filedlg(m, NULL, UI_FD_OPEN, "Open", "/home/src", "", NULL, fd_list, fd_done, NULL);
    wkey(m, KSYM_TAB);
    wkey(m, KSYM_BACKSPACE);
    wkey(m, KSYM_TAB);
    wtext(m, "a");                       /* the filter adds .c? no filter: not found */
    wkey(m, KSYM_RETURN);
    wkey(m, KSYM_RETURN);                /* OK on "not found" */
    wtext(m, ".c");
    wkey(m, KSYM_RETURN);
    KCHECK_STR(g_fd, "/home/a.c");
    wm_window *d = ui_filedlg(m, NULL, UI_FD_FOLDER, "Folder", "/home", "", NULL, fd_list, fd_done, NULL);
    gfx_fb *fb = gfx_fb_create(800, 600);
    wm_render(m, fb, NULL);
    gfx_fb_destroy(fb);
    wkey(m, KSYM_RETURN);                /* the folder shown */
    KCHECK_STR(g_fd, "/home");
    d = ui_filedlg(m, NULL, UI_FD_OPEN, "Open", "/", "", NULL, fd_list, fd_done, NULL);
    ui_filedlg_abandon(d);
    KCHECK_EQ(wm_window_count(m), 0);
    wm_destroy(m);
}

/* KST-31: code mode: Enter keeps the indentation (one level more after {),
 * Tab inserts spaces to the next multiple of 4, go to line lands on the
 * line's first character; colours and line numbers paint without trouble. */
static void type_each(ui_textedit *t, const char *s) {
    for (; *s; s++) {
        char one[2] = { *s, 0 };
        type(t, one);
    }
}

KTEST(textedit_code_mode)
{
    ui_textedit *t = ui_textedit_create(true);
    ui_textedit_set_rect(t, (gfx_rect){0, 0, 400, 200});
    ui_textedit_set_code(t, true);
    type_each(t, "int main(void) {");
    key(t, KSYM_RETURN, 0);
    type_each(t, "return 0;");
    key(t, KSYM_RETURN, 0);
    type(t, "x");
    KCHECK_STR(text(t), "int main(void) {\n    return 0;\n    x");
    key(t, KSYM_HOME, 0);
    key(t, KSYM_RIGHT, 0);
    key(t, KSYM_TAB, 0); /* column 1 -> 4: three spaces */
    KCHECK_STR(text(t), "int main(void) {\n    return 0;\n       x");
    const char *src = "/* a\n b */ int x = 1;\n  \"s\" // c\n";
    ui_textedit_set_text(t, src, strlen(src));
    ui_textedit_goto_line(t, 3);
    int line, col;
    ui_textedit_caret_line_col(t, &line, &col);
    KCHECK_EQ(line, 2);
    KCHECK_EQ(col, 2);
    gfx_fb *fb = gfx_fb_create(400, 200);
    ui_textedit_paint(t, fb, 0, 0, true);
    gfx_fb_destroy(fb);
    ui_textedit_destroy(t);
}

KTEST_MAIN()
