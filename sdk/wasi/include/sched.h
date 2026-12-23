/* Kestrel SDK overlay: wasi-libc's <sched.h> plus CPU sets (kestrel_posix.c):
 * a program runs on one CPU (Kestrel's worker). */
#include_next <sched.h>
#ifndef KESTREL_SCHED_H
#define KESTREL_SCHED_H
#ifndef SCHED_OTHER
/* scheduling policies: Kestrel has one (its cooperative scheduler), which
 * every policy names; priorities are 0 (kestrel_posix.c) */
#define SCHED_OTHER 0
#define SCHED_FIFO 1
#define SCHED_RR 2
#define SCHED_BATCH 3
#define SCHED_IDLE 5
#include <sys/types.h>
#ifdef __cplusplus
extern "C" {
#endif
struct timespec;
int sched_get_priority_max(int policy);
int sched_get_priority_min(int policy);
int sched_getparam(pid_t pid, struct sched_param *p);
int sched_getscheduler(pid_t pid);
int sched_rr_get_interval(pid_t pid, struct timespec *t);
int sched_setparam(pid_t pid, const struct sched_param *p);
int sched_setscheduler(pid_t pid, int policy, const struct sched_param *p);
#ifdef __cplusplus
}
#endif
#endif
#ifndef CPU_SETSIZE
#include <stddef.h>
#include <string.h>
#include <sys/types.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct cpu_set_t { unsigned long __bits[128 / sizeof(long)]; } cpu_set_t;
int __sched_cpucount(size_t size, const cpu_set_t *set);
int sched_getaffinity(pid_t pid, size_t size, cpu_set_t *set);
int sched_setaffinity(pid_t pid, size_t size, const cpu_set_t *set);
int sched_getcpu(void);
#define CPU_SETSIZE 1024
#define __CPU_W(i) ((i) / (8 * sizeof(long)))
#define __CPU_B(i) (1UL << ((i) % (8 * sizeof(long))))
#define CPU_ZERO_S(size, set) memset(set, 0, size)
#define CPU_ZERO(set) CPU_ZERO_S(sizeof(cpu_set_t), set)
#define CPU_SET(i, set) ((set)->__bits[__CPU_W(i)] |= __CPU_B(i))
#define CPU_CLR(i, set) ((set)->__bits[__CPU_W(i)] &= ~__CPU_B(i))
#define CPU_ISSET(i, set) (((set)->__bits[__CPU_W(i)] & __CPU_B(i)) != 0)
#define CPU_COUNT_S(size, set) __sched_cpucount(size, set)
#define CPU_COUNT(set) CPU_COUNT_S(sizeof(cpu_set_t), set)
#define CPU_SET_S(i, size, set) CPU_SET(i, set)
#define CPU_ISSET_S(i, size, set) CPU_ISSET(i, set)
#ifdef __cplusplus
}
#endif
#endif
#endif
