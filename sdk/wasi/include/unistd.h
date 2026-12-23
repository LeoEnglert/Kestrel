/* Kestrel SDK overlay: wasi-libc's unistd.h plus the descriptor and process
 * functions WASI leaves out (sdk/wasi/kestrel_proc.c, KST-195). A started
 * program is another Kestrel program (a domain), never a copy of this one:
 * fork() fails with ENOSYS; exec*() runs the program with the same standard
 * streams, waits for it and exits with its code. */
#include_next <unistd.h>
#ifndef KESTREL_UNISTD_H
#define KESTREL_UNISTD_H
#ifdef __cplusplus
extern "C" {
#endif
int pipe(int fds[2]);
int pipe2(int fds[2], int flags);
int dup(int fd);
int dup2(int fd, int to);
int dup3(int fd, int to, int flags);
pid_t fork(void);
pid_t vfork(void);
int execv(const char *path, char *const argv[]);
int execve(const char *path, char *const argv[], char *const envp[]);
int execvp(const char *file, char *const argv[]);
int execl(const char *path, const char *arg, ...);
int execlp(const char *file, const char *arg, ...);
int execle(const char *path, const char *arg, ...);
/* kestrel_posix.c */
pid_t getppid(void);
int chown(const char *path, uid_t uid, gid_t gid);
int fchown(int fd, uid_t uid, gid_t gid);
int lchown(const char *path, uid_t uid, gid_t gid);
int fchownat(int dirfd, const char *path, uid_t uid, gid_t gid, int flags);
/* sessions and process groups: every program is its own (no job control) */
pid_t setsid(void);
pid_t getsid(pid_t pid);
int setpgid(pid_t pid, pid_t pgid);
pid_t getpgid(pid_t pid);
pid_t getpgrp(void);
pid_t setpgrp(void);
/* users (kestrel_users.c): the program's user is uid/gid 1000 */
uid_t getuid(void);
uid_t geteuid(void);
gid_t getgid(void);
gid_t getegid(void);
int getgroups(int n, gid_t list[]);
int setuid(uid_t uid);
int seteuid(uid_t uid);
int setgid(gid_t gid);
int setegid(gid_t gid);
#ifdef __cplusplus
}
#endif
#endif
