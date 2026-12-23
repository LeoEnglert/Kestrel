/* Console mode (KST-96, KST-97): `kestrel --console` runs the loader on a
 * scheduler without any GUI. Runtime logs go to the terminal (k_log, stderr),
 * the exit code of every program is printed (stdout) and becomes the process
 * exit status. With --run FILE the program runs once (as before); with
 * -c "COMMAND" one shell command line runs (ksh script mode); otherwise the
 * Kestrel shell (runtime/shell) reads commands interactively.
 *
 * "IMAGE.kxe@export" starts a named export instead of the entry (tests,
 * crash demos: crash.kxe@trap).
 */
#include "loader/loader.h"
#include "loader/users.h"
#include "core/paths.h"

#include <termios.h>

#include "core/core.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define CONSOLE_MAX_RUNS 16

typedef struct {
    const char *runs[CONSOLE_MAX_RUNS];
    int nruns;
    const char *perms;
    const char *cache;    /* --cache: argv; default: owned (free at exit) */
    bool cache_owned;
    int exit_code;
    const char *command;  /* -c */
} console_opts;

static void console_usage(FILE *out)
{
    fprintf(out,
            "usage: kestrel --console [--run IMAGE.kxe]... [--perms GRANTS] [--cache FILE]\n"
            "  --run IMAGE      load, verify and run the image (several allowed);\n"
            "                   IMAGE@EXPORT starts a named export instead of the entry\n"
            "  --perms GRANTS   grants for the programs (default 'log,time'; see\n"
            "                   docs/spec/runtime-api.md): log, time, fs:read[:DIR], fs:write[:DIR]\n"
            "  --cache FILE     verify-once cache store (ADR-0011; default:\n"
            "                   ~/.cache/kestrel/verified.cache when that directory exists)\n"
            "  -c COMMAND       run one shell command line and exit with its status\n"
            "  without --run: the Kestrel shell (/system/programs/shell.kxe; 'help')\n");
}

/* Default cache store: used only when its directory already exists, so a
 * fresh checkout stays silent. */
static char *default_cache(void)
{
    const char *base = getenv("XDG_CACHE_HOME");
    char path[1024];
    if (base && *base) snprintf(path, sizeof path, "%s/kestrel/verified.cache", base);
    else {
        const char *home = getenv("HOME");
        if (!home) return NULL;
        snprintf(path, sizeof path, "%s/.cache/kestrel/verified.cache", home);
    }
    char *dir = strdup(path);
    char *slash = strrchr(dir, '/');
    struct stat st;
    if (!slash || stat(dir, &st) || !S_ISDIR(st.st_mode)) { free(dir); return NULL; }
    free(dir);
    return strdup(path);
}

static void console_run_image(console_opts *o, const char *image)
{
    char err[512];
    char path[1500];
    snprintf(path, sizeof path, "%s", image);
    const char *export = strrchr(path, '@');
    if (export) *(char *)export++ = 0;
    kld_opts lo = { .grants = o->perms, .cache_path = o->cache, .auto_release = true };
    kld_domain *d = kld_load_file(path, &lo, err, sizeof err);
    if (!d) {
        K_ERROR("kestrel", "%s: %s", path, err);
        o->exit_code = 1;
        return;
    }
    int rc = kld_domain_start(d, export);
    if (rc) {
        K_ERROR("kestrel", "%s: cannot start: %s", path, strerror(-rc));
        o->exit_code = 1;
        kld_domain_free(d);
        return;
    }
    int code = kld_domain_wait(d);
    kld_state st = kld_domain_state(d);
    const char *how = st == KLD_EXITED ? "exited" : st == KLD_KILLED ? "killed" : "trapped";
    printf("%s%s%s: %s with code %d\n", path, export ? "@" : "", export ? export : "", how, code);
    fflush(stdout);
    o->exit_code = code;
    kld_domain_free(d);
}

/* The shell program in the console: its streams are the process's
 * stdin/stdout/stderr. On a terminal the input goes to raw mode (the shell's
 * line editor echoes). */
static void console_shell(console_opts *o)
{
    if (kld_install_built_programs() > 0) K_WARN("kestrel", "some programs could not be installed in %s", k_path(KP_SYSTEM_PROGRAMS));
    char home[1024];
    if (!k_path_from_host(k_path(KP_HOME), home, sizeof home)) snprintf(home, sizeof home, "/");
    bool tty = !o->command && isatty(0);
    struct termios saved;
    if (tty && !tcgetattr(0, &saved)) {
        struct termios raw = saved;
        raw.c_lflag &= ~(tcflag_t)(ECHO | ICANON | IEXTEN | ISIG);
        raw.c_iflag &= ~(tcflag_t)(ICRNL | INPCK | ISTRIP | IXON);
        raw.c_cc[VMIN] = 1, raw.c_cc[VTIME] = 0;
        tcsetattr(0, TCSANOW, &raw);
    } else tty = false;
    const char *argv[3] = { "shell", o->command ? "-c" : (tty ? "-i" : "-s"), o->command };
    char err[512];
    kld_domain *d = kld_launch("shell", o->command ? 3 : 2, argv, home, NULL, NULL, NULL, err, sizeof err);
    if (!d) { K_ERROR("kestrel", "shell: %s", err); o->exit_code = 1; }
    else {
        o->exit_code = kld_domain_wait(d);
        kld_domain_free(d);
    }
    if (tty) tcsetattr(0, TCSAFLUSH, &saved);
}

static void console_task(void *arg)
{
    console_opts *o = arg;
    if (o->nruns == 0) {
        console_shell(o);
        return;
    }
    for (int i = 0; i < o->nruns; i++) console_run_image(o, o->runs[i]);
}

int kld_console_main(int argc, char **argv)
{
    console_opts o = { .perms = "log,time", .exit_code = 0 };
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "--console")) continue;
        if (!strcmp(a, "--run") && i + 1 < argc) {
            if (o.nruns == CONSOLE_MAX_RUNS) { fprintf(stderr, "kestrel: too many --run\n"); return 2; }
            o.runs[o.nruns++] = argv[++i];
        } else if (!strcmp(a, "--perms") && i + 1 < argc) o.perms = argv[++i];
        else if (!strcmp(a, "--cache") && i + 1 < argc) o.cache = argv[++i];
        else if (!strcmp(a, "-c") && i + 1 < argc) o.command = argv[++i];
        else if (!strcmp(a, "--help") || !strcmp(a, "-h")) { console_usage(stdout); return 0; }
        else {
            fprintf(stderr, "kestrel: unknown or incomplete option '%s' in console mode\n", a);
            console_usage(stderr);
            return 2;
        }
    }
    if (!o.cache) { o.cache = default_cache(); o.cache_owned = o.cache != NULL; }
    if (o.cache) K_INFO("kestrel", "verify-once cache: %s", o.cache);

    sched_t *s = sched_create(NULL);
    kld_runtime_init(s);
    kld_use_verify_store();
    ku_init(); /* the users file (KST-165); the console acts for its administrator */
    sched_spawn(s, "console", console_task, &o);
    sched_run(s);
    sched_destroy(s);
    if (o.cache_owned) free((void *)o.cache);
    return o.exit_code;
}
