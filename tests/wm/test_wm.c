/* Window manager behaviour via injected events: focus, z-order, drag,
 * resize, minimise/maximise/restore, close, taskbar, Start menu, damage,
 * client event routing and the screenshot script runner. */
#include "ktest.h"
#include "gfx/theme.h"
#include "wm/wm.h"
#include "wm/wm_impl.h"

/* windows drawn by the window manager itself, for these tests only (all
 * of Kestrel's own windows are programs, KST-161) */
void wm_demo_populate(wm *m);
#include "demo_windows.c"

#include <stdint.h>

#define SW 800
#define SH 600

static u64 g_time = 10000;

static void send(wm *m, plat_event_type t, int x, int y, int button) {
    g_time += 20;
    plat_event ev = {.type = t, .time_ms = g_time, .x = x, .y = y, .button = button};
    wm_handle_event(m, &ev);
}
static void click(wm *m, int x, int y) {
    send(m, PLAT_EV_MOUSE_MOVE, x, y, 0);
    send(m, PLAT_EV_MOUSE_DOWN, x, y, PLAT_BTN_LEFT);
    send(m, PLAT_EV_MOUSE_UP, x, y, PLAT_BTN_LEFT);
    g_time += 1000; /* never part of a double click */
}
static void drag(wm *m, int x0, int y0, int x1, int y1) {
    send(m, PLAT_EV_MOUSE_MOVE, x0, y0, 0);
    send(m, PLAT_EV_MOUSE_DOWN, x0, y0, PLAT_BTN_LEFT);
    send(m, PLAT_EV_MOUSE_MOVE, (x0 + x1) / 2, (y0 + y1) / 2, 0);
    send(m, PLAT_EV_MOUSE_MOVE, x1, y1, 0);
    send(m, PLAT_EV_MOUSE_UP, x1, y1, PLAT_BTN_LEFT);
    g_time += 1000;
}
static void key(wm *m, u32 keysym, u32 mods) {
    plat_event ev = {.type = PLAT_EV_KEY_DOWN, .time_ms = ++g_time, .keysym = keysym, .mods = mods};
    wm_handle_event(m, &ev);
    ev.type = PLAT_EV_KEY_UP;
    wm_handle_event(m, &ev);
}

/* A client that records what it receives. */
typedef struct {
    int events, downs, ups, texts, keys, paints, destroyed;
    int last_x, last_y;
    bool veto_close;
    bool close_on_click;
} probe;

static bool probe_event(wm_window *w, const plat_event *ev, void *user) {
    probe *p = user;
    p->events++;
    if (ev->type == PLAT_EV_MOUSE_DOWN) p->downs++;
    if (ev->type == PLAT_EV_MOUSE_UP) {
        p->ups++;
        if (p->close_on_click) wm_window_close(w); /* destroys itself mid-dispatch */
    }
    if (ev->type == PLAT_EV_TEXT) p->texts++;
    if (ev->type == PLAT_EV_KEY_DOWN) p->keys++;
    p->last_x = ev->x;
    p->last_y = ev->y;
    return true;
}
static void probe_paint(wm_window *w, gfx_fb *fb, gfx_rect c, void *user) {
    (void)w;
    ((probe *)user)->paints++;
    gfx_fill_rect(fb, c, GFX_HEX(0x00FF00));
}
static bool probe_close(wm_window *w, void *user) { (void)w; return !((probe *)user)->veto_close; }
static void probe_destroy(wm_window *w, void *user) { (void)w; ((probe *)user)->destroyed++; }

static wm_window *mkwin(wm *m, const char *title, gfx_rect r, unsigned style, probe *p) {
    return wm_window_create(m, &(wm_window_desc){
                                   .title = title, .rect = r, .style = style,
                                   .paint = probe_paint, .event = probe_event,
                                   .close = probe_close, .destroy = probe_destroy, .user = p});
}

static gfx_rect center_of(gfx_rect r) { return (gfx_rect){r.x + r.w / 2, r.y + r.h / 2, 0, 0}; }

