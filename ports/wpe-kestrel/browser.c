/* browser [URL]: Kestrel's web browser on WPE WebKit (KST-199, KST-200).
 *
 * One window in the Windows 2000 look, all Kestrel controls: a menu, a
 * toolbar (Back, Forward, Stop, Refresh, Home), the address bar, tabs and a
 * status bar with the page's progress; the page below is drawn by WebKit
 * through Kestrel's platform (wpe-kestrel.c), each tab a WPEView in the
 * same window. All tabs share one web process (related views): a tab opens
 * at once and memory stays low.
 *
 * The address bar takes an address (https:// is added), a path (file://)
 * or words, which are searched with DuckDuckGo. kestrel://home is the start
 * page. Keys: Ctrl+T new tab, Ctrl+W close it, Ctrl+Tab next tab, Ctrl+L
 * address bar, F5 refresh, Alt+Left / Alt+Right back and forward.
 *
 * View > Classic View (Ctrl+K, KST-80) shows the current site the classic
 * way -- the Windows 2000 window's font and colours, plain blue links, no
 * rounded corners, shadows or animations -- and remembers it per site
 * (~/appdata/browser/classic.txt, one host a line). View > Reader View (F9)
 * shows only the page's article: its text and pictures in one readable
 * column; F9 again (or Refresh) brings the page back.
 *
 * The same program is WebKit's web and network process when started under
 * those names (processes.cpp). BROWSER_DEBUG: load events on stderr. */
#include "wpe-kestrel.h"
#include <wpe/webkit.h>
#include <fontconfig/fontconfig.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void g_io_openssl_load(GIOModule *module);

#define HOME "kestrel://home/"
#define SEARCH "https://html.duckduckgo.com/html/?q="

/* controls (WPE_KESTREL_CANVAS is the page) and menu commands */
enum { BACK = 1, FORWARD, STOP, REFRESH, HOMEBTN, ADDR_LABEL, ADDR, GO, TABS, NEWTAB, CLOSETAB, STATUS, PROGRESS };
enum { M_NEWTAB = 101, M_CLOSETAB, M_EXIT, M_STOP, M_REFRESH, M_BACK, M_FORWARD, M_HOME, M_ADDRESS, M_NEXTTAB,
       M_CLASSIC, M_READER };
enum { BAR = 30, TABS_H = 22, TOP = BAR + TABS_H + 2, STATUS_H = 22, MAX_TABS = 20 };

typedef struct {
    WebKitWebView *web;
    char *title;
} tab;

static struct {
    WPEDisplay *display;
    WPEToplevel *tl;
    int win;
    GPtrArray *tabs;   /* tab * */
    int cur;
    GMainLoop *loop;
    int debug;
    char status[512];  /* the load state; a link under the mouse shows instead */
    WebKitUserContentManager *ucm; /* every tab's: the classic view's style sheets */
    GPtrArray *classic;            /* char *: the hosts shown the classic way */
} g;

static tab *cur_tab(void) { return g.cur >= 0 && g.cur < (int)g.tabs->len ? g_ptr_array_index(g.tabs, g.cur) : NULL; }
static int tab_index(WebKitWebView *web)
{
    for (guint i = 0; i < g.tabs->len; i++)
        if (((tab *)g_ptr_array_index(g.tabs, i))->web == web) return (int)i;
    return -1;
}

static const char *tab_name(tab *t)
{
    if (t->title && *t->title) return t->title;
    const char *uri = webkit_web_view_get_uri(t->web);
    return uri && *uri ? uri : "New tab";
}

/* ---- the window's controls follow the shown tab ---- */
static void show_tabs(void)
{
    GString *s = g_string_new(NULL);
    for (guint i = 0; i < g.tabs->len; i++) {
        const char *name = tab_name(g_ptr_array_index(g.tabs, i));
        glong n = g_utf8_strlen(name, -1);
        char *cut = g_utf8_substring(name, 0, MIN(n, 22));
        for (char *c = cut; *c; c++) if (*c == '\n' || *c == '\r' || *c == '\t') *c = ' ';
        g_string_append_printf(s, "%s%s%s", i ? "\n" : "", cut, n > 22 ? "..." : "");
        g_free(cut);
    }
    ui_set_text(g.win, TABS, s->str);
    ui_set_value(g.win, TABS, g.cur);
    ui_enable(g.win, CLOSETAB, g.tabs->len > 1);
    g_string_free(s, TRUE);
}

