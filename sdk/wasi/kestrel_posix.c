/* Small POSIX pieces WASI leaves out (KST-198), for programs rebuilt from
 * Debian: interface names, CPU sets, resource limits, the mount table,
 * getppid, chown, spawn attributes. F_DUPFD and pthread_exit:
 * kestrel_wrap.c. */
#include <errno.h>
#include <fcntl.h>
#include <mntent.h>
#include <net/if.h>
#include <sched.h>
#include <setjmp.h>
#include <signal.h>
#include <spawn.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <pthread.h>
#include <time.h>
#include <wasi/api.h>
#include <unistd.h>

/* ---- interfaces: only the loopback ---- */
unsigned int if_nametoindex(const char *name)
{
    if (!strcmp(name, "lo")) return 1;
    errno = ENXIO;
    return 0;
}
char *if_indextoname(unsigned int index, char *name)
{
    if (index != 1) { errno = ENXIO; return NULL; }
    return strcpy(name, "lo");
}
struct if_nameindex *if_nameindex(void)
{
    struct if_nameindex *l = calloc(2, sizeof *l);
    if (!l) return NULL;
    l[0].if_index = 1;
    l[0].if_name = strdup("lo");
    return l;
}
void if_freenameindex(struct if_nameindex *l)
{
    if (!l) return;
    for (struct if_nameindex *p = l; p->if_index; p++) free(p->if_name);
    free(l);
}

/* ---- CPUs: one ---- */
int __sched_cpucount(size_t size, const cpu_set_t *set)
{
    int n = 0;
    for (size_t i = 0; i < size / sizeof(long); i++) n += __builtin_popcountl(set->__bits[i]);
    return n;
}
int sched_getaffinity(pid_t pid, size_t size, cpu_set_t *set)
{
    (void)pid;
    memset(set, 0, size);
    set->__bits[0] = 1;
    return 0;
}
int sched_setaffinity(pid_t pid, size_t size, const cpu_set_t *set) { (void)pid, (void)size, (void)set; return 0; }
int sched_getcpu(void) { return 0; }

/* ---- resource limits: unlimited ---- */
int getrlimit(int r, struct rlimit *rl)
{
    if (r < 0 || r >= RLIM_NLIMITS) { errno = EINVAL; return -1; }
    rl->rlim_cur = rl->rlim_max = r == RLIMIT_NOFILE ? 124 : RLIM_INFINITY;
    return 0;
}
int setrlimit(int r, const struct rlimit *rl)
{
    (void)rl;
    if (r < 0 || r >= RLIM_NLIMITS) { errno = EINVAL; return -1; }
    return 0;
}

/* ---- the mount table ---- */
static const char kestrel_mounts[] = "kestrel / kestrelfs rw 0 0\n";

FILE *setmntent(const char *file, const char *mode)
{
    FILE *f = file ? fopen(file, mode) : NULL;
    return f ? f : fmemopen((void *)kestrel_mounts, sizeof kestrel_mounts - 1, "r");
}
int endmntent(FILE *f) { if (f) fclose(f); return 1; }

struct mntent *getmntent_r(FILE *f, struct mntent *m, char *buf, int len)
{
    while (fgets(buf, len, f)) {
        char *save, *fields[4];
        int n = 0;
        if (buf[0] == '#') continue;
        for (char *t = strtok_r(buf, " \t\n", &save); t && n < 4; t = strtok_r(NULL, " \t\n", &save)) fields[n++] = t;
        if (n < 4) continue;
        char *freq = strtok_r(NULL, " \t\n", &save), *pass = freq ? strtok_r(NULL, " \t\n", &save) : NULL;
        *m = (struct mntent){ fields[0], fields[1], fields[2], fields[3], freq ? atoi(freq) : 0, pass ? atoi(pass) : 0 };
        return m;
    }
    return NULL;
}
struct mntent *getmntent(FILE *f)
{
    static struct mntent m;
    static char buf[1024];
    return getmntent_r(f, &m, buf, sizeof buf);
}
int addmntent(FILE *f, const struct mntent *m)
{
    return fprintf(f, "%s %s %s %s %d %d\n", m->mnt_fsname, m->mnt_dir, m->mnt_type, m->mnt_opts, m->mnt_freq, m->mnt_passno) < 0;
}
char *hasmntopt(const struct mntent *m, const char *opt)
{
    size_t n = strlen(opt);
    for (char *p = m->mnt_opts; (p = strstr(p, opt)); p += n)
        if ((p == m->mnt_opts || p[-1] == ',') && (p[n] == 0 || p[n] == ',' || p[n] == '=')) return p;
    return NULL;
}

