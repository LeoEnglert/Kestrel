/* Kestrel runtime entry point.
 *
 * Opens the display (X11 window or headless), shows the desktop with demo
 * windows and runs everything on the scheduler (KST-98): a desktop task drains
 * the platform events, repaints and waits (epoll on the display's fd through
 * an input task, timers for the clock), the Kestrel Shell window runs ksh as
 * another task, so programs never block the desktop. Headless screenshots
 * and the WM input script run on the same scheduler. */
#include "ui/kapi_ui.h"
#include "gpu/kapi_gpu.h"
#include "core/core.h"
#include "gfx/png.h"
#include "gfx/font.h"
#include "loader/loader.h"
#include "loader/users.h"
#include "net/net.h"
#include "platform/platform.h"
#include "platform/power.h"
#include "sched/sched.h"
#include "core/paths.h"
#include "wm/wm.h"

#include <dirent.h>
#include <errno.h>
#include <unistd.h>
#include <sys/stat.h>
#include "init/init.h"

#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <time.h>

typedef struct {
    int width, height;
    bool exact_size;
    bool fullscreen;
    bool headless;
    const char *screenshot;
    const char *script;
    const char *shot_dir;
    const char *kbd;
    int clock_h, clock_m; /* fixed clock (-1 = real time) */
    bool demo;
    bool native; /* own the machine: DRM/KMS + evdev (default as PID 1) */
} options;

static void usage(void) {
    fprintf(stderr,
            "usage: kestrel [options]\n"
            "  --console           no GUI: run programs from the terminal (see --help below)\n"
            "  --window            run in a window instead of fullscreen\n"
            "  --size WxH          window size (implies --window; default 1024x768)\n"
            "  --headless          render without X11 (for screenshots/tests)\n"
            "  --screenshot FILE   write a PNG of the final screen and exit\n"
            "  --script FILE       run a WM input script (see wm.h) before the screenshot\n"
            "  --shot-dir DIR      directory for 'shot' commands in scripts (default .)\n"
            "  --clock HH:MM       show a fixed time instead of the real clock\n"
            "  --kbd LAYOUT        keyboard layout: de (default) or us\n"
            "  --no-demo           start with an empty desktop\n"
            "  --native            draw on DRM/KMS and read evdev input (no X11)\n");
}

static bool parse_args(int argc, char **argv, options *o) {
    *o = (options){1024, 768, false, true, false, NULL, NULL, ".", NULL, -1, -1, true, false}; /* kbd NULL: the saved one, or German */
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        const char *v = i + 1 < argc ? argv[i + 1] : NULL;
        if (!strcmp(a, "--headless")) o->headless = true;
        else if (!strcmp(a, "--no-demo")) o->demo = false;
        else if (!strcmp(a, "--window")) o->fullscreen = false;
        else if (!strcmp(a, "--native")) o->native = true;
        else if (!strcmp(a, "--help") || !strcmp(a, "-h")) return false;
        else if (v && !strcmp(a, "--size")) {
            if (sscanf(v, "%dx%d", &o->width, &o->height) != 2 || o->width < 320 ||
                o->height < 240 || o->width > 8192 || o->height > 8192) {
                fprintf(stderr, "kestrel: bad --size '%s'\n", v);
                return false;
            }
            o->exact_size = true;
            o->fullscreen = false;
            i++;
        } else if (v && !strcmp(a, "--screenshot")) { o->screenshot = v; i++; }
        else if (v && !strcmp(a, "--script")) { o->script = v; i++; }
        else if (v && !strcmp(a, "--shot-dir")) { o->shot_dir = v; i++; }
        else if (v && !strcmp(a, "--kbd")) { o->kbd = v; i++; }
        else if (v && !strcmp(a, "--clock")) {
            if (sscanf(v, "%d:%d", &o->clock_h, &o->clock_m) != 2) {
                fprintf(stderr, "kestrel: bad --clock '%s'\n", v);
                return false;
            }
            i++;
        } else {
            fprintf(stderr, "kestrel: unknown or incomplete option '%s'\n", a);
            return false;
        }
    }
    return true;
}

