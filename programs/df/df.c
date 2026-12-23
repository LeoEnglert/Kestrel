/* df [-h] [PATH...]: size, used and free space of the disk (holding PATH). */
#include <cmd.h>

int main(int argc, char **argv) {
    char F[128];
    int first = kc_opts(argc, argv, "hk", NULL, F, NULL, "df [-h] [PATH...]");
    if (first < 0) return 2;
    if (first >= argc) argv[argc++] = "/";
    printf("%-12s %10s %10s %10s %5s\n", "Disk of", F['h'] ? "Size" : "1K-blocks", "Used", "Free", "Use%");
    int rc = 0;
    for (int i = first; i < argc; i++) {
        int64_t b[2];
        int r = k_space(argv[i], b);
        if (r < 0) { fprintf(stderr, "df: %s: %s\n", argv[i], strerror(-r)); rc = 1; continue; }
        int64_t used = b[0] - b[1];
        char s[3][32];
        int64_t v[3] = { b[0], used, b[1] };
        for (int k = 0; k < 3; k++) {
            if (F['h']) kc_human(v[k], s[k], sizeof s[k]);
            else snprintf(s[k], sizeof s[k], "%lld", (long long)(v[k] / 1024));
        }
        printf("%-12s %10s %10s %10s %4d%%\n", argv[i], s[0], s[1], s[2], b[0] ? (int)((used * 100 + b[0] - 1) / b[0]) : 0);
    }
    return rc;
}
