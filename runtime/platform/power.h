/* The computer's power (KST-236): the battery (Linux's
 * /sys/class/power_supply), its history, and whether it runs on mains.
 *
 * power_start() starts a thread of its own (never the scheduler's): every
 * 10 s it reads the battery into a cache the taskbar shows; every minute it
 * adds the charge to /system/logs/battery.log ("EPOCH PERCENT STATE" lines,
 * the last 30 days), so Power Options can draw how full it was and how fast
 * it fell. KESTREL_POWER_SYSFS points it at another folder (tests). */
#ifndef KESTREL_POWER_H
#define KESTREL_POWER_H

#include <stddef.h>

typedef struct {
    int battery;          /* 1: a battery (a laptop); 0: mains only */
    int percent;          /* 0..100, -1 unknown */
    int ac;               /* on mains (charger plugged in) */
    char state[16];       /* charging, discharging, full, not charging, unknown */
    int minutes;          /* until empty (discharging) or full (charging); -1 unknown */
    int health;           /* full charge now / when new, percent; -1 unknown */
    long full_mwh, design_mwh, now_mwh; /* energy, mWh (0 unknown) */
    long rate_mw;         /* power drawn or charged, mW (0 unknown) */
    int cycles;           /* charge cycles, -1 unknown */
    char maker[48], model[48], tech[16];
} power_state;

/* Reads the battery and mains now. */
void power_read(power_state *s);
/* The cached percent (-1: no battery) and whether it charges, for the taskbar. */
void power_cached(int *percent, int *charging);
/* Starts the reading and recording thread (once). */
void power_start(void);
/* "key=value\n" lines of the state into out; returns the length. */
int power_format(const power_state *s, char *out, size_t cap);
/* The history of the last `seconds` ("EPOCH PERCENT STATE\n" lines) into a
 * malloc'd string; *len its length. NULL when there is none. */
char *power_history(long seconds, size_t *len);

#endif
