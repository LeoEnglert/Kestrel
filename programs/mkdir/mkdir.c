/* mkdir [-pv] FOLDER...: creates folders.   -p with the folders above it,
 * no error if it is there   -v name each folder made */
#include <cmd.h>

static char F[128];

static int make(const char *p) {
    int r = k_mkdir(p);
    if (r == 0 && F['v']) printf("mkdir: created '%s'\n", p);
    if (r == -EEXIST && F['p'] && kc_is_dir(p)) return 0;
    if (r == -ENOENT && F['p']) { /* make the parent first */
        char parent[1024];
        snprintf(parent, sizeof parent, "%s", p);
        char *s = strrchr(parent, '/');
        while (s && s > parent && s[1] == 0) { *s = 0; s = strrchr(parent, '/'); }
        if (s && s > parent) {
            *s = 0;
            if (make(parent) == 0) return make(p);
        }
    }
    return r;
}

int main(int argc, char **argv) {
    int first = kc_opts(argc, argv, "pv", NULL, F, NULL, "mkdir [-pv] FOLDER...");
    if (first < 0) return 2;
    if (first >= argc) { fprintf(stderr, "usage: mkdir [-pv] FOLDER...\n"); return 2; }
    int rc = 0;
    for (int i = first; i < argc; i++) {
        int r = make(argv[i]);
        if (r < 0) { fprintf(stderr, "mkdir: %s: %s\n", argv[i], strerror(-r)); rc = 1; }
    }
    return rc;
}
