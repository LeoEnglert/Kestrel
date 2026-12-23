/* kestrel-cc (KST-204): POSIX functions wasi-libc leaves out that Debian's
 * programs call; linked into every native program, weak (a program or the
 * SDK that has its own wins). */
#include <errno.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <string.h>

/* no timer signal in Kestrel: nothing is scheduled (xz, e2fsprogs call it
 * for progress output) */
__attribute__((weak)) unsigned alarm(unsigned seconds)
{
    (void)seconds;
    return 0;
}

/* FLT_ROUNDS: wasi-libc's <float.h> asks clang's builtin, which gcc does not
 * have; rounding is always to nearest here (jq) */
__attribute__((weak)) int kcc_flt_rounds(void) __asm__("__builtin_flt_rounds");
__attribute__((weak)) int kcc_flt_rounds(void)
{
    return 1;
}

/* chmod: Kestrel's files have no Unix modes (what a program may do is its
 * permissions'): changing them succeeds for a file that exists, as on a
 * FAT disk, instead of wasi-libc's "not implemented" that makes gzip, xz
 * and bzip2 give up after writing (linked with --wrap) */
#include <sys/stat.h>
#include <fcntl.h>

int __wrap_chmod(const char *path, mode_t mode)
{
    struct stat st;
    (void)mode;
    return stat(path, &st);
}

int __wrap_fchmod(int fd, mode_t mode)
{
    struct stat st;
    (void)mode;
    return fstat(fd, &st);
}

int __wrap_fchmodat(int dirfd, const char *path, mode_t mode, int flags)
{
    struct stat st;
    (void)mode;
    return fstatat(dirfd, path, &st, flags & AT_SYMLINK_NOFOLLOW);
}

/* terminals (<termios.h> of tools/kcc/include): not one yet (KST-202) */
#include <termios.h>
__attribute__((weak)) int tcgetattr(int fd, struct termios *t) { (void)fd, (void)t; errno = ENOTTY; return -1; }
__attribute__((weak)) int tcsetattr(int fd, int act, const struct termios *t) { (void)fd, (void)act, (void)t; errno = ENOTTY; return -1; }
__attribute__((weak)) int tcdrain(int fd) { (void)fd; errno = ENOTTY; return -1; }
__attribute__((weak)) int tcflush(int fd, int q) { (void)fd, (void)q; errno = ENOTTY; return -1; }
__attribute__((weak)) int tcflow(int fd, int a) { (void)fd, (void)a; errno = ENOTTY; return -1; }
__attribute__((weak)) int tcsendbreak(int fd, int d) { (void)fd, (void)d; errno = ENOTTY; return -1; }
__attribute__((weak)) pid_t tcgetpgrp(int fd) { (void)fd; errno = ENOTTY; return -1; }
__attribute__((weak)) int tcsetpgrp(int fd, pid_t p) { (void)fd, (void)p; errno = ENOTTY; return -1; }
__attribute__((weak)) pid_t tcgetsid(int fd) { (void)fd; errno = ENOTTY; return -1; }
__attribute__((weak)) speed_t cfgetospeed(const struct termios *t) { return t->c_ospeed; }
__attribute__((weak)) speed_t cfgetispeed(const struct termios *t) { return t->c_ispeed; }
__attribute__((weak)) int cfsetospeed(struct termios *t, speed_t s) { t->c_ospeed = s; return 0; }
__attribute__((weak)) int cfsetispeed(struct termios *t, speed_t s) { t->c_ispeed = s; return 0; }
__attribute__((weak)) void cfmakeraw(struct termios *t)
{
    t->c_iflag &= ~(tcflag_t)(IGNBRK | BRKINT | PARMRK | ISTRIP | INLCR | IGNCR | ICRNL | IXON);
    t->c_oflag &= ~(tcflag_t)OPOST;
    t->c_lflag &= ~(tcflag_t)(ECHO | ECHONL | ICANON | ISIG | IEXTEN);
    t->c_cflag = (t->c_cflag & ~(tcflag_t)(CSIZE | PARENB)) | CS8;
}

/* umask: Kestrel's files have no modes; the value is kept for the program */
static mode_t g_umask = 022;
__attribute__((weak)) mode_t umask(mode_t mask)
{
    mode_t old = g_umask;
    g_umask = mask & 0777;
    return old;
}

/* wait3/wait4 (dash): waitpid without the resource usage */
struct rusage;
__attribute__((weak)) pid_t wait4(pid_t pid, int *status, int options, struct rusage *ru)
{
    (void)ru;
    return waitpid(pid, status, options);
}
__attribute__((weak)) pid_t wait3(int *status, int options, struct rusage *ru)
{
    return wait4(-1, status, options, ru);
}

/* initgroups (tar, as root restoring owners): one user per program in
 * Kestrel, no supplementary groups to set */
__attribute__((weak)) int initgroups(const char *user, gid_t group) { (void)user, (void)group; return 0; }

/* sigwait: Kestrel delivers no asynchronous signals to wait for */
#include <signal.h>
__attribute__((weak)) int sigwait(const sigset_t *set, int *sig) { (void)set, (void)sig; return ENOSYS; }