/* ---- processes and owners ---- */
pid_t getppid(void) { return 1; }
static int own(uid_t u, gid_t g)
{
    if ((u == (uid_t)-1 || u == 1000) && (g == (gid_t)-1 || g == 1000)) return 0;
    errno = EPERM;
    return -1;
}
int chown(const char *path, uid_t u, gid_t g) { (void)path; return own(u, g); }
int lchown(const char *path, uid_t u, gid_t g) { (void)path; return own(u, g); }
int fchown(int fd, uid_t u, gid_t g) { (void)fd; return own(u, g); }
int fchownat(int dirfd, const char *path, uid_t u, gid_t g, int flags) { (void)dirfd, (void)path, (void)flags; return own(u, g); }

int posix_spawnattr_setsigdefault(posix_spawnattr_t *a, const sigset_t *s) { (void)a, (void)s; return 0; }
int posix_spawnattr_getsigdefault(const posix_spawnattr_t *a, sigset_t *s) { (void)a; sigemptyset(s); return 0; }
int posix_spawnattr_setsigmask(posix_spawnattr_t *a, const sigset_t *s) { (void)a, (void)s; return 0; }
int posix_spawnattr_getsigmask(const posix_spawnattr_t *a, sigset_t *s) { (void)a; sigemptyset(s); return 0; }
int posix_spawnattr_setpgroup(posix_spawnattr_t *a, pid_t p) { (void)a, (void)p; return 0; }
int posix_spawnattr_getpgroup(const posix_spawnattr_t *a, pid_t *p) { (void)a; *p = 0; return 0; }

#ifndef _REENTRANT
/* one thread: ending it ends the program (threads: kestrel_wrap.c) */
_Noreturn void pthread_exit(void *value) { (void)value; exit(0); }
#endif

/* ---- DNS message fields (arpa/nameser.h), network byte order ---- */
unsigned ns_get16(const unsigned char *p) { return (unsigned)p[0] << 8 | p[1]; }
unsigned long ns_get32(const unsigned char *p)
{
    return (unsigned long)p[0] << 24 | (unsigned long)p[1] << 16 | (unsigned long)p[2] << 8 | p[3];
}
void ns_put16(unsigned v, unsigned char *p) { p[0] = (unsigned char)(v >> 8), p[1] = (unsigned char)v; }
void ns_put32(unsigned long v, unsigned char *p)
{
    p[0] = (unsigned char)(v >> 24), p[1] = (unsigned char)(v >> 16), p[2] = (unsigned char)(v >> 8), p[3] = (unsigned char)v;
}

/* ---- thread attributes Kestrel has no use for ---- */
#include <pthread.h>
int pthread_getname_np(pthread_t t, char *name, size_t len)
{
    (void)t;
    if (len) name[0] = 0;
    return 0;
}
int pthread_attr_setinheritsched(pthread_attr_t *a, int inherit) { (void)a, (void)inherit; return 0; }
int pthread_attr_getinheritsched(const pthread_attr_t *a, int *inherit) { (void)a; *inherit = 0; return 0; }
int pthread_getaffinity_np(pthread_t t, size_t size, cpu_set_t *set) { (void)t; return sched_getaffinity(0, size, set); }
int pthread_setaffinity_np(pthread_t t, size_t size, const cpu_set_t *set) { (void)t, (void)size, (void)set; return 0; }
int pthread_setname_np(pthread_t t, const char *name) { (void)t, (void)name; return 0; }

/* the computer's name (Settings could name it later) */
int gethostname(char *name, size_t len)
{
    const char *h = "kestrel";
    if (len <= strlen(h)) { errno = ENAMETOOLONG; return -1; }
    strcpy(name, h);
    return 0;
}