static char *read_file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    usize cap = 4096, len = 0;
    char *buf = k_xmalloc(cap);
    usize n;
    while ((n = fread(buf + len, 1, cap - len - 1, f)) > 0) {
        len += n;
        if (cap - len - 1 == 0) buf = k_xrealloc(buf, cap *= 2);
    }
    fclose(f);
    buf[len] = 0;
    return buf;
}

/* Set by SIGINT/SIGTERM; the main loop exits cleanly when it sees it. */
static volatile sig_atomic_t g_stop;
/* Owned by main: the process exit status (script / screenshot failures). */
static int g_rc;

static void on_signal(int sig) {
    (void)sig;
    g_stop = 1;
}

/* Update the taskbar clock; returns ms until the next minute starts. */
static int update_clock(wm *m, const options *o) {
    if (o->clock_h >= 0) {
        wm_set_clock(m, o->clock_h, o->clock_m);
        return -1;
    }
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    struct tm tm;
    localtime_r(&ts.tv_sec, &tm);
    wm_set_clock(m, tm.tm_hour, tm.tm_min);
    int ms_into_minute = tm.tm_sec * 1000 + (int)(ts.tv_nsec / 1000000);
    return K_MAX(60000 - ms_into_minute, 0) + 20;
}

/* ---- the desktop on the scheduler ------------------------------------------- */
typedef struct desktop {
    wm *m;
    plat_display *d;
    const options *o;
    gfx_fb *fb;
    sched_t *sched;
    sched_waitq wake;        /* woken by shell output and by host input */
    volatile bool running;   /* cleared by the script task / quit */
} desktop;

static void launch(desktop *dt, int argc, const char *const *argv);
static bool launch_watched(desktop *dt, int argc, const char *const *argv, volatile bool *running);

/* the screen saver (Display > Screen Saver): after the idle minutes of the
 * signed-in user's settings; it ends itself on any input */
static volatile bool g_saver_running;
static u64 g_last_input;

static int screen_saver_due(desktop *dt, u64 now);

/* the screen's backlight on or off (a laptop's panel, KST-236): only when
 * Kestrel owns the computer */
static void backlight_power(bool on)
{
    if (getpid() != 1) return;
    DIR *dir = opendir("/sys/class/backlight");
    if (!dir) return;
    struct dirent *e;
    while ((e = readdir(dir))) {
        if (e->d_name[0] == '.') continue;
        char p[320];
        snprintf(p, sizeof p, "/sys/class/backlight/%s/bl_power", e->d_name);
        FILE *f = fopen(p, "w");
        if (f) fputs(on ? "0" : "4", f), fclose(f);
    }
    closedir(dir);
}

/* Power Options' "Turn off monitor": a black screen (the blank screen
 * saver) and the backlight off; any input turns it on again */
static bool g_monitor_off;
static volatile bool g_blank_running;
static int monitor_off(desktop *dt, u64 now)
{
    if (g_monitor_off) {
        if (g_last_input + 1000 > now || !g_blank_running) { /* input: on again */
            g_monitor_off = false;
            backlight_power(true);
        }
        return 1000;
    }
    int bat, plugged;
    power_cached(&bat, &plugged);
    int wait = bat >= 0 && !plugged ? kld_prefs.monitor_off_bat_min : kld_prefs.monitor_off_min;
    if (wait <= 0 || !*ku_session_user()) return 60000;
    u64 due = g_last_input + (u64)wait * 60000u;
    if (now < due) return (int)K_MIN(due - now + 50, 60000u);
    const char *argv[] = { "scrnsave", "blank" };
    if (launch_watched(dt, 2, argv, &g_blank_running)) {
        g_monitor_off = true;
        backlight_power(false);
    }
    return 1000;
}

static int screen_saver(desktop *dt)
{
    u64 now = k_now_ms();
    if (!g_last_input) g_last_input = now;
    int off = monitor_off(dt, now);
    if (g_monitor_off) return off;
    int ss = screen_saver_due(dt, now);
    return K_MIN(off, ss);
}

