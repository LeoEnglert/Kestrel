/* uninstall NAME...: removes programs you installed (install NAME.kxe),
 * with their permissions; the programs of the system cannot be removed.
 * Without NAME: lists what can be uninstalled. */
#include <cmd.h>

int main(int argc, char **argv) {
    if (argc < 2) {
        int err = 0, pos = 0, n = 0;
        char *buf = kc_list("/programs", &err), t, *name;
        while (buf && (name = kc_next(buf, &pos, &t)))
            if (t == 'd') printf("%s\n", name), n++;
        free(buf);
        if (!n) printf("no programs installed (install NAME.kxe installs one)\n");
        else printf("\nusage: uninstall NAME...\n");
        return 0;
    }
    int rc = 0;
    for (int i = 1; i < argc; i++) {
        char p[256];
        snprintf(p, sizeof p, "/system/programs/%s.kxe", argv[i]);
        k_stat_t st;
        int r = k_pkg_remove(argv[i]);
        if (r == -2 && k_stat(p, &st) == 0) { fprintf(stderr, "uninstall: %s is part of the system\n", argv[i]); rc = 1; }
        else if (r < 0) { fprintf(stderr, "uninstall: %s: %s\n", argv[i], r == -2 ? "not installed" : strerror(-r)); rc = 1; }
        else { k_policy_clear(argv[i]); printf("uninstalled %s\n", argv[i]); }
    }
    return rc;
}
