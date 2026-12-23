/* basename PATH [SUFFIX]: the last part of PATH (without SUFFIX). */
#include <cmd.h>

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: basename PATH [SUFFIX]\n"); return 2; }
    char b[1024];
    snprintf(b, sizeof b, "%s", kc_base(argv[1]));
    size_t n = strlen(b);
    while (n > 1 && b[n - 1] == '/') b[--n] = 0;
    if (argc > 2) {
        size_t s = strlen(argv[2]);
        if (s < n && !strcmp(b + n - s, argv[2])) b[n - s] = 0;
    }
    printf("%s\n", b);
    return 0;
}
