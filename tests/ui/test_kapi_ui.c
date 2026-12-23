/* ADR-0015: Notes is the verified program notes.kxe using the window API
 * (kestrel.ui): its window, typing into the system's edit control, Ctrl+S
 * through the menu's accelerator, the unsaved-changes question on close, and
 * windows going away with the program. */
#include "ktest.h"
#include "core/paths.h"
#include "loader/loader.h"
#include "ui/kapi_ui.h"
#include "wm/wm.h"
#include "ui/menu.h"
#define UI_MENUBAR_H_TEST UI_MENUBAR_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

static char g_root[256];

static void key(wm *m, u32 sym, u32 mods)
{
    plat_event ev = {.type = PLAT_EV_KEY_DOWN, .keysym = sym, .mods = mods};
    wm_handle_event(m, &ev);
}

static void type(wm *m, const char *s)
{
    plat_event ev = {.type = PLAT_EV_TEXT};
    snprintf(ev.text, sizeof ev.text, "%s", s);
    wm_handle_event(m, &ev);
}

static void body(void *arg)
{
    int *rc = arg;
    *rc = 0;
    wm *m = wm_create(1024, 768);
    sched_waitq wake;
    sched_waitq_init(&wake);
    kui_init(m, &wake);
    char path[600];
    snprintf(path, sizeof path, "%s/users/user/t.txt", g_root);
    FILE *f = fopen(path, "w");
    fputs("old\n", f);
    fclose(f);
    const char *argv[] = { "notes", "t.txt" };
    char err[512];
    kld_domain *d = kld_launch("notes", 2, argv, "/users/user", NULL, NULL, NULL, err, sizeof err);
    KCHECK(d != NULL);
    if (!d) { fprintf(stderr, "  %s\n", err); return; }
    sched_sleep_ms(200);
    KCHECK_EQ(wm_window_count(m), 1);
    wm_window *w = wm_active_window(m);
    KCHECK(w && !strcmp(wm_window_title(w), "t.txt - Notes"));
    type(m, "new ");                       /* the system's edit control, caret at the start */
    key(m, 's', PLAT_MOD_CTRL);            /* accelerator -> CMD_SAVE in the program */
    sched_sleep_ms(200);
    char buf[64] = "";
    f = fopen(path, "r");
    KCHECK(f && fgets(buf, sizeof buf, f));
    if (f) fclose(f);
    KCHECK_STR(buf, "new old\n");
    /* close with unsaved changes: the program asks; "No" ends it */
    type(m, "x");
    wm_window_close(w);
    sched_sleep_ms(200);
    KCHECK_EQ(wm_window_count(m), 2);     /* Notes + the question */
    key(m, KSYM_TAB, 0);                   /* Yes -> No */
    key(m, KSYM_RETURN, 0);
    KCHECK_EQ(kld_domain_wait(d), 0);
    kld_domain_free(d);
    sched_sleep_ms(50);
    KCHECK_EQ(wm_window_count(m), 0);     /* its windows went with it */
    /* without the "ui" grant the program gets no window */
    const char *argv2[] = { "./notes.kxe" };
    char cmd[700];
    snprintf(cmd, sizeof cmd, "cp %s/system/programs/notes.kxe %s/users/user/", g_root, g_root);
    KCHECK(system(cmd) == 0);
    d = kld_launch("./notes.kxe", 1, argv2, "/users/user", NULL, NULL, NULL, err, sizeof err);
    KCHECK(d != NULL);
    if (d) {
        sched_sleep_ms(200); /* the desktop asks (KST-155): Deny */
        wm_window *q = wm_active_window(m);
        KCHECK(q && !strcmp(wm_window_title(q), "Permission"));
        key(m, KSYM_RETURN, 0); /* Enter = Deny, the default */
        KCHECK_EQ(kld_domain_wait(d), 1);
        kld_domain_free(d);
    }
    KCHECK_EQ(wm_window_count(m), 0);

    KCHECK_EQ(wm_window_count(m), 0);
    wm_destroy(m);
}

KTEST(notes_program_uses_the_window_api)
{
    snprintf(g_root, sizeof g_root, "/tmp/kestrel-uitest-%ld", (long)getpid());
    setenv("KESTREL_ROOT", g_root, 1);
    unsetenv("KESTREL_POLICY");
    k_paths_init(false);
    KCHECK_EQ(kld_install_programs("build/programs"), 0);
    sched_t *s = sched_create(NULL);
    kld_runtime_init(s);
    int rc = -1;
    sched_spawn(s, "test", body, &rc);
    sched_run(s);
    sched_destroy(s);
    KCHECK_EQ(rc, 0);
}

