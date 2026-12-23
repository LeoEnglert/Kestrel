/* Descriptors and started programs for WASI programs (KST-195, E23 route A).
 *
 * pipe/dup/dup2 work on wasi-libc's descriptors through kestrel.wasi
 * (handle, adopt, dup). A started program is a new Kestrel program
 * (kestrel.proc.spawn, permission "spawn"): posix_spawn, system, popen and
 * the exec family go there; descriptors above 3 that posix_spawn's file
 * actions dup2 into the child go along (kestrel.proc.spawn_fds); waitpid/wait collect the exit codes. The pid
 * of a started program is its kestrel.proc handle + 100. */
#include <errno.h>
#include <fcntl.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#ifdef __kestrel_native__
#define KIMPORT(m, n) __asm__("__kimp_" m "__" n)
#else
#define KIMPORT(m, n) __attribute__((import_module(m), import_name(n)))
#endif
int k__spawn(const char *const *argv, int count, const int *stdio) KIMPORT("kestrel.proc", "spawn");
int k__spawn_fds(const char *const *argv, int count, const int *stdio,
                                                      const int *fds, int nfds) KIMPORT("kestrel.proc", "spawn_fds");
int k__wait(int proc) KIMPORT("kestrel.proc", "wait");
int k__poll(int proc) KIMPORT("kestrel.proc", "poll");
int k__pipe(int fds[2]) KIMPORT("kestrel.proc", "pipe");
int k__fork(void) KIMPORT("kestrel.proc", "fork");
int k__handle(int fd) KIMPORT("kestrel.wasi", "handle");
int k__adopt(int handle) KIMPORT("kestrel.wasi", "adopt");
int k__dup(int fd, int to) KIMPORT("kestrel.wasi", "dup");
int k__close(int handle) KIMPORT("kestrel.fs", "close");

#define PID_BASE 100
#define MAX_KIDS 64

/* kestrel.proc / kestrel.wasi return -(Linux errno); wasi-libc numbers its
 * errno values differently. */
static int lx(int e)
{
    switch (e) {
    case 1: return EPERM;   case 2: return ENOENT;  case 4: return EINTR;   case 5: return EIO;
    case 7: return E2BIG;   case 8: return ENOEXEC; case 9: return EBADF;   case 10: return ECHILD;
    case 11: return EAGAIN; case 12: return ENOMEM; case 13: return EACCES; case 14: return EFAULT;
    case 16: return EBUSY;  case 17: return EEXIST; case 22: return EINVAL; case 24: return EMFILE;
    case 28: return ENOSPC; case 32: return EPIPE;  case 38: return ENOSYS;
    default: return EIO;
    }
}
#define L_EAGAIN (-11)
#define L_EBADF  (-9)
#define L_ENOENT (-2)
#define L_ECHILD (-10)

static int fail(int err) { errno = err; return -1; }

/* ---- descriptors ------------------------------------------------------------ */
int pipe2(int fds[2], int flags)
{
    int h[2];
    int r = k__pipe(h);
    if (r < 0) return fail(lx(-r));
    int a = k__adopt(h[0]);
    if (a < 0) { k__close(h[0]); k__close(h[1]); return fail(lx(-a)); }
    int b = k__adopt(h[1]);
    if (b < 0) { close(a); k__close(h[1]); return fail(lx(-b)); }
    if (flags & O_NONBLOCK) {
        fcntl(a, F_SETFL, O_NONBLOCK);
        fcntl(b, F_SETFL, O_NONBLOCK);
    }
    fds[0] = a;
    fds[1] = b;
    return 0;
}

int pipe(int fds[2]) { return pipe2(fds, 0); }

int dup(int fd)
{
    int r = k__dup(fd, -1);
    return r < 0 ? fail(lx(-r)) : r;
}

int dup3(int fd, int to, int flags)
{
    (void)flags; /* O_CLOEXEC: nothing is inherited by exec anyway */
    if (fd == to) return fail(EINVAL);
    if (to < 0) return fail(EBADF);
    int r = k__dup(fd, to);
    return r < 0 ? fail(lx(-r)) : r;
}