KTEST(create_focus_and_zorder) {
    wm *m = wm_create(SW, SH);
    probe pa = {0}, pb = {0};
    wm_window *a = mkwin(m, "A", (gfx_rect){10, 10, 300, 200}, WM_STYLE_MAIN, &pa);
    wm_window *b = mkwin(m, "B", (gfx_rect){100, 100, 300, 200}, WM_STYLE_MAIN, &pb);
    KCHECK(wm_active_window(m) == b);
    KCHECK_EQ(wm_window_z_index(b), 1);
    KCHECK(wm_find_window(m, "A") == a);
    /* Click a visible part of A: it comes to the front and gets the focus. */
    click(m, 50, 150);
    KCHECK(wm_active_window(m) == a);
    KCHECK(wm_window_at_z(m, 1) == a);
    KCHECK(wm_window_is_active(a) && !wm_window_is_active(b));
    KCHECK_EQ(pa.downs, 1); /* client got the click */
    /* Client coordinates are relative to the client area. */
    gfx_rect ca = wm_window_client_rect(a);
    KCHECK_EQ(pa.last_x, 50 - ca.x);
    KCHECK_EQ(pa.last_y, 150 - ca.y);
    /* Clicking the desktop removes the focus. */
    click(m, 700, 500);
    KCHECK(wm_active_window(m) == NULL);
    wm_destroy(m);
    KCHECK_EQ(pa.destroyed, 1);
    KCHECK_EQ(pb.destroyed, 1);
}

KTEST(hit_test_parts) {
    wm *m = wm_create(SW, SH);
    probe p = {0};
    wm_window *w = mkwin(m, "W", (gfx_rect){100, 100, 300, 200}, WM_STYLE_MAIN, &p);
    KCHECK_EQ(wm_hit_test(m, 50, 50).part, WM_PART_NONE);
    KCHECK_EQ(wm_hit_test(m, 200, 110).part, WM_PART_CAPTION);
    KCHECK_EQ(wm_hit_test(m, 200, 200).part, WM_PART_CLIENT);
    KCHECK_EQ(wm_hit_test(m, 106, 106).part, WM_PART_ICON);
    gfx_rect cl = wm_window_part_rect(w, WM_PART_CLOSE);
    KCHECK_EQ(cl.w, THEME_CAPTION_BTN_W);
    KCHECK_EQ(cl.x + cl.w, 100 + 300 - 4 - 2); /* 2 px from the caption end */
    KCHECK_EQ(wm_hit_test(m, cl.x + 3, cl.y + 3).part, WM_PART_CLOSE);
    gfx_rect mx = wm_window_part_rect(w, WM_PART_MAXIMIZE);
    gfx_rect mn = wm_window_part_rect(w, WM_PART_MINIMIZE);
    KCHECK_EQ(mx.x + mx.w + 2, cl.x);
    KCHECK_EQ(mn.x + mn.w, mx.x);
    KCHECK_EQ(wm_hit_test(m, 100, 200).part, WM_PART_LEFT);
    KCHECK_EQ(wm_hit_test(m, 399, 200).part, WM_PART_RIGHT);
    KCHECK_EQ(wm_hit_test(m, 250, 299).part, WM_PART_BOTTOM);
    KCHECK_EQ(wm_hit_test(m, 250, 100).part, WM_PART_TOP);
    KCHECK_EQ(wm_hit_test(m, 399, 299).part, WM_PART_BOTTOMRIGHT);
    KCHECK_EQ(wm_hit_test(m, 101, 101).part, WM_PART_TOPLEFT);
    KCHECK_EQ(wm_hit_test(m, 398, 290).part, WM_PART_BOTTOMRIGHT); /* corner zone */
    KCHECK_EQ(wm_hit_test(m, 30, SH - 10).part, WM_PART_START);
    KCHECK_EQ(wm_hit_test(m, SW - 20, SH - 10).part, WM_PART_TRAY);
    wm_hit h = wm_hit_test(m, center_of(wm_task_button_rect(m, w)).x, SH - 10);
    KCHECK_EQ(h.part, WM_PART_TASKBUTTON);
    KCHECK(h.window == w);
    /* Dialog: 3-px frame that does not resize, no min/max buttons. */
    probe q = {0};
    wm_window *d = mkwin(m, "D", (gfx_rect){500, 50, 200, 120}, WM_STYLE_DIALOG, &q);
    KCHECK_EQ(wm_hit_test(m, 500, 100).part, WM_PART_FRAME);
    KCHECK(gfx_rect_empty(wm_window_part_rect(d, WM_PART_MAXIMIZE)));
    KCHECK_EQ(wm_window_client_rect(d).x, 503);
    KCHECK_EQ(wm_window_client_rect(d).y, 50 + 3 + THEME_CAPTION_H + 1);
    wm_destroy(m);
}

