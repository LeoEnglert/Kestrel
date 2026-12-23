/* Kestrel program API (docs/spec/runtime-api.md). A Kestrel program is a
 * C program compiled to WebAssembly with the Kestrel SDK, turned into native
 * code by the isolator and checked by the verifier before it runs. It has no
 * system calls: everything it can do goes through the functions below, and
 * only the ones its permissions allow are linked (ADR-0006); the others
 * return -EACCES (-13).
 *
 * Paths are Kestrel paths ("/users/user/notes.txt"); relative paths start at
 * the program's current folder. Negative results are -errno values. */
#ifndef KESTREL_H
#define KESTREL_H

#include <stddef.h>
#include <stdint.h>

#ifdef __kestrel_native__ /* kestrel-cc: a runtime call through the slot table (tools/kcc) */
#define K_IMPORT(mod, fn) __asm__("__kimp_" mod "__" fn)
#else
#define K_IMPORT(mod, fn) __attribute__((import_module(mod), import_name(fn)))
#endif

/* ---- basics (always available) ---- */
void k_log(int level, const char *msg) K_IMPORT("kestrel.krt", "krt_log"); /* "log" */
void k_yield(void) K_IMPORT("kestrel.krt", "krt_yield");
int64_t k_now_ms(void) K_IMPORT("kestrel.krt", "krt_now_ms");              /* "time": ms since 1970 */
/* Floating-point mode of the calling thread (the processor's MXCSR, which
 * programs cannot set themselves): K_FP_NEAREST/DOWN/UP/TOWARD_ZERO, plus
 * K_FP_FLUSH_ZERO (tiny results become 0) and K_FP_DENORMALS_ZERO (tiny
 * inputs count as 0); -1 only asks. Returns the previous mode. */
enum { K_FP_NEAREST = 0, K_FP_DOWN = 1, K_FP_UP = 2, K_FP_TOWARD_ZERO = 3, K_FP_FLUSH_ZERO = 4, K_FP_DENORMALS_ZERO = 8 };
/* Floating-point mode of the calling thread: rounding (K_FP_NEAREST, _DOWN, _UP, _TOWARD_ZERO) plus K_FP_FLUSH_ZERO and K_FP_DENORMALS_ZERO. Returns the previous mode; -1 only asks. The mode stays across runtime calls and task switches. */
int k_fp_mode(int mode) K_IMPORT("kestrel.krt", "fp_mode");
int k_utc_offset(int64_t ms) K_IMPORT("kestrel.krt", "utc_offset");     /* "time": minutes local time is ahead of UTC */
void k_sleep_ms(int64_t ms) K_IMPORT("kestrel.krt", "krt_sleep_ms");       /* "time" */
_Noreturn void k_exit(int code) K_IMPORT("kestrel.krt", "exit");
/* (arguments: the isolator passes them to main(argc, argv)) */

/* ---- files ("fs", "fs:read:DIR", "fs:write:DIR") ---- */
enum { K_O_READ = 0, K_O_WRITE = 1, K_O_RDWR = 2, K_O_CREATE = 4, K_O_TRUNC = 8, K_O_APPEND = 16 };
/* Opens a file: flags K_O_READ, K_O_WRITE or K_O_RDWR, plus K_O_CREATE, K_O_TRUNC, K_O_APPEND. Returns a handle (>= 0) for k_read / k_write / k_close, or -errno (-2 not found, -1 not allowed). */
int k_open(const char *path, int flags) K_IMPORT("kestrel.fs", "open");
/* Reads up to len bytes from handle h into buf, waiting until there are some. Returns the count, 0 at the end of the file, or -errno. */
int k_read(int h, void *buf, int len) K_IMPORT("kestrel.fs", "read");
/* Like k_read, but -11 (EAGAIN) instead of waiting when nothing is there; 0 = end. */
int k_read_nb(int h, void *buf, int len) K_IMPORT("kestrel.fs", "read_nb");
/* Writes len bytes from buf to handle h. Returns the count written or -errno. */
int k_write(int h, const void *buf, int len) K_IMPORT("kestrel.fs", "write");
/* Closes handle h; the handle number may be reused afterwards. 0 or -errno. */
int k_close(int h) K_IMPORT("kestrel.fs", "close");
typedef struct {
    int64_t size;
    int64_t mtime_ms;
    int32_t type;   /* K_FT_* */
    int32_t pad;
} k_stat_t;
enum { K_FT_FILE = 1, K_FT_DIR = 2, K_FT_OTHER = 3 };
/* Size, modification time (ms since 1970) and type (K_FT_FILE, K_FT_DIR, K_FT_OTHER) of path into *st. 0 or -errno (-2: it does not exist). */
int k_stat(const char *path, k_stat_t *st) K_IMPORT("kestrel.fs", "stat");
int k_touch(const char *path) K_IMPORT("kestrel.fs", "touch"); /* modified: now */
/* The disk holding path: bytes[0] its size, bytes[1] free. */
int k_space(const char *path, int64_t bytes[2]) K_IMPORT("kestrel.fs", "space");
/* Directory listing: one line per entry, "d name\n" / "f name\n" / "o name\n",
 * sorted by name. Returns the bytes the full listing needs (call again with a
 * larger buffer when that is more than len). */