static int screen_saver_due(desktop *dt, u64 now)
{
    if (!*kld_prefs.saver || kld_prefs.saver_wait_min <= 0 || g_saver_running || !*ku_session_user()) return 60000;
    u64 due = g_last_input + (u64)kld_prefs.saver_wait_min * 60000u;
    if (now < due) return (int)K_MIN(due - now + 50, 60000u);
    const char *argv[] = { "scrnsave", kld_prefs.saver };
    launch_watched(dt, 2, argv, &g_saver_running);
    return 60000;
}

/* Open files of the whole runtime (all programs share one process and its
 * limit): logged every time the count passes a new high mark, with what they
 * are, so a leak shows in /system/logs/kestrel.log. */
static void fd_report(int n)
{
    static const char *kinds[] = { "socket:", "pipe:", "anon_inode:[eventpoll]", "anon_inode:[eventfd]",
                                   "anon_inode:[timerfd]", "/dev/input/", "/dev/dri/", "/system/", "/users/", "/proc/", "/sys/", "/" };
    enum { NK = sizeof kinds / sizeof *kinds };
    int count[NK + 1] = { 0 };
    DIR *dir = opendir("/proc/self/fd");
    if (!dir) return;
    struct dirent *e;
    while ((e = readdir(dir))) {
        if (e->d_name[0] == '.') continue;
        char p[300], t[256];
        snprintf(p, sizeof p, "/proc/self/fd/%s", e->d_name);
        ssize_t l = readlink(p, t, sizeof t - 1);
        if (l < 0) continue;
        t[l] = 0;
        int k = 0;
        while (k < NK && strncmp(t, kinds[k], strlen(kinds[k]))) k++;
        count[k]++;
    }
    closedir(dir);
    char line[512];
    int o = 0;
    for (int k = 0; k <= NK; k++)
        if (count[k]) o += snprintf(line + o, sizeof line - (size_t)o, " %s %d", k < NK ? kinds[k] : "other", count[k]);
    k_log(K_LOG_WARN, "fds", "%d files open:%s", n, line);
}

static int fd_count(void)
{
    DIR *dir = opendir("/proc/self/fd");
    if (!dir) return -1;
    int n = 0;
    struct dirent *e;
    while ((e = readdir(dir))) n += e->d_name[0] != '.';
    closedir(dir);
    return n - 1; /* the directory's own */
}

static void fd_watch_task(void *arg)
{
    (void)arg;
    int mark = 64;
    for (;;) {
        sched_sleep_ms(5000);
        int n = fd_count();
        if (n >= mark) {
            fd_report(n);
            mark = n + 32;
        }
    }
}

static void desktop_task(void *arg)
{
    desktop *dt = arg;
    while (dt->running && !g_stop && !wm_quit_requested(dt->m)) {
        plat_event ev;
        while (plat_next_event(dt->d, &ev)) {
            if (ev.type == PLAT_EV_QUIT) dt->running = false;
            else {
                g_last_input = k_now_ms();
                wm_handle_event(dt->m, &ev);
            }
        }
        wm_set_clock_12h(dt->m, kld_prefs.clock12);
        static u64 desktop_since;
        if (!desktop_since) desktop_since = k_now_ms();
        if (kinit_on_trial() && k_now_ms() - desktop_since > 30000) kinit_trial_passed(); /* KST-174 */
        int bat, charging;
        power_cached(&bat, &charging);
        wm_set_battery(dt->m, bat, charging);
        int timeout = K_MIN(update_clock(dt->m, dt->o), screen_saver(dt));
        gfx_damage dmg;
        if (wm_render(dt->m, dt->fb, &dmg)) plat_present(dt->d, dmg.rects, dmg.count);
        /* a SIGINT/SIGTERM only interrupts the scheduler's poll, not this wait:
         * a short upper bound keeps the shutdown prompt (two wakeups a second) */
        if (dt->running && !g_stop && !wm_quit_requested(dt->m)) sched_wait(&dt->wake, K_MIN(timeout, 500));
    }
    sched_stop(sched_current_sched());
}

