/* Edit control (Win2000 EDIT): single- or multi-line UTF-8 text with caret,
 * mouse and Shift selection, clipboard (Ctrl+X/C/V, Ctrl+A), Home/End,
 * Ctrl+Home/End, PageUp/PageDown, tab stops, a vertical scroll bar and
 * horizontal scrolling that keeps the caret in view. No word wrap (like
 * Notepad with "Word Wrap" off).
 *
 * The control lives inside a window's client area: `rect` and all event
 * coordinates are client-relative; paint gets the client's screen origin. */
#ifndef KESTREL_UI_TEXTEDIT_H
#define KESTREL_UI_TEXTEDIT_H

#include "gfx/font.h"
#include "gfx/gfx.h"
#include "platform/platform.h"

typedef struct ui_textedit ui_textedit;

ui_textedit *ui_textedit_create(bool multiline);
void ui_textedit_destroy(ui_textedit *t);
/* Text font: GFX_FONT_REGULAR (default) or GFX_FONT_MONO (Courier). */
void ui_textedit_set_font(ui_textedit *t, gfx_font_style style);
/* Password field: '*' per character, cannot be copied. */
void ui_textedit_set_password(ui_textedit *t, bool on);
/* read-only: selecting, scrolling and copying work; typing, deleting,
 * pasting and undo do nothing (set_text still replaces the text) */
void ui_textedit_set_readonly(ui_textedit *t, bool on);
bool ui_textedit_readonly(const ui_textedit *t);

/* Outer rect (sunken edge included), client-relative. */
void ui_textedit_set_rect(ui_textedit *t, gfx_rect r);
gfx_rect ui_textedit_rect(const ui_textedit *t);

void ui_textedit_set_text(ui_textedit *t, const char *s, usize len); /* caret at start */
const char *ui_textedit_text(const ui_textedit *t, usize *len);      /* NUL-terminated */
bool ui_textedit_modified(const ui_textedit *t);
void ui_textedit_set_modified(ui_textedit *t, bool m);

/* Caret and selection as byte offsets (sel_start <= sel_end). */
usize ui_textedit_caret(const ui_textedit *t);
void ui_textedit_selection(const ui_textedit *t, usize *start, usize *end);
void ui_textedit_set_caret(ui_textedit *t, usize pos, bool extend_selection);
/* Line and column (both 0-based, column in characters) of the caret. */
void ui_textedit_caret_line_col(const ui_textedit *t, int *line, int *col);
int ui_textedit_line_count(const ui_textedit *t);

/* Editing commands (also bound to keys). */
void ui_textedit_insert(ui_textedit *t, const char *s, usize len); /* replaces the selection */
void ui_textedit_select_all(ui_textedit *t);
void ui_textedit_copy(ui_textedit *t);
void ui_textedit_cut(ui_textedit *t);
void ui_textedit_paste(ui_textedit *t);
void ui_textedit_delete(ui_textedit *t); /* selection, else the character after the caret */
bool ui_textedit_undo(ui_textedit *t);   /* one level, like Notepad */
bool ui_textedit_has_selection(const ui_textedit *t);

/* Input. Returns true if the control changed (repaint). `focused`
 * is whether the window is active. */
bool ui_textedit_event(ui_textedit *t, const plat_event *ev);
/* Code mode (the IDE): C colours, line numbers, Tab = spaces, auto-indent. */
void ui_textedit_set_code(ui_textedit *t, bool on);
/* Caret to the first character of line `line` (1-based), scrolled into view. */
void ui_textedit_goto_line(ui_textedit *t, int line);
/* Code assistance (code mode, KST-234). Marks: "LINE COL LEN KIND MESSAGE\n"
 * (1-based, the column in bytes; KIND 0 error, 1 warning): red or green
 * underlines that follow edits, the message when the mouse is over one.
 * Words: "NAME\tSIGNATURE\tDOCUMENTATION\n", sorted: the completion list
 * (from two letters typed, or Ctrl+Space) and the parameter hint after '('.
 * The generation counts changes to the text. */
void ui_textedit_set_marks(ui_textedit *t, const char *spec);
void ui_textedit_set_words(ui_textedit *t, const char *spec);
int ui_textedit_generation(const ui_textedit *t);
void ui_textedit_paint(ui_textedit *t, gfx_fb *fb, int origin_x, int origin_y, bool focused);

/* ---- clipboard (shared by every control and the shell window) ------------- */
void ui_clipboard_set(const char *s, usize len);
const char *ui_clipboard_get(usize *len); /* "" when empty; valid until the next set */

#endif
