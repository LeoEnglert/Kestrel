/* What SQLite's shell needs from POSIX that a Kestrel program does not have:
 * no subprocesses through libc (popen fails, .system/.shell are compiled out)
 * and no host name. */
#include <errno.h>
#include <stdio.h>
#include <string.h>

FILE *popen(const char *cmd, const char *mode) { (void)cmd; (void)mode; errno = ENOSYS; return NULL; }
int pclose(FILE *f) { (void)f; errno = ENOSYS; return -1; }
int gethostname(char *name, size_t len)
{
    if (len) { strncpy(name, "kestrel", len); name[len - 1] = 0; }
    return 0;
}