static void show_status(const char *text)
{
    ui_set_text(g.win, STATUS, text ? text : "");
}

static void show_title(void)
{
    tab *t = cur_tab();
    if (!t) return;
    char *title = g_strdup_printf("%s - Web Browser", tab_name(t));
    ui_set_title(g.win, title);
    g_free(title);
}

static void show_address(void)
{
    tab *t = cur_tab();
    const char *uri = t ? webkit_web_view_get_uri(t->web) : NULL;
    ui_set_text(g.win, ADDR, uri ? uri : "");
    ui_text_state(g.win, ADDR, 0);
}

static void show_buttons(void)
{
    tab *t = cur_tab();
    if (!t) return;
    gboolean loading = webkit_web_view_is_loading(t->web);
    ui_enable(g.win, BACK, webkit_web_view_can_go_back(t->web));
    ui_enable(g.win, FORWARD, webkit_web_view_can_go_forward(t->web));
    ui_enable(g.win, STOP, loading);
    ui_enable(g.win, M_BACK, webkit_web_view_can_go_back(t->web));
    ui_enable(g.win, M_FORWARD, webkit_web_view_can_go_forward(t->web));
    ui_enable(g.win, M_STOP, loading);
    int p = (int)(webkit_web_view_get_estimated_load_progress(t->web) * 100);
    ui_show(g.win, PROGRESS, loading);
    ui_set_value(g.win, PROGRESS, p);
    snprintf(g.status, sizeof g.status, "%s", loading ? "Opening page..." : "Done");
    show_status(g.status);
}

static void show_all(void)
{
    show_tabs();
    show_title();
    show_address();
    show_buttons();
}

/* ---- tabs ---- */
static void select_tab(int i)
{
    if (i < 0 || i >= (int)g.tabs->len) return;
    g.cur = i;
    WPEView *view = webkit_web_view_get_wpe_view(cur_tab()->web);
    if (view) wpe_toplevel_kestrel_show_view(g.tl, view);
    show_all();
}

static void on_title(WebKitWebView *web, GParamSpec *p, gpointer data)
{
    (void)p;
    tab *t = data;
    g_free(t->title);
    t->title = g_strdup(webkit_web_view_get_title(web));
    show_tabs();
    if (t == cur_tab()) show_title();
}

static void on_uri(WebKitWebView *web, GParamSpec *p, gpointer data)
{
    (void)web; (void)p;
    if (data == cur_tab()) {
        show_address();
        show_buttons();
    }
    show_tabs();
}

static void on_progress(WebKitWebView *web, GParamSpec *p, gpointer data)
{
    (void)p;
    if (data != cur_tab()) return;
    ui_set_value(g.win, PROGRESS, (int)(webkit_web_view_get_estimated_load_progress(web) * 100));
}

static void on_load(WebKitWebView *web, WebKitLoadEvent e, gpointer data)
{
    if (g.debug) fprintf(stderr, "browser: load event %d %s\n", (int)e, webkit_web_view_get_uri(web));
    if (e == WEBKIT_LOAD_FINISHED) printf("browser: loaded %s\n", webkit_web_view_get_uri(web));
    if (data == cur_tab()) show_buttons();
}

static gboolean on_failed(WebKitWebView *web, WebKitLoadEvent e, char *uri, GError *error, gpointer data)
{
    (void)web; (void)e; (void)data;
    fprintf(stderr, "browser: %s: %s\n", uri, error->message);
    return FALSE;   /* WebKit shows its error page */
}

static void on_hover(WebKitWebView *web, WebKitHitTestResult *hit, guint mods, gpointer data)
{
    (void)web; (void)mods;
    if (data != cur_tab()) return;
    show_status(webkit_hit_test_result_context_is_link(hit) ? webkit_hit_test_result_get_link_uri(hit) : g.status);
}

/* the tab's web process ended (crashed or used too much memory): say so in
 * the tab, with a way to try again, instead of a blank page */