/* Waits for host input on the display's descriptor and wakes the desktop. */
static void input_task(void *arg)
{
    desktop *dt = arg;
    int fd = plat_fd(dt->d);
    while (dt->running) {
        int rc = sched_wait_fd(fd, EPOLLIN, -1);
        if (rc < 0) { /* no descriptor (headless) or not pollable: idle */
            sched_sleep_ms(200);
            continue;
        }
        sched_wake_all(&dt->wake);
    }
}

/* KESTREL_PANIC_TEST=1 (kernel command line in the VM): panic 2 s after
 * start, to check panic records and the automatic restart. */
static void panic_test_task(void *arg)
{
    (void)arg;
    sched_sleep_ms(2000);
    k_panic("panic test requested (KESTREL_PANIC_TEST)");
}

static void script_task(void *arg)
{
    desktop *dt = arg;
    char *text = read_file(dt->o->script);
    if (!text) {
        K_ERROR("kestrel", "cannot read script %s", dt->o->script);
        g_rc = 1;
    } else {
        if (!wm_script_run(dt->m, dt->d, text, dt->o->shot_dir)) g_rc = 1;
        free(text);
    }
    dt->running = false;
    sched_wake_all(&dt->wake);
}

static void reap_task(void *arg)
{
    kld_domain *d = arg;
    kld_domain_wait(d);
    kld_domain_free(d);
}

typedef struct { kld_domain *d; volatile bool *running; } watched;

static void reap_watched_task(void *arg)
{
    watched *w = arg;
    kld_domain_wait(w->d);
    kld_domain_free(w->d);
    *w->running = false;
    free(w);
}

/* Start a program on the desktop (it runs in the user's folder). */
static void launch(desktop *dt, int argc, const char *const *argv)
{
    char home[1024], err[512];
    if (!k_path_from_host(k_path(KP_HOME), home, sizeof home)) snprintf(home, sizeof home, "/");
    kld_domain *d = kld_launch(argv[0], argc, argv, home, NULL, NULL, NULL, err, sizeof err);
    if (!d) {
        K_WARN("kestrel", "%s: %s", argv[0], err);
        return;
    }
    kld_domain_set_auto_release(d, true);
    sched_spawn(dt->sched, "reap", reap_task, d);
}

/* the tray's battery: Power Options (KST-236) */
static void open_power_options(wm *m, void *ud)
{
    (void)m;
    static const char *const argv[] = {"settings", "power"};
    launch(ud, 2, argv);
}

/* launch, and *running stays true while the program runs */
static bool launch_watched(desktop *dt, int argc, const char *const *argv, volatile bool *running)
{
    char home[1024], err[512];
    if (!k_path_from_host(k_path(KP_HOME), home, sizeof home)) snprintf(home, sizeof home, "/");
    kld_domain *d = kld_launch(argv[0], argc, argv, home, NULL, NULL, NULL, err, sizeof err);
    if (!d) {
        K_WARN("kestrel", "%s: %s", argv[0], err);
        return false;
    }
    kld_domain_set_auto_release(d, true);
    watched *w = K_NEW(watched);
    w->d = d, w->running = running;
    *running = true;
    sched_spawn(dt->sched, "reap", reap_watched_task, w);
    return true;
}

/* A command line from a config file: words split at blanks. */
typedef struct {
    desktop *dt;
    char label[64];
    char line[256];
} menu_entry;

static void run_line(desktop *dt, const char *line)
{
    char buf[256], home[1024];
    if (!k_path_from_host(k_path(KP_HOME), home, sizeof home)) snprintf(home, sizeof home, "/");
    snprintf(buf, sizeof buf, "%s", line);
    static char words[16][1100]; /* "~" and "~/..." become the user's folder */
    const char *argv[16];
    int argc = 0;
    char *save;
    for (char *t = strtok_r(buf, " \t", &save); t && argc < 16; t = strtok_r(NULL, " \t", &save)) {
        if (t[0] == '~' && (t[1] == 0 || t[1] == '/')) {
            snprintf(words[argc], sizeof words[0], "%s%s", home, t + 1);
            argv[argc] = words[argc];
        } else argv[argc] = t;
        argc++;
    }
    if (argc) launch(dt, argc, argv);
}