KTEST(drag_moves_window) {
    wm *m = wm_create(SW, SH);
    probe p = {0};
    wm_window *w = mkwin(m, "W", (gfx_rect){100, 100, 300, 200}, WM_STYLE_MAIN, &p);
    drag(m, 200, 110, 250, 180);
    KCHECK(gfx_rect_eq(wm_window_rect(w), (gfx_rect){150, 170, 300, 200}));
    /* The pointer is confined to the work area during the drag. */
    drag(m, 300, 180, 300, SH + 100);
    KCHECK_EQ(wm_window_rect(w).y, 170 + (SH - WM_TASKBAR_H - 1) - 180);
    KCHECK_EQ(p.downs, 0); /* caption drags never reach the client */
    wm_destroy(m);
}

KTEST(resize_by_borders) {
    wm *m = wm_create(SW, SH);
    probe p = {0};
    wm_window *w = mkwin(m, "W", (gfx_rect){100, 100, 300, 200}, WM_STYLE_MAIN, &p);
    drag(m, 399, 299, 449, 339); /* bottom-right corner */
    KCHECK(gfx_rect_eq(wm_window_rect(w), (gfx_rect){100, 100, 350, 240}));
    drag(m, 100, 200, 130, 200); /* left edge inwards */
    KCHECK(gfx_rect_eq(wm_window_rect(w), (gfx_rect){130, 100, 320, 240}));
    drag(m, 130, 200, 600, 200); /* far past the right: clamps to min width */
    KCHECK_EQ(wm_window_rect(w).w, 112);
    KCHECK_EQ(wm_window_rect(w).x + wm_window_rect(w).w, 450);
    /* Dialog frames do not resize. */
    probe q = {0};
    wm_window *d = mkwin(m, "D", (gfx_rect){500, 300, 200, 120}, WM_STYLE_DIALOG, &q);
    drag(m, 699, 419, 760, 480);
    KCHECK(gfx_rect_eq(wm_window_rect(d), (gfx_rect){500, 300, 200, 120}));
    wm_destroy(m);
}

KTEST(minimize_and_taskbar_restore) {
    wm *m = wm_create(SW, SH);
    probe pa = {0}, pb = {0};
    wm_window *a = mkwin(m, "A", (gfx_rect){10, 10, 300, 200}, WM_STYLE_MAIN, &pa);
    wm_window *b = mkwin(m, "B", (gfx_rect){100, 100, 300, 200}, WM_STYLE_MAIN, &pb);
    gfx_rect mn = wm_window_part_rect(b, WM_PART_MINIMIZE);
    click(m, mn.x + 5, mn.y + 5);
    KCHECK(wm_window_is_minimized(b));
    KCHECK(wm_active_window(m) == a); /* focus passes to the next window */
    KCHECK(wm_hit_test(m, 350, 250).window != b);
    /* Task button of a minimised window restores and activates it. */
    gfx_rect tb = wm_task_button_rect(m, b);
    click(m, tb.x + 5, tb.y + 5);
    KCHECK(!wm_window_is_minimized(b));
    KCHECK(wm_active_window(m) == b);
    /* Task button of the active window minimises it. */
    click(m, tb.x + 5, tb.y + 5);
    KCHECK(wm_window_is_minimized(b));
    /* Task button of an inactive window activates it. */
    click(m, tb.x + 5, tb.y + 5);
    gfx_rect ta = wm_task_button_rect(m, a);
    click(m, ta.x + 5, ta.y + 5);
    KCHECK(wm_active_window(m) == a);
    KCHECK(wm_window_at_z(m, 1) == a);
    wm_destroy(m);
}

KTEST(caption_button_needs_release_inside) {
    wm *m = wm_create(SW, SH);
    probe p = {0};
    wm_window *w = mkwin(m, "W", (gfx_rect){100, 100, 300, 200}, WM_STYLE_MAIN, &p);
    gfx_rect cl = wm_window_part_rect(w, WM_PART_CLOSE);
    drag(m, cl.x + 5, cl.y + 5, cl.x - 40, cl.y + 60); /* press, slide off, release */
    KCHECK_EQ(wm_window_count(m), 1);
    KCHECK_EQ(p.destroyed, 0);
    click(m, cl.x + 5, cl.y + 5);
    KCHECK_EQ(wm_window_count(m), 0);
    KCHECK_EQ(p.destroyed, 1);
    wm_destroy(m);
}

