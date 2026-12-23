/* Kestrel SDK overlay: wasi-libc's <pthread.h> plus pthread_exit
 * (kestrel_posix.c: back to where the thread started). */
#include_next <pthread.h>
#ifndef KESTREL_PTHREAD_H
#define KESTREL_PTHREAD_H
#ifdef __cplusplus
extern "C" {
#endif
/* scheduling: one policy, priority 0 (see <sched.h>) */
int pthread_getschedparam(pthread_t t, int *__restrict policy, struct sched_param *__restrict p);
int pthread_setschedparam(pthread_t t, int policy, const struct sched_param *p);
/* signals to a thread: signal 0 (is it there?) and to the calling thread */
int pthread_kill(pthread_t t, int sig);
_Noreturn void pthread_exit(void *value);
#ifdef __cplusplus
}
#endif
#endif