static void on_crashed(WebKitWebView *web, WebKitWebProcessTerminationReason reason, gpointer data)
{
    (void)data;
    const char *uri = webkit_web_view_get_uri(web);
    char *safe = g_markup_escape_text(uri ? uri : "", -1);
    fprintf(stderr, "browser: the web process of %s ended (%d)\n", uri ? uri : "?", (int)reason);
    char *html = g_strdup_printf(
        "<!DOCTYPE html><html><head><meta charset=\"utf-8\"><title>Page stopped</title><style>"
        "body{font-family:sans-serif;background:#d4d0c8;margin:0}"
        ".box{background:#fff;border:2px solid #808080;margin:40px auto;max-width:560px;padding:20px 30px}"
        "h1{color:#0a246a;font-size:20px}</style></head><body><div class=\"box\">"
        "<h1>This page stopped working</h1><p>%s</p><p>%s</p><p><a href=\"%s\">Try again</a></p></div></body></html>",
        reason == WEBKIT_WEB_PROCESS_EXCEEDED_MEMORY_LIMIT ? "It used more memory than it may." : "The program that shows it ended unexpectedly.",
        safe, safe);
    webkit_web_view_load_alternate_html(web, html, uri ? uri : "about:blank", NULL);
    g_free(html);
    g_free(safe);
}

static void close_tab(int i);
static tab *add_tab(WebKitWebView *related);

static void on_close(WebKitWebView *web, gpointer data)
{
    (void)data;
    close_tab(tab_index(web));
}

static void on_ready(WebKitWebView *web, gpointer data)
{
    (void)data;
    select_tab(tab_index(web));
}

/* a page opens a window (target=_blank, window.open): a new tab */
static WebKitWebView *on_create(WebKitWebView *web, WebKitNavigationAction *action, gpointer data)
{
    (void)action; (void)data;
    if (g.tabs->len >= MAX_TABS) return NULL;
    tab *t = add_tab(web);
    return t ? t->web : NULL;
}

static tab *add_tab(WebKitWebView *related)
{
    tab *t = g_new0(tab, 1);
    /* related: the same web process as the other tabs */
    t->web = related ? g_object_new(WEBKIT_TYPE_WEB_VIEW, "display", g.display, "related-view", related,
                                    "user-content-manager", g.ucm, NULL)
                     : g_object_new(WEBKIT_TYPE_WEB_VIEW, "display", g.display, "user-content-manager", g.ucm, NULL);
    /* a wheel step scrolls at once: animating it costs a whole repaint per
     * step of the animation (no GPU), and the page lags behind the wheel */
    WebKitSettings *set = webkit_web_view_get_settings(t->web);
    webkit_settings_set_enable_smooth_scrolling(set, FALSE);
    /* no GPU display: an accelerated canvas or WebGL would need one (a page
     * with a <canvas> ended its web process) */
    webkit_settings_set_enable_2d_canvas_acceleration(set, FALSE);
    webkit_settings_set_enable_webgl(set, FALSE);
    /* BROWSER_DEBUG (KESTREL_ENV=BROWSER_DEBUG=1 outside Kestrel): the pages'
     * console messages and script errors in the log */
    if (g.debug) webkit_settings_set_enable_write_console_messages_to_stdout(set, TRUE);
    g_signal_connect(t->web, "notify::title", G_CALLBACK(on_title), t);
    g_signal_connect(t->web, "notify::uri", G_CALLBACK(on_uri), t);
    g_signal_connect(t->web, "notify::estimated-load-progress", G_CALLBACK(on_progress), t);
    g_signal_connect(t->web, "load-changed", G_CALLBACK(on_load), t);
    g_signal_connect(t->web, "load-failed", G_CALLBACK(on_failed), t);
    g_signal_connect(t->web, "mouse-target-changed", G_CALLBACK(on_hover), t);
    g_signal_connect(t->web, "create", G_CALLBACK(on_create), t);
    g_signal_connect(t->web, "ready-to-show", G_CALLBACK(on_ready), t);
    g_signal_connect(t->web, "close", G_CALLBACK(on_close), t);
    g_signal_connect(t->web, "web-process-terminated", G_CALLBACK(on_crashed), t);
    g_ptr_array_add(g.tabs, t);
    show_tabs();
    return t;
}

static void new_tab(const char *uri)
{
    if (g.tabs->len >= MAX_TABS) return;
    tab *first = g.tabs->len ? g_ptr_array_index(g.tabs, 0) : NULL;
    tab *t = add_tab(first ? first->web : NULL);
    webkit_web_view_load_uri(t->web, uri);
    select_tab((int)g.tabs->len - 1);
}