KTEST(maximize_restore) {
    wm *m = wm_create(SW, SH);
    probe p = {0};
    wm_window *w = mkwin(m, "W", (gfx_rect){100, 100, 300, 200}, WM_STYLE_MAIN, &p);
    gfx_rect mx = wm_window_part_rect(w, WM_PART_MAXIMIZE);
    click(m, mx.x + 5, mx.y + 5);
    KCHECK(wm_window_is_maximized(w));
    gfx_rect wa = wm_work_area(m);
    KCHECK(gfx_rect_eq(wm_window_rect(w), (gfx_rect){-4, -4, wa.w + 8, wa.h + 8}));
    KCHECK(gfx_rect_eq(wm_window_client_rect(w),
                       (gfx_rect){0, THEME_CAPTION_H + 1, wa.w, wa.h - THEME_CAPTION_H - 1}));
    /* A maximised window cannot be dragged. */
    drag(m, 300, 5, 350, 100);
    KCHECK(wm_window_is_maximized(w));
    KCHECK_EQ(wm_window_rect(w).x, -4);
    /* Double-click on the caption restores. */
    send(m, PLAT_EV_MOUSE_DOWN, 300, 5, PLAT_BTN_LEFT);
    send(m, PLAT_EV_MOUSE_UP, 300, 5, PLAT_BTN_LEFT);
    send(m, PLAT_EV_MOUSE_DOWN, 300, 5, PLAT_BTN_LEFT);
    send(m, PLAT_EV_MOUSE_UP, 300, 5, PLAT_BTN_LEFT);
    KCHECK(!wm_window_is_maximized(w));
    KCHECK(gfx_rect_eq(wm_window_rect(w), (gfx_rect){100, 100, 300, 200}));
    /* Two slow clicks are not a double click. */
    click(m, 200, 110);
    click(m, 200, 110);
    KCHECK(!wm_window_is_maximized(w));
    wm_destroy(m);
}

KTEST(close_veto_alt_f4_and_self_destroy) {
    wm *m = wm_create(SW, SH);
    probe p = {0}, q = {0};
    wm_window *a = mkwin(m, "A", (gfx_rect){10, 10, 300, 200}, WM_STYLE_MAIN, &p);
    p.veto_close = true;
    key(m, KSYM_F1 + 3, PLAT_MOD_ALT);
    KCHECK_EQ(wm_window_count(m), 1);
    p.veto_close = false;
    key(m, KSYM_F1 + 3, PLAT_MOD_ALT);
    KCHECK_EQ(wm_window_count(m), 0);
    KCHECK_EQ(p.destroyed, 1);
    (void)a;
    /* A window that closes itself from inside its own event handler. */
    q.close_on_click = true;
    wm_window *b = mkwin(m, "B", (gfx_rect){10, 10, 300, 200}, WM_STYLE_MAIN, &q);
    gfx_rect c = wm_window_client_rect(b);
    click(m, c.x + 10, c.y + 10);
    KCHECK_EQ(q.destroyed, 1);
    KCHECK_EQ(wm_window_count(m), 0);
    KCHECK(wm_active_window(m) == NULL);
    wm_destroy(m);
}

KTEST(keyboard_routing_and_alt_tab) {
    wm *m = wm_create(SW, SH);
    probe pa = {0}, pb = {0};
    wm_window *a = mkwin(m, "A", (gfx_rect){10, 10, 300, 200}, WM_STYLE_MAIN, &pa);
    wm_window *b = mkwin(m, "B", (gfx_rect){100, 100, 300, 200}, WM_STYLE_MAIN, &pb);
    plat_event t = {.type = PLAT_EV_TEXT, .text = "ä"};
    wm_handle_event(m, &t);
    KCHECK_EQ(pb.texts, 1);
    KCHECK_EQ(pa.texts, 0);
    key(m, KSYM_TAB, PLAT_MOD_ALT);
    KCHECK(wm_active_window(m) == a);
    key(m, KSYM_TAB, PLAT_MOD_ALT);
    KCHECK(wm_active_window(m) == b);
    key(m, 'x', 0);
    KCHECK_EQ(pb.keys, 1);
    wm_destroy(m);
}

