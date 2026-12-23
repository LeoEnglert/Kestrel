/* wasitest: what standard C programs (wasi-libc) need from Kestrel, checked
 * from inside a program: stdio, files, folders, the working folder, the
 * environment, time, formatting and the C library. Run it in a folder the
 * program may write (default permissions: the user's folder); it works in a
 * scratch folder it creates and removes. Exit code = failures.
 *
 * wasitest net PORT: TCP against an echo server on 127.0.0.1:PORT (needs
 * the permission "net"; tests/shell/test_shell.c starts the server).
 * wasitest sjlj: setjmp/longjmp (runtime nested calls, KST-148).
 * wasitest ipc: socket pairs passing a memfd to another program (and a
 * socket handed to it as descriptor 17 when it starts), shared
 * memory between the two (KST-196). */
#include <arpa/inet.h>
#include <dirent.h>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <poll.h>
#include <setjmp.h>
#include <spawn.h>
#include <sys/mman.h>
#include <sys/select.h>
#include <sys/wait.h>
#include <sys/socket.h>
#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static int failures;
static void check(const char *what, int ok)
{
    printf("%-36s %s\n", what, ok ? "ok" : "FAILED");
    if (!ok) failures++;
}

static int cmp_int(const void *a, const void *b) { return *(const int *)a - *(const int *)b; }

static int net_checks(int port)
{
    char svc[16], buf[64];
    snprintf(svc, sizeof svc, "%d", port);
    struct addrinfo hints = { .ai_family = AF_INET, .ai_socktype = SOCK_STREAM }, *res = NULL;
    check("getaddrinfo localhost", getaddrinfo("localhost", svc, &hints, &res) == 0 && res &&
                                       res->ai_family == AF_INET &&
                                       ((struct sockaddr_in *)res->ai_addr)->sin_port == htons((uint16_t)port));
    int fd = res ? socket(res->ai_family, res->ai_socktype, res->ai_protocol) : -1;
    check("socket", fd >= 0);
    check("connect (blocking)", fd >= 0 && connect(fd, res->ai_addr, res->ai_addrlen) == 0);
    check("send", send(fd, "hello\n", 6, MSG_NOSIGNAL) == 6);
    struct pollfd pf = { .fd = fd, .events = POLLIN };
    check("poll: readable", poll(&pf, 1, 5000) == 1 && (pf.revents & POLLIN));
    check("recv MSG_PEEK", recv(fd, buf, 2, MSG_PEEK) == 2 && !memcmp(buf, "he", 2));
    ssize_t n = 0;
    while (n < 6) { ssize_t r = read(fd, buf + n, sizeof buf - (size_t)n); if (r <= 0) break; n += r; }
    check("echo back", n == 6 && !memcmp(buf, "hello\n", 6));
    struct sockaddr_in peer;
    socklen_t pl = sizeof peer;
    check("getpeername", getpeername(fd, (struct sockaddr *)&peer, &pl) == 0 && peer.sin_port == htons((uint16_t)port));
    pf.revents = 0;
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    int pr = poll(&pf, 1, 100);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    long ms = (t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000;
    check("poll: timeout when idle", pr == 0 && ms >= 90);
    close(fd);

    /* non-blocking connect, as curl does it */
    fd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);
    int rc = fd >= 0 ? connect(fd, res->ai_addr, res->ai_addrlen) : -1;
    check("connect (non-blocking)", rc == 0 || (rc < 0 && errno == EINPROGRESS));
    fd_set wr;
    FD_ZERO(&wr);
    FD_SET(fd, &wr);
    struct timeval tv = { 5, 0 };
    int err = -1;
    socklen_t el = sizeof err;
    check("select: writable", select(fd + 1, NULL, &wr, NULL, &tv) == 1 && FD_ISSET(fd, &wr));
    check("SO_ERROR = 0", getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &el) == 0 && err == 0);
    check("read would block: EAGAIN", read(fd, buf, sizeof buf) < 0 && errno == EAGAIN);
    close(fd);
    freeaddrinfo(res);

    struct sockaddr_in closed = { .sin_family = AF_INET, .sin_port = htons(1) };
    inet_pton(AF_INET, "127.0.0.1", &closed.sin_addr);
    fd = socket(AF_INET, SOCK_STREAM, 0);
    check("connect to a closed port: ECONNREFUSED", connect(fd, (struct sockaddr *)&closed, sizeof closed) < 0 &&
                                                     errno == ECONNREFUSED);
    close(fd);
    check("unknown service", getaddrinfo("localhost", "nosuch", &hints, &res) == EAI_SERVICE);
    printf(failures ? "%d check(s) FAILED\n" : "all checks passed\n", failures);
    return failures;
}

