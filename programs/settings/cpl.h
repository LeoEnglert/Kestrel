/* settings: Kestrel's Control Panel (KST-166), in the manner of Windows 2000.
 * cpanel.c is the Control Panel window (an icon for each part); every part
 * is a property sheet of its own (sheet.h) in its own file:
 *
 *   settings                the Control Panel
 *   settings display        Display Properties   (also: desktop)
 *   settings keyboard       Keyboard Properties
 *   settings mouse          Mouse Properties
 *   settings time           Date/Time Properties
 *   settings regional       Regional Options
 *   settings users          Users and Passwords
 *   settings programs       Add/Remove Programs
 *   settings system         System Properties    (also: about)
 *   settings network        Network
 *   settings permissions    Permissions of programs
 *   settings power          Power Options: power schemes, battery, its history
 *   settings security PATH  a program's Properties: General, Security (KST-45)
 *
 * Changing the computer (keyboard, time, users, programs, permissions)
 * needs an administrator: for others those controls are greyed out. */
#ifndef KESTREL_CPL_H
#define KESTREL_CPL_H

#include <cmd.h>
#include <icons.h>
#include <sheet.h>
#include <ui.h>

#ifndef K_CLAMP
#define K_MIN(a, b) ((a) < (b) ? (a) : (b))
#define K_MAX(a, b) ((a) > (b) ? (a) : (b))
#define K_CLAMP(v, lo, hi) K_MIN(K_MAX((v), (lo)), (hi))
#endif

int cpl_display(void);
int cpl_keyboard(void);
int cpl_mouse(void);
int cpl_time(void);
int cpl_regional(void);
int cpl_users(void);
int cpl_programs(void);
int cpl_system(void);
int cpl_network(void);
int cpl_permissions(void);
int cpl_power(void);       /* settings power: Power Options (KST-236) */
int cpl_security(const char *path); /* settings security PATH: a program's Properties (KST-45) */

/* the system's facts ("key=value" lines of k_sysinfo) */
static inline const char *cpl_info(const char *key, char *out, int n) {
    static char info[1100];
    k_sysinfo(info, sizeof info);
    return ks_info(info, key, out, n);
}

/* a setting of the runtime (k_setting_get) as a number */
static inline int cpl_get_int(const char *key, int def) {
    char v[64];
    return k_setting_get(key, v, sizeof v) >= 0 && *v ? atoi(v) : def;
}

static inline int cpl_set_int(const char *key, int value) {
    char v[32];
    snprintf(v, sizeof v, "%d", value);
    return k_setting_set(key, v);
}

/* a message in the manner of Windows for a failed change */
static inline void cpl_fail(int win, const char *title, const char *what, int rc) {
    char m[400];
    if (rc == -1 || rc == -13) snprintf(m, sizeof m, "%s\n\nOnly an administrator can change this.", what);
    else snprintf(m, sizeof m, "%s\n\n%s", what, strerror(-rc));
    ui_msgbox(win, title, m, UI_MB_OK);
}

/* wait for the sheet's events: returns KS_OK, KS_CANCEL, KS_APPLY, or
 * KS_NONE with *ev a control's event */
static inline int cpl_next(ks_sheet *s, ui_event2 *ev, int timeout) {
    if (ui_next(ev, timeout) <= 0 || ev->win != s->win) return -1;
    return ks_event(s, ev);
}

#endif
