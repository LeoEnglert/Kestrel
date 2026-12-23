/* mv [-nv] FROM... TO: moves or renames files and folders; TO may be a
 * folder (they go into it).   -n never overwrite   -v name each move */
#include <cmd.h>

int main(int argc, char **argv) {
    char F[128];
    int first = kc_opts(argc, argv, "nvf", NULL, F, NULL, "mv [-nv] FROM... TO");
    if (first < 0) return 2;
    if (argc - first < 2) { fprintf(stderr, "usage: mv [-nv] FROM... TO\n"); return 2; }
    const char *dest = argv[argc - 1];
    int dir = kc_is_dir(dest), rc = 0;
    if (argc - first > 2 && !dir) { fprintf(stderr, "mv: %s is not a folder\n", dest); return 2; }
    for (int i = first; i < argc - 1; i++) {
        char to[1024];
        if (dir) kc_join(dest, kc_base(argv[i]), to, sizeof to);
        else snprintf(to, sizeof to, "%s", dest);
        k_stat_t st;
        if (F['n'] && k_stat(to, &st) == 0) continue;
        int r = k_rename(argv[i], to);
        if (r < 0) { fprintf(stderr, "mv: %s: %s\n", argv[i], strerror(-r)); rc = 1; }
        else if (F['v']) printf("'%s' -> '%s'\n", argv[i], to);
    }
    return rc;
}
