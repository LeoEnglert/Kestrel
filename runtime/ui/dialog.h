/* Push buttons and two standard dialogs: a message box (OK, Yes/No/Cancel)
 * and an input box (a prompt with one text field, OK/Cancel). Dialogs are
 * small windows centred over their owner; they report the result through a
 * callback exactly once, then close. */
#ifndef KESTREL_UI_DIALOG_H
#define KESTREL_UI_DIALOG_H

#include "wm/wm.h"

/* ---- push button ------------------------------------------------------------ */
typedef struct {
    gfx_rect r;        /* client-relative */
    const char *label;
    bool held, down;
} ui_button;

void ui_button_paint(const ui_button *b, gfx_fb *fb, gfx_rect client, unsigned theme_flags);
/* Feed client events; true when the button was clicked. */
bool ui_button_event(ui_button *b, wm_window *w, const plat_event *ev);

/* ---- dialogs ------------------------------------------------------------------- */
typedef enum { UI_MB_OK, UI_MB_YES_NO_CANCEL, UI_MB_ALLOW_DENY /* Deny is the default */ } ui_mb_kind;
typedef enum { UI_ID_OK = 1, UI_ID_CANCEL, UI_ID_YES, UI_ID_NO, UI_ID_ALLOW, UI_ID_DENY } ui_dialog_result;

/* Message box; `done` gets UI_ID_*. Returns the dialog window. */
wm_window *ui_msgbox(wm *m, wm_window *owner, const char *title, const char *text, ui_mb_kind kind,
                     void (*done)(int result, void *ud), void *ud);
/* Input box; `done` gets the text, or NULL when cancelled. */
wm_window *ui_inputbox(wm *m, wm_window *owner, const char *title, const char *prompt,
                       const char *initial, void (*done)(const char *text, void *ud), void *ud);
/* Open / Save As / folder dialog (filedlg.c). `list` gives a folder's
 * entries ("d name\n" / "f name\n", *out malloc'd) with the permissions of
 * whoever asks; `done` gets the chosen Kestrel path, or NULL (cancelled).
 * filter: "*.c *.h" or "" for all files. */
enum { UI_FD_OPEN = 0, UI_FD_SAVE = 1, UI_FD_FOLDER = 2 };
typedef long long (*ui_fd_list_fn)(void *ud, const char *dir, char **out);
wm_window *ui_filedlg(wm *m, wm_window *owner, int mode, const char *title, const char *dir, const char *name,
                      const char *filter, ui_fd_list_fn list, void (*done)(const char *path, void *ud), void *ud);
void ui_filedlg_abandon(wm_window *dlg);
/* Close a dialog without calling its callback (its owner is going away). */
void ui_dialog_abandon(wm_window *dlg);

#endif