/* sessions and process groups: every program leads its own (no job control) */
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"
__attribute__((weak)) pid_t getpid(void); /* -lwasi-emulated-getpid, when linked (kcc) */
static pid_t self_pid(void) { return getpid ? getpid() : 1; }
#pragma clang diagnostic pop
pid_t setsid(void) { return self_pid(); }
pid_t getsid(pid_t pid) { return pid ? pid : self_pid(); }
int setpgid(pid_t pid, pid_t pgid) { (void)pid; (void)pgid; return 0; }
pid_t getpgid(pid_t pid) { return pid ? pid : self_pid(); }
pid_t getpgrp(void) { return self_pid(); }
pid_t setpgrp(void) { return self_pid(); }

/* scheduling: Kestrel's cooperative scheduler is the one policy; every
 * thread has priority 0 */
int sched_get_priority_max(int policy) { (void)policy; return 0; }
int sched_get_priority_min(int policy) { (void)policy; return 0; }
int sched_getparam(pid_t pid, struct sched_param *p) { (void)pid; p->sched_priority = 0; return 0; }
int sched_getscheduler(pid_t pid) { (void)pid; return SCHED_OTHER; }
int sched_rr_get_interval(pid_t pid, struct timespec *t) { (void)pid; t->tv_sec = 0; t->tv_nsec = 0; return 0; }
int sched_setparam(pid_t pid, const struct sched_param *p) { (void)pid; (void)p; return 0; }
int sched_setscheduler(pid_t pid, int policy, const struct sched_param *p) { (void)pid; (void)policy; (void)p; return SCHED_OTHER; }
int pthread_getschedparam(pthread_t t, int *policy, struct sched_param *p)
{
    (void)t;
    *policy = SCHED_OTHER;
    p->sched_priority = 0;
    return 0;
}
int pthread_setschedparam(pthread_t t, int policy, const struct sched_param *p) { (void)t; (void)policy; (void)p; return 0; }

/* signals to threads: 0 asks whether the thread is there; a signal to the
 * calling thread goes to its handler; others: not yet (ENOTSUP) */
int pthread_kill(pthread_t t, int sig)
{
    if (sig == 0) return 0;
    if (pthread_equal(t, pthread_self())) return raise(sig) ? errno : 0;
    return ENOTSUP;
}

/* CPU-time clocks: WASI's ids, which Kestrel answers */
struct __clockid { __wasi_clockid_t id; };
const struct __clockid _CLOCK_PROCESS_CPUTIME_ID = {__WASI_CLOCKID_PROCESS_CPUTIME_ID};
const struct __clockid _CLOCK_THREAD_CPUTIME_ID = {__WASI_CLOCKID_THREAD_CPUTIME_ID};

/* flock: granted, as fcntl's locks are (kestrel_wrap.c); the descriptor
 * must be open */
int flock(int fd, int op)
{
    (void)op;
    if (fcntl(fd, F_GETFD) < 0) return -1;
    return 0;
}

/* C++ thread_local destructors (libc++abi asks libc for this): a list per
 * thread, run in reverse when the thread ends, and for the first thread at
 * exit */
struct tl_dtor { void (*fn)(void *); void *obj; struct tl_dtor *next; };
static pthread_key_t tl_key;
static pthread_once_t tl_once = PTHREAD_ONCE_INIT;
static void tl_run(void *head)
{
    for (struct tl_dtor *d = head, *n; d; d = n) {
        n = d->next;
        d->fn(d->obj);
        free(d);
    }
}
static void tl_atexit(void)
{
    void *head = pthread_getspecific(tl_key);
    pthread_setspecific(tl_key, NULL);
    tl_run(head);
}
static void tl_init(void)
{
    pthread_key_create(&tl_key, tl_run);
    atexit(tl_atexit);
}
int __cxa_thread_atexit(void (*fn)(void *), void *obj, void *dso)
{
    (void)dso;
    pthread_once(&tl_once, tl_init);
    struct tl_dtor *d = malloc(sizeof *d);
    if (!d) return -1;
    d->fn = fn;
    d->obj = obj;
    d->next = pthread_getspecific(tl_key);
    pthread_setspecific(tl_key, d);
    return 0;
}
int __cxa_thread_atexit_impl(void (*fn)(void *), void *obj, void *dso) { return __cxa_thread_atexit(fn, obj, dso); }