static void close_tab(int i)
{
    if (i < 0 || i >= (int)g.tabs->len) return;
    if (g.tabs->len == 1) { g_main_loop_quit(g.loop); return; } /* the last tab: the window closes */
    tab *t = g_ptr_array_index(g.tabs, i);
    g_ptr_array_remove_index(g.tabs, i);
    int next = g.cur > i || (g.cur == i && i == (int)g.tabs->len) ? g.cur - 1 : g.cur;
    g.cur = -1;
    select_tab(next);
    g_signal_handlers_disconnect_by_data(t->web, t);
    g_object_unref(t->web);
    g_free(t->title);
    g_free(t);
}

/* ---- going somewhere ---- */
/* what was typed into the address bar → an address */
static char *address_for(const char *typed)
{
    while (*typed == ' ') typed++;
    char *s = g_strstrip(g_strdup(typed));
    char *uri;
    if (!*s) uri = NULL;
    else if (strstr(s, "://") || g_str_has_prefix(s, "about:") || g_str_has_prefix(s, "data:")) uri = g_strdup(s);
    else if (*s == '/') uri = g_strconcat("file://", s, NULL);
    else if (!strchr(s, ' ') && (strchr(s, '.') || g_str_has_prefix(s, "localhost"))) uri = g_strconcat("https://", s, NULL);
    else {
        char *q = g_uri_escape_string(s, NULL, FALSE);
        uri = g_strconcat(SEARCH, q, NULL);
        g_free(q);
    }
    g_free(s);
    return uri;
}

static void go_typed(void)
{
    tab *t = cur_tab();
    char buf[4096];
    ui_get_text(g.win, ADDR, buf, sizeof buf);
    char *uri = address_for(buf);
    if (t && uri) {
        webkit_web_view_load_uri(t->web, uri);
        wpe_toplevel_kestrel_focus_page(g.tl);
    }
    g_free(uri);
}

/* ---- Classic View and Reader View (KST-80) ---- */
static const char classic_css[] =
    "*,*::before,*::after{border-radius:0!important;box-shadow:none!important;text-shadow:none!important;"
    "animation:none!important;transition:none!important;font-family:Tahoma,'DejaVu Sans',Verdana,sans-serif!important}"
    "html,body{background:#fff!important;color:#000!important}"
    "body *{background-color:transparent!important;background-image:none!important;color:#000!important}"
    "body{font-size:13px!important;line-height:1.35!important}"
    "a,a *{color:#0000ee!important;text-decoration:underline!important}a:visited,a:visited *{color:#551a8b!important}"
    "button,input[type=button],input[type=submit],input[type=reset]{background:#d4d0c8!important;color:#000!important;"
    "border:2px outset #fff!important;padding:2px 8px!important}"
    "input,select,textarea{background:#fff!important;color:#000!important;border:2px inset #808080!important}"
    "header,nav,footer,aside{background:#d4d0c8!important;color:#000!important}"
    "header *,nav *,footer *,aside *{background-color:transparent!important;color:#000!important}"
    "::selection{background:#0a246a!important;color:#fff!important}";

static char *classic_path(void)
{
    const char *home = g_getenv("HOME");
    return g_build_filename(home ? home : ".", "appdata", "browser", "classic.txt", NULL);
}

static void classic_load(void)
{
    g.classic = g_ptr_array_new_with_free_func(g_free);
    char *path = classic_path(), *text = NULL;
    if (g_file_get_contents(path, &text, NULL, NULL)) {
        char **lines = g_strsplit(text, "\n", -1);
        for (char **l = lines; *l; l++) {
            g_strstrip(*l);
            if (**l && **l != '#') g_ptr_array_add(g.classic, g_strdup(*l));
        }
        g_strfreev(lines);
        g_free(text);
    }
    g_free(path);
}

static void classic_save(void)
{
    char *path = classic_path(), *dir = g_path_get_dirname(path);
    g_mkdir_with_parents(dir, 0700);
    GString *s = g_string_new("# Kestrel browser: the sites shown in Classic View (View > Classic View)\n");
    for (guint i = 0; i < g.classic->len; i++) g_string_append_printf(s, "%s\n", (char *)g_ptr_array_index(g.classic, i));
    /* written in place: g_file_set_contents replaces a file through link(), which Kestrel does not have */
    FILE *f = fopen(path, "w");
    if (!f || fwrite(s->str, 1, s->len, f) != s->len || fclose(f)) fprintf(stderr, "browser: cannot write %s\n", path);
    g_string_free(s, TRUE);
    g_free(dir);
    g_free(path);
}

