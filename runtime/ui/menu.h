/* Win2000 menu bar with drop-down menus (shown as WM popups).
 *
 * Labels may mark a mnemonic with '&' ("&File"): Alt+F opens that menu, the
 * letter is underlined, and inside an open menu the letter picks the item.
 * Mouse: click a title to open, slide across titles, click an item. Keys:
 * F10 or Alt+mnemonic, arrows, Enter, Esc. */
#ifndef KESTREL_UI_MENU_H
#define KESTREL_UI_MENU_H

#include "wm/wm.h"

#define UI_MENUBAR_H 19 /* SM_CYMENU */

typedef struct {
    const char *label;    /* NULL = separator */
    int id;               /* passed to the command callback */
    const char *shortcut; /* right-aligned hint ("Ctrl+S"), may be NULL */
} ui_menu_item;

typedef struct {
    const char *label;
    const ui_menu_item *items;
    int nitems;
} ui_menu;

typedef struct ui_menubar ui_menubar;

/* `enabled` may be NULL (all items enabled). Callbacks run after the menu
 * has closed. */
ui_menubar *ui_menubar_create(wm_window *w, const ui_menu *menus, int n,
                              void (*command)(int id, void *ud),
                              bool (*enabled)(int id, void *ud), void *ud);
void ui_menubar_destroy(ui_menubar *mb);
/* Paint the strip at the top of the client area (screen coordinates). */
void ui_menubar_paint(ui_menubar *mb, gfx_fb *fb, gfx_rect client);
/* Client events (client-relative coordinates); true if consumed. */
bool ui_menubar_event(ui_menubar *mb, const plat_event *ev);
/* Index of the open menu, or -1. */
int ui_menubar_open_index(const ui_menubar *mb);
/* Client-relative rect of menu title i (tests). */
gfx_rect ui_menubar_title_rect(const ui_menubar *mb, int i);
/* Screen rect of item j of the open menu (tests). */
gfx_rect ui_menubar_item_rect(const ui_menubar *mb, int j);

/* Text with "&x" mnemonics: x underlined ("&&" = "&"), its width, and the
 * mnemonic letter in lower case (0: none). Also used by program controls. */
void ui_draw_mnemonic_text(gfx_fb *fb, int x, int y, const char *label, gfx_color c, bool disabled);
int ui_mnemonic_text_width(const char *label);
char ui_mnemonic(const char *label);

#endif
