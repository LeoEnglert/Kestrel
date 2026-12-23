/* dirname PATH: PATH without its last part ("." if there is none). */
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv) {
    if (argc < 2) { fprintf(stderr, "usage: dirname PATH\n"); return 2; }
    char p[1024];
    snprintf(p, sizeof p, "%s", argv[1]);
    size_t n = strlen(p);
    while (n > 1 && p[n - 1] == '/') p[--n] = 0;
    char *s = strrchr(p, '/');
    if (!s) { printf(".\n"); return 0; }
    while (s > p && s[-1] == '/') s--;
    if (s == p) s++;
    *s = 0;
    printf("%s\n", p);
    return 0;
}
