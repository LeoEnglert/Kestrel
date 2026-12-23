/* ps: the running programs. */
#include <kestrel.h>
#include <stdio.h>
#include <string.h>

int main(int argc, char **argv) {
    static char buf[16384];
    int n = k_proc_list(buf, sizeof buf - 1);
    if (n < 0) { fprintf(stderr, "ps: %s\n", strerror(-n)); return 1; }
    printf("  ID  STATE    NAME\n");
    for (char *line = buf; *line;) {
        char *end = strchr(line, '\n');
        if (!end) break;
        *end = 0;
        char *state = strchr(line, ' ');
        char *name = state ? strchr(state + 1, ' ') : NULL;
        if (name) { *state++ = 0; *name++ = 0; printf("%4s  %-8s %s\n", line, state, name); }
        line = end + 1;
    }
    return 0;
}
