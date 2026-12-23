/* Link-time wrappers for programs built by tools/debian/kcc (KST-198),
 * which links with --wrap=fcntl --wrap=pthread_create: fcntl gains
 * F_DUPFD, every thread starts through `begin` so pthread_exit can return
 * there. Only linked when the wrappers are asked for. */
#include <errno.h>
#include <fcntl.h>
#include <setjmp.h>
#include <stdarg.h>
#include <stdlib.h>
#include <unistd.h>

/* ---- fcntl with F_DUPFD (kcc links with --wrap=fcntl) ---- */
int __real_fcntl(int fd, int cmd, ...);
int __wrap_fcntl(int fd, int cmd, ...)
{
    va_list ap;
    va_start(ap, cmd);
    if (cmd == F_GETLK || cmd == F_SETLK || cmd == F_SETLKW) { /* advisory locks: granted */
        struct flock *l = va_arg(ap, struct flock *);
        va_end(ap);
        if (cmd == F_GETLK && l) l->l_type = F_UNLCK;
        return 0;
    }
    int arg = va_arg(ap, int);
    va_end(ap);
    if (cmd != F_DUPFD && cmd != F_DUPFD_CLOEXEC) return __real_fcntl(fd, cmd, arg);
    if (arg < 0) { errno = EINVAL; return -1; }
    /* the lowest free number from arg on. F_GETFL asks the runtime about the
     * descriptor; wasi-libc answers F_GETFD for any number without asking. */
    for (int to = arg; to < 1024; to++)
        if (__real_fcntl(to, F_GETFL) < 0 && errno == EBADF) return dup2(fd, to);
    errno = EMFILE;
    return -1;
}

/* ---- pthread_exit: back to where the thread started (kcc links with
 * --wrap=pthread_create, which starts every thread through `begin`) ---- */
#ifdef _REENTRANT
#include <pthread.h>
static _Thread_local jmp_buf *exit_to;
static _Thread_local void *exit_value;
struct begin_args { void *(*fn)(void *); void *arg; };

static void *begin(void *p)
{
    struct begin_args b = *(struct begin_args *)p;
    free(p);
    jmp_buf jb;
    if (setjmp(jb)) return exit_value;
    exit_to = &jb;
    return b.fn(b.arg);
}

int __real_pthread_create(pthread_t *t, const pthread_attr_t *a, void *(*fn)(void *), void *arg);
int __wrap_pthread_create(pthread_t *t, const pthread_attr_t *a, void *(*fn)(void *), void *arg)
{
    struct begin_args *b = malloc(sizeof *b);
    if (!b) return EAGAIN;
    *b = (struct begin_args){ fn, arg };
    int r = __real_pthread_create(t, a, begin, b);
    if (r) free(b);
    return r;
}

_Noreturn void pthread_exit(void *value)
{
    if (exit_to) {
        exit_value = value;
        longjmp(*exit_to, 1);
    }
    exit(0); /* the main thread */
}
#endif
