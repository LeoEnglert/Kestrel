/* Scripted input for screenshots and tests (see wm_script_run in wm.h). */
#include "gfx/png.h"
#include "loader/loader.h"
#include "core/paths.h"
#include "sched/sched.h"
#include "wm/wm_impl.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const struct { const char *name; u32 sc; } SCANCODES[] = {
    {"esc", KEY_ESC}, {"escape", KEY_ESC}, {"enter", KEY_ENTER}, {"return", KEY_ENTER},
    {"space", KEY_SPACE}, {"tab", KEY_TAB}, {"backspace", KEY_BACKSPACE},
    {"shift", KEY_LEFTSHIFT}, {"lshift", KEY_LEFTSHIFT}, {"rshift", KEY_RIGHTSHIFT},
    {"ctrl", KEY_LEFTCTRL}, {"lctrl", KEY_LEFTCTRL}, {"rctrl", KEY_RIGHTCTRL},
    {"alt", KEY_LEFTALT}, {"lalt", KEY_LEFTALT}, {"altgr", KEY_RIGHTALT}, {"ralt", KEY_RIGHTALT},
    {"super", KEY_LEFTMETA}, {"win", KEY_LEFTMETA}, {"capslock", KEY_CAPSLOCK},
    {"numlock", KEY_NUMLOCK}, {"minus", KEY_MINUS}, {"equal", KEY_EQUAL}, {"grave", KEY_GRAVE},
    {"leftbrace", KEY_LEFTBRACE}, {"rightbrace", KEY_RIGHTBRACE}, {"semicolon", KEY_SEMICOLON},
    {"apostrophe", KEY_APOSTROPHE}, {"backslash", KEY_BACKSLASH}, {"comma", KEY_COMMA},
    {"dot", KEY_DOT}, {"slash", KEY_SLASH}, {"102nd", KEY_102ND}, {"up", KEY_UP},
    {"down", KEY_DOWN}, {"left", KEY_LEFT}, {"right", KEY_RIGHT}, {"home", KEY_HOME},
    {"end", KEY_END}, {"pgup", KEY_PAGEUP}, {"pgdn", KEY_PAGEDOWN}, {"insert", KEY_INSERT},
    {"delete", KEY_DELETE}, {"kp0", KEY_KP0}, {"kpdot", KEY_KPDOT}, {"kpenter", KEY_KPENTER},
};

u32 wm_script_scancode(const char *name) {
    static const u8 letters[26] = {KEY_A, KEY_B, KEY_C, KEY_D, KEY_E, KEY_F, KEY_G, KEY_H, KEY_I,
                                   KEY_J, KEY_K, KEY_L, KEY_M, KEY_N, KEY_O, KEY_P, KEY_Q, KEY_R,
                                   KEY_S, KEY_T, KEY_U, KEY_V, KEY_W, KEY_X, KEY_Y, KEY_Z};
    if (name[0] && !name[1]) {
        if (name[0] >= 'a' && name[0] <= 'z') return letters[name[0] - 'a'];
        if (name[0] >= '1' && name[0] <= '9') return KEY_1 + (u32)(name[0] - '1');
        if (name[0] == '0') return KEY_0;
    }
    if ((name[0] == 'f' || name[0] == 'F') && name[1]) {
        int n = atoi(name + 1);
        if (n >= 1 && n <= 10) return KEY_F1 + (u32)(n - 1);
        if (n == 11) return KEY_F11;
        if (n == 12) return KEY_F12;
    }
    for (usize i = 0; i < K_ARRAY_LEN(SCANCODES); i++)
        if (!strcmp(SCANCODES[i].name, name)) return SCANCODES[i].sc;
    return 0;
}

typedef struct {
    wm *m;
    plat_display *d;
    u64 t;    /* virtual time for mouse events (double-click detection) */
    int x, y; /* pointer */
} script_ctx;

static void pump(script_ctx *c) {
    plat_event ev;
    while (plat_next_event(c->d, &ev)) wm_handle_event(c->m, &ev);
}

static void mouse(script_ctx *c, plat_event_type type, int x, int y, int button) {
    c->t += 20;
    c->x = x;
    c->y = y;
    plat_event ev = {.type = type, .time_ms = c->t, .x = x, .y = y, .button = button};
    plat_inject(c->d, &ev);
    pump(c);
}

static int cmp_u64(const void *x, const void *y) {
    u64 a = *(const u64 *)x, b = *(const u64 *)y;
    return a < b ? -1 : a > b;
}

/* latency N KEY (KST-64): N presses of KEY to the focused window; for each,
 * the time from the key until the composed screen shows a change (input to
 * pixel: the program got the key, drew, and the desktop composed it), and
 * the time composing the whole screen takes (frame time). Run a busy program next to
 * it to see that a hostile loop does not slow the desktop down. Printed as
 * "latency: ..." on stdout and to the log. */
