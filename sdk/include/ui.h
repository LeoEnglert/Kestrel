/* ui.h: windows for Kestrel programs (permission "ui").
 *
 * The system draws the window, its menu bar and its controls in the
 * Windows 2000 look and handles typing, focus (Tab), selection and the
 * clipboard; the program places controls and reacts to events:
 *
 *     #include <ui.h>
 *     enum { NAME = 1, OK = 2 };
 *     int win = ui_window("Hallo", 300, 120, UI_CLIENT_SIZE);
 *     ui_set_icon(win, "notes");                   (any of Kestrel's icons)
 *     ui_label(win, 0, 10, 10, 200, 16, "Your name:");
 *     ui_field(win, NAME, 10, 30, 200, 22, "");
 *     ui_button(win, OK, 220, 30, 75, 23, "OK");
 *     ui_event2 ev;
 *     while (ui_next(&ev, -1) > 0) {
 *         if (ev.type == UI_EV_CLOSE) break;
 *         if (ui_clicked(&ev, OK)) { char name[100]; ui_get_text(win, NAME, name, sizeof name); ... }
 *     }
 *
 * A field only for showing text (selectable, copyable, not editable):
 * ui_readonly(win, id, 1). The window's icon: ui_set_icon(win, "name") or
 * your own 16x16 picture with ui_set_icon_pixels; by default a window shows
 * the icon named like its program, else Kestrel's logo.
 *
 * Coordinates are pixels in the window's client area (below the menu bar).
 * Colours are 0xRRGGBB. Examples: /system/sdk/examples. The runtime side is
 * runtime/ui/kapi_ui.c. Works with Kestrel's own SDK and with cc (wcc). */
#ifndef KESTREL_UI_H
#define KESTREL_UI_H

#ifndef K_IMPORT
#ifdef __kestrel_native__ /* kestrel-cc: a runtime call through the slot table (tools/kcc) */
#define K_IMPORT(mod, fn) __asm__("__kimp_" mod "__" fn)
#else
#define K_IMPORT(mod, fn) __attribute__((import_module(mod), import_name(fn)))
#endif
#endif

/* Standard Edit commands (done and enabled by the system) */
#define UI_CMD_UNDO 0xE001
#define UI_CMD_CUT 0xE002
#define UI_CMD_COPY 0xE003
#define UI_CMD_PASTE 0xE004
#define UI_CMD_DELETE 0xE005
#define UI_CMD_SELECT_ALL 0xE006

/* event types */
enum {
    UI_EV_COMMAND = 1,    /* menu item, button, check, radio, list (x = value; list y = 1: double click/Enter),
                             field (y = 1: Enter) */
    UI_EV_CLOSE = 2,      /* the user wants to close window `win` (call ui_close) */
    UI_EV_MOUSE_DOWN = 3, /* canvas: x, y, extra = button (1 left, 2 middle, 3 right) */
    UI_EV_MOUSE_UP = 4,
    UI_EV_MOUSE_MOVE = 5, /* canvas: x, y, extra = 1 while a button is held */
    UI_EV_KEY = 6,        /* canvas with focus: x = key (UI_KEY_* or the lower-case letter), y = modifiers,
                             extra = 1 when the key repeats because it is held */
    UI_EV_CHAR = 7,       /* canvas with focus: x = the typed character (Unicode) */
    UI_EV_RESIZE = 8,     /* the window's size: x, y = width, height below the menu bar (also once at the start) */
    UI_EV_WHEEL = 9,      /* canvas: x, y, extra = wheel steps (> 0: away from you, scroll up) */
    UI_EV_KEY_UP = 10,    /* canvas with focus: the key x was let go (as UI_EV_KEY) */
};
enum { UI_OK = 1, UI_CANCEL, UI_YES, UI_NO };
enum { UI_MB_OK = 0, UI_MB_YES_NO_CANCEL = 1 };
enum { UI_CLIENT_SIZE = 1,  /* ui_window flags: w, h are the client area's size */
       UI_MAXIMIZED = 2,     /* start maximised */
       UI_DESKTOP = 4,       /* the desktop: covers the screen below all windows, no frame */
       UI_FULLSCREEN = 8 };  /* the whole screen, above the taskbar (screen savers) */
/* ui_set_value(win, button, 1): the default button (thick frame, Enter presses it) */
#define UI_PX_CLEAR 0x01000000u /* in ui_pixels: a transparent pixel */
enum { UI_ANCHOR_LEFT = 1, UI_ANCHOR_TOP = 2, UI_ANCHOR_RIGHT = 4, UI_ANCHOR_BOTTOM = 8 };