/* ---- setjmp/longjmp ---- */
static jmp_buf jb_outer, jb_inner;
static int depth_reached;

__attribute__((noinline)) static void dive(int n, int val)
{
    depth_reached = n;
    if (n == 0) longjmp(jb_outer, val);
    dive(n - 1, val);
    printf("not reached\n");
}

__attribute__((noinline)) static double mix(int a, double b, long long c, float d, int e, int f, int g, int h, double i)
{
    return a + b + (double)c + d + e + f + g + h + i;
}

__attribute__((noinline)) static int inner_catch(int rethrow)
{
    if (setjmp(jb_inner)) {
        if (rethrow) longjmp(jb_outer, 7);
        return 5;
    }
    dive(3, 1); /* jumps to jb_outer, through this frame */
    return -1;
}

__attribute__((noinline)) static void throw_inner(void) { longjmp(jb_inner, 1); }

static int sjlj_checks(void)
{
    volatile int r, kept = 11;
    r = setjmp(jb_outer);
    if (r == 0) dive(100, 42);
    check("longjmp from 100 calls deep", r == 42 && depth_reached == 0 && kept == 11);

    r = setjmp(jb_outer);
    if (r == 0) dive(2, 0);
    check("longjmp(env, 0) returns 1", r == 1);

    volatile double m = 0;
    r = setjmp(jb_outer);
    if (r == 0) m = mix(1, 2.5, 3000000000LL, 0.5f, 5, 6, 7, 8, 9.25);
    check("calls with mixed arguments", r == 0 && m == 3000000039.25);

    volatile int got = 0;
    r = setjmp(jb_outer);
    if (r == 0) {
        if (setjmp(jb_inner) == 0) throw_inner();
        else got = 3;
    }
    check("nested setjmp, inner catches", r == 0 && got == 3);

    r = setjmp(jb_outer);
    if (r == 0) got = inner_catch(0);
    check("jump past an inner setjmp", r == 1);

    volatile int n = 0;
    for (int i = 0; i < 5000; i++) {
        if (setjmp(jb_outer) == 0) dive(i % 7, i + 1);
        else n++;
    }
    check("5000 jumps in a loop", n == 5000);

    int s = setjmp(jb_outer);
    if (s == 0) {
        static jmp_buf *chain;
        chain = &jb_outer;
        (void)chain;
        if (setjmp(jb_inner) == 0) dive(5, 9);
    }
    check("jump to the outer of two", s == 9);
    printf("%d failures\n", failures);
    return failures;
}

/* ---- descriptors and started programs (KST-195) ------------------------------- */
static int read_all(int fd, char *buf, int cap)
{
    int n = 0;
    for (ssize_t r; n < cap - 1 && (r = read(fd, buf + n, (size_t)(cap - 1 - n))) > 0;) n += (int)r;
    buf[n] = 0;
    return n;
}

