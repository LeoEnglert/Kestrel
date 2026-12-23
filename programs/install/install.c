/* install                       list the programs you installed
 * install FILE.kxe [GRANT...]   install a program (name = file name) and
 *                               give it permissions (ui, net, fs, ...)
 * install -n NAME FILE.kxe ...  under another name
 * install -r NAME               remove it (or: uninstall NAME)
 *
 * Installed programs live in /programs/NAME and start by name from the
 * shell; programs with windows also appear in Start > Programs. Every
 * program gets "log time" plus what you grant here or later with allow. */
#include <kestrel.h>
#include <stdio.h>
#include <string.h>

static int list(void)
{
    static char buf[16384];
    int n = k_list("/programs", buf, sizeof buf - 1);
    if (n < 0) { printf("no programs installed\n"); return 0; }
    buf[n] = 0;
    int count = 0;
    for (char *line = buf; *line;) {
        char *next = strchr(line, '\n');
        if (next) *next++ = 0;
        if (line[0] == 'd' && line[1] == ' ') { /* "d NAME": each program is a folder */
            line += 2;
            static char g[1024];
            int saved = k_policy_get(line, g, sizeof g);
            printf("%-20s %s%s\n", line, *g ? g : "nothing", saved > 0 ? "" : " (default)");
            count++;
        }
        line = next ? next : line + strlen(line);
    }
    if (!count) printf("no programs installed\n");
    return 0;
}

int main(int argc, char **argv)
{
    if (argc == 1) return list();
    if (!strcmp(argv[1], "-h") || !strcmp(argv[1], "--help")) {
        printf("usage: install [-n NAME] FILE.kxe [GRANT...] | install -r NAME | install\n"
               "grants: ui net fs fs:read:DIR fs:write:DIR spawn (see: help allow)\n");
        return 0;
    }
    if (!strcmp(argv[1], "-r")) {
        if (argc != 3) { fprintf(stderr, "usage: install -r NAME\n"); return 2; }
        int r = k_pkg_remove(argv[2]);
        if (r < 0) { fprintf(stderr, "install: %s: %s\n", argv[2], r == -2 ? "not installed" : strerror(-r)); return 1; }
        printf("removed %s\n", argv[2]);
        return 0;
    }
    int i = 1;
    char name[65] = "";
    if (!strcmp(argv[i], "-n") && argc > 3) { snprintf(name, sizeof name, "%s", argv[i + 1]); i += 2; }
    const char *file = argv[i++];
    if (!name[0]) {
        const char *b = strrchr(file, '/') ? strrchr(file, '/') + 1 : file;
        size_t l = strlen(b);
        if (l > 4 && !strcmp(b + l - 4, ".kxe")) l -= 4;
        snprintf(name, sizeof name, "%.*s", (int)l, b);
    }
    int r = k_pkg_install(file, name);
    if (r < 0) {
        const char *why = r == -2 ? "file not found" : r == -17 ? "a Kestrel program has this name (use -n NAME)"
                        : r == -8 ? "not a verified Kestrel program (.kxe)" : r == -22 ? "bad name" : strerror(-r);
        fprintf(stderr, "install: %s: %s\n", file, why);
        return 1;
    }
    char grants[1024] = "log time", err[256] = "";
    for (; i < argc; i++) {
        size_t l = strlen(grants);
        snprintf(grants + l, sizeof grants - l, " %s", argv[i]);
    }
    if (argc > 2 && (r = k_policy_set(name, grants, err, sizeof err)) < 0) {
        fprintf(stderr, "install: %s installed, but the permissions were refused: %s\n", name, err[0] ? err : strerror(-r));
        return 1;
    }
    char g[1024];
    k_policy_get(name, g, sizeof g);
    printf("installed %s (may: %s). Start it with: %s\n", name, *g ? g : "nothing", name);
    return 0;
}
