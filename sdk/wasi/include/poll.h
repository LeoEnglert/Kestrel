/* Kestrel SDK overlay: wasi-libc's <poll.h> plus POLLPRI (urgent data does
 * not exist for Kestrel programs: accepted in events, never reported). */
#include_next <poll.h>
#ifndef POLLPRI
#define POLLPRI 0x0400
#endif