static void run_entry(wm *m, void *ud)
{
    (void)m;
    menu_entry *e = ud;
    run_line(e->dt, e->line);
}

static bool program_exists(const char *name)
{
    char host[1024];
    bool installed;
    return kld_find_program(name, "/", host, sizeof host, &installed) == 0;
}

static char *trim(char *s)
{
    while (*s == ' ' || *s == '\t') s++;
    char *e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n')) *--e = 0;
    return s;
}

/* /system/config/startmenu (KST-161, KST-181): sections [Programs],
 * [Documents], [Settings], [Search] (the submenus) and [Help], [Run] (the
 * commands); lines "NAME | PROGRAM ARGS | ICON" (ICON: a Kestrel icon name,
 * kestrel_iconart.h). The Start menu shows what the system has: nothing is
 * built in; entries of programs that are not installed are left out. */
static menu_entry g_menu[96];
static int g_nmenu, g_nprograms;
static menu_entry g_cmd[WM_COMMANDS];

static void load_startmenu(desktop *dt)
{
    char path[1024];
    snprintf(path, sizeof path, "%s/startmenu", k_path(KP_CONFIG));
    char *text = read_file(path);
    if (!text) { K_WARN("kestrel", "no %s: the Start menu lists only installed programs", path); return; }
    static const char *const SECTIONS[] = { "Programs", "Documents", "Settings", "Search", "Help", "Run" };
    int section = 0; /* WM_SUB_* or WM_SUBMENUS + WM_CMD_* */
    char *save;
    for (char *l = strtok_r(text, "\n", &save); l; l = strtok_r(NULL, "\n", &save)) {
        l = trim(l);
        if (*l == '[') {
            for (int i = 0; i < (int)K_ARRAY_LEN(SECTIONS); i++)
                if (!strncmp(l + 1, SECTIONS[i], strlen(SECTIONS[i])) && l[1 + strlen(SECTIONS[i])] == ']') section = i;
            continue;
        }
        char *bar = strchr(l, '|');
        if (!*l || *l == '#' || !bar || g_nmenu == (int)K_ARRAY_LEN(g_menu)) continue;
        *bar = 0;
        char *icon_name = strchr(bar + 1, '|');
        if (icon_name) *icon_name++ = 0;
        menu_entry *e = section >= WM_SUBMENUS ? &g_cmd[section - WM_SUBMENUS] : &g_menu[g_nmenu];
        snprintf(e->label, sizeof e->label, "%s", trim(l));
        snprintf(e->line, sizeof e->line, "%s", trim(bar + 1));
        char prog[65];
        snprintf(prog, sizeof prog, "%.*s", (int)strcspn(e->line, " \t"), e->line);
        if (!program_exists(prog)) continue; /* not installed (yet) */
        e->dt = dt;
        if (section >= WM_SUBMENUS) { wm_set_menu_command(dt->m, section - WM_SUBMENUS, run_entry, e); continue; }
        int id = icon_name ? wm_icon_named(trim(icon_name)) : -1;
        int at = wm_add_menu_entry(dt->m, section, e->label, wm_icon(id >= 0 ? id : wm_icon_named("program"), 16), run_entry, e);
        wm_set_menu_entry_command(dt->m, section, at, prog);
        g_nmenu++;
        if (section == WM_SUB_PROGRAMS) g_nprograms++;
    }
    free(text);
}

/* /system/config/startup: the programs started with the desktop */
static void run_startup(desktop *dt)
{
    char path[1024];
    snprintf(path, sizeof path, "%s/startup", k_path(KP_CONFIG));
    char *text = read_file(path);
    if (!text) return;
    char *save;
    for (char *l = strtok_r(text, "\n", &save); l; l = strtok_r(NULL, "\n", &save)) {
        l = trim(l);
        if (*l && *l != '#') run_line(dt, l);
    }
    free(text);
}