/* control kinds */
enum {
    UI_LABEL = 1,  /* text */
    UI_BUTTON = 2, /* push button: UI_EV_COMMAND when clicked */
    UI_FIELD = 3,  /* one line of text input */
    UI_CHECK = 4,  /* check box: value 0/1 */
    UI_RADIO = 5,  /* radio button; radios created one after another form a group */
    UI_LIST = 6,   /* list box: text = items, one per line; value = selected line (-1: none) */
    UI_CANVAS = 7, /* a picture the program draws (ui_fill, ui_line, ui_text_at, ui_pixels) */
    UI_TEXT = 8,   /* several lines of text input (Courier) */
    UI_CODE = 9,   /* UI_TEXT for C: colours, line numbers, Tab = spaces, auto-indent;
                    * value: the caret's line (set: go to that line) */
    UI_PASSWORD = 10, /* UI_FIELD that shows * for each character and cannot be copied */
    /* Windows 2000 controls (KST-177) */
    UI_GROUP = 11,    /* group box: an etched frame with the text as its title (create it before what it holds) */
    UI_TABS = 12,     /* tabs of a property sheet: text = names, one per line; value = the page shown;
                         UI_EV_COMMAND x = the page picked; the program shows/hides the page's controls.
                         Create it before the pages' controls; the page area starts 20 px below its top.
                         Ctrl+Tab / Ctrl+PgDn change pages. */
    UI_COMBO = 13,    /* drop-down list: text = items, value = selected item; UI_EV_COMMAND x = the new one;
                         ui_get_text gives the item's text. Height 21. */
    UI_SLIDER = 14,   /* track bar: text "MIN MAX [TICKS]", value; UI_EV_COMMAND x = the new value. Height 30. */
    UI_PROGRESS = 15, /* progress bar: value 0..100 */
    UI_TABLE = 16,    /* list with column headers: first line "Name:120\tGroup" (widths optional),
                         then one row per line, cells separated by \t; like UI_LIST otherwise */
};

/* keys in UI_EV_KEY */
enum {
    UI_KEY_BACKSPACE = 0xff08, UI_KEY_TAB = 0xff09, UI_KEY_ENTER = 0xff0d, UI_KEY_ESCAPE = 0xff1b,
    UI_KEY_HOME = 0xff50, UI_KEY_LEFT = 0xff51, UI_KEY_UP = 0xff52, UI_KEY_RIGHT = 0xff53, UI_KEY_DOWN = 0xff54,
    UI_KEY_PAGE_UP = 0xff55, UI_KEY_PAGE_DOWN = 0xff56, UI_KEY_END = 0xff57, UI_KEY_DELETE = 0xffff,
    UI_KEY_F1 = 0xffbe, UI_KEY_SPACE = 0x20,
};
enum { UI_MOD_SHIFT = 1, UI_MOD_CTRL = 2, UI_MOD_ALT = 4 };
/* ui_set_value on a canvas: flags. UI_CANVAS_KEYS: it gets every key, Tab
 * too (a terminal); UI_CANVAS_MODS: mouse events carry the modifier keys in
 * extra >> 8 (UI_MOD_*), the button in extra & 0xFF. Setting it focuses it. */
enum { UI_CANVAS_KEYS = 1, UI_CANVAS_MODS = 2 };

typedef struct { int type, win, id; } ui_event;
typedef struct { int type, win, id, x, y, extra; } ui_event2;

/* ---- windows ---- */
/* Opens a window with this title, w x h pixels (UI_CLIENT_SIZE: the inside), flags UI_*. Returns its handle (win), < 0 on error. */
int ui_window(const char *title, int w, int h, int flags) K_IMPORT("kestrel.ui", "window");
/* Changes a window's title (also on its taskbar button). */
int ui_set_title(int win, const char *title) K_IMPORT("kestrel.ui", "set_title");
/* Closes the window win. */
int ui_close(int win) K_IMPORT("kestrel.ui", "close");
/* One line per entry: "&File" a menu, "  &Save\tCtrl+S\t3" an item (id 3), "  -" a line. */
int ui_menu(int win, const char *spec) K_IMPORT("kestrel.ui", "menu");
/* Enable or grey out a menu item or control. */
int ui_enable(int win, int id, int on) K_IMPORT("kestrel.ui", "enable");

