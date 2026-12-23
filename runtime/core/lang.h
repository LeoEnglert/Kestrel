/* String tables (KST-56): the user interface in the user's language.
 *
 * /system/lang/CODE.txt holds one translation per line, "English\tOther"
 * (\n in either half stands for a line break; # starts a comment). The
 * runtime translates what programs put on screen -- window titles, menus,
 * labels, buttons, check boxes, tabs, table headers, message and input
 * boxes, file dialogs -- and its own words (Start, the window menu, dialog
 * buttons), by exact match: text a table does not have stays as it is, and
 * what users type is never touched. "en" (the default) translates nothing. */
#pragma once
#include <stddef.h>

/* Switches the language ("en", "de"); loads its table. Thread-safe. */
void k_lang_set(const char *code);
const char *k_lang(void);
/* s in the current language: the table's text, or s itself. The result
 * stays valid until the next k_lang_set (tables are kept, not freed). */
const char *k_tr(const char *s);
/* k_tr for text of several lines: the whole text if the table has it,
 * else each line on its own. Into buf (cap bytes); returns buf. */
char *k_tr_lines(const char *s, char *buf, size_t cap);
/* a menu text ("&File\n  &Open\tCtrl+O\t1\n"...): each item's label */
char *k_tr_menu(const char *s, char *buf, size_t cap);