/* KST-19, KST-29, KST-30: a program written in C inside Kestrel (cc), installed
 * with its "ui" permission (install), places controls; mouse and keys reach
 * it as events. */
static void click(wm *m, wm_window *w, int x, int y)
{
    gfx_rect c = wm_window_client_rect(w);
    plat_event ev = {.type = PLAT_EV_MOUSE_DOWN, .x = c.x + x, .y = c.y + y, .button = PLAT_BTN_LEFT};
    wm_handle_event(m, &ev);
    ev.type = PLAT_EV_MOUSE_UP;
    wm_handle_event(m, &ev);
    sched_sleep_ms(30);
}

static int run_prog(int argc, const char *const *argv, kld_stream *out)
{
    char err[512];
    kld_domain *d = kld_launch(argv[0], argc, argv, "/users/user", NULL, out, out, err, sizeof err);
    if (!d) { fprintf(stderr, "  %s: %s\n", argv[0], err); return -1; }
    int rc = kld_domain_wait(d);
    kld_domain_free(d);
    return rc;
}

static void controls_body(void *arg)
{
    int *rc = arg;
    *rc = 0;
    wm *m = wm_create(1024, 768);
    sched_waitq wake;
    sched_waitq_init(&wake);
    kui_init(m, &wake);
    char cmd[800], path[600];
    snprintf(cmd, sizeof cmd, "cp tests/ui/data/ctltest.c %s/users/user/", g_root);
    KCHECK(system(cmd) == 0);
    const char *cc[] = { "cc", "ctltest.c" };
    KCHECK_EQ(run_prog(2, cc, NULL), 0);
    const char *inst[] = { "install", "ctltest.kxe", "ui" };
    KCHECK_EQ(run_prog(3, inst, NULL), 0);
    snprintf(path, sizeof path, "%s/users/user/out.txt", g_root);
    FILE *f = fopen(path, "w+");
    kld_stream *out = kld_stream_fd_new(dup(fileno(f)));
    const char *argv[] = { "ctltest" };
    char err[512];
    kld_domain *d = kld_launch("ctltest", 1, argv, "/users/user", NULL, out, out, err, sizeof err);
    KCHECK(d != NULL);
    if (!d) { fprintf(stderr, "  %s\n", err); fclose(f); wm_destroy(m); return; }
    sched_sleep_ms(300);
    wm_window *w = wm_active_window(m);
    KCHECK(w && !strcmp(wm_window_title(w), "Controls"));
    if (w) {
        int top = UI_MENUBAR_H_TEST;
        type(m, "d");                        /* the field has the focus */
        key(m, KSYM_RETURN, 0);
        sched_sleep_ms(30);
        click(m, w, 130, top + 15);          /* button */
        click(m, w, 15, top + 45);           /* check */
        click(m, w, 15, top + 85);           /* radio B */
        click(m, w, 125, top + 40 + 2 + 13 + 4); /* list line 2 */
        key(m, 'g', PLAT_MOD_ALT);           /* Alt+G: the button's mnemonic */
        sched_sleep_ms(30);
        click(m, w, 20, top + 120);          /* canvas */
        wm_window_close(w);
    }
    KCHECK_EQ(kld_domain_wait(d), 0);
    kld_domain_free(d);
    kld_stream_unref(out);
    char buf[1024] = "";
    rewind(f);
    size_t n = fread(buf, 1, sizeof buf - 1, f);
    buf[n] = 0;
    fclose(f);
    KCHECK_STR(buf, "ready\n"
                    "1 1 0 1 0 dabc\n"
                    "1 2 0 0 0 &Go\n"
                    "1 3 1 0 0 Check\n"
                    "1 5 1 0 0 B\n"
                    "1 6 1 0 0 y\n"
                    "1 2 0 0 0 &Go\n"
                    "3 7 10 10 1 \n"
                    "4 7 10 10 1 \n"
                    "2 0 0 0 0 \n"
                    "radio 0 1 check 1 list 1\n");
    KCHECK_EQ(wm_window_count(m), 0);
    /* KST-155: started by path, the signed program has no "ui"; the desktop
     * asks. Deny (the default, Escape too): no window. Allow: saved for the
     * key, the program goes on and opens its window; next time no question. */
    const char *byp[] = { "./ctltest.kxe" };
    for (int round = 0; round < 3; round++) {
        d = kld_launch(byp[0], 1, byp, "/users/user", NULL, NULL, NULL, err, sizeof err);
        KCHECK(d != NULL);
        if (!d) break;
        sched_sleep_ms(300);
        wm_window *a = wm_active_window(m);
        if (round < 2) {
            KCHECK(a && !strcmp(wm_window_title(a), "Permission"));
            if (round == 0) key(m, KSYM_ESCAPE, 0);
            else { key(m, KSYM_TAB, 0); key(m, KSYM_RETURN, 0); } /* Deny has the focus: Tab to Allow */
            sched_sleep_ms(300);
        }
        if (round == 0) { KCHECK_EQ(kld_domain_wait(d), 1); }
        else {
            a = wm_active_window(m);
            KCHECK(a && !strcmp(wm_window_title(a), "Controls"));
            if (a) wm_window_close(a);
            KCHECK_EQ(kld_domain_wait(d), 0);
        }
        kld_domain_free(d);
    }
    snprintf(cmd, sizeof cmd, "grep -l ui %s/system/config/permissions/@key-* > %s/keyfile 2>/dev/null", g_root, g_root);
    KCHECK(system(cmd) == 0); /* the key's permissions were saved with ui */
    KCHECK_EQ(wm_window_count(m), 0);
    wm_destroy(m);
}