static int proc_checks(void)
{
    char buf[256];
    int p[2];
    check("pipe", pipe(p) == 0);
    check("pipe: write, read back", write(p[1], "abc", 3) == 3 && read(p[0], buf, sizeof buf) == 3 && !memcmp(buf, "abc", 3));
    int d = dup(p[1]);
    check("dup shares the pipe end", d > 2 && write(d, "xy", 2) == 2 && read(p[0], buf, sizeof buf) == 2 && !memcmp(buf, "xy", 2));
    close(d);
    close(p[1]);
    check("all writers closed: end of file", read(p[0], buf, sizeof buf) == 0);
    close(p[0]);

    /* stdout into a file and back */
    fflush(stdout);
    int saved = dup(1), f = open("proc.tmp", O_CREAT | O_TRUNC | O_WRONLY, 0644);
    int redirected = saved > 2 && f > 2 && dup2(f, 1) == 1;
    printf("into the file\n");
    fflush(stdout);
    dup2(saved, 1);
    close(saved);
    close(f);
    f = open("proc.tmp", O_RDONLY);
    int n = f >= 0 ? read_all(f, buf, sizeof buf) : 0;
    check("dup2 onto stdout", redirected);
    check("stdout restored, the file has the line", n == 14 && !strcmp(buf, "into the file\n"));
    if (f >= 0) close(f);
    unlink("proc.tmp");

    /* started programs */
    FILE *pf = popen("echo hello from echo", "r");
    check("popen reads a command's output", pf && fgets(buf, sizeof buf, pf) && !strcmp(buf, "hello from echo\n"));
    check("pclose: exit status 0", pf && pclose(pf) == 0);
    int st = system("wasitest exit 5");
    check("system: exit code", WIFEXITED(st) && WEXITSTATUS(st) == 5);
    check("system: no such program", system("nosuchprogram") != 0);

    pipe(p);
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, p[1], 1);
    char *const eargv[] = { "echo", "spawned", NULL };
    pid_t pid = 0;
    int rc = posix_spawnp(&pid, "echo", &fa, NULL, eargv, NULL);
    posix_spawn_file_actions_destroy(&fa);
    close(p[1]);
    n = rc == 0 ? read_all(p[0], buf, sizeof buf) : 0;
    close(p[0]);
    check("posix_spawnp with stdout into a pipe", rc == 0 && pid > 0 && !strcmp(buf, "spawned\n"));
    check("waitpid", waitpid(pid, &st, 0) == pid && WIFEXITED(st) && WEXITSTATUS(st) == 0);
    check("waitpid: no children left", waitpid(-1, &st, WNOHANG) < 0 && errno == ECHILD);

    char *const xargv[] = { "wasitest", "exit", "3", NULL };
    rc = posix_spawn(&pid, "wasitest", NULL, NULL, xargv, NULL);
    pid_t got = wait(&st);
    if (got != pid || WEXITSTATUS(st) != 3) printf("  spawn %d pid %d got %d status %d errno %d\n", rc, pid, got, st, errno);
    check("wait for any", rc == 0 && got == pid && WEXITSTATUS(st) == 3);
    check("exec: runs the program, ends with its code", system("wasitest exec") == (9 << 8));
    /* fork: a copy that continues with 0 */
    static int shared_value = 1;
    pipe(p);
    pid = fork();
    if (pid == 0) {
        shared_value = 2; /* the parent keeps its own copy */
        close(p[0]);
        write(p[1], "from the child", 14);
        _exit(4);
    }
    close(p[1]);
    n = pid > 0 ? read_all(p[0], buf, sizeof buf) : 0;
    close(p[0]);
    check("fork: the child writes into the pipe", pid > 0 && !strcmp(buf, "from the child"));
    check("fork: waitpid gets the child's exit code", pid > 0 && waitpid(pid, &st, 0) == pid && WEXITSTATUS(st) == 4);
    check("fork: memory is copied, not shared", shared_value == 1);
    /* the classic fork + dup2 + exec */
    pipe(p);
    pid = fork();
    if (pid == 0) {
        dup2(p[1], 1);
        close(p[0]);
        close(p[1]);
        char *const ea[] = { "echo", "via", "exec", NULL };
        execvp("echo", ea);
        _exit(127);
    }
    close(p[1]);
    n = pid > 0 ? read_all(p[0], buf, sizeof buf) : 0;
    close(p[0]);
    check("fork + dup2 + exec", pid > 0 && !strcmp(buf, "via exec\n") && waitpid(pid, &st, 0) == pid && WEXITSTATUS(st) == 0);
    printf(failures ? "%d check(s) FAILED\n" : "all checks passed\n", failures);
    return failures;
}

/* sends `text` and, if fd >= 0, the descriptor with it */
static int send_fd(int sock, const char *text, int fd)
{
    struct iovec v = { (void *)text, strlen(text) };
    union { struct cmsghdr h; char buf[CMSG_SPACE(sizeof(int))]; } ctl;
    struct msghdr m = { .msg_iov = &v, .msg_iovlen = 1 };
    if (fd >= 0) {
        memset(&ctl, 0, sizeof ctl);
        m.msg_control = ctl.buf;
        m.msg_controllen = sizeof ctl.buf;
        struct cmsghdr *c = CMSG_FIRSTHDR(&m);
        c->cmsg_level = SOL_SOCKET;
        c->cmsg_type = SCM_RIGHTS;
        c->cmsg_len = CMSG_LEN(sizeof(int));
        memcpy(CMSG_DATA(c), &fd, sizeof fd);
    }
    return (int)sendmsg(sock, &m, 0);
}

