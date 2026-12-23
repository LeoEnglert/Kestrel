/* allow                       list the saved permissions
 * allow PROG                  show what PROG may do
 * allow PROG GRANT...         save PROG's permissions (log time fs fs:read:DIR
 *                             fs:write:DIR spawn procs policy net syslog ui install)
 * allow FILE.kxe GRANT...     permissions for exactly this program file, from
 *                             wherever it is started; a changed file loses them
 * allow -k FILE.kxe GRANT...  for every program signed with the key that
 *                             signed FILE.kxe (see sign)
 * allow key:ID GRANT...       the same with the key id (sign -k shows yours)
 * allow X nothing             X may do nothing
 * allow X default             back to what Kestrel ships */
#include <errno.h>
#include <kestrel.h>
#include <stdio.h>
#include <string.h>

static int is_file(const char *s) {
    size_t n = strlen(s);
    return strchr(s, '/') || (n > 4 && !strcmp(s + n - 4, ".kxe"));
}

int main(int argc, char **argv) {
    static char buf[16384];
    if (argc == 1) {
        int n = k_policy_list(buf, sizeof buf - 1);
        if (n < 0) { fprintf(stderr, "allow: %s\n", strerror(-n)); return 1; }
        if (!n) printf("no saved permissions: programs have what Kestrel ships\n");
        else fputs(buf, stdout);
        return 0;
    }
    int ai = 1, by_key = 0;
    if (!strcmp(argv[1], "-k")) {
        by_key = 1, ai = 2;
        if (argc < 3) { fprintf(stderr, "usage: allow -k FILE.kxe GRANT...\n"); return 2; }
    }
    char key[96];
    const char *prog = argv[ai];
    if (by_key || is_file(prog)) {
        char id[160];
        int r = k_pkg_identify(prog, id, sizeof id - 1);
        if (r == -EPERM) { fprintf(stderr, "allow: %s: the signature does not match (changed after signing)\n", prog); return 1; }
        if (r < 0) { fprintf(stderr, "allow: %s: %s\n", prog, strerror(-r)); return 1; }
        id[r] = 0;
        char *nl = strchr(id, '\n');
        if (by_key) {
            if (!nl || !nl[1]) { fprintf(stderr, "allow: %s is not signed (sign it with: sign %s)\n", prog, prog); return 1; }
            snprintf(key, sizeof key, "%.*s", (int)strcspn(nl + 1, "\n"), nl + 1);
        } else snprintf(key, sizeof key, "%.*s", (int)strcspn(id, "\n"), id);
        prog = key;
    }
    argc -= ai - 1, argv += ai - 1;
    if (argc == 2) {
        int saved = k_policy_get(prog, buf, sizeof buf);
        if (saved < 0) { fprintf(stderr, "allow: %s: %s\n", prog, strerror(-saved)); return 1; }
        printf("%s may: %s%s\n", prog, *buf ? buf : "nothing", saved ? "" : " (default)");
        return 0;
    }
    if (argc == 3 && !strcmp(argv[2], "default")) {
        int r = k_policy_clear(prog);
        if (r < 0) { fprintf(stderr, "allow: %s: %s\n", prog, strerror(-r)); return 1; }
        k_policy_get(prog, buf, sizeof buf);
        printf("%s may: %s (default)\n", prog, *buf ? buf : "nothing");
        return 0;
    }
    char all[1024] = "";
    if (!(argc == 3 && !strcmp(argv[2], "nothing")))
        for (int i = 2; i < argc; i++) {
            size_t l = strlen(all);
            snprintf(all + l, sizeof all - l, "%s%s", l ? "," : "", argv[i]);
        }
    char err[256] = "";
    int r = k_policy_set(prog, all, err, sizeof err);
    if (r < 0) { fprintf(stderr, "allow: %s\n", *err ? err : strerror(-r)); return 1; }
    printf("%s may now: %s\n", prog, *all ? all : "nothing");
    return 0;
}