int k_list(const char *path, char *buf, int len) K_IMPORT("kestrel.fs", "list");
/* Creates the folder path (its parent must exist). 0, or -errno (-17: it exists already). */
int k_mkdir(const char *path) K_IMPORT("kestrel.fs", "mkdir");
/* The file's data is on the disk when this returns (use before closing a save). */
int k_sync(int h) K_IMPORT("kestrel.fs", "sync");
int k_remove(const char *path) K_IMPORT("kestrel.fs", "remove");  /* file or empty folder */
/* 0 if k_remove(path) would be allowed (a folder may still need emptying) */
int k_removable(const char *path) K_IMPORT("kestrel.fs", "removable");
/* Renames or moves a file or folder from `from` to `to` (an existing file at `to` is replaced). 0 or -errno. */
int k_rename(const char *from, const char *to) K_IMPORT("kestrel.fs", "rename");
/* The current folder into buf (len bytes, 0-terminated). Returns its length or -errno. */
int k_getcwd(char *buf, int len) K_IMPORT("kestrel.fs", "getcwd");
/* Makes path the current folder: relative paths start there from now on. 0 or -errno. */
int k_chdir(const char *path) K_IMPORT("kestrel.fs", "chdir");
int k_datadir(char *buf, int len) K_IMPORT("kestrel.fs", "datadir"); /* the program's own folder */

/* ---- programs ("spawn"; "procs" for list / kill_id) ---- */
/* argv: count strings; stdio: 3 handles of the caller given to the program as
 * its 0, 1, 2 (K_INHERIT: the caller's own). Returns a process handle. */
#define K_INHERIT (-1)
/* Starts a program: argv[0] is its name ("notes") or path, argv[1..count-1] its arguments. Use k_wait, k_poll or k_release on the handle it returns (or -errno). */
int k_spawn(const char *const *argv, int count, const int *stdio) K_IMPORT("kestrel.proc", "spawn");
int k_wait(int proc) K_IMPORT("kestrel.proc", "wait");           /* exit code; frees the handle */
/* the exit code is not needed (a program started from an icon): frees the
 * handle at once; the program keeps running */
int k_release(int proc) K_IMPORT("kestrel.proc", "release");
int k_poll(int proc) K_IMPORT("kestrel.proc", "poll");           /* -EAGAIN while it runs, else like k_wait */
int k_kill(int proc) K_IMPORT("kestrel.proc", "kill");
int k_pipe(int fds[2]) K_IMPORT("kestrel.proc", "pipe");          /* [read end, write end] */
/* A pipe that counts as a terminal for the programs using it (a terminal
 * program runs the shell through two of these). */
int k_tpipe(int fds[2]) K_IMPORT("kestrel.proc", "tpipe");
int k_busy(int proc) K_IMPORT("kestrel.proc", "busy");            /* 1: a program it started runs */
int k_interrupt(int proc) K_IMPORT("kestrel.proc", "interrupt");  /* Ctrl+C: end the programs it started */
int k_proc_list(char *buf, int len) K_IMPORT("kestrel.proc", "list"); /* "id state name\n" lines */
int k_kill_id(int id) K_IMPORT("kestrel.proc", "kill_id");
/* "id state cpu_ms mem_kb files name\n" per program (Task Manager) */
int k_proc_info(char *buf, int len) K_IMPORT("kestrel.proc", "info");