/* one style sheet for all classic hosts: it applies to their pages only */
static void classic_apply(void)
{
    webkit_user_content_manager_remove_all_style_sheets(g.ucm);
    if (!g.classic->len) return;
    char **allow = g_new0(char *, 2 * g.classic->len + 1);
    for (guint i = 0; i < g.classic->len; i++) {
        const char *h = g_ptr_array_index(g.classic, i);
        allow[2 * i] = g_strdup_printf("*://%s/*", h);
        allow[2 * i + 1] = g_strdup_printf("*://*.%s/*", h);
    }
    WebKitUserStyleSheet *sheet = webkit_user_style_sheet_new(classic_css, WEBKIT_USER_CONTENT_INJECT_ALL_FRAMES,
                                                              WEBKIT_USER_STYLE_LEVEL_USER, (const char *const *)allow, NULL);
    webkit_user_content_manager_add_style_sheet(g.ucm, sheet);
    webkit_user_style_sheet_unref(sheet);
    g_strfreev(allow);
}

/* the page's host without "www.", or NULL (kestrel://, file://) */
static char *page_host(tab *t)
{
    const char *uri = t ? webkit_web_view_get_uri(t->web) : NULL;
    if (!uri || (g_ascii_strncasecmp(uri, "http://", 7) && g_ascii_strncasecmp(uri, "https://", 8))) return NULL;
    GUri *u = g_uri_parse(uri, G_URI_FLAGS_NONE, NULL);
    if (!u) return NULL;
    const char *h = g_uri_get_host(u);
    char *host = h && *h ? g_ascii_strdown(g_str_has_prefix(h, "www.") ? h + 4 : h, -1) : NULL;
    g_uri_unref(u);
    return host;
}

static void classic_toggle(tab *t)
{
    char *host = page_host(t);
    if (!host) { show_status("Classic View is for web sites (http, https)"); return; }
    guint i;
    for (i = 0; i < g.classic->len && strcmp(g_ptr_array_index(g.classic, i), host); i++) {}
    gboolean on = i == g.classic->len;
    if (on) g_ptr_array_add(g.classic, g_strdup(host));
    else g_ptr_array_remove_index(g.classic, i);
    classic_save();
    classic_apply();
    webkit_web_view_reload(t->web); /* style sheets apply to pages loaded from now on */
    char msg[300];
    snprintf(msg, sizeof msg, "Classic View %s for %s", on ? "on" : "off", host);
    snprintf(g.status, sizeof g.status, "%s", msg);
    show_status(msg);
    g_free(host);
}

/* the reader: the element with the most paragraph text (an <article> or <main>
 * counts double), cleaned (no scripts, styles, frames, forms, menus), alone in
 * one column; a reader page again: the page itself (a reload) */
static const char reader_js[] =
    "(function(){"
    "if(document.getElementById('kestrel-reader')){location.reload();return 'off';}"
    "var best=document.body,top=0;"
    "document.querySelectorAll('article,main,[role=main],section,div,td').forEach(function(e){"
    " var n=0;e.querySelectorAll(':scope>p,:scope>div>p,:scope>pre,:scope>blockquote,:scope>ul,:scope>ol,:scope>h2,:scope>h3').forEach(function(p){n+=p.textContent.trim().length;});"
    " if(/^(ARTICLE|MAIN)$/.test(e.tagName)||e.getAttribute('role')=='main')n*=2;"
    " if(n>top){top=n;best=e;}});"
    "var c=best.cloneNode(true);"
    "c.querySelectorAll('script,style,link,iframe,object,embed,form,button,input,select,textarea,nav,aside,footer,noscript,svg,[aria-hidden=true]').forEach(function(e){e.remove();});"
    "c.querySelectorAll('*').forEach(function(e){e.removeAttribute('style');e.removeAttribute('class');e.removeAttribute('width');e.removeAttribute('height');});"
    "c.querySelectorAll('img').forEach(function(i){var s=i.getAttribute('data-src')||i.getAttribute('data-lazy-src');if(s)i.src=s;i.removeAttribute('srcset');});"
    "var t=document.title,h=document.createElement('h1');h.textContent=t;"
    "var src=document.createElement('p');src.className='src';src.textContent=location.hostname+'  \u2014  F9: back to the page';"
    "var b=document.createElement('body'),w=document.createElement('div');w.id='kestrel-reader';"
    "w.appendChild(src);w.appendChild(h);while(c.firstChild)w.appendChild(c.firstChild);b.appendChild(w);"
    "document.head.innerHTML='<meta charset=utf-8><style>'"
    "+'html{background:#f4f1ea}body{margin:0}#kestrel-reader{max-width:42em;margin:0 auto;padding:16px 24px 48px;background:#fff;'"
    "+'color:#111;font:17px/1.6 DejaVu Serif,Liberation Serif,Georgia,serif;min-height:100vh}'"
    "+'#kestrel-reader h1{font:bold 26px/1.25 DejaVu Sans,sans-serif}#kestrel-reader h2,#kestrel-reader h3{font-family:DejaVu Sans,sans-serif}'"
    "+'#kestrel-reader img,#kestrel-reader video,#kestrel-reader figure{max-width:100%;height:auto}'"
    "+'#kestrel-reader pre{overflow:auto;background:#eee;padding:8px;font-size:14px}#kestrel-reader a{color:#0000ee}'"
    "+'#kestrel-reader .src{font:12px Tahoma,DejaVu Sans,sans-serif;color:#666;border-bottom:1px solid #ccc;padding-bottom:6px}</style>';"
    "document.documentElement.replaceChild(b,document.body);document.title=t;scrollTo(0,0);return 'on';})()";