KTEST(programs_written_in_kestrel_use_controls)
{
    if (access("build/programs/cc.kxe", F_OK)) {
        fprintf(stderr, "  skipped: ports not built (make PORTS=0)\n");
        return;
    }
    snprintf(g_root, sizeof g_root, "/tmp/kestrel-uitest2-%ld", (long)getpid());
    setenv("KESTREL_ROOT", g_root, 1);
    unsetenv("KESTREL_POLICY");
    k_paths_init(false);
    KCHECK_EQ(kld_install_programs("build/programs"), 0);
    sched_t *s = sched_create(NULL);
    kld_runtime_init(s);
    int rc = -1;
    sched_spawn(s, "test", controls_body, &rc);
    sched_run(s);
    sched_destroy(s);
    KCHECK_EQ(rc, 0);
}

/* wait (up to 3 s) until the active window's title contains `part` */
static wm_window *wait_active(wm *m, const char *part)
{
    for (int i = 0; i < 60; i++) {
        wm_window *w = wm_active_window(m);
        if (w && strstr(wm_window_title(w), part)) return w;
        sched_sleep_ms(50);
    }
    return wm_active_window(m);
}

/* KST-157: the IDE saves the file being edited (Ctrl+S) */
static void ide_body(void *arg)
{
    int *rc = arg;
    *rc = 0;
    wm *m = wm_create(1280, 720);
    sched_waitq wake;
    sched_waitq_init(&wake);
    kui_init(m, &wake);
    char path[600];
    snprintf(path, sizeof path, "%s/users/user/p", g_root);
    mkdir(path, 0755);
    snprintf(path, sizeof path, "%s/users/user/p/main.c", g_root);
    FILE *f = fopen(path, "w");
    fputs("int x;\n", f);
    fclose(f);
    char fp[600];
    snprintf(fp, sizeof fp, "%s/users/user/p/form.form", g_root);
    f = fopen(fp, "w");
    fputs("form \"T\" 200 100\nbutton ID_OK 10 10 75 24 \"OK\"\n", f);
    fclose(f);
    const char *argv[] = { "ide", "p" };
    char err[512];
    kld_domain *d = kld_launch("ide", 2, argv, "/users/user", NULL, NULL, NULL, err, sizeof err);
    KCHECK(d != NULL);
    if (!d) { fprintf(stderr, "  %s\n", err); return; }
    sched_sleep_ms(300);
    wm_window *w = wm_active_window(m);
    KCHECK(w && strstr(wm_window_title(w), "main.c"));
    click(m, w, 600, 300);                 /* into the editor */
    key(m, KSYM_END, PLAT_MOD_CTRL);
    type(m, "int y;");
    key(m, 's', PLAT_MOD_CTRL);
    sched_sleep_ms(300);
    char buf[64] = "";
    f = fopen(path, "r");
    size_t n = f ? fread(buf, 1, sizeof buf - 1, f) : 0;
    buf[n] = 0;
    if (f) fclose(f);
    KCHECK_STR(buf, "int x;\nint y;");
    kld_domain_kill(d);
    kld_domain_wait(d);
    kld_domain_free(d);
    /* a new window project, then an edit in its main.c */
    const char *argv2[] = { "ide" };
    d = kld_launch("ide", 1, argv2, "/users/user", NULL, NULL, NULL, err, sizeof err);
    sched_sleep_ms(300);
    w = wait_active(m, "Untitled - Kestrel IDE"); /* set when it is ready */
    key(m, 'N', PLAT_MOD_CTRL | PLAT_MOD_SHIFT);
    KCHECK(wait_active(m, "New Window Project") != w); /* the name question */
    key(m, 'a', PLAT_MOD_CTRL);
    type(m, "p2");
    key(m, KSYM_RETURN, 0);
    KCHECK(strstr(wm_window_title(wait_active(m, "p2 - main.c")), "p2 - main.c") != NULL);
    click(m, w, 600, 300);
    key(m, KSYM_END, PLAT_MOD_CTRL);
    type(m, "// edit");
    key(m, 's', PLAT_MOD_CTRL);
    sched_sleep_ms(300);
    snprintf(path, sizeof path, "%s/users/user/Projects/p2/main.c", g_root);
    char big[4096] = "";
    f = fopen(path, "r");
    n = f ? fread(big, 1, sizeof big - 1, f) : 0;
    big[n] = 0;
    if (f) fclose(f);
    KCHECK(strstr(big, "// edit") != NULL);
    kld_domain_kill(d);
    kld_domain_wait(d);
    kld_domain_free(d);
    /* KST-160: Open Project shows the folder dialog; Enter on a project's name opens it */
    d = kld_launch("ide", 1, argv2, "/users/user", NULL, NULL, NULL, err, sizeof err);
    sched_sleep_ms(300);
    w = wm_active_window(m);
    w = wait_active(m, "Untitled - Kestrel IDE"); /* set when it is ready */
    key(m, 'O', PLAT_MOD_CTRL | PLAT_MOD_SHIFT);
    wm_window *dlg = wait_active(m, "Open Project");
    KCHECK(dlg != w && dlg && !strncmp(wm_window_title(dlg), "Open Project", 12));
    type(m, "p2");
    key(m, KSYM_RETURN, 0);
    KCHECK(strstr(wm_window_title(wait_active(m, "p2 - ")), "p2 - ") != NULL);
    kld_domain_kill(d);
    kld_domain_wait(d);
    kld_domain_free(d);
    wm_destroy(m);
}

