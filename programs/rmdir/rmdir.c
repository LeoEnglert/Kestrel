/* rmdir FOLDER...: removes empty folders. */
#include <cmd.h>

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: rmdir FOLDER...\n"); return 2; }
    int rc = 0;
    for (int i = 1; i < argc; i++) {
        if (!kc_is_dir(argv[i])) { fprintf(stderr, "rmdir: %s: not a folder\n", argv[i]); rc = 1; continue; }
        int r = k_remove(argv[i]);
        if (r < 0) { fprintf(stderr, "rmdir: %s: %s\n", argv[i], strerror(-r)); rc = 1; }
    }
    return rc;
}