static void reader_toggle(tab *t)
{
    if (!t) return;
    const char *uri = webkit_web_view_get_uri(t->web);
    if (!uri || g_str_has_prefix(uri, "kestrel:")) { show_status("Reader View is for web pages"); return; }
    webkit_web_view_evaluate_javascript(t->web, reader_js, -1, NULL, NULL, NULL, NULL, NULL);
}

static void command(int id)
{
    tab *t = cur_tab();
    switch (id) {
    case BACK: case M_BACK: if (t) webkit_web_view_go_back(t->web); break;
    case FORWARD: case M_FORWARD: if (t) webkit_web_view_go_forward(t->web); break;
    case STOP: case M_STOP: if (t) webkit_web_view_stop_loading(t->web); break;
    case REFRESH: case M_REFRESH: if (t) webkit_web_view_reload(t->web); break;
    case HOMEBTN: case M_HOME: if (t) webkit_web_view_load_uri(t->web, HOME); break;
    case GO: go_typed(); break;
    case NEWTAB: case M_NEWTAB: new_tab(HOME); ui_focus(g.win, ADDR); break;
    case CLOSETAB: case M_CLOSETAB: close_tab(g.cur); break;
    case M_NEXTTAB: select_tab((g.cur + 1) % (int)g.tabs->len); break;
    case M_ADDRESS: ui_focus(g.win, ADDR); break;
    case M_CLASSIC: classic_toggle(t); break;
    case M_READER: reader_toggle(t); break;
    case M_EXIT: g_main_loop_quit(g.loop); break;
    }
}

/* the window's events before the page gets them */
static void layout(int w, int h);

static gboolean on_window_event(const ui_event2 *ev, gpointer data)
{
    (void)data;
    if (ev->win != g.win) return FALSE;
    switch (ev->type) {
    case UI_EV_RESIZE:
        layout(ev->x, ev->y);
        return FALSE; /* the page area follows too */
    case UI_EV_CLOSE:
        g_main_loop_quit(g.loop);
        return TRUE;
    case UI_EV_COMMAND:
        if (ev->id == ADDR) { if (ev->y == 1) go_typed(); return TRUE; } /* Enter */
        if (ev->id == TABS) { select_tab(ev->x); wpe_toplevel_kestrel_focus_page(g.tl); return TRUE; }
        command(ev->id);
        return TRUE;
    case UI_EV_KEY:
        if (ev->id != WPE_KESTREL_CANVAS) return FALSE;
        if ((ev->y & UI_MOD_ALT) && ev->x == UI_KEY_LEFT) { command(BACK); return TRUE; }
        if ((ev->y & UI_MOD_ALT) && ev->x == UI_KEY_RIGHT) { command(FORWARD); return TRUE; }
        if ((ev->y & UI_MOD_CTRL) && ev->x == UI_KEY_TAB && g.tabs->len > 1) {
            int n = (int)g.tabs->len;
            select_tab((g.cur + (ev->y & UI_MOD_SHIFT ? n - 1 : 1)) % n);
            return TRUE;
        }
        return FALSE;
    }
    return FALSE;
}