/* receives into buf (NUL-terminated); *fd = a passed descriptor or -1 */
static int recv_fd(int sock, char *buf, int cap, int *fd, int *flags)
{
    struct iovec v = { buf, (size_t)cap - 1 };
    union { struct cmsghdr h; char b[CMSG_SPACE(sizeof(int) * 4)]; } ctl;
    struct msghdr m = { .msg_iov = &v, .msg_iovlen = 1, .msg_control = ctl.b, .msg_controllen = sizeof ctl.b };
    int n = (int)recvmsg(sock, &m, 0);
    buf[n > 0 ? n : 0] = 0;
    *fd = -1;
    struct cmsghdr *c = CMSG_FIRSTHDR(&m);
    if (c && c->cmsg_type == SCM_RIGHTS) memcpy(fd, CMSG_DATA(c), sizeof *fd);
    if (flags) *flags = m.msg_flags;
    return n;
}

#define SHM_SIZE (256 * 1024)

/* the other program: its stdin is the socket */
static int ipc_child(void)
{
    char buf[64];
    int fd;
    if (recv_fd(0, buf, sizeof buf, &fd, NULL) <= 0 || strcmp(buf, "take it") || fd < 0) return 2;
    char *m = mmap(NULL, SHM_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (m == MAP_FAILED) { fprintf(stderr, "ipc-child: mmap: %s\n", strerror(errno)); return 3; }
    if (strcmp(m, "from the parent") || m[SHM_SIZE - 1] != 'P') { fprintf(stderr, "ipc-child: sees \"%.20s\"\n", m); return 3; }
    strcpy(m + 4096, "from the child");
    m[SHM_SIZE - 1] = 'C';
    munmap(m, SHM_SIZE);
    close(fd);
    return send_fd(0, "done", -1) == 4 ? 0 : 4;
}

/* a program given a socket as descriptor N (named in argv, as WebKit
 * starts its helper programs) */
static int ipc_fd_child(int n) { return write(n, "via fd", 6) == 6 ? 0 : 5; }

static int ipc_checks(void)
{
    int sv[2];
    char buf[64];
    setvbuf(stdout, NULL, _IOLBF, 0); /* each check as it happens */
    check("socketpair (seqpacket)", socketpair(AF_UNIX, SOCK_SEQPACKET, 0, sv) == 0);
    check("messages keep their boundaries", send_fd(sv[0], "one", -1) == 3 && send_fd(sv[0], "two", -1) == 3 &&
          read(sv[1], buf, sizeof buf) == 3 && read(sv[1], buf, sizeof buf) == 3 && !memcmp(buf, "two", 3));
    int fl = 0, got;
    struct iovec v = { buf, 2 };
    struct msghdr m = { .msg_iov = &v, .msg_iovlen = 1 };
    send_fd(sv[0], "longer", -1);
    check("a cut message says so (MSG_TRUNC)", recvmsg(sv[1], &m, 0) == 2 && (m.msg_flags & MSG_TRUNC));

    int mfd = memfd_create("wasitest", 0);
    check("memfd_create + ftruncate", mfd >= 0 && ftruncate(mfd, SHM_SIZE) == 0);
    char *shm = mmap(NULL, SHM_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, mfd, 0);
    check("mmap shared memory", shm != MAP_FAILED && ((unsigned long)shm & 4095) == 0);
    strcpy(shm, "from the parent");
    shm[SHM_SIZE - 1] = 'P';
    int mfd2 = -1;
    check("a descriptor passed within the program", send_fd(sv[0], "x", mfd) == 1 &&
          recv_fd(sv[1], buf, sizeof buf, &mfd2, &fl) == 1 && mfd2 >= 0 && mfd2 != mfd);
    char *again = mfd2 >= 0 ? mmap(NULL, SHM_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, mfd2, 0) : MAP_FAILED;
    check("two mappings, the same memory", again != MAP_FAILED && !strcmp(again, "from the parent") &&
          (again[10] = '#', shm[10] == '#'));
    if (again != MAP_FAILED) munmap(again, SHM_SIZE);
    shm[10] = 'a'; /* "from the parent"[10] */
    close(mfd2);

    /* another program: the socket is its stdin; the memfd travels in a message */
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, sv[1], 0);
    char *const ca[] = { "wasitest", "ipc-child", NULL };
    pid_t pid;
    int st = -1;
    int spawned = posix_spawnp(&pid, "wasitest", &fa, NULL, ca, NULL) == 0;
    check("start the other program", spawned);
    close(sv[1]); /* the child's end: if it ends early, our read sees it */
    check("pass the memfd to it", spawned && send_fd(sv[0], "take it", mfd) == 7);
    got = spawned ? recv_fd(sv[0], buf, sizeof buf, &mfd2, NULL) : -1;
    check("its answer", got == 4 && !strcmp(buf, "done"));
    check("its writes are in our memory", !strcmp(shm + 4096, "from the child") && shm[SHM_SIZE - 1] == 'C');
    int waited = spawned && waitpid(pid, &st, 0) == pid;
    if (waited && WEXITSTATUS(st)) printf("(the other program ended with %d)\n", WEXITSTATUS(st));
    check("it ended well", waited && WEXITSTATUS(st) == 0);
    /* descriptors above the standard ones: GLib dups the socket high, then
     * asks for it under the number the child is told */
    int sp[2];
    check("socketpair (stream)", socketpair(AF_UNIX, SOCK_STREAM, 0, sp) == 0);
    int high = dup2(sp[1], 40), target = 17;
    char num[16], *const fa2[] = { "wasitest", "ipc-fd", num, NULL };
    snprintf(num, sizeof num, "%d", target);
    posix_spawn_file_actions_t fa3;
    posix_spawn_file_actions_init(&fa3);
    posix_spawn_file_actions_adddup2(&fa3, high, target);
    int src = high >= 0 ? posix_spawnp(&pid, "wasitest", &fa3, NULL, fa2, NULL) : errno;
    spawned = high >= 0 && src == 0;
    if (!spawned) printf("(%s: %s)\n", high < 0 ? "dup2" : "posix_spawnp", strerror(src));
    posix_spawn_file_actions_destroy(&fa3);
    check("start a program with descriptor 17", spawned);
    close(high), close(sp[1]);
    got = spawned ? (int)read(sp[0], buf, sizeof buf) : -1;
    check("it writes to its descriptor 17", got == 6 && !memcmp(buf, "via fd", 6));
    check("and ends well", spawned && waitpid(pid, &st, 0) == pid && WEXITSTATUS(st) == 0);
    close(sp[0]);
    check("munmap", munmap(shm, SHM_SIZE) == 0);
    char *anon = mmap(NULL, 3 * 65536, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    check("anonymous memory is zeroed", anon != MAP_FAILED && anon[0] == 0 && anon[3 * 65536 - 1] == 0 && munmap(anon, 3 * 65536) == 0);
    close(mfd), close(sv[0]);
    printf(failures ? "%d check(s) FAILED\n" : "all checks passed\n", failures);
    return failures;
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "ipc")) return ipc_checks();
    if (argc == 2 && !strcmp(argv[1], "ipc-child")) return ipc_child();
    if (argc == 3 && !strcmp(argv[1], "ipc-fd")) return ipc_fd_child(atoi(argv[2]));
    if (argc == 2 && !strcmp(argv[1], "proc")) return proc_checks();
    if (argc == 3 && !strcmp(argv[1], "exit")) return atoi(argv[2]);
    if (argc == 2 && !strcmp(argv[1], "exec")) {
        char *const xa[] = { "wasitest", "exit", "9", NULL };
        execvp("wasitest", xa);
        return 1; /* not reached */
    }
    if (argc == 2 && !strcmp(argv[1], "sjlj")) return sjlj_checks();
    if (argc == 3 && !strcmp(argv[1], "net")) return net_checks(atoi(argv[2]));
    char buf[512], cwd[256];
    check("arguments", argc >= 1 && strstr(argv[0], "wasitest") != NULL);
    check("environment (HOME, PWD)", getenv("HOME") && getenv("PWD"));
    check("working folder = $PWD", getcwd(cwd, sizeof cwd) && !strcmp(cwd, getenv("PWD")));

    /* a scratch folder beneath the working folder */
    rmdir("wasitest.tmp/sub");
    unlink("wasitest.tmp/a.txt"), unlink("wasitest.tmp/b.txt"), rmdir("wasitest.tmp");
    check("mkdir", mkdir("wasitest.tmp", 0755) == 0 && mkdir("wasitest.tmp/sub", 0755) == 0);
    FILE *f = fopen("wasitest.tmp/a.txt", "w");
    int wrote = f && fprintf(f, "line one\nzwei: %d %.2f grüß\n", 42, 2.5) > 0;
    check("fopen/fprintf/fclose", wrote && fclose(f) == 0);
    f = fopen("wasitest.tmp/a.txt", "r");
    int read_ok = f && fgets(buf, sizeof buf, f) && !strcmp(buf, "line one\n") && fgets(buf, sizeof buf, f) &&
                  !strcmp(buf, "zwei: 42 2.50 grüß\n") && !fgets(buf, sizeof buf, f) && feof(f);
    check("fgets back what was written", read_ok);
    check("fseek/ftell", f && fseek(f, 5, SEEK_SET) == 0 && ftell(f) == 5 && fgetc(f) == 'o');
    if (f) fclose(f);
    f = fopen("wasitest.tmp/a.txt", "a");
    if (f) fputs("three\n", f), fclose(f);
    struct stat st;
    check("append + stat size", stat("wasitest.tmp/a.txt", &st) == 0 && st.st_size == 36 && S_ISREG(st.st_mode));
    check("rename", rename("wasitest.tmp/a.txt", "wasitest.tmp/b.txt") == 0 && access("wasitest.tmp/b.txt", F_OK) == 0 &&
                        access("wasitest.tmp/a.txt", F_OK) != 0);
    int entries = 0, saw_b = 0, saw_sub = 0;
    DIR *d = opendir("wasitest.tmp");
    for (struct dirent *e; d && (e = readdir(d));) {
        if (e->d_name[0] == '.') continue;
        entries++;
        saw_b |= !strcmp(e->d_name, "b.txt");
        saw_sub |= !strcmp(e->d_name, "sub");
    }
    if (d) closedir(d);
    check("opendir/readdir", entries == 2 && saw_b && saw_sub);
    check("chdir + relative open", chdir("wasitest.tmp") == 0 && access("b.txt", R_OK) == 0 && chdir("..") == 0);
    check("open missing file: ENOENT", fopen("wasitest.tmp/nope", "r") == NULL && errno == ENOENT);
    check("write outside grants: refused", fopen("/system/wasitest", "w") == NULL);
    check("unlink/rmdir", unlink("wasitest.tmp/b.txt") == 0 && rmdir("wasitest.tmp/sub") == 0 && rmdir("wasitest.tmp") == 0);

    /* time, formatting, libc */
    check("time", time(NULL) > 1700000000);
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    struct timespec nap = { 0, 20 * 1000 * 1000 };
    nanosleep(&nap, NULL);
    clock_gettime(CLOCK_MONOTONIC, &t1);
    long ms = (t1.tv_sec - t0.tv_sec) * 1000 + (t1.tv_nsec - t0.tv_nsec) / 1000000;
    check("nanosleep 20 ms", ms >= 19 && ms < 1000);
    snprintf(buf, sizeof buf, "%.3f %e %g %5.1f %x %lld", 3.14159, 12345.678, 0.0001, -2.25, 255, -9000000000LL);
    check("printf formats", !strcmp(buf, "3.142 1.234568e+04 0.0001  -2.2 ff -9000000000"));
    check("strtod / math", fabs(strtod("2.5e3", NULL) - 2500.0) < 1e-9 && fabs(sqrt(2.0) - 1.41421356) < 1e-6 &&
                               fabs(sin(M_PI / 2) - 1.0) < 1e-12);
    int v[] = { 5, 3, 9, 1, 7 };
    qsort(v, 5, sizeof v[0], cmp_int);
    check("qsort", v[0] == 1 && v[4] == 9);
    char *big = malloc(16 << 20);
    if (big) memset(big, 1, 16 << 20);
    check("malloc 16 MiB", big && big[(16 << 20) - 1] == 1);
    free(big);
    printf(failures ? "%d check(s) FAILED\n" : "all checks passed\n", failures);
    return failures;
}
