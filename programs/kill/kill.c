/* kill ID|NAME: ends a running program. */
#include <kestrel.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(int argc, char **argv) {
    if (argc != 2) { fprintf(stderr, "usage: kill ID|NAME\n"); return 2; }
    int id = -1;
    if (argv[1][0] >= '0' && argv[1][0] <= '9') id = atoi(argv[1]);
    else {
        static char buf[16384];
        int n = k_proc_list(buf, sizeof buf - 1);
        for (char *line = buf; n > 0 && *line;) {
            char *end = strchr(line, '\n');
            if (!end) break;
            *end = 0;
            char *name = strrchr(line, ' ');
            if (name && !strcmp(name + 1, argv[1]) && strstr(line, " running ")) id = atoi(line);
            line = end + 1;
        }
    }
    int r = id < 0 ? -3 : k_kill_id(id);
    if (r < 0) { fprintf(stderr, "kill: %s: %s\n", argv[1], r == -3 ? "no such program" : strerror(-r)); return 1; }
    return 0;
}