/* Programs the user installed (/programs, KST-30): those with windows get a
 * Start menu entry after the system's; rebuilt after every install / remove. */
static struct { desktop *dt; char name[65]; } g_user_progs[14];
static int g_nuser_progs;

static void run_user_program(wm *m, void *ud)
{
    (void)m;
    struct { desktop *dt; char name[65]; } *p = ud;
    const char *argv[] = { p->name };
    launch(p->dt, 1, argv);
}

static void add_user_program(const char *name, bool windowed, void *ud)
{
    if (!windowed || g_nuser_progs == (int)K_ARRAY_LEN(g_user_progs)) return;
    g_user_progs[g_nuser_progs].dt = ud;
    snprintf(g_user_progs[g_nuser_progs].name, sizeof g_user_progs[0].name, "%s", name);
    int at = wm_add_program(((desktop *)ud)->m, name, wm_icon(wm_icon_named("program"), 16), run_user_program, &g_user_progs[g_nuser_progs]);
    wm_set_menu_entry_command(((desktop *)ud)->m, WM_SUB_PROGRAMS, at, name);
    g_nuser_progs++;
}

static void user_programs_changed(void *ud)
{
    desktop *dt = ud;
    wm_truncate_programs(dt->m, g_nprograms);
    g_nuser_progs = 0;
    kld_installed_programs(add_user_program, dt);
}

/* Ctrl+Alt+F (KST-49): the screen as it is now goes to
 * ~/appdata/feedback/screen.png, written on a helper thread (the desktop
 * does not wait for the PNG), and the Feedback program starts with it and the
 * active window's title. */
static plat_display *g_display;
typedef struct { gfx_fb *fb; char path[1100]; } shot_job;

static void *write_shot(void *arg)
{
    shot_job *j = arg;
    char tmp[1200];
    snprintf(tmp, sizeof tmp, "%s.part", j->path);
    if (gfx_png_write(j->fb, tmp)) rename(tmp, j->path);
    free(j->fb->pixels);
    gfx_fb_destroy(j->fb);
    free(j);
    return NULL;
}

static void feedback_hotkey(wm *m, void *ud)
{
    desktop *dt = ud;
    char dir[1000], vpath[1024] = "";
    snprintf(dir, sizeof dir, "%s/appdata", k_path(KP_HOME));
    mkdir(dir, 0700);
    snprintf(dir, sizeof dir, "%s/appdata/feedback", k_path(KP_HOME));
    mkdir(dir, 0700);
    gfx_fb *fb = g_display ? plat_framebuffer(g_display) : NULL;
    shot_job *j = fb ? calloc(1, sizeof *j) : NULL;
    u32 *px = j ? malloc((usize)fb->stride * (usize)fb->dh * 4) : NULL;
    if (px) {
        memcpy(px, fb->pixels, (usize)fb->stride * (usize)fb->dh * 4);
        j->fb = gfx_fb_wrap_scaled(px, fb->dw, fb->dh, fb->stride, fb->scale);
        snprintf(j->path, sizeof j->path, "%s/screen.png", dir);
        unlink(j->path);
        pthread_t t;
        if (j->fb && !pthread_create(&t, NULL, write_shot, j)) {
            pthread_detach(t);
            char host[1100];
            snprintf(host, sizeof host, "%s/screen.png", dir);
            if (!k_path_from_host(host, vpath, sizeof vpath)) vpath[0] = 0;
        } else {
            if (j->fb) gfx_fb_destroy(j->fb);
            free(px), free(j);
        }
    } else free(j);
    wm_window *w = wm_active_window(m);
    const char *title = w ? wm_window_title(w) : NULL;
    const char *argv[4] = { "feedback", vpath[0] ? vpath : "-", title && *title ? title : "-", NULL };
    launch(dt, 3, argv);
}