KTEST(start_menu_and_shutdown) {
    wm *m = wm_create(SW, SH);
    probe p = {0};
    mkwin(m, "W", (gfx_rect){100, 100, 300, 200}, WM_STYLE_MAIN, &p);
    gfx_rect sb = wm_start_button_rect(m);
    click(m, sb.x + 5, sb.y + 5);
    KCHECK(wm_start_menu_open(m));
    key(m, KSYM_ESCAPE, 0);
    KCHECK(!wm_start_menu_open(m));
    key(m, KSYM_ESCAPE, PLAT_MOD_CTRL);
    KCHECK(wm_start_menu_open(m));
    /* A click outside closes the menu and is swallowed. */
    click(m, 200, 200);
    KCHECK(!wm_start_menu_open(m));
    KCHECK_EQ(p.downs, 0);
    /* The last item is "Shut Down...". */
    click(m, sb.x + 5, sb.y + 5);
    int x = 60, y = SH - WM_TASKBAR_H - 10;
    wm_hit h = wm_hit_test(m, x, y);
    KCHECK_EQ(h.part, WM_PART_START_MENU);
    KCHECK(h.index >= 0);
    click(m, x, y);
    KCHECK(wm_quit_requested(m));
    KCHECK(!wm_start_menu_open(m));
    wm_destroy(m);
}

/* ---- KST-108: Start > Programs with a real (moving) pointer ---------------- */
static int g_runs[3];

static void run_prog(wm *m, void *ud) {
    (void)m;
    g_runs[(int)(intptr_t)ud]++;
}
/* Centre of Start menu item `i` (Programs 0, Documents 1, Settings 2). */
static gfx_rect menu_item_center(const wm *m, int i) {
    gfx_rect mr = wm_start_menu_rect(m);
    return (gfx_rect){mr.x + 3 + 21 + 40, mr.y + 3 + i * 26 + 13, 0, 0};
}
/* Centre of program `i` of the Programs submenu. */
static gfx_rect prog_center(const wm *m, int i) {
    gfx_rect pr = wm_programs_rect(m);
    return (gfx_rect){pr.x + 40, pr.y + 3 + i * 26 + 13, 0, 0};
}
static int hit_index(const wm *m, int x, int y) { return wm_hit_test(m, x, y).index; }
static void open_menu_and_hover_programs(wm *m, const gfx_rect *sb, const gfx_rect *programs) {
    click(m, sb->x + 5, sb->y + 5);
    send(m, PLAT_EV_MOUSE_MOVE, programs->x, programs->y, 0);
}

/* The reported bug at the product owner's size and at the size the scripted
 * demo used: the geometry is the same, a pointer moving one pixel at a time
 * from "Programs" to the submenu closed it on the menu border in between. */