int dup2(int fd, int to)
{
    if (fd == to) return fcntl(fd, F_GETFL) < 0 ? -1 : fd; /* F_GETFD does not check the descriptor */
    return dup3(fd, to, 0);
}

/* ---- started programs ----------------------------------------------------------- */
/* pids not yet waited for; ended[] holds the exit code once the watcher saw
 * the program end (the runtime frees a handle when it reports its end). */
static int kids[MAX_KIDS], ended[MAX_KIDS], nkids;
#define RUNNING (-0x7fffffff)

#ifdef _REENTRANT
#include <pthread.h>
#include <signal.h>
static pthread_mutex_t kids_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t kids_cond = PTHREAD_COND_INITIALIZER;
static bool watching;
#define LOCK() pthread_mutex_lock(&kids_lock)
#define UNLOCK() pthread_mutex_unlock(&kids_lock)

/* SIGCHLD: a thread looks at the started programs while there are any and
 * raises SIGCHLD for each that ended, as Linux does (GLib's child watches
 * wait for it). */
static void *watch(void *arg)
{
    (void)arg;
    for (;;) {
        LOCK();
        while (!nkids) pthread_cond_wait(&kids_cond, &kids_lock);
        int raised = 0;
        for (int i = 0; i < nkids; i++) {
            if (ended[i] != RUNNING) continue;
            int code = k__poll(kids[i] - PID_BASE);
            if (code == L_EAGAIN) continue;
            ended[i] = code;
            raised++;
        }
        UNLOCK();
        struct sigaction sa;
        if (raised && !sigaction(SIGCHLD, NULL, &sa) && sa.sa_handler != SIG_DFL && sa.sa_handler != SIG_IGN)
            for (; raised; raised--) raise(SIGCHLD);
        struct timespec ts = { 0, 5000000 };
        nanosleep(&ts, NULL);
    }
    return NULL;
}
#else
#define LOCK() ((void)0)
#define UNLOCK() ((void)0)
#endif

static void kid_add(int pid)
{
    LOCK();
    if (nkids < MAX_KIDS) {
        ended[nkids] = RUNNING;
        kids[nkids++] = pid;
    }
#ifdef _REENTRANT
    if (!watching) {
        pthread_t t;
        pthread_attr_t at;
        pthread_attr_init(&at);
        pthread_attr_setstacksize(&at, 64 * 1024);
        if (!pthread_create(&t, &at, watch, NULL)) {
            pthread_detach(t);
            watching = true;
        }
        pthread_attr_destroy(&at);
    }
    pthread_cond_signal(&kids_cond);
#endif
    UNLOCK();
}

/* the exit code of a started program, RUNNING while it runs (L_EAGAIN-like);
 * a program that ended leaves the list. -1: not ours. */
static int kid_take(int pid, bool block)
{
    LOCK();
    int i = 0;
    while (i < nkids && kids[i] != pid) i++;
    if (i == nkids) { UNLOCK(); return -1; }
    int code = ended[i];
    if (code == RUNNING) {
        if (block) {
            UNLOCK(); /* waiting outside the lock: the watcher may collect it meanwhile */
            code = k__wait(pid - PID_BASE);
            LOCK();
            i = 0;
            while (i < nkids && kids[i] != pid) i++;
            if (i == nkids) { UNLOCK(); return code; }
            /* the watcher's poll collected it first: the runtime reports the
             * exit code once, so this wait got -ECHILD; the code is in ended[] */
            if (code == L_ECHILD && ended[i] != RUNNING) code = ended[i];
        } else {
            code = k__poll(pid - PID_BASE);
            if (code == L_EAGAIN) { UNLOCK(); return RUNNING; }
        }
    }
    kids[i] = kids[nkids - 1];
    ended[i] = ended[nkids - 1];
    nkids--;
    UNLOCK();
    return code;
}

