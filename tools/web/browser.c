/* browser [URL]: the Web Browser of the web version (KST-239).
 *
 * WebKit is far too big and too slow for an emulated PC, and the visitor's
 * own browser is already there: this program is the window (as in
 * ports/wpe-kestrel/browser.c: menu, toolbar, address bar, tabs, status bar),
 * and the page in it is shown by the visitor's browser (host.js), at full
 * speed. What it says to host.js goes the way of 3D programs, kestrel.gpu,
 * as the "source" of a shader that does not exist:
 *
 *   nav TAB URL, show TAB, close TAB, back TAB, forward TAB, refresh TAB,
 *   outside URL (a tab of the visitor's browser)
 *
 * and glGetString answers the shown tab's state in three lines:
 *   TAB LOADING BACK FORWARD FOREIGN VERSION / address / title
 * (FOREIGN: another site's page, not one of tools/web/browser)
 *
 * Some sites refuse to be shown inside another page; Go > Open Outside
 * (Ctrl+O) opens the address in a tab of the visitor's browser. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "kestrel.h"
#include "ui.h"
#include "../../sdk/gl/kgl_ops.h"

int k_gpu_open(int win, int id, int w, int h) K_IMPORT("kestrel.gpu", "open");
int k_gpu_submit(int h, const void *buf, int len) K_IMPORT("kestrel.gpu", "submit");
int k_gpu_call(int h, const void *buf, int len, void *reply, int cap) K_IMPORT("kestrel.gpu", "call");
int k_gpu_present(int h) K_IMPORT("kestrel.gpu", "present");
int k_gpu_resize(int h, int w, int hh) K_IMPORT("kestrel.gpu", "resize");

#define HOME "kestrel://home/"
#define SEARCH "https://www.bing.com/search?q="
enum { URL_MAX = 2048, MAX_TABS = 12, POLL_MS = 200 };

enum { PAGE = 1, BACK, FORWARD, REFRESH, HOMEBTN, OUTSIDE, ADDR_LABEL, ADDR, GO, TABS, NEWTAB, CLOSETAB, STATUS };
enum { M_NEWTAB = 101, M_CLOSETAB, M_EXIT, M_REFRESH, M_BACK, M_FORWARD, M_HOME, M_ADDRESS, M_NEXTTAB, M_OUTSIDE };
enum { BAR = 30, TABS_H = 22, TOP = BAR + TABS_H + 2, STATUS_H = 22, TOOL_W = 4 + 58 + 66 + 62 + 54 + 68 + 52 };

typedef struct { int id; char url[URL_MAX], title[128]; } tab;
static tab tabs[MAX_TABS];
static int ntabs, cur, next_id = 1;
static int win, gpu, pw, ph;
static char seen[64]; /* the state line shown now */

static void tell(const char *verb, int id, const char *arg)
{
    static uint64_t rec[4 + (URL_MAX + 64) / 8];
    char *text = (char *)(rec + 3);
    memset(rec, 0, sizeof rec);
    int n = id ? snprintf(text, URL_MAX + 63, "%s %d %s", verb, id, arg) : snprintf(text, URL_MAX + 63, "%s %s", verb, arg);
    if (n >= URL_MAX + 63) return;
    uint64_t words = 3 + (uint64_t)(n + 1 + 7) / 8;
    rec[0] = KGL_OP_ShaderSource | words << 32;
    rec[1] = 0xFFFFFFFFu;
    rec[2] = (uint64_t)1 << 32 | (uint64_t)(n + 1);
    k_gpu_submit(gpu, rec, (int)(words * 8));
    seen[0] = 0; /* look again */
}

static void show_tabs(void)
{
    char s[MAX_TABS * 40] = "";
    for (int i = 0; i < ntabs; i++) {
        const char *name = tabs[i].title[0] ? tabs[i].title : tabs[i].url;
        int n = 0, cut = 0; /* 22 characters, whole ones (UTF-8) */
        for (; name[n]; n++)
            if ((name[n] & 0xC0) != 0x80 && cut++ == 22) break;
        if (n > 90) n = 90;
        size_t have = strlen(s);
        if (have + (size_t)n + 5 >= sizeof s) break;
        snprintf(s + have, sizeof s - have, "%s%.*s%s", i ? "\n" : "", n, name, name[n] ? "..." : "");
    }
    ui_set_text(win, TABS, s);
    ui_set_value(win, TABS, cur);
    ui_enable(win, CLOSETAB, ntabs > 1);
}

static void show_page(void)
{
    char title[200];
    snprintf(title, sizeof title, "%s - Web Browser", tabs[cur].title[0] ? tabs[cur].title : tabs[cur].url);
    ui_set_title(win, title);
}

static void show_address(void)
{
    /* the start page: an empty bar, to click and type into */
    ui_set_text(win, ADDR, strcmp(tabs[cur].url, HOME) ? tabs[cur].url : "");
    ui_text_state(win, ADDR, 0);
}