/* ---- permissions ("policy") ---- */
int k_policy_get(const char *prog, char *buf, int len) K_IMPORT("kestrel.policy", "get"); /* 1 saved, 0 default */
int k_policy_set(const char *prog, const char *grants, char *err, int errlen) K_IMPORT("kestrel.policy", "set");
/* Forgets the saved permissions of program prog: it gets its defaults again. 0 or -errno. */
int k_policy_clear(const char *prog) K_IMPORT("kestrel.policy", "clear");

/* ---- installing programs ("install") ---- */
/* Install a .kxe (read with the caller's permissions) as /programs/NAME. */
int k_pkg_install(const char *path, const char *name) K_IMPORT("kestrel.pkg", "install");
/* Uninstalls /programs/NAME (one installed with k_pkg_install). 0 or -errno. */
int k_pkg_remove(const char *name) K_IMPORT("kestrel.pkg", "remove");
/* "sha256:HEX\n" and, if validly signed, "key:ID\n" (KST-46); -EPERM: the
 * signature does not match. Needs read access to the file. */
int k_pkg_identify(const char *path, char *buf, int n) K_IMPORT("kestrel.pkg", "identify");
/* Your build as the system's (KST-174; "install" and an administrator): a verified program signed by its builder
 * replaces /system/programs/NAME.kxe (the old one is kept: k_pkg_system_undo puts it back). */
int k_pkg_system(const char *path, const char *name) K_IMPORT("kestrel.pkg", "system");
int k_pkg_system_undo(const char *name) K_IMPORT("kestrel.pkg", "system_undo");
/* A runtime built inside Kestrel (make kestrel) runs on trial at the next start; if it fails, the old one goes on. */
int k_pkg_runtime(const char *path) K_IMPORT("kestrel.pkg", "runtime");
/* "runtime.new", "runtime.trial", "runtime.failed", "runtime.prev", "prev NAME" lines. Returns the length (or the size needed + 1). */
int k_pkg_system_status(char *buf, int n) K_IMPORT("kestrel.pkg", "system_status");
/* Users (KST-165). whoami: your name into buf, returns 1 for an administrator. */
int k_whoami(char *buf, int len) K_IMPORT("kestrel.user", "whoami");
/* "NAME ADMIN HAS_PASSWORD FULL NAME\n" lines; returns the bytes it needs. */
int k_users(char *buf, int len) K_IMPORT("kestrel.user", "list");
/* "users" permission, an administrator signed in: */
int k_user_add(const char *name, const char *password, const char *full_name, int admin) K_IMPORT("kestrel.user", "add");
/* Deletes the user account name (not its files). 0 or -errno. */
int k_user_remove(const char *name) K_IMPORT("kestrel.user", "remove");
/* Makes user name an administrator (admin 1) or a standard user (admin 0). 0 or -errno. */
int k_user_admin(const char *name, int admin) K_IMPORT("kestrel.user", "admin");
/* your own password (old one needed), or anyone's as an administrator */
int k_passwd(const char *name, const char *old_password, const char *new_password) K_IMPORT("kestrel.user", "passwd");
/* "session" permission (the login program): sign a user in */
int k_login(const char *name, const char *password) K_IMPORT("kestrel.user", "login");
/* Settings (KST-166). info: "key=value\n" lines (version, uptime, mem_total,
 * mem_free, cpus, screen, keyboard, timezone, user, admin); returns the
 * bytes it needs. The others need the "settings" permission and an
 * administrator. */
/* settings by name (see docs/spec/sdk.md, Control Panel): your own
 * (scheme, dblclick_ms, swap_buttons, pointer_speed, pointer_accel,
 * repeat_delay, repeat_rate) or the computer's (hostname, clock:
 * administrators). get returns the bytes needed. */