/* exit code -> Linux status word */
static int status_of(int code) { return (code & 0xff) << 8; }

struct kestrel_spawn_action {
    enum { SA_DUP2, SA_CLOSE, SA_OPEN } kind;
    int fd, to, oflag;
    mode_t mode;
    char *path;
};

static int add_action(posix_spawn_file_actions_t *fa, struct kestrel_spawn_action a)
{
    if (fa->n == fa->cap) {
        int cap = fa->cap ? fa->cap * 2 : 4;
        struct kestrel_spawn_action *p = realloc(fa->a, (size_t)cap * sizeof *p);
        if (!p) return ENOMEM;
        fa->a = p;
        fa->cap = cap;
    }
    fa->a[fa->n++] = a;
    return 0;
}

int posix_spawn_file_actions_init(posix_spawn_file_actions_t *fa) { memset(fa, 0, sizeof *fa); return 0; }
int posix_spawn_file_actions_destroy(posix_spawn_file_actions_t *fa)
{
    for (int i = 0; i < fa->n; i++) free(fa->a[i].path);
    free(fa->a);
    memset(fa, 0, sizeof *fa);
    return 0;
}
int posix_spawn_file_actions_adddup2(posix_spawn_file_actions_t *fa, int fd, int to)
{
    if (fd < 0 || to < 0) return EBADF;
    return add_action(fa, (struct kestrel_spawn_action){ SA_DUP2, fd, to, 0, 0, NULL });
}
int posix_spawn_file_actions_addclose(posix_spawn_file_actions_t *fa, int fd)
{
    if (fd < 0) return EBADF;
    return add_action(fa, (struct kestrel_spawn_action){ SA_CLOSE, fd, 0, 0, 0, NULL });
}
int posix_spawn_file_actions_addopen(posix_spawn_file_actions_t *fa, int fd, const char *path, int oflag, mode_t mode)
{
    if (fd < 0) return EBADF;
    char *p = strdup(path);
    if (!p) return ENOMEM;
    int r = add_action(fa, (struct kestrel_spawn_action){ SA_OPEN, fd, 0, oflag, mode, p });
    if (r) free(p);
    return r;
}
int posix_spawnattr_init(posix_spawnattr_t *a) { a->flags = 0; return 0; }
int posix_spawnattr_destroy(posix_spawnattr_t *a) { (void)a; return 0; }
int posix_spawnattr_setflags(posix_spawnattr_t *a, short flags) { a->flags = flags; return 0; }
int posix_spawnattr_getflags(const posix_spawnattr_t *a, short *flags) { *flags = (short)a->flags; return 0; }

/* The child's standard streams: the descriptor each of 0..2 refers to after
 * the file actions (opened files are closed again after the start). */