/* what the visitor's browser says about the page */
static void poll_state(void)
{
    uint64_t rec[2] = {KGL_OP_GetString | (uint64_t)2 << 32, 0};
    static uint64_t reply[(URL_MAX + 512) / 8];
    int n = k_gpu_call(gpu, rec, sizeof rec, reply, sizeof reply - 8);
    if (n < 16 || n > (int)sizeof reply - 8) return;
    char *s = (char *)(reply + 2);
    s[reply[1] < (uint64_t)n - 16 ? reply[1] : (uint64_t)n - 16] = 0;
    char *url = strchr(s, '\n');
    if (!url) return;
    *url++ = 0;
    char *title = strchr(url, '\n');
    if (!title || !strcmp(seen, s)) return;
    *title++ = 0;
    int id = 0, loading = 0, back = 0, forward = 0, foreign = 0;
    sscanf(s, "%d %d %d %d %d", &id, &loading, &back, &forward, &foreign);
    if (id != tabs[cur].id) return;
    snprintf(seen, sizeof seen, "%s", s);
    int moved = strcmp(tabs[cur].url, url) != 0;
    if (moved || strcmp(tabs[cur].title, title)) {
        snprintf(tabs[cur].url, URL_MAX, "%s", url);
        snprintf(tabs[cur].title, sizeof tabs[cur].title, "%s", title);
        show_page();
        if (moved) show_address();
        show_tabs();
    }
    ui_enable(win, BACK, back), ui_enable(win, M_BACK, back);
    ui_enable(win, FORWARD, forward), ui_enable(win, M_FORWARD, forward);
    ui_set_text(win, STATUS, loading ? "Opening page..." : foreign ? "Done (an empty page: the site refuses to be shown here, use Outside)" : "Done");
}

static void go(const char *url)
{
    snprintf(tabs[cur].url, URL_MAX, "%s", url);
    tabs[cur].title[0] = 0;
    ui_set_text(win, STATUS, "Opening page...");
    tell("nav", tabs[cur].id, url);
    show_page();
    show_address();
    show_tabs();
}

static void select_tab(int i)
{
    if (i < 0 || i >= ntabs) return;
    cur = i;
    tell("show", tabs[i].id, "");
    show_page();
    show_address();
    show_tabs();
}

static void new_tab(const char *url)
{
    if (ntabs == MAX_TABS) return;
    tabs[ntabs++] = (tab){.id = next_id++};
    cur = ntabs - 1;
    go(url);
}

static int close_tab(void) /* 0: it was the last */
{
    if (ntabs == 1) return 0;
    tell("close", tabs[cur].id, "");
    memmove(tabs + cur, tabs + cur + 1, (size_t)(--ntabs - cur) * sizeof *tabs);
    select_tab(cur < ntabs ? cur : ntabs - 1);
    return 1;
}

/* what was typed into the address bar -> an address */
static int address_for(const char *s, char *out)
{
    while (*s == ' ') s++;
    size_t n = strlen(s);
    while (n && s[n - 1] == ' ') n--;
    if (!n || n > URL_MAX - 16) return 0;
    char t[URL_MAX];
    snprintf(t, sizeof t, "%.*s", (int)n, s);
    if (!strncmp(t, "http://", 7) || !strncmp(t, "https://", 8) || !strncmp(t, "kestrel://", 10)) snprintf(out, URL_MAX, "%s", t);
    else if (!strchr(t, ' ') && !strstr(t, "://") && (strchr(t, '.') || !strncmp(t, "localhost", 9))) snprintf(out, URL_MAX, "https://%.*s", URL_MAX - 9, t);
    else {
        size_t o = (size_t)snprintf(out, URL_MAX, "%s", SEARCH);
        for (const unsigned char *c = (const unsigned char *)t; *c && o + 4 < URL_MAX; c++)
            if ((*c >= '0' && *c <= '9') || ((*c | 32) >= 'a' && (*c | 32) <= 'z') || strchr("-_.~", *c)) out[o++] = (char)*c, out[o] = 0;
            else o += (size_t)snprintf(out + o, URL_MAX - o, "%%%02X", *c);
    }
    return 1;
}

static void go_typed(void)
{
    char typed[URL_MAX], url[URL_MAX];
    ui_get_text(win, ADDR, typed, sizeof typed);
    if (address_for(typed, url)) go(url), ui_focus(win, PAGE);
}

static void layout(int w, int h)
{
    if (w < TOOL_W + 120) w = TOOL_W + 120;
    if (h < TOP + STATUS_H + 40) h = TOP + STATUS_H + 40;
    ui_place(win, ADDR, TOOL_W, 5, w - TOOL_W - 44, 22);
    ui_place(win, GO, w - 40, 4, 36, 23);
    ui_place(win, TABS, 2, BAR, w - 56, TABS_H);
    ui_place(win, NEWTAB, w - 52, BAR, 24, 20);
    ui_place(win, CLOSETAB, w - 26, BAR, 24, 20);
    ui_place(win, STATUS, 4, h - STATUS_H + 3, w - 8, 16);
    int nw = w, nh = h - TOP - STATUS_H;
    if (nw == pw && nh == ph) return;
    pw = nw, ph = nh;
    ui_place(win, PAGE, 0, TOP, pw, ph);
    k_gpu_resize(gpu, pw, ph);
    k_gpu_present(gpu);
}