static bool latency(script_ctx *c, int n, const char *key, int lineno) {
    u32 sc = wm_script_scancode(key);
    if (!sc || n < 1 || n > 1000) {
        K_ERROR("script", "line %d: latency N KEY (N 1..1000, a known key)", lineno);
        return false;
    }
    gfx_fb *fb = plat_framebuffer(c->d);
    usize bytes = (usize)fb->stride * (usize)fb->dh * 4;
    u32 *before = malloc(bytes);
    u64 *lat = calloc((usize)n, sizeof *lat), *frame = calloc(20, sizeof *frame);
    if (!before || !lat || !frame) { free(before), free(lat), free(frame); return false; }
    int nf = 0, lost = 0;
    for (int i = 0; i < n; i++) {
        wm_render(c->m, fb, NULL);
        memcpy(before, fb->pixels, bytes);
        u64 t0 = k_now_ns();
        plat_inject_key(c->d, sc, true);
        plat_inject_key(c->d, sc, false);
        pump(c);
        for (;;) {
            if (sched_current()) k_yield();
            pump(c);
            wm_render(c->m, fb, NULL);
            u64 f1 = k_now_ns();
            if (memcmp(before, fb->pixels, bytes)) { lat[i] = f1 - t0; break; }
            if (f1 - t0 > 2000000000ull) { lat[i] = f1 - t0; lost++; break; } /* nothing changed in 2 s */
        }
        if (sched_current()) sched_sleep_ms(20); /* typing speed, and the caret settles */
    }
    for (; nf < 20; nf++) { /* frame time: the whole screen composed */
        if (sched_current()) k_yield();
        wm_invalidate_all(c->m);
        u64 f0 = k_now_ns();
        wm_render(c->m, fb, NULL);
        frame[nf] = k_now_ns() - f0;
    }
    qsort(lat, (usize)n, sizeof *lat, cmp_u64);
    qsort(frame, (usize)nf, sizeof *frame, cmp_u64);
    char line[300];
    snprintf(line, sizeof line,
             "latency: %d keys: input to pixel median %.2f ms, 95%% %.2f ms, max %.2f ms; whole-screen frame median %.2f ms, max %.2f ms%s",
             n, lat[n / 2] / 1e6, lat[(n * 95) / 100 < n ? (n * 95) / 100 : n - 1] / 1e6, lat[n - 1] / 1e6,
             frame[nf / 2] / 1e6, frame[nf - 1] / 1e6, lost ? " (some keys showed nothing)" : "");
    K_INFO("script", "%s", line);
    printf("%s\n", line);
    fflush(stdout);
    free(before), free(lat), free(frame);
    return true;
}

static int parse_button(const char *s) {
    if (!s || !*s || !strcmp(s, "left")) return PLAT_BTN_LEFT;
    if (!strcmp(s, "right")) return PLAT_BTN_RIGHT;
    if (!strcmp(s, "middle")) return PLAT_BTN_MIDDLE;
    return 0;
}