/* ---- kestrel://home: the start page ---- */
static const char home_html[] =
    "<!DOCTYPE html><html><head><meta charset=\"utf-8\"><title>Kestrel</title><style>"
    "body{font-family:sans-serif;background:#d4d0c8;margin:0}"
    ".box{background:#fff;border:2px solid #808080;margin:40px auto;max-width:640px;padding:20px 30px}"
    "h1{color:#0a246a;font-size:24px;margin:0 0 12px 0}input[type=text]{width:70%;font-size:16px}"
    "ul{line-height:1.8}a{color:#0a246a}</style></head><body><div class=\"box\">"
    "<h1>Kestrel Web Browser</h1>"
    "<form action=\"https://html.duckduckgo.com/html/\" method=\"get\">"
    "<input type=\"text\" name=\"q\" autofocus> <input type=\"submit\" value=\"Search\"></form>"
    "<p>Type an address or any words in the address bar at the top.</p><ul>"
    "<li><a href=\"https://de.wikipedia.org/\">Wikipedia (Deutsch)</a> &middot; <a href=\"https://en.wikipedia.org/\">Wikipedia</a></li>"
    "<li><a href=\"https://www.tagesschau.de/\">tagesschau.de</a> &middot; <a href=\"https://www.bbc.com/news\">BBC News</a></li>"
    "<li><a href=\"https://news.ycombinator.com/\">Hacker News</a> &middot; <a href=\"https://github.com/\">GitHub</a></li>"
    "<li><a href=\"https://www.openstreetmap.org/\">OpenStreetMap</a></li>"
    "</ul><p style=\"color:#808080;font-size:12px\">WPE WebKit on Kestrel. Ctrl+T new tab, Ctrl+W close tab, "
    "Ctrl+L address bar, F5 refresh, Alt+Left back.</p></div></body></html>";

static void on_kestrel_scheme(WebKitURISchemeRequest *req, gpointer data)
{
    (void)data;
    const char *path = webkit_uri_scheme_request_get_path(req);
    if (g_strcmp0(webkit_uri_scheme_request_get_uri(req), HOME) && g_strcmp0(path, "/") && g_strcmp0(path, "")) {
        GError *e = g_error_new_literal(G_IO_ERROR, G_IO_ERROR_NOT_FOUND, "no such Kestrel page");
        webkit_uri_scheme_request_finish_error(req, e);
        g_error_free(e);
        return;
    }
    GInputStream *in = g_memory_input_stream_new_from_data(home_html, sizeof home_html - 1, NULL);
    webkit_uri_scheme_request_finish(req, in, sizeof home_html - 1, "text/html");
    g_object_unref(in);
}

/* ---- the window ---- */
enum { TOOL_W = 4 + 58 + 66 + 50 + 62 + 60 + 52 }; /* the buttons and "Address" */

/* the controls follow the window's size (also once at the start, maximised) */
static void layout(int w, int h)
{
    if (w < TOOL_W + 120) w = TOOL_W + 120;
    ui_place(g.win, ADDR, TOOL_W, 5, w - TOOL_W - 44, 22);
    ui_place(g.win, GO, w - 40, 4, 36, 23);
    ui_place(g.win, TABS, 2, BAR, w - 56, TABS_H);
    ui_place(g.win, NEWTAB, w - 52, BAR, 24, 20);
    ui_place(g.win, CLOSETAB, w - 26, BAR, 24, 20);
    ui_place(g.win, STATUS, 4, h - STATUS_H + 3, w - 140, 16);
    ui_place(g.win, PROGRESS, w - 130, h - STATUS_H + 3, 126, 16);
}