/* Start menu: Enter on typed text that names no entry (KST-237): as Run... */
static void start_run_text(wm *m, const char *text, void *ud)
{
    (void)m;
    const char *argv[] = {"run", "--open", text};
    launch(ud, 3, argv);
}

static void register_programs(desktop *dt)
{
    wm_set_start_run(dt->m, start_run_text, dt);
    g_nmenu = g_nprograms = 0;
    for (int i = 0; i < WM_SUBMENUS; i++) wm_clear_menu(dt->m, i);
    for (int i = 0; i < WM_COMMANDS; i++) wm_set_menu_command(dt->m, i, NULL, NULL);
    load_startmenu(dt);
    if (program_exists("feedback")) wm_set_menu_command(dt->m, WM_CMD_FEEDBACK, feedback_hotkey, dt);
    user_programs_changed(dt);
    kld_on_programs_changed(user_programs_changed, dt);
}

/* ---- settings (KST-166) ---- */
static wm *g_wm_main;
static const char *hook_keyboard(void) { return plat_keyboard(g_display); }
static bool hook_set_keyboard(const char *l) { return plat_set_keyboard(g_display, l); }
static void hook_screen(int *w, int *h) { *w = wm_screen_width(g_wm_main), *h = wm_screen_height(g_wm_main); }
static void hook_repaint_all(void) { wm_invalidate_all(g_wm_main); }
static void hook_display(int *w, int *h, int *scale) { plat_physical_size(g_display, w, h), *scale = plat_scale(g_display); }
static volatile bool g_restart;
static void hook_restart(void) { g_restart = true, wm_request_quit(g_wm_main); }

/* ---- sessions (KST-165): sign in, the desktop, log off ---- */
static desktop *g_dt;

static void begin_desktop(desktop *dt)
{
    wm_set_locked(dt->m, false);
    kld_user_prefs_apply();
    register_programs(dt);
    run_startup(dt);
}

static void on_login(const char *user)
{
    (void)user;
    begin_desktop(g_dt);
}

/* who signs in: by itself when there is one user without a password
 * (unless they just logged off), else the login program */
static void start_session(desktop *dt, bool allow_auto)
{
    char name[64];
    if (allow_auto && ku_auto_login(name, sizeof name) && ku_session_begin(name) == 0) {
        begin_desktop(dt);
        return;
    }
    wm_set_locked(dt->m, true); /* KST-238: the login screen offers nothing to start */
    const char *argv[] = { "login" };
    launch(dt, 1, argv);
}

static void logoff(wm *m, void *ud)
{
    desktop *dt = ud;
    for (usize i = 0; i < kld_window_capacity(); i++) { /* every program of the session ends */
        kld_domain *d = kld_domain_at((int)i);
        if (d) kld_domain_kill(d);
    }
    ku_session_end();
    kld_user_prefs_reset();
    wm_invalidate_all(m);
    g_nmenu = g_nprograms = 0;
    for (int i = 0; i < WM_SUBMENUS; i++) wm_clear_menu(m, i);
    start_session(dt, false);
}

/* Settings > Display: the scale (/system/config/display: "scale=150";
 * "scale=auto" or none: chosen from the screen size) */
static int display_scale(void)
{
    char path[1100], line[64];
    snprintf(path, sizeof path, "%s/display", k_path(KP_CONFIG));
    FILE *f = fopen(path, "r");
    int scale = 0;
    if (!f) return 0;
    while (fgets(line, sizeof line, f))
        if (!strncmp(line, "scale=", 6)) scale = atoi(line + 6);
    fclose(f);
    return scale >= 100 && scale <= 300 ? scale : 0;
}