static int start(pid_t *pid, const char *prog, const posix_spawn_file_actions_t *fa, char *const argv[])
{
    int map[3] = { 0, 1, 2 }, opened[16], nopened = 0, rc = 0;
    int extra[32], nextra = 0; /* pairs: our descriptor → the child's number (above 3) */
    for (int i = 0; fa && i < fa->n && !rc; i++) {
        struct kestrel_spawn_action *a = &fa->a[i];
        int src = a->fd;
        if (a->kind == SA_DUP2) { /* the source as the child sees it so far */
            if (src < 3) src = map[src];
            else for (int j = 0; j < nextra; j += 2) if (extra[j + 1] == src) src = extra[j];
        }
        if (a->kind == SA_DUP2 && a->to < 3) map[a->to] = src;
        else if (a->kind == SA_DUP2 && a->to > 3) {
            int j = 0;
            while (j < nextra && extra[j + 1] != a->to) j += 2;
            if (j == nextra) {
                if (nextra == 32) { rc = EMFILE; break; }
                nextra += 2;
            }
            extra[j] = src, extra[j + 1] = a->to;
        } else if (a->kind == SA_DUP2) rc = EINVAL; /* 3 is the child's root folder */
        else if (a->kind == SA_CLOSE && a->fd > 3) {
            for (int j = 0; j < nextra; j += 2)
                if (extra[j + 1] == a->fd) { extra[j] = extra[nextra - 2], extra[j + 1] = extra[nextra - 1]; nextra -= 2; break; }
        }
        else if (a->kind == SA_CLOSE && a->fd < 3) map[a->fd] = -1;
        else if (a->kind == SA_OPEN && a->fd < 3) {
            int f = open(a->path, a->oflag, a->mode);
            if (f < 0) rc = errno;
            else {
                map[a->fd] = f;
                if (nopened < 16) opened[nopened++] = f;
            }
        }
    }
    int stdio[3];
    for (int i = 0; i < 3 && !rc; i++) {
        if (map[i] < 0) { stdio[i] = -1; continue; } /* closed: Kestrel gives it the parent's */
        int h = k__handle(map[i]);
        if (h < 0) rc = lx(-h);
        else stdio[i] = h;
    }
    int argc = 0;
    while (argv && argv[argc]) argc++;
    const char **args = calloc((size_t)argc + 1, sizeof *args);
    if (!rc && !args) rc = ENOMEM;
    if (!rc) {
        args[0] = prog;
        for (int i = 1; i < argc; i++) args[i] = argv[i];
        int p = nextra ? k__spawn_fds(args, argc ? argc : 1, stdio, extra, nextra / 2) : k__spawn(args, argc ? argc : 1, stdio);
        if (p < 0) rc = lx(-p);
        else {
            if (pid) *pid = p + PID_BASE;
            kid_add(p + PID_BASE);
        }
    }
    free(args);
    for (int i = 0; i < nopened; i++) close(opened[i]);
    return rc;
}

int posix_spawn(pid_t *pid, const char *path, const posix_spawn_file_actions_t *fa, const posix_spawnattr_t *attr,
                char *const argv[], char *const envp[])
{
    (void)attr;
    (void)envp;
    return start(pid, path, fa, argv);
}

int posix_spawnp(pid_t *pid, const char *file, const posix_spawn_file_actions_t *fa, const posix_spawnattr_t *attr,
                 char *const argv[], char *const envp[])
{
    /* Kestrel finds programs by name itself (installed programs) */
    return posix_spawn(pid, file, fa, attr, argv, envp);
}

static void nap(void)
{
    struct timespec ts = { 0, 2000000 };
    nanosleep(&ts, NULL);
}

pid_t waitpid(pid_t pid, int *status, int options)
{
    for (;;) {
        if (pid > 0) {
            int code = kid_take(pid, !(options & WNOHANG));
            if (code == RUNNING) return 0;
            if (code == -1) { /* not started through kid_add (or already collected) */
                code = options & WNOHANG ? k__poll(pid - PID_BASE) : k__wait(pid - PID_BASE);
                if (code == L_EAGAIN && (options & WNOHANG)) return 0;
            }
            if (code == L_EBADF || code == L_ENOENT || code == L_ECHILD || pid < PID_BASE) return fail(ECHILD);
            if (status) *status = status_of(code);
            return pid;
        }
        LOCK();
        int n = nkids, snap[MAX_KIDS];
        memcpy(snap, kids, sizeof snap);
        UNLOCK();
        if (!n) return fail(ECHILD); /* -1 or a group: any started program */
        for (int i = 0; i < n; i++) {
            int code = kid_take(snap[i], false);
            if (code == RUNNING || code == -1) continue;
            if (status) *status = status_of(code);
            return snap[i];
        }
        if (options & WNOHANG) return 0;
        nap();
    }
}

pid_t wait(int *status) { return waitpid(-1, status, 0); }

/* fork: the runtime copies this program (memory, files, working folder)
 * into a new one that continues here with 0; only the calling thread goes
 * along. Not available inside a function that called setjmp (ENOSYS). */