/* KST-162: the shell window is the program terminal.kxe: keys reach the
 * shell through a terminal pipe; "exit" ends the shell and the window */
static void terminal_body(void *arg)
{
    int *rc = arg;
    *rc = 0;
    wm *m = wm_create(1280, 720);
    sched_waitq wake;
    sched_waitq_init(&wake);
    kui_init(m, &wake);
    const char *argv[] = { "terminal" };
    char err[512];
    kld_domain *d = kld_launch("terminal", 1, argv, "/users/user", NULL, NULL, NULL, err, sizeof err);
    KCHECK(d != NULL);
    if (!d) { fprintf(stderr, "  %s\n", err); return; }
    KCHECK(wait_active(m, "Kestrel Shell") != NULL);
    sched_sleep_ms(500); /* the shell's prompt */
    for (const char *c = "exit"; *c; c++) {
        char one[2] = { *c, 0 };
        type(m, one);
    }
    key(m, KSYM_RETURN, 0);
    KCHECK_EQ(kld_domain_wait(d), 0);
    kld_domain_free(d);
    sched_sleep_ms(50);
    KCHECK_EQ(wm_window_count(m), 0);
    wm_destroy(m);
}

KTEST(terminal_program_runs_the_shell)
{
    snprintf(g_root, sizeof g_root, "/tmp/kestrel-uitest4-%ld", (long)getpid());
    setenv("KESTREL_ROOT", g_root, 1);
    unsetenv("KESTREL_POLICY");
    k_paths_init(false);
    KCHECK_EQ(kld_install_programs("build/programs"), 0);
    sched_t *s = sched_create(NULL);
    kld_runtime_init(s);
    int rc = -1;
    sched_spawn(s, "test", terminal_body, &rc);
    sched_run(s);
    sched_destroy(s);
    KCHECK_EQ(rc, 0);
}

KTEST(ide_saves_the_edited_file)
{
    snprintf(g_root, sizeof g_root, "/tmp/kestrel-uitest3-%ld", (long)getpid());
    setenv("KESTREL_ROOT", g_root, 1);
    unsetenv("KESTREL_POLICY");
    k_paths_init(false);
    KCHECK_EQ(kld_install_programs("build/programs"), 0);
    sched_t *s = sched_create(NULL);
    kld_runtime_init(s);
    int rc = -1;
    sched_spawn(s, "test", ide_body, &rc);
    sched_run(s);
    sched_destroy(s);
    KCHECK_EQ(rc, 0);
}

KTEST_MAIN()
