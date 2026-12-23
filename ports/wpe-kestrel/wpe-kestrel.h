/* Kestrel's platform for WPE WebKit (KST-199, KST-200).
 *
 * WebKit draws a page into a WPEView; this platform puts views into Kestrel
 * windows: a toplevel is a window with one canvas, the page area, and holds
 * any number of views (a browser's tabs), one of them shown. Frames arrive
 * as WPEBufferSHM (WebKit paints with Skia on the CPU: Kestrel has no GL);
 * each view keeps its last frame, so showing another tab draws at once.
 * Mouse, wheel, keys and typed characters on the canvas go to the shown
 * view. The window's events wake GLib's main loop through ui_event_fd.
 *
 *   wpe_display_kestrel_new()   a display; also registered as "wpe-display-kestrel"
 *                               so wpe_display_get_default() picks it
 *   wpe_display_kestrel_set_event_func(display, fn, data)
 *                               a program's own controls in the window (toolbar,
 *                               address bar): fn sees every event of every window
 *                               first; returning TRUE keeps it from the page
 *   wpe_display_kestrel_set_toplevel(display, toplevel)
 *                               views made from now on join this toplevel (tabs)
 *                               instead of getting a window each (NULL: back to that)
 *   wpe_toplevel_kestrel_new(display)  a window for views (for set_toplevel)
 *   wpe_toplevel_kestrel_get_window(toplevel)  its Kestrel window (for ui_* calls)
 *   wpe_toplevel_kestrel_set_margins(toplevel, top, bottom)
 *                               room above and below the page area for the
 *                               program's controls (the page is as wide as the window)
 *   wpe_toplevel_kestrel_show_view(toplevel, view)  the tab shown (it gets the input)
 *   wpe_toplevel_kestrel_focus_page(toplevel)  keys go to the page again
 *   wpe_view_kestrel_get_window(view)  the view's Kestrel window
 */
#pragma once
#include <wpe/wpe-platform.h>
#include <ui.h>

G_BEGIN_DECLS

/* the page area's control id in a toplevel's window: a program's own
 * controls use other ids */
#define WPE_KESTREL_CANVAS 0x7F00

#define WPE_TYPE_DISPLAY_KESTREL (wpe_display_kestrel_get_type())
G_DECLARE_FINAL_TYPE(WPEDisplayKestrel, wpe_display_kestrel, WPE, DISPLAY_KESTREL, WPEDisplay)
#define WPE_TYPE_VIEW_KESTREL (wpe_view_kestrel_get_type())
G_DECLARE_FINAL_TYPE(WPEViewKestrel, wpe_view_kestrel, WPE, VIEW_KESTREL, WPEView)
#define WPE_TYPE_TOPLEVEL_KESTREL (wpe_toplevel_kestrel_get_type())
G_DECLARE_FINAL_TYPE(WPEToplevelKestrel, wpe_toplevel_kestrel, WPE, TOPLEVEL_KESTREL, WPEToplevel)

typedef gboolean (*WPEKestrelEventFunc)(const ui_event2 *ev, gpointer data);

WPEDisplay *wpe_display_kestrel_new(void);
void wpe_display_kestrel_set_event_func(WPEDisplay *display, WPEKestrelEventFunc func, gpointer data);
void wpe_display_kestrel_set_toplevel(WPEDisplay *display, WPEToplevel *toplevel);

WPEToplevel *wpe_toplevel_kestrel_new(WPEDisplay *display);
/* -1 if the window could not be made (windows count from 0) */
int wpe_toplevel_kestrel_get_window(WPEToplevel *toplevel);
void wpe_toplevel_kestrel_set_margins(WPEToplevel *toplevel, int top, int bottom);
void wpe_toplevel_kestrel_show_view(WPEToplevel *toplevel, WPEView *view);
void wpe_toplevel_kestrel_focus_page(WPEToplevel *toplevel);

/* the Kestrel window of a view (-1 before it is shown) */
int wpe_view_kestrel_get_window(WPEView *view);

G_END_DECLS
