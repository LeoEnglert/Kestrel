/* Kestrel SDK overlay: wasi-libc's <fcntl.h> plus F_DUPFD and advisory
 * record locks (kestrel_wrap.c; programs built by tools/debian/kcc get them
 * through fcntl). Locks are granted at once. */
#include_next <fcntl.h>
#ifndef KESTREL_FCNTL_H
#define KESTREL_FCNTL_H
#ifndef F_DUPFD
#define F_DUPFD 0
#endif
#ifndef F_DUPFD_CLOEXEC
#define F_DUPFD_CLOEXEC 1030
#endif
#ifndef F_SETLK
#define F_GETLK 5
#define F_SETLK 6
#define F_SETLKW 7
#endif
#ifndef F_RDLCK
#define F_RDLCK 0
#define F_WRLCK 1
#define F_UNLCK 2
#endif
#endif