/* Changes setting key to value (text); the change applies at once. 0, or -1 when only an administrator may change it, or -errno. */
int k_setting_set(const char *key, const char *value) K_IMPORT("kestrel.sys", "set");
/* The value of setting key (see k_setting_set) into buf, 0-terminated. Returns the bytes the value needs, or -errno for an unknown key. */
int k_setting_get(const char *key, char *buf, int len) K_IMPORT("kestrel.sys", "get");
int k_devices(char *buf, int len) K_IMPORT("kestrel.sys", "devices"); /* "Category\tName\n" lines */
/* The computer's facts as "key=value\n" lines (version, uptime, mem_total, mem_free, cpus, screen, keyboard, timezone, user, admin). Returns the bytes needed. */
int k_sysinfo(char *buf, int len) K_IMPORT("kestrel.sys", "info");
int k_set_keyboard(const char *layout) K_IMPORT("kestrel.sys", "set_keyboard"); /* "de", "us" */
int k_timezones(char *buf, int len) K_IMPORT("kestrel.sys", "timezones");       /* "Europe/Berlin\n"... */
/* Sets the time zone (a name from k_timezones, "Europe/Berlin"); needs the "settings" permission and an administrator. 0 or -errno. */
int k_set_timezone(const char *zone) K_IMPORT("kestrel.sys", "set_timezone");
/* The battery and the mains as "key=value\n" lines: battery (1 on a laptop), percent, ac (1 on mains), state
 * (charging, discharging, full, not charging), minutes (left until empty or full, -1 unknown), health (percent of
 * the charge when new), full_mwh, design_mwh, now_mwh, rate_mw, cycles, maker, model, technology. Returns the bytes needed. */
int k_power(char *buf, int len) K_IMPORT("kestrel.sys", "power");
/* The battery's charge over the last `seconds`: "EPOCH PERCENT STATE\n" lines, one a minute (Kestrel keeps 30 days). Returns the bytes needed. */
int k_power_history(int seconds, char *buf, int len) K_IMPORT("kestrel.sys", "power_history");
/* what PROG may do now: its grants, "* " first if an administrator changed them */
int k_policy_effective(const char *prog, char *buf, int len) K_IMPORT("kestrel.policy", "effective");
int k_policy_list(char *buf, int len) K_IMPORT("kestrel.policy", "list"); /* "prog grants\n" lines */

/* ---- network ("net") ---- */
/* The network's state as one line: "up ADDRESS GATEWAY DNS LEASE_SECONDS" when connected, else the state ("down", "asking DHCP", "failed", ...) and the error. Returns the length. */
int k_net_status(char *buf, int len) K_IMPORT("kestrel.net", "status");
/* Wi-Fi ("settings"): cmd "scan", "list" ("SIGNAL\tSECURITY\tSAVED\tSSID\n"),
 * "connect" (a = SSID, b = password, "" if open, "user\npassword" for 802.1X),
 * "forget" (a = SSID), "saved", "status" ("state=...\nssid=...\nsignal=...\nip=...\n").
 * Returns the length of out or -errno (-19: no Wi-Fi adapter). */
int k_wifi(const char *cmd, const char *a, const char *b, char *out, int cap) K_IMPORT("kestrel.net", "wifi");
/* Looks up a host name with DNS: its IPv4 address as text ("93.184.216.34") into buf. Returns the length or -errno. */
int k_net_lookup(const char *name, char *buf, int len) K_IMPORT("kestrel.net", "lookup");
/* HTTP GET; writes the response body to handle h; returns the HTTP status. */
int k_http_get(const char *url, int h) K_IMPORT("kestrel.net", "http_get");

/* ---- system ("syslog") ---- */
int k_syslog_read(char *buf, int len) K_IMPORT("kestrel.sys", "log_read");
/* The security log ("syslog" permission, KST-73): "DATE TIME\tTYPE\tCATEGORY\tPROGRAM\tWHAT\n"
 * lines, oldest first; TYPE success, failure or info; CATEGORY Launch, Permission, Policy,
 * Install, Logon, Accounts or Isolation. Returns the bytes the log needs (call with len 0 to learn it). */
int k_security_log(char *buf, int len) K_IMPORT("kestrel.sys", "security_log");

/* ---- windows ("ui"): see ui.h ---- */

#endif