/* ---- events ---- */
/* Next event, waiting up to timeout_ms (-1: forever, 0: just look).
 * 1: *ev filled; 0: nothing happened (use it for animations). */
int ui_next(ui_event2 *ev, int timeout_ms) K_IMPORT("kestrel.ui", "next");
int ui_wait(ui_event *ev, int timeout_ms) K_IMPORT("kestrel.ui", "wait"); /* older form: type, win, id */
/* A file handle that is readable while events wait (poll it in a main loop
 * that waits on descriptors, such as GLib's; then take the events with
 * ui_next(ev, 0)). Close it when done. A program on wasi-libc turns it
 * into a descriptor first: kestrel.wasi.adopt(handle). */
int ui_event_fd(void) K_IMPORT("kestrel.ui", "event_fd");

/* ---- controls ---- */
/* Creates a control of a kind (UI_BUTTON, UI_LABEL, UI_FIELD, ...) at x, y, w x h in window win; id is your number for it (events carry it). The short forms ui_button, ui_label, ... do the same. */
int ui_control(int win, int kind, int x, int y, int w, int h, const char *text, int id) K_IMPORT("kestrel.ui", "control");
/* Sets a control's text: a label's or button's caption, a field's contents, a list's items (one per line). */
int ui_set_text(int win, int id, const char *text) K_IMPORT("kestrel.ui", "set_text");
/* Copies the text (NUL-terminated, at most cap - 1 bytes); returns its full length. List: the selected item. */
int ui_get_text(int win, int id, char *buf, int cap) K_IMPORT("kestrel.ui", "get_text");
/* Sets a control's value: check box 0/1, the selected list item, a slider's or progress bar's position. */
int ui_set_value(int win, int id, int value) K_IMPORT("kestrel.ui", "set_value");
/* A control's value: check box 0/1, the selected list item (-1 none), a slider's position. */
int ui_get_value(int win, int id) K_IMPORT("kestrel.ui", "get_value");
/* Hide (on = 0) or show a control. */
int ui_show(int win, int id, int on) K_IMPORT("kestrel.ui", "show");
/* Give a control the keyboard; a field's text is selected, so typing
 * replaces it (Ctrl+L in a browser). */
int ui_focus(int win, int id) K_IMPORT("kestrel.ui", "focus");
/* Shut Down from the login screen (KST-238); -EPERM once someone is signed in. */
int ui_shutdown(void) K_IMPORT("kestrel.ui", "shutdown");
/* Move / resize a control (a canvas keeps its picture's top left). */
int ui_place(int win, int id, int x, int y, int w, int h) K_IMPORT("kestrel.ui", "place");
/* Keep the control's distance to these window edges when the window is
 * resized (UI_ANCHOR_*): LEFT|RIGHT stretches it, RIGHT alone moves it. */
int ui_anchor(int win, int id, int edges) K_IMPORT("kestrel.ui", "anchor");
/* A field / text control: bit 0 = modified (set: 0 or 1 sets it, -1 only
 * asks); UI_TS_LINE(s), UI_TS_COL(s): where the caret is (1-based). */
int ui_text_state(int win, int id, int set) K_IMPORT("kestrel.ui", "text_state");
#define UI_TS_MODIFIED(s) ((s) & 1)
#define UI_TS_GEN(s) (((s) >> 1) & 0x7F) /* changes when the text changes */
/* Code assistance in a UI_CODE control. UI_CODE_MARKS: "LINE COL LEN KIND
 * MESSAGE\n" lines (1-based, the column in bytes; KIND 0 error, 1 warning)
 * underline errors red, warnings green, and show the message under the
 * mouse; they follow edits. UI_CODE_WORDS: "NAME\tSIGNATURE\tDOC\n" lines,
 * sorted: the completion list while typing (Ctrl+Space shows it at once)
 * and the parameter hint after '('. UI_CODE_INSERT: text at the caret. */
enum { UI_CODE_MARKS = 1, UI_CODE_WORDS = 2, UI_CODE_INSERT = 3 };
/* Code-editor services for control id (a UI_EDIT): op UI_CODE_MARKS, UI_CODE_WORDS or UI_CODE_INSERT with text as described above. 0 or -errno. */
int ui_code(int win, int id, int op, const char *text) K_IMPORT("kestrel.ui", "code");
/* Text in the user's language (Regional Options; /system/lang tables, KST-56)
 * into out (cap bytes); returns its length. Window titles, menus, labels,
 * buttons and message boxes are translated by themselves: this is for text a
 * program draws on a canvas. Text the table does not have comes back as it is. */
