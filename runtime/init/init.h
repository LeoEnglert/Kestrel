/* Kestrel as PID 1: the first and only process the kernel starts. */
#ifndef KESTREL_INIT_H
#define KESTREL_INIT_H

#include <stdbool.h>

/* True when this process is the system's init (PID 1). */
bool kinit_is_pid1(void);
/* Bring the system up: mount /proc, /sys, /dev, /tmp, /run, set up the
 * environment (HOME=/users/user, TZ, PATH), reap orphans automatically, send the
 * log to the serial console. Safe to call only as PID 1. */
void kinit_early(void);
/* Log to /log/kestrel.log (previous boot: kestrel.old.log) and save a
 * /log/panic-*.txt record, then reboot, if the runtime panics. Part of
 * kinit_early. */
void kinit_log(void);
/* Your own runtime (KST-174): starts /system/kestrel.new on trial when it
 * is there (does not return then), or puts it aside when its last trial did
 * not pass. Call after kinit_early. KESTREL_TRIAL_TEST=1 outside PID 1: the
 * same with the hosted root (tests). */
void kinit_runtime_trial(char **argv);
bool kinit_on_trial(void);
/* The new runtime ran long enough: it becomes /system/kestrel, the old one
 * /system/kestrel.prev. */
void kinit_trial_passed(void);
/* Flush disks and power the machine off (or reboot). Never returns. */
_Noreturn void kinit_halt(bool reboot);

#endif
