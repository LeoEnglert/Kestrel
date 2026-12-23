/* sleep SECONDS: waits (1.5 = one and a half seconds). */
#include <kestrel.h>
#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv) {
    if (argc != 2) { fprintf(stderr, "usage: sleep SECONDS\n"); return 2; }
    char *end;
    long whole = strtol(argv[1], &end, 10), ms = whole * 1000;
    if (*end == '.') { long f = 100; for (end++; *end >= '0' && *end <= '9'; end++, f /= 10) ms += (*end - '0') * f; }
    k_sleep_ms(ms);
    return 0;
}
