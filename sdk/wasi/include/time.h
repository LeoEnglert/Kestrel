/* Kestrel SDK overlay: wasi-libc's <time.h> plus tzset and its variables
 * (sdk/wasi/kestrel_stdlib.c). Local time is UTC, as in wasi-libc. */
#include_next <time.h>
#ifndef KESTREL_TIME_H
#define KESTREL_TIME_H
#ifdef __cplusplus
extern "C" {
#endif
void tzset(void);
extern char *tzname[2];
extern int daylight;
extern long timezone;
/* CPU-time clocks (Kestrel measures them per program and per thread) */
#ifndef CLOCK_PROCESS_CPUTIME_ID
extern const struct __clockid _CLOCK_PROCESS_CPUTIME_ID;
extern const struct __clockid _CLOCK_THREAD_CPUTIME_ID;
#define CLOCK_PROCESS_CPUTIME_ID (&_CLOCK_PROCESS_CPUTIME_ID)
#define CLOCK_THREAD_CPUTIME_ID (&_CLOCK_THREAD_CPUTIME_ID)
#endif
#ifdef __cplusplus
}
#endif
#endif
