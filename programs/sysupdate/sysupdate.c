/* sysupdate: your own build becomes the system (KST-174). Administrators.
 *
 *   sysupdate status            what is replaced, kept, on trial
 *   sysupdate programs [DIR]    every program built in DIR (~/build/programs:
 *                               cd /system/src; make) replaces the system's
 *   sysupdate NAME...           only these (from ~/build/programs)
 *   sysupdate runtime [FILE]    the runtime (~/build/runtime/kestrel: make
 *                               kestrel) runs on trial at the next start
 *   sysupdate undo NAME...|all  the system programs from before come back
 *
 * Each program must pass the verifier and carry its builder's signature
 * (cc signs with your key). The one it replaces is kept in
 * /system/programs.prev. A new runtime runs on trial: once its desktop has
 * run half a minute it is the system's (the old one kept as
 * /system/kestrel.prev); if it crashes or hangs, the computer starts again
 * with the old one, and the new one is put aside (/system/kestrel.failed). */
#include <kestrel.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char g_home[512];

static const char *why(int rc) {
    switch (rc) {
    case -1: return "only an administrator may change the system";
    case -2: return "not found";
    case -8: return "not a verified Kestrel program, or not a runtime";
    case -13: return "no permission (sysupdate needs \"install\")";
    case -17: return "exists";
    default: return rc == -22 ? "bad name" : "failed";
    }
}

static int status(void) {
    char buf[8192];
    int n = k_pkg_system_status(buf, sizeof buf);
    if (n < 0) { printf("sysupdate: %s\n", why(n)); return 1; }
    int progs = 0;
    printf("Runtime:\n");
    if (strstr(buf, "runtime.new\n")) printf("  your runtime waits for the next start (%s)\n",
                                             strstr(buf, "runtime.trial\n") ? "on trial now" : "then on trial");
    if (strstr(buf, "runtime.failed\n")) printf("  your last runtime failed its trial: /system/kestrel.failed\n");
    if (strstr(buf, "runtime.prev\n")) printf("  the runtime before yours is kept: /system/kestrel.prev\n");
    if (!strstr(buf, "runtime.")) printf("  the system's own\n");
    printf("System programs replaced by your build (the old ones kept):\n");
    for (char *l = buf; (l = strstr(l, "prev ")); progs++) {
        char *e = strchr(l, '\n');
        printf("  %.*s\n", (int)(e ? e - l - 5 : (long)strlen(l + 5)), l + 5);
        l = e ? e + 1 : l + strlen(l);
    }
    if (!progs) printf("  none\n");
    return 0;
}

static int one(const char *dir, const char *name) {
    char path[1024];
    snprintf(path, sizeof path, "%s/%s.kxe", dir, name);
    int rc = k_pkg_system(path, name);
    if (rc) printf("  %-16s not replaced: %s\n", name, why(rc));
    else printf("  %-16s replaced\n", name);
    return rc != 0;
}

static int programs(const char *dir) {
    int need = k_list(dir, NULL, 0);
    if (need < 0) { printf("sysupdate: %s: nothing built there (cd /system/src; make)\n", dir); return 1; }
    char *buf = malloc((size_t)need + 1);
    if (!buf || k_list(dir, buf, need + 1) < 0) return 1;
    int failed = 0, done = 0;
    printf("Your programs from %s become the system's:\n", dir);
    for (char *l = buf; *l;) {
        char *e = strchr(l, '\n');
        if (e) *e = 0;
        size_t n = strlen(l);
        if (l[0] == 'f' && n > 6 && !strcmp(l + n - 4, ".kxe")) {
            l[n - 4] = 0;
            failed += one(dir, l + 2);
            done++;
        }
        if (!e) break;
        l = e + 1;
    }
    free(buf);
    printf("%d replaced, %d not. Programs started from now on are yours; \"sysupdate undo all\" goes back.\n",
           done - failed, failed);
    return failed != 0;
}

int main(int argc, char **argv) {
    const char *h = getenv("HOME");
    snprintf(g_home, sizeof g_home, "%s", h && *h ? h : "/users/user");
    char dir[600];
    snprintf(dir, sizeof dir, "%s/build/programs", g_home);
    if (argc < 2 || !strcmp(argv[1], "status")) return status();
    if (!strcmp(argv[1], "-h") || !strcmp(argv[1], "--help")) {
        printf("sysupdate status | programs [DIR] | NAME... | runtime [FILE] | undo NAME...|all\n");
        return 0;
    }
    if (!strcmp(argv[1], "programs")) return programs(argc > 2 ? argv[2] : dir);
    if (!strcmp(argv[1], "runtime")) {
        char file[600];
        snprintf(file, sizeof file, "%s/build/runtime/kestrel", g_home);
        int rc = k_pkg_runtime(argc > 2 ? argv[2] : file);
        if (rc) { printf("sysupdate: the runtime %s: %s\n", argc > 2 ? argv[2] : file, why(rc)); return 1; }
        printf("Your runtime runs on trial at the next start (Start > Shut Down > Restart).\n"
               "After half a minute of desktop it is the system's; if it fails, the old one goes on.\n");
        return 0;
    }
    if (!strcmp(argv[1], "undo")) {
        int failed = 0;
        if (argc > 2 && !strcmp(argv[2], "all")) {
            char buf[8192];
            if (k_pkg_system_status(buf, sizeof buf) < 0) return 1;
            for (char *l = buf; (l = strstr(l, "prev "));) {
                char *e = strchr(l, '\n'), name[64];
                snprintf(name, sizeof name, "%.*s", (int)(e ? e - l - 5 : (long)strlen(l + 5)), l + 5);
                int rc = k_pkg_system_undo(name);
                printf("  %-16s %s\n", name, rc ? why(rc) : "the system's again");
                failed += rc != 0;
                l = e ? e + 1 : l + strlen(l);
            }
            return failed != 0;
        }
        for (int i = 2; i < argc; i++) {
            int rc = k_pkg_system_undo(argv[i]);
            printf("  %-16s %s\n", argv[i], rc ? why(rc) : "the system's again");
            failed += rc != 0;
        }
        return failed != 0;
    }
    int failed = 0;
    printf("Your programs from %s become the system's:\n", dir);
    for (int i = 1; i < argc; i++) failed += one(dir, argv[i]);
    return failed != 0;
}
