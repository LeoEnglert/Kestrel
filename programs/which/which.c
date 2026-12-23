/* which NAME...: where the program NAME is (what the shell would run). */
#include <cmd.h>

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: which NAME...\n"); return 2; }
    static const char *builtins[] = { "cd", "pwd", "exit", "help" };
    int rc = 0;
    for (int i = 1; i < argc; i++) {
        const char *n = argv[i];
        int found = 0;
        for (int b = 0; b < 4; b++) if (!strcmp(n, builtins[b])) { printf("%s: built into the shell\n", n); found = 1; }
        if (found) continue;
        char p[1024];
        k_stat_t st;
        if (strchr(n, '/')) snprintf(p, sizeof p, "%s", n);
        else snprintf(p, sizeof p, "/system/programs/%s.kxe", n);
        if (k_stat(p, &st) == 0) { printf("%s\n", p); continue; }
        snprintf(p, sizeof p, "/programs/%s/%s.kxe", n, n);
        if (!strchr(n, '/') && k_stat(p, &st) == 0) { printf("%s\n", p); continue; }
        snprintf(p, sizeof p, "%s.kxe", n);
        if (k_stat(p, &st) == 0) { printf("./%s (in this folder: run it as ./%s)\n", p, p); continue; }
        fprintf(stderr, "which: no %s\n", n);
        rc = 1;
    }
    return rc;
}