static void make_window(void)
{
    g.tl = wpe_toplevel_kestrel_new(g.display);
    g.win = wpe_toplevel_kestrel_get_window(g.tl);
    int w = 1024, h = 700, x = 4;
    ui_set_icon(g.win, "browser");
    ui_menu(g.win,
            "&File\n"
            "  New &Tab\tCtrl+T\t101\n"
            "  &Close Tab\tCtrl+W\t102\n"
            "  -\n"
            "  E&xit\t\t103\n"
            "&Edit\n"
            "  Cu&t\tCtrl+X\t57346\n"
            "  &Copy\tCtrl+C\t57347\n"
            "  &Paste\tCtrl+V\t57348\n"
            "  -\n"
            "  Select &All\tCtrl+A\t57350\n"
            "&View\n"
            "  &Stop\t\t104\n"
            "  &Refresh\tF5\t105\n"
            "  -\n"
            "  &Next Tab\tCtrl+Tab\t110\n"
            "  -\n"
            "  &Classic View (this site)\tCtrl+K\t111\n"
            "  Rea&der View\tF9\t112\n"
            "&Go\n"
            "  &Back\tAlt+Left\t106\n"
            "  &Forward\tAlt+Right\t107\n"
            "  &Home Page\t\t108\n"
            "  -\n"
            "  &Address Bar\tCtrl+L\t109\n");
    /* toolbar: buttons, then the address bar to the right edge */
    ui_button(g.win, BACK, x, 4, 56, 23, "Back"), x += 58;
    ui_button(g.win, FORWARD, x, 4, 64, 23, "Forward"), x += 66;
    ui_button(g.win, STOP, x, 4, 48, 23, "Stop"), x += 50;
    ui_button(g.win, REFRESH, x, 4, 60, 23, "Refresh"), x += 62;
    ui_button(g.win, HOMEBTN, x, 4, 52, 23, "Home"), x += 60;
    ui_label(g.win, ADDR_LABEL, x, 8, 50, 16, "Address"), x += 52;
    ui_field(g.win, ADDR, x, 5, w - x - 44, 22, "");
    ui_button(g.win, GO, w - 40, 4, 36, 23, "Go");
    /* tabs, and the buttons for a new one and closing this one */
    ui_control(g.win, UI_TABS, 2, BAR, w - 56, TABS_H, "", TABS);
    ui_button(g.win, NEWTAB, w - 52, BAR, 24, 20, "+");
    ui_button(g.win, CLOSETAB, w - 26, BAR, 24, 20, "x");
    /* status bar */
    ui_label(g.win, STATUS, 4, h - STATUS_H + 3, w - 140, 16, "");
    ui_control(g.win, UI_PROGRESS, w - 130, h - STATUS_H + 3, 126, 16, "", PROGRESS);
    wpe_toplevel_kestrel_set_margins(g.tl, TOP, STATUS_H);
    wpe_display_kestrel_set_toplevel(g.display, g.tl);
    wpe_display_kestrel_set_event_func(g.display, on_window_event, NULL);
}

int wpe_kestrel_process_main(const char *name, int argc, char **argv, int *handled); /* processes.cpp */

int main(int argc, char **argv)
{
    /* started as WebKit's web or network process (the same program under
     * another name): run that part */
    const char *name = argc > 0 && strrchr(argv[0], '/') ? strrchr(argv[0], '/') + 1 : argc > 0 ? argv[0] : "";
    int handled, rc = wpe_kestrel_process_main(name, argc, argv, &handled);
    if (handled) return rc;

    setvbuf(stdout, NULL, _IOLBF, 0);
    g.debug = getenv("BROWSER_DEBUG") != NULL;
    /* the font list, cached in ~/.cache/fontconfig (KST-212): the web helper
     * may only read files, so without this every page's helper scanned
     * every font again; the browser builds the cache (once per user and
     * font set) before it starts the first helper */
    FcInit();
    g_io_openssl_load(NULL);    /* TLS for HTTPS (static GIO module) */

    g.display = wpe_display_kestrel_new();
    GError *error = NULL;
    if (!wpe_display_connect(g.display, &error)) {
        fprintf(stderr, "browser: %s\n", error->message);
        return 1;
    }
    wpe_display_set_primary(g.display);
    WebKitWebContext *ctx = webkit_web_context_get_default();
    webkit_web_context_register_uri_scheme(ctx, "kestrel", on_kestrel_scheme, NULL, NULL);
    webkit_security_manager_register_uri_scheme_as_local(webkit_web_context_get_security_manager(ctx), "kestrel");

    g.ucm = webkit_user_content_manager_new();
    classic_load();
    classic_apply();
    g.loop = g_main_loop_new(NULL, FALSE);
    g.tabs = g_ptr_array_new();
    g.cur = -1;
    make_window();
    char *uri = argc > 1 ? address_for(argv[1]) : NULL;
    new_tab(uri ? uri : HOME);
    g_free(uri);
    wpe_toplevel_kestrel_focus_page(g.tl);
    g_main_loop_run(g.loop);
    while (g.tabs->len) {
        tab *t = g_ptr_array_steal_index(g.tabs, g.tabs->len - 1);
        g_signal_handlers_disconnect_by_data(t->web, t);
        g_object_unref(t->web);
        g_free(t->title);
        g_free(t);
    }
    g_object_unref(g.tl);
    return 0;
}