int ui_tr(const char *text, char *out, int cap) K_IMPORT("kestrel.ui", "tr");
/* ui_tr for a short text, used at once (8 results are kept, then reused). */
static inline const char *ui_t(const char *text) {
    static char buf[8][256];
    static int next;
    char *o = buf[next++ & 7];
    return ui_tr(text, o, (int)sizeof buf[0]) < 0 ? text : o;
}
/* The clipboard (the one Ctrl+C / Ctrl+V use in every text field): put len
 * bytes of text on it. 0 or a negative error. */
int ui_clipboard_set(const char *text, int len) K_IMPORT("kestrel.ui", "clipboard_set");
/* Copy the clipboard's text into buf (at most cap bytes, no 0 added);
 * returns its whole length (call with cap 0 to learn it). */
int ui_clipboard_get(char *buf, int cap) K_IMPORT("kestrel.ui", "clipboard_get");
#define UI_TS_COL(s) (((s) >> 8) & 0xFFF)
#define UI_TS_LINE(s) ((unsigned)(s) >> 20)

/* ---- drawing on a canvas (0xRRGGBB) ---- */
/* Fills a rectangle of a canvas with a colour 0xRRGGBB. */
int ui_fill(int win, int id, int x, int y, int w, int h, int color) K_IMPORT("kestrel.ui", "fill");
/* Draws a line on a canvas from x0, y0 to x1, y1 in a colour 0xRRGGBB. */
int ui_line(int win, int id, int x0, int y0, int x1, int y1, int color) K_IMPORT("kestrel.ui", "line");
/* Text with its top-left corner at x, y; returns its width. */
int ui_text_at(int win, int id, int x, int y, const char *text, int color) K_IMPORT("kestrel.ui", "text_at");
/* The same in a font: UI_FONT_REGULAR, _BOLD or _MONO (fixed width). */
enum { UI_FONT_REGULAR = 0, UI_FONT_BOLD = 1, UI_FONT_MONO = 2 };
/* Text at x, y in a font (UI_FONT_REGULAR, UI_FONT_BOLD, UI_FONT_MONO) and colour 0xRRGGBB on canvas id; returns its width in pixels. */
int ui_text_font(int win, int id, int x, int y, const char *text, int color, int font) K_IMPORT("kestrel.ui", "text_font");
/* A font's line height (>> 16) and the width of "M" (& 0xFFFF). */
int ui_font_size(int font) K_IMPORT("kestrel.ui", "font_size");
/* w * h colours, row by row: the fast way to draw a whole picture. */
int ui_pixels(int win, int id, int x, int y, int w, int h, const unsigned *rgb) K_IMPORT("kestrel.ui", "pixels");

/* ---- a whole-window text editor (Notes) ---- */
/* Turns the whole window into a text editor (as Notes). */
int ui_edit(int win) K_IMPORT("kestrel.ui", "edit");
/* Sets the text of the window's editor. */
int ui_edit_set(int win, const char *text, int len) K_IMPORT("kestrel.ui", "edit_set");
int ui_edit_get(int win, char *buf, int cap) K_IMPORT("kestrel.ui", "edit_get"); /* full length */
int ui_edit_modified(int win, int set) K_IMPORT("kestrel.ui", "edit_modified"); /* set -1: query */

/* ---- dialogs ---- */
/* Open / Save As / Browse for Folder (Windows style): the chosen path into
 * out, returns its length; -1 cancelled. dir: where to start (NULL or
 * relative: the current folder), name: suggested file name, filter:
 * "*.c *.h" or NULL for all files. The dialog shows only what the program
 * may read. */
enum { UI_FILE_OPEN = 0, UI_FILE_SAVE = 1, UI_FILE_FOLDER = 2 };
/* Shows an Open, Save As or Browse for Folder dialog (mode UI_FILE_*): the chosen path into out (cap bytes); returns its length, -1 if cancelled. See above for dir, name, filter. */
int ui_file_dialog(int win, int mode, const char *title, const char *dir,
                                                     const char *name, const char *filter, char *out, int cap) K_IMPORT("kestrel.ui", "filedlg");