static void check_programs_paths(int sw, int sh) {
    wm *m = wm_create(sw, sh);
    const char *names[] = {"Kestrel Shell", "hello", "crash"};
    for (int i = 0; i < 3; i++) {
        KCHECK(wm_add_program(m, names[i], NULL, run_prog, (void *)(intptr_t)i) >= 0);
        g_runs[i] = 0;
    }
    gfx_rect sb = wm_start_button_rect(m);
    gfx_rect programs = menu_item_center(m, 0), documents = menu_item_center(m, 1), settings = menu_item_center(m, 2);
    gfx_rect shell = prog_center(m, 0), hello = prog_center(m, 1), crash = prog_center(m, 2);
    gfx_rect pr = wm_programs_rect(m);

    /* Slow pointer: Start, onto "Programs" (the submenu opens), then one pixel
     * at a time rightwards to "Kestrel Shell". Every position keeps the submenu
     * open, also the menu border between item and submenu (x 174..179). */
    open_menu_and_hover_programs(m, &sb, &programs);
    KCHECK_EQ(hit_index(m, programs.x, programs.y), 0);
    KCHECK_EQ(hit_index(m, shell.x, shell.y), WM_PROG_BASE + 0); /* submenu is shown */
    for (int x = programs.x + 1; x <= shell.x; x++) {
        send(m, PLAT_EV_MOUSE_MOVE, x, programs.y, 0);
        if (hit_index(m, x, programs.y) < 0) { /* "no item": the submenu is gone */
            KCHECK_EQ(hit_index(m, shell.x, shell.y), WM_PROG_BASE + 0);
            KCHECK_EQ(x, -1);
        }
    }
    KCHECK_EQ(hit_index(m, shell.x, shell.y), WM_PROG_BASE + 0);
    click(m, shell.x, shell.y);
    KCHECK_EQ(g_runs[0], 1);
    KCHECK(!wm_start_menu_open(m));

    /* Slow pointer down to "hello": right along the "Programs" row, then down. */
    open_menu_and_hover_programs(m, &sb, &programs);
    send(m, PLAT_EV_MOUSE_MOVE, shell.x, programs.y, 0);
    for (int y = programs.y + 1; y <= hello.y; y++) send(m, PLAT_EV_MOUSE_MOVE, hello.x, y, 0);
    KCHECK_EQ(hit_index(m, hello.x, hello.y), WM_PROG_BASE + 1);
    click(m, hello.x, hello.y);
    KCHECK_EQ(g_runs[1], 1);
    KCHECK(!wm_start_menu_open(m));

    /* Quick pointer: one jump from "Programs" onto "crash". */
    open_menu_and_hover_programs(m, &sb, &programs);
    send(m, PLAT_EV_MOUSE_MOVE, crash.x, crash.y, 0);
    KCHECK_EQ(hit_index(m, crash.x, crash.y), WM_PROG_BASE + 2);
    click(m, crash.x, crash.y);
    KCHECK_EQ(g_runs[2], 1);
    KCHECK(!wm_start_menu_open(m));

    /* Leave the submenu sideways (it stays) and come back; move on to
     * "Documents" (the submenu closes) and back to "Programs" (it reopens). */
    open_menu_and_hover_programs(m, &sb, &programs);
    send(m, PLAT_EV_MOUSE_MOVE, crash.x, crash.y, 0);
    send(m, PLAT_EV_MOUSE_MOVE, pr.x + pr.w + 30, crash.y, 0);
    send(m, PLAT_EV_MOUSE_MOVE, crash.x, crash.y, 0);
    KCHECK_EQ(hit_index(m, crash.x, crash.y), WM_PROG_BASE + 2);
    send(m, PLAT_EV_MOUSE_MOVE, documents.x, documents.y, 0);
    KCHECK_EQ(hit_index(m, documents.x, documents.y), 1);
    KCHECK(hit_index(m, crash.x, crash.y) < WM_PROG_BASE); /* not a program: hidden */
    send(m, PLAT_EV_MOUSE_MOVE, programs.x, programs.y, 0);
    KCHECK_EQ(hit_index(m, crash.x, crash.y), WM_PROG_BASE + 2);
    send(m, PLAT_EV_MOUSE_MOVE, crash.x, crash.y, 0);
    KCHECK_EQ(hit_index(m, crash.x, crash.y), WM_PROG_BASE + 2);

    /* "Settings" is a stub submenu: clicking keeps the menu open, highlighted. */
    send(m, PLAT_EV_MOUSE_MOVE, settings.x, settings.y, 0);
    click(m, settings.x, settings.y);
    KCHECK(wm_start_menu_open(m));
    KCHECK_EQ(hit_index(m, settings.x, settings.y), 2);
    KCHECK_EQ(g_runs[0] + g_runs[1] + g_runs[2], 3);
    key(m, KSYM_ESCAPE, 0);
    KCHECK(!wm_start_menu_open(m));

    /* Shut Down. */
    click(m, sb.x + 5, sb.y + 5);
    click(m, 60, sh - WM_TASKBAR_H - 16); /* last item: "Shut Down..." */
    KCHECK(wm_quit_requested(m));
    KCHECK(!wm_start_menu_open(m));
    wm_destroy(m);
}

KTEST(start_menu_programs_moving_pointer_1280x720) { check_programs_paths(1280, 720); }
KTEST(start_menu_programs_moving_pointer_1024x768) { check_programs_paths(1024, 768); }

