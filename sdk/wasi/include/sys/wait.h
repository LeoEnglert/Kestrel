/* Kestrel SDK: waiting for started programs (sdk/wasi/kestrel_proc.c). The
 * status words follow Linux: exit code << 8. */
#ifndef KESTREL_SYS_WAIT_H
#define KESTREL_SYS_WAIT_H
#include <sys/types.h>
#ifdef __cplusplus
extern "C" {
#endif
#define WNOHANG    1
#define WUNTRACED  2
#define WEXITSTATUS(s) (((s) & 0xff00) >> 8)
#define WTERMSIG(s)    ((s) & 0x7f)
#define WSTOPSIG(s)    WEXITSTATUS(s)
#define WIFEXITED(s)   (!WTERMSIG(s))
#define WIFSIGNALED(s) (((s) & 0xffff) - 1u < 0xffu)
#define WIFSTOPPED(s)  0
#define WIFCONTINUED(s) 0
pid_t wait(int *status);
pid_t waitpid(pid_t pid, int *status, int options);
#ifdef __cplusplus
}
#endif
#endif
