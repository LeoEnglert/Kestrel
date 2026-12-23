/* included before SQLite's sources (see compat.c) */
#include <stdio.h>
FILE *popen(const char *cmd, const char *mode);
int pclose(FILE *f);