KTEST(damage_is_local) {
    wm *m = wm_create(SW, SH);
    gfx_fb *fb = gfx_fb_create(SW, SH);
    probe p = {0};
    mkwin(m, "W", (gfx_rect){100, 100, 300, 200}, WM_STYLE_MAIN, &p);
    gfx_damage dmg;
    KCHECK(wm_render(m, fb, &dmg));
    KCHECK_EQ(dmg.count, 1);
    KCHECK(gfx_rect_eq(dmg.rects[0], (gfx_rect){0, 0, SW, SH})); /* first frame: all */
    KCHECK_EQ(gfx_get_pixel(fb, 5, 5), THEME_DESKTOP);
    KCHECK(p.paints >= 1);
    KCHECK(!wm_render(m, fb, &dmg)); /* nothing changed */
    KCHECK_EQ(dmg.count, 0);
    /* Moving the pointer over the desktop only repaints the cursor area. */
    send(m, PLAT_EV_MOUSE_MOVE, 600, 400, 0);
    wm_render(m, fb, NULL);
    int paints = p.paints;
    send(m, PLAT_EV_MOUSE_MOVE, 610, 405, 0);
    KCHECK(wm_render(m, fb, &dmg));
    KCHECK(gfx_damage_area(&dmg) <= 2 * 12 * 19);
    KCHECK_EQ(p.paints, paints); /* the window was not repainted */
    KCHECK_EQ(gfx_get_pixel(fb, 610, 405), GFX_HEX(0x000000)); /* cursor tip */
    /* The clock only damages the tray. */
    wm_set_clock(m, 9, 41);
    KCHECK(wm_render(m, fb, &dmg));
    KCHECK(gfx_rect_contains_rect((gfx_rect){SW / 2, SH - WM_TASKBAR_H, SW / 2, WM_TASKBAR_H},
                                  gfx_damage_bounds(&dmg)));
    wm_set_clock(m, 9, 41);
    KCHECK(!wm_needs_render(m));
    /* Leaving the host window hides the cursor. */
    send(m, PLAT_EV_MOUSE_LEAVE, 0, 0, 0);
    wm_render(m, fb, NULL);
    KCHECK_EQ(gfx_get_pixel(fb, 610, 405), THEME_DESKTOP);
    gfx_fb_destroy(fb);
    wm_destroy(m);
}

KTEST(render_frame_pixels) {
    wm *m = wm_create(SW, SH);
    gfx_fb *fb = gfx_fb_create(SW, SH);
    probe p = {0};
    mkwin(m, "W", (gfx_rect){100, 100, 300, 200}, WM_STYLE_MAIN, &p);
    send(m, PLAT_EV_MOUSE_LEAVE, 0, 0, 0);
    wm_render(m, fb, NULL);
    KCHECK_EQ(gfx_get_pixel(fb, 100, 100), THEME_LIGHT);
    KCHECK_EQ(gfx_get_pixel(fb, 101, 101), THEME_HIGHLIGHT);
    KCHECK_EQ(gfx_get_pixel(fb, 399, 299), THEME_DARK_SHADOW);
    KCHECK_EQ(gfx_get_pixel(fb, 104, 104), THEME_ACTIVE_CAPTION_1);   /* caption start */
    KCHECK_EQ(gfx_get_pixel(fb, 200, 200), GFX_HEX(0x00FF00));        /* client paint */
    KCHECK_EQ(gfx_get_pixel(fb, 0, SH - WM_TASKBAR_H + 1), THEME_HIGHLIGHT); /* taskbar edge */
    wm_destroy(m);
    gfx_fb_destroy(fb);
}

KTEST(demo_script_runs) {
    plat_config cfg = {1024, 768, false, "t", "de", false, 0};
    plat_display *d = plat_open("headless", &cfg);
    wm *m = wm_create(1024, 768);
    wm_demo_populate(m);
    KCHECK_EQ(wm_window_count(m), 2); /* Welcome, About (Notes is a program now) */
    const char *script =
        "# comment\n"
        "clock 07:30\n"
        "drag 200 40 260 100\n"
        "click 300 300\n"
        "key shift g\n"
        "key altgr q\n"
        "key equal\n"
        "key e\n"
        "key backspace\n";
    KCHECK(wm_script_run(m, d, script, NULL));
    wm_window *w = wm_find_window(m, "Welcome to Kestrel");
    KCHECK(w != NULL);
    if (w) KCHECK_EQ(wm_window_rect(w).x, 36 + 60);
    KCHECK(!wm_script_run(m, d, "bogus 1 2\n", NULL));
    KCHECK(!wm_script_run(m, d, "key nosuchkey\n", NULL));
    /* Close the About box with Enter, the Welcome window with its button. */
    wm_window *about = wm_find_window(m, "About Kestrel");
    if (about) wm_window_activate(about);
    KCHECK(wm_script_run(m, d, "key enter\n", NULL));
    KCHECK(wm_find_window(m, "About Kestrel") == NULL);
    wm_destroy(m);
    plat_close(d);
}

KTEST_MAIN()