/* Shows a message box; kind UI_MB_OK or UI_MB_YES_NO_CANCEL. Returns the button: UI_OK, UI_YES, UI_NO, UI_CANCEL. */
int ui_msgbox(int win, const char *title, const char *text, int kind) K_IMPORT("kestrel.ui", "msgbox");
/* Length of the answer, -1 if cancelled. */
/* Asks for a line of text: title, prompt and initial text; the answer into out (cap bytes). Returns its length, -1 if cancelled. */
int ui_inputbox(int win, const char *title, const char *prompt,
                                                   const char *initial, char *out, int cap) K_IMPORT("kestrel.ui", "inputbox");

/* ---- window icons and read-only text (KST-191) ---- */
/* One of Kestrel's icons by name: "notes", "browser", "folder", "settings",
 * "computer", "terminal", "picture", "program", ... (kestrel_iconart.h). */
int ui_set_icon(int win, const char *name) K_IMPORT("kestrel.ui", "set_icon");
/* Your own icon: 16 * 16 colours 0xRRGGBB row by row (UI_PX_CLEAR: see-through). */
int ui_set_icon_pixels(int win, const unsigned *rgb) K_IMPORT("kestrel.ui", "set_icon_pixels");
/* A field or text the user can select and copy from but not change
 * (on: 1; 0 makes it editable again). The program still sets its text. */
int ui_readonly(int win, int id, int on) K_IMPORT("kestrel.ui", "readonly");

/* ---- short forms (the same as ui_control with the kind) ---- */
/* A text label at x, y. */
static inline int ui_label(int win, int id, int x, int y, int w, int h, const char *text) { return ui_control(win, UI_LABEL, x, y, w, h, text, id); }
/* A push button; clicking it sends UI_EV_COMMAND with its id (ui_clicked(&ev, id)). */
static inline int ui_button(int win, int id, int x, int y, int w, int h, const char *text) { return ui_control(win, UI_BUTTON, x, y, w, h, text, id); }
/* A one-line text field; ui_get_text reads what was typed. */
static inline int ui_field(int win, int id, int x, int y, int w, int h, const char *text) { return ui_control(win, UI_FIELD, x, y, w, h, text, id); }
/* A field that shows * for each character. */
static inline int ui_password(int win, int id, int x, int y, int w, int h) { return ui_control(win, UI_PASSWORD, x, y, w, h, "", id); }
/* A text box with several lines. */
static inline int ui_text(int win, int id, int x, int y, int w, int h, const char *text) { return ui_control(win, UI_TEXT, x, y, w, h, text, id); }
/* A check box, ticked when on is 1; ui_get_value reads it. */
static inline int ui_check(int win, int id, int x, int y, int w, int h, const char *text, int on) { int r = ui_control(win, UI_CHECK, x, y, w, h, text, id); if (r >= 0 && on) ui_set_value(win, id, 1); return r; }
/* A radio button; radio buttons created one after another form a group. */
static inline int ui_radio(int win, int id, int x, int y, int w, int h, const char *text) { return ui_control(win, UI_RADIO, x, y, w, h, text, id); }
/* A list box; lines are its items. ui_get_value is the selected one. */
static inline int ui_list(int win, int id, int x, int y, int w, int h, const char *lines) { return ui_control(win, UI_LIST, x, y, w, h, lines, id); }
/* A drop-down list; lines are its items. */
static inline int ui_combo(int win, int id, int x, int y, int w, const char *lines) { return ui_control(win, UI_COMBO, x, y, w, 21, lines, id); }
/* A canvas to draw on (ui_fill, ui_line, ui_text_at, ui_pixels); it sends mouse and key events. */
static inline int ui_canvas(int win, int id, int x, int y, int w, int h) { return ui_control(win, UI_CANVAS, x, y, w, h, "", id); }
/* A group box: a frame with a title around other controls (create it first). */
static inline int ui_group(int win, int id, int x, int y, int w, int h, const char *title) { return ui_control(win, UI_GROUP, x, y, w, h, title, id); }
/* A progress bar; ui_set_value(win, id, 0..100). */
static inline int ui_progress(int win, int id, int x, int y, int w, int h) { return ui_control(win, UI_PROGRESS, x, y, w, h, "", id); }
/* a read-only field in one call (text to show and copy, not to change) */
static inline int ui_output(int win, int id, int x, int y, int w, int h, const char *text) { int r = ui_control(win, UI_FIELD, x, y, w, h, text, id); if (r >= 0) ui_readonly(win, id, 1); return r; }
/* ev is a click on (or Enter in) control `id` / a menu item `id` */
static inline int ui_clicked(const ui_event2 *ev, int id) { return ev->type == UI_EV_COMMAND && ev->id == id; }

#endif