int main(int argc, char **argv) {
    /* console mode needs no display: hand over before anything GUI touches
     * the process (the GUI path below is unchanged) */
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--console")) return kld_console_main(argc, argv);
    }
    bool pid1 = kinit_is_pid1();
    if (pid1) kinit_early();
    if (pid1 || getenv("KESTREL_TRIAL_TEST")) kinit_runtime_trial(argv); /* your own runtime on trial (KST-174) */
    options o;
    if (!parse_args(argc, argv, &o)) {
        if (pid1) kinit_halt(false);
        usage();
        return 2;
    }
    K_INFO("kestrel", "Kestrel runtime starting");
    plat_config cfg = {o.width, o.height, o.exact_size, "Kestrel OS", o.kbd,
                       o.fullscreen && !o.headless, display_scale()};
    if (pid1) o.native = true;
    plat_display *d = plat_open(o.headless ? "headless" : o.native ? "kms" : "x11", &cfg);
    if (!d) {
        if (pid1) kinit_halt(false);
        if (!o.headless) K_ERROR("kestrel", "no display; try --headless --screenshot out.png");
        return 1;
    }
    gfx_fb *fb = plat_framebuffer(d);
    gfx_set_ui_scale(fb->scale);       /* programs' canvases are drawn at it too (UI scaling) */
    gfx_font_prepare_scale(fb->scale); /* the letters for it, made once */
    wm *m = wm_create(fb->width, fb->height);
    update_clock(m, &o);

    /* the scheduler runs the desktop, the shell windows and their programs */
    sched_t *s = sched_create(NULL);
    kld_runtime_init(s);
    kld_use_verify_store();
    kld_memguard_start(s);
    if (!pid1 && kld_install_built_programs() > 0) K_WARN("kestrel", "some programs could not be installed in %s", k_path(KP_SYSTEM_PROGRAMS));
    desktop dt = { .m = m, .d = d, .o = &o, .fb = fb, .running = true };
    dt.sched = s;
    sched_waitq_init(&dt.wake);
    kui_init(m, &dt.wake);
    kgpu_init();
    ku_init();
    g_display = d, g_wm_main = m;
    kld_settings_init();
    kld_set_settings_hooks(&(kld_settings_hooks){ hook_keyboard, hook_set_keyboard, hook_screen, hook_repaint_all,
                                                  hook_display, hook_restart });
    kld_system_prefs_apply();
    char saved_kbd[16];
    if (!o.kbd && kld_keyboard_saved(saved_kbd, sizeof saved_kbd)) plat_set_keyboard(d, saved_kbd);
    g_dt = &dt;
    kld_on_login(on_login);
    power_start();
    wm_set_battery_open(m, open_power_options, &dt);
    wm_set_logoff(m, logoff, &dt);
    if (o.demo) {
        ku_require_login(); /* KST-238: until someone signs in, no rights and nothing starts but login */
        start_session(&dt, true);
    }
    else register_programs(&dt);

    struct sigaction sa = {0};
    sa.sa_handler = on_signal; /* no SA_RESTART: epoll returns EINTR */
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    sched_spawn(s, "desktop", desktop_task, &dt);
    sched_spawn(s, "host-input", input_task, &dt);
    sched_spawn(s, "fd-watch", fd_watch_task, NULL);
    if (o.script) sched_spawn(s, "script", script_task, &dt);
    if (pid1) net_start(s); /* on a host, Linux owns the network */
    if (getenv("KESTREL_PANIC_TEST")) sched_spawn(s, "panic-test", panic_test_task, NULL);
    sched_run(s);
    if (o.headless || o.screenshot) {
        wm_render(m, fb, NULL);
        if (o.screenshot && !gfx_png_write(fb, o.screenshot)) g_rc = 1;
        else if (o.screenshot) K_INFO("kestrel", "screenshot written to %s", o.screenshot);
    }
    K_INFO("kestrel", "shutting down");
    sched_destroy(s);
    wm_destroy(m);
    plat_close(d);
    if (g_restart) { /* Settings asked: Kestrel starts again, the computer keeps running */
        K_INFO("kestrel", "restarting");
        setenv("KESTREL_RESTARTED", "1", 1);
        execv("/proc/self/exe", argv);
        K_ERROR("kestrel", "cannot restart: %s", strerror(errno));
    }
    if (pid1) kinit_halt(false); /* Shut Down powers the machine off */
    return g_rc;
}