static bool run_line(script_ctx *c, char *line, const char *shot_dir, int lineno) {
    char *argv[16];
    int argc = 0;
    char *save = NULL;
    for (char *tok = strtok_r(line, " \t\r", &save); tok && argc < 16;
         tok = strtok_r(NULL, " \t\r", &save))
        argv[argc++] = tok;
    if (argc == 0 || argv[0][0] == '#') return true;
    const char *cmd = argv[0];
    int a[5] = {0};
    for (int i = 1; i < argc && i <= 5; i++) a[i - 1] = atoi(argv[i]);

    if (!strcmp(cmd, "move") && argc == 3) {
        mouse(c, PLAT_EV_MOUSE_MOVE, a[0], a[1], 0);
    } else if ((!strcmp(cmd, "down") || !strcmp(cmd, "up")) && argc <= 2) {
        int b = parse_button(argc == 2 ? argv[1] : NULL);
        if (!b) goto bad;
        mouse(c, cmd[0] == 'd' ? PLAT_EV_MOUSE_DOWN : PLAT_EV_MOUSE_UP, c->x, c->y, b);
    } else if ((!strcmp(cmd, "click") || !strcmp(cmd, "dblclick")) && argc == 3) {
        int n = cmd[0] == 'd' ? 2 : 1;
        mouse(c, PLAT_EV_MOUSE_MOVE, a[0], a[1], 0);
        for (int i = 0; i < n; i++) {
            mouse(c, PLAT_EV_MOUSE_DOWN, a[0], a[1], PLAT_BTN_LEFT);
            mouse(c, PLAT_EV_MOUSE_UP, a[0], a[1], PLAT_BTN_LEFT);
        }
        c->t += 1000; /* the next click starts a new double-click pair */
    } else if (!strcmp(cmd, "drag") && (argc == 5 || argc == 6)) {
        int steps = argc == 6 ? K_MAX(a[4], 1) : 8;
        mouse(c, PLAT_EV_MOUSE_MOVE, a[0], a[1], 0);
        mouse(c, PLAT_EV_MOUSE_DOWN, a[0], a[1], PLAT_BTN_LEFT);
        for (int i = 1; i <= steps; i++)
            mouse(c, PLAT_EV_MOUSE_MOVE, a[0] + (a[2] - a[0]) * i / steps,
                  a[1] + (a[3] - a[1]) * i / steps, 0);
        mouse(c, PLAT_EV_MOUSE_UP, a[2], a[3], PLAT_BTN_LEFT);
        c->t += 1000;
    } else if (!strcmp(cmd, "glide") && (argc == 5 || argc == 6)) {
        int steps = argc == 6 ? K_MAX(a[4], 1) : 8;
        for (int i = 1; i <= steps; i++)
            mouse(c, PLAT_EV_MOUSE_MOVE, a[0] + (a[2] - a[0]) * i / steps,
                  a[1] + (a[3] - a[1]) * i / steps, 0);
    } else if (!strcmp(cmd, "wheel") && argc == 4) {
        c->t += 20;
        plat_event ev = {.type = PLAT_EV_WHEEL, .time_ms = c->t, .x = a[0], .y = a[1], .wheel_dy = a[2]};
        plat_inject(c->d, &ev);
        pump(c);
    } else if (!strcmp(cmd, "key") && argc >= 2) {
        u32 sc[15];
        for (int i = 1; i < argc; i++) {
            sc[i - 1] = wm_script_scancode(argv[i]);
            if (!sc[i - 1]) {
                K_ERROR("script", "line %d: unknown key '%s'", lineno, argv[i]);
                return false;
            }
        }
        for (int i = 0; i < argc - 1; i++) plat_inject_key(c->d, sc[i], true);
        for (int i = argc - 2; i >= 0; i--) plat_inject_key(c->d, sc[i], false);
        pump(c);
    } else if (!strcmp(cmd, "run") && argc >= 2) { /* start a program as Start > Run does */
        char home[1024], err[512];
        if (!k_path_from_host(k_path(KP_HOME), home, sizeof home)) snprintf(home, sizeof home, "/");
        kld_domain *d = kld_launch(argv[1], argc - 1, (const char *const *)argv + 1, home, NULL, NULL, NULL, err, sizeof err);
        if (!d) { K_WARN("script", "line %d: %s: %s", lineno, argv[1], err); return false; }
        kld_domain_set_auto_release(d, true);
    } else if (!strcmp(cmd, "clock") && argc == 2) {
        int h, mi;
        if (sscanf(argv[1], "%d:%d", &h, &mi) != 2) goto bad;
        wm_set_clock(c->m, h, mi);
    } else if (!strcmp(cmd, "wait") && argc == 2) {
        c->t += (u64)K_MAX(a[0], 0);
        if (sched_current()) sched_sleep_ms((u64)K_MAX(a[0], 0)); /* on the scheduler: let other tasks run */
    } else if (!strcmp(cmd, "latency") && argc == 3) { /* latency N KEY (KST-64) */
        if (!latency(c, (int)a[0], argv[2], lineno)) return false;
    } else if (!strcmp(cmd, "shot") && argc == 2) {
        char path[1024];
        if (argv[1][0] == '/' || !shot_dir || !*shot_dir) snprintf(path, sizeof path, "%s", argv[1]);
        else snprintf(path, sizeof path, "%s/%s", shot_dir, argv[1]);
        gfx_fb *fb = plat_framebuffer(c->d);
        wm_render(c->m, fb, NULL);
        if (!gfx_png_write(fb, path)) return false;
        K_INFO("script", "wrote %s", path);
    } else {
        goto bad;
    }
    if (sched_current()) k_yield(); /* a script on the scheduler lets the desktop and shell tasks run */
    return true;
bad:
    K_ERROR("script", "line %d: cannot parse command '%s'", lineno, cmd);
    return false;
}

bool wm_script_run(wm *m, plat_display *d, const char *script, const char *shot_dir) {
    script_ctx c = {m, d, 1000000, m->cx, m->cy};
    char *copy = k_xstrdup(script);
    bool ok = true;
    int lineno = 0;
    for (char *p = copy; ok && p && *p;) {
        char *nl = strchr(p, '\n');
        if (nl) *nl = 0;
        lineno++;
        ok = run_line(&c, p, shot_dir, lineno);
        p = nl ? nl + 1 : NULL;
    }
    free(copy);
    return ok;
}