static int command(int id) /* 0: the end */
{
    switch (id) {
    case BACK: case M_BACK: tell("back", tabs[cur].id, ""); break;
    case FORWARD: case M_FORWARD: tell("forward", tabs[cur].id, ""); break;
    case REFRESH: case M_REFRESH: tell("refresh", tabs[cur].id, ""); break;
    case HOMEBTN: case M_HOME: go(HOME); break;
    case OUTSIDE: case M_OUTSIDE: tell("outside", 0, tabs[cur].url); break;
    case GO: go_typed(); break;
    case NEWTAB: case M_NEWTAB: new_tab(HOME); ui_focus(win, ADDR); break;
    case CLOSETAB: case M_CLOSETAB: return close_tab();
    case M_NEXTTAB: select_tab((cur + 1) % ntabs); break;
    case M_ADDRESS: ui_focus(win, ADDR); break;
    case M_EXIT: return 0;
    }
    return 1;
}

int main(int argc, char **argv)
{
    int w = 860, h = 560, x = 4;
    win = ui_window("Web Browser", w, h, UI_CLIENT_SIZE);
    if (win < 0) return 1;
    ui_set_icon(win, "browser");
    ui_menu(win,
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
            "  &Refresh\tF5\t104\n"
            "  -\n"
            "  &Next Tab\tCtrl+Tab\t109\n"
            "&Go\n"
            "  &Back\tAlt+Left\t105\n"
            "  &Forward\tAlt+Right\t106\n"
            "  &Home Page\t\t107\n"
            "  -\n"
            "  &Open Outside Kestrel\tCtrl+O\t110\n"
            "  &Address Bar\tCtrl+L\t108\n");
    ui_button(win, BACK, x, 4, 56, 23, "Back"), x += 58;
    ui_button(win, FORWARD, x, 4, 64, 23, "Forward"), x += 66;
    ui_button(win, REFRESH, x, 4, 60, 23, "Refresh"), x += 62;
    ui_button(win, HOMEBTN, x, 4, 52, 23, "Home"), x += 54;
    ui_button(win, OUTSIDE, x, 4, 60, 23, "Outside"), x += 68;
    ui_label(win, ADDR_LABEL, x, 8, 50, 16, "Address"), x += 52;
    ui_field(win, ADDR, x, 5, w - x - 44, 22, "");
    ui_button(win, GO, w - 40, 4, 36, 23, "Go");
    ui_control(win, UI_TABS, 2, BAR, w - 56, TABS_H, "", TABS);
    ui_button(win, NEWTAB, w - 52, BAR, 24, 20, "+");
    ui_button(win, CLOSETAB, w - 26, BAR, 24, 20, "x");
    ui_label(win, STATUS, 4, h - STATUS_H + 3, w - 8, 16, "");
    pw = w, ph = h - TOP - STATUS_H;
    ui_canvas(win, PAGE, 0, TOP, pw, ph);
    gpu = k_gpu_open(win, PAGE, pw, ph);
    if (gpu < 0) {
        ui_msgbox(win, "Web Browser", "This page cannot show web pages (its emulator changed?).", UI_MB_OK);
        return 1;
    }
    k_gpu_present(gpu);
    char url[URL_MAX];
    new_tab(argc > 1 && address_for(argv[1], url) ? url : HOME);

    int64_t asked = 0;
    for (int run = 1; run;) {
        ui_event2 ev;
        int r = ui_next(&ev, POLL_MS);
        if (r < 0) break;
        if (k_now_ms() - asked >= POLL_MS) poll_state(), asked = k_now_ms();
        if (!r || ev.win != win) continue;
        if (ev.type == UI_EV_CLOSE) break;
        if (ev.type == UI_EV_RESIZE) layout(ev.x, ev.y);
        else if (ev.type == UI_EV_KEY && ev.id == PAGE) {
            if ((ev.y & UI_MOD_ALT) && ev.x == UI_KEY_LEFT) command(BACK);
            else if ((ev.y & UI_MOD_ALT) && ev.x == UI_KEY_RIGHT) command(FORWARD);
            else if ((ev.y & UI_MOD_CTRL) && ev.x == UI_KEY_TAB) command(M_NEXTTAB);
        } else if (ev.type == UI_EV_COMMAND) {
            if (ev.id == ADDR) { if (ev.y == 1) go_typed(); }
            else if (ev.id == TABS) select_tab(ev.x);
            else run = command(ev.id);
        }
    }
    ui_close(win);
    return 0;
}