pid_t fork(void)
{
    fflush(NULL); /* the child must not write the parent's buffered output again */
    int r = k__fork();
    if (r < 0) return fail(lx(-r));
    if (r == 0) {
        nkids = 0; /* the parent's children are not this one's */
#ifdef _REENTRANT
        pthread_mutex_init(&kids_lock, NULL); /* the watcher thread did not come along */
        pthread_cond_init(&kids_cond, NULL);
        watching = false;
#endif
        return 0;
    }
    kid_add(r - 1 + PID_BASE);
    return r - 1 + PID_BASE;
}
pid_t vfork(void) { return fork(); }


/* exec: the new program takes over this one's streams; this one waits and
 * ends with its exit code (the closest Kestrel has to replacing an image). */
int execv(const char *path, char *const argv[])
{
    pid_t pid;
    int rc = start(&pid, path, NULL, argv);
    if (rc) return fail(rc);
    int st = 0;
    waitpid(pid, &st, 0);
    fflush(NULL);
    _exit(WEXITSTATUS(st));
}

int execve(const char *path, char *const argv[], char *const envp[]) { (void)envp; return execv(path, argv); }
int execvp(const char *file, char *const argv[]) { return execv(file, argv); }

static int execl_common(const char *path, const char *arg, va_list ap, bool env)
{
    const char *args[256];
    int n = 0;
    args[n++] = arg;
    while (n < 255 && (args[n] = va_arg(ap, const char *)) != NULL) n++;
    args[n] = NULL;
    if (env) (void)va_arg(ap, char *const *);
    return execv(path, (char *const *)args);
}

int execl(const char *path, const char *arg, ...)
{
    va_list ap;
    va_start(ap, arg);
    int r = execl_common(path, arg, ap, false);
    va_end(ap);
    return r;
}
int execlp(const char *file, const char *arg, ...)
{
    va_list ap;
    va_start(ap, arg);
    int r = execl_common(file, arg, ap, false);
    va_end(ap);
    return r;
}
int execle(const char *path, const char *arg, ...)
{
    va_list ap;
    va_start(ap, arg);
    int r = execl_common(path, arg, ap, true);
    va_end(ap);
    return r;
}

/* ---- the shell: system, popen --------------------------------------------------- */
int system(const char *cmd)
{
    if (!cmd) return 1;
    char *const argv[] = { "shell", "-c", (char *)cmd, NULL };
    pid_t pid;
    int rc = start(&pid, "shell", NULL, argv);
    if (rc) { errno = rc; return 127 << 8; }
    int st = 0;
    return waitpid(pid, &st, 0) < 0 ? -1 : st;
}

static struct { FILE *f; pid_t pid; } popened[16];

FILE *popen(const char *cmd, const char *mode)
{
    bool rd = mode && mode[0] == 'r';
    if (!mode || (mode[0] != 'r' && mode[0] != 'w')) { errno = EINVAL; return NULL; }
    int fds[2];
    if (pipe(fds)) return NULL;
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, rd ? fds[1] : fds[0], rd ? 1 : 0);
    char *const argv[] = { "shell", "-c", (char *)cmd, NULL };
    pid_t pid;
    int rc = start(&pid, "shell", &fa, argv);
    posix_spawn_file_actions_destroy(&fa);
    close(rd ? fds[1] : fds[0]);
    if (rc) { close(rd ? fds[0] : fds[1]); errno = rc; return NULL; }
    FILE *f = fdopen(rd ? fds[0] : fds[1], rd ? "r" : "w");
    if (!f) { close(rd ? fds[0] : fds[1]); return NULL; }
    for (int i = 0; i < 16; i++)
        if (!popened[i].f) { popened[i].f = f; popened[i].pid = pid; break; }
    return f;
}

int pclose(FILE *f)
{
    pid_t pid = -1;
    for (int i = 0; i < 16; i++)
        if (popened[i].f == f) { pid = popened[i].pid; popened[i].f = NULL; break; }
    fclose(f);
    if (pid < 0) return fail(ECHILD);
    int st = 0;
    return waitpid(pid, &st, 0) < 0 ? -1 : st;
}
