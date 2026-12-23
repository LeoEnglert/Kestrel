/* touch FILE...: creates empty files, or marks existing ones as changed now. */
#include <cmd.h>

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: touch FILE...\n"); return 2; }
    int rc = 0;
    for (int i = 1; i < argc; i++) {
        k_stat_t st;
        int r;
        if (k_stat(argv[i], &st) == 0) r = k_touch(argv[i]);
        else if ((r = k_open(argv[i], K_O_WRITE | K_O_CREATE)) >= 0) { k_close(r); r = 0; }
        if (r < 0) { fprintf(stderr, "touch: %s: %s\n", argv[i], strerror(-r)); rc = 1; }
    }
    return rc;
}
