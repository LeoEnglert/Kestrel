/* PID 1 duties. Kestrel replaces the whole Linux userland: there is no
 * systemd, no shell, no getty: the kernel starts /system/kestrel directly. */
#include "init/init.h"
#include "core/paths.h"
#include "core/seclog.h"
#include <limits.h>

#include "core/core.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <time.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>

bool kinit_is_pid1(void) { return getpid() == 1; }

static void mnt(const char *src, const char *dst, const char *type, unsigned long fl, const char *opt) {
    mkdir(dst, 0755);
    if (mount(src, dst, type, fl, opt) < 0 && errno != EBUSY)
        K_WARN("init", "mount %s on %s failed: %s", type, dst, strerror(errno));
}

/* Disks made before ADR-0014: move the old places to the new layout once. */
static void move_once(const char *from, const char *to) {
    struct stat st;
    if (lstat(from, &st) || !lstat(to, &st)) return;
    if (rename(from, to) == 0) K_INFO("init", "moved %s to %s (new file layout)", from, to);
    else K_WARN("init", "cannot move %s to %s: %s", from, to, strerror(errno));
}

static void migrate_layout(void) {
    mkdir("/system", 0755);
    mkdir("/system/config", 0755);
    mkdir("/users", 0755);
    move_once("/user", "/users/user");
    move_once("/log", "/system/logs");
    move_once("/etc/kestrel/perms", "/system/config/permissions");
    move_once("/etc/localtime", "/system/config/localtime");
    move_once("/users/user/.kestrel/data", "/users/user/appdata");
    move_once("/users/user/.kestrel/perms", "/system/config/permissions");
    DIR *d = opendir("/users/user/.kestrel/apps"); /* old copies of the programs */
    struct dirent *e;
    while (d && (e = readdir(d)))
        if (e->d_name[0] != '.') unlinkat(dirfd(d), e->d_name, 0);
    if (d) closedir(d);
    rmdir("/users/user/.kestrel/apps");
    rmdir("/users/user/.kestrel");
    unlink("/kestrel/kestrel"); /* the runtime is now /system/kestrel */
    rmdir("/kestrel");
    rmdir("/etc/kestrel");
    rmdir("/etc");
}

/* All programs run in this one process and share its open-file limit
 * (1024 by default): as PID 1, allow the kernel's most. */
static void raise_file_limit(void) {
    struct rlimit rl = { 65536, 65536 };
    if (setrlimit(RLIMIT_NOFILE, &rl)) {
        getrlimit(RLIMIT_NOFILE, &rl);
        rl.rlim_cur = rl.rlim_max;
        setrlimit(RLIMIT_NOFILE, &rl);
    }
}

void kinit_early(void) {
    raise_file_limit();
    if (getenv("KESTREL_RESTARTED")) { /* Kestrel restarted itself (Settings > Display): all is set up */
        unsetenv("KESTREL_RESTARTED");
        k_paths_init(true);
        kinit_log();
        K_INFO("init", "Kestrel restarted (PID 1)");
        return;
    }
    mnt("proc", "/proc", "proc", MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL);
    mnt("sysfs", "/sys", "sysfs", MS_NOSUID | MS_NODEV | MS_NOEXEC, NULL);
    mnt("devtmpfs", "/dev", "devtmpfs", MS_NOSUID, "mode=0755");
    mnt("tmpfs", "/tmp", "tmpfs", MS_NOSUID | MS_NODEV, "mode=1777");
    mnt("tmpfs", "/run", "tmpfs", MS_NOSUID | MS_NODEV, "mode=0755");
    /* log to the serial console (the host keeps it as build/vm/serial.log) */
    int fd = open("/dev/ttyS0", O_WRONLY | O_NOCTTY | O_CLOEXEC);
    if (fd < 0) fd = open("/dev/console", O_WRONLY | O_NOCTTY | O_CLOEXEC);
    if (fd >= 0) {
        dup2(fd, STDOUT_FILENO);
        dup2(fd, STDERR_FILENO);
        if (fd > 2) close(fd);
    }
    int nul = open("/dev/null", O_RDONLY | O_CLOEXEC);
    if (nul >= 0) {
        dup2(nul, STDIN_FILENO);
        if (nul > 0) close(nul);
    }
    /* orphans are reaped by the kernel */
    struct sigaction sa = {.sa_handler = SIG_IGN, .sa_flags = SA_NOCLDWAIT};
    sigaction(SIGCHLD, &sa, NULL);
    migrate_layout();
    k_paths_init(true); /* ADR-0014: creates /system, /programs, /users/NAME; sets HOME */
    setenv("PATH", k_path(KP_SYSTEM_PROGRAMS), 1);
    setenv("TZ", "/system/config/localtime", 0);
    if (chdir(k_path(KP_HOME)) < 0) K_WARN("init", "no home folder %s", k_path(KP_HOME));
    kinit_log();
    K_INFO("init", "Kestrel is PID 1; filesystems mounted");
}

/* ---- persistent log and panic records (/system/logs) ---------------------- */
#define LOG_DIR "/system/logs"

static void panic_record(void) {
    static char buf[64 * 1024];
    usize n = k_log_snapshot(buf, sizeof buf);
    time_t t = time(NULL);
    struct tm tm;
    gmtime_r(&t, &tm);
    char path[96];
    strftime(path, sizeof path, LOG_DIR "/panic-%Y%m%d-%H%M%S.txt", &tm);
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    if (fd >= 0) {
        static const char head[] = "Kestrel panic record. Please attach this file to your report.\n\n";
        if (write(fd, head, sizeof head - 1) < 0 || write(fd, buf, n) < 0) { /* best effort */ }
        fsync(fd);
        close(fd);
    }
    sync();
    mount(NULL, "/", NULL, MS_REMOUNT | MS_RDONLY, NULL);
    reboot(RB_AUTOBOOT); /* PID 1 must not exit: restart the machine */
}

void kinit_log(void) {
    mkdir(LOG_DIR, 0755);
    rename(LOG_DIR "/kestrel.log", LOG_DIR "/kestrel.old.log"); /* previous boot */
    int fd = open(LOG_DIR "/kestrel.log", O_WRONLY | O_CREAT | O_TRUNC | O_APPEND | O_CLOEXEC, 0644);
    if (fd < 0) K_WARN("init", "no log file: %s", strerror(errno));
    else k_log_set_fd(fd);
    k_set_panic_hook(panic_record);
    /* tell about crashes nobody has looked at yet */
    DIR *d = opendir(LOG_DIR);
    struct dirent *e;
    while (d && (e = readdir(d)))
        if (!strncmp(e->d_name, "panic-", 6))
            K_WARN("init", "Kestrel crashed earlier; report in " LOG_DIR "/%s", e->d_name);
    if (d) closedir(d);
}

_Noreturn void kinit_halt(bool reboot_machine) {
    K_INFO("init", "%s", reboot_machine ? "rebooting" : "powering off");
    k_log_set_fd(-1);
    sync();
    /* leave the disk clean: no journal replay needed on the next start */
    if (mount(NULL, "/", NULL, MS_REMOUNT | MS_RDONLY, NULL) < 0)
        K_WARN("init", "cannot remount / read-only: %s", strerror(errno));
    reboot(reboot_machine ? RB_AUTOBOOT : RB_POWER_OFF);
    /* reboot() only returns on failure; PID 1 must never exit */
    for (;;) pause();
}

/* ---- your own runtime, on trial (KST-174) ----------------------------------
 * sysupdate puts a runtime built inside Kestrel at /system/kestrel.new. The
 * next start runs it on trial: /system/kestrel.trial is written (and synced)
 * first, then the new runtime takes over this process. Once its desktop has
 * run for a while it commits: the old one becomes kestrel.prev, the new one
 * /system/kestrel. If it crashes or hangs, the computer starts again
 * (panic=10, the runtime's panic record, or the power button) with the old
 * runtime, which finds kestrel.trial still there: the new one is moved to
 * kestrel.failed and the old one goes on. */
static bool g_on_trial;

static void runtime_file(char *out, size_t n, const char *suffix) {
    snprintf(out, n, "%s%s", k_path(KP_RUNTIME), suffix);
}

void kinit_runtime_trial(char **argv) {
    char nw[PATH_MAX], trial[PATH_MAX], failed[PATH_MAX];
    runtime_file(nw, sizeof nw, ".new");
    runtime_file(trial, sizeof trial, ".trial");
    runtime_file(failed, sizeof failed, ".failed");
    if (getenv("KESTREL_TRIAL")) { /* we are the new one */
        unsetenv("KESTREL_TRIAL");
        g_on_trial = true;
        K_INFO("init", "the new runtime %s runs on trial", nw);
        return;
    }
    if (!access(trial, F_OK)) { /* the new one was tried and did not finish its trial */
        unlink(failed);
        rename(nw, failed);
        unlink(trial);
        sync();
        K_WARN("init", "the new runtime failed its trial: it is now %s; this one goes on", failed);
        k_seclog(K_SEC_FAILURE, "Install", "kestrel", "the new runtime failed its trial (kept as %s)", failed);
        return;
    }
    if (access(nw, X_OK)) return;
    int fd = open(trial, O_CREAT | O_WRONLY | O_TRUNC | O_CLOEXEC, 0644);
    if (fd < 0) { K_WARN("init", "cannot start the new runtime's trial: %s", strerror(errno)); return; }
    close(fd);
    sync();
    K_INFO("init", "starting the new runtime %s on trial", nw);
    setenv("KESTREL_RESTARTED", "1", 1); /* all is mounted: it does not mount again */
    setenv("KESTREL_TRIAL", "1", 1);
    argv[0] = nw;
    execv(nw, argv);
    K_WARN("init", "the new runtime does not start: %s", strerror(errno));
    unsetenv("KESTREL_RESTARTED"), unsetenv("KESTREL_TRIAL");
    unlink(failed);
    rename(nw, failed);
    unlink(trial);
    sync();
}

bool kinit_on_trial(void) { return g_on_trial; }

void kinit_trial_passed(void) {
    if (!g_on_trial) return;
    g_on_trial = false;
    char cur[PATH_MAX], nw[PATH_MAX], trial[PATH_MAX], prev[PATH_MAX];
    snprintf(cur, sizeof cur, "%s", k_path(KP_RUNTIME));
    runtime_file(nw, sizeof nw, ".new");
    runtime_file(trial, sizeof trial, ".trial");
    runtime_file(prev, sizeof prev, ".prev");
    unlink(prev);
    if (link(cur, prev) && errno != ENOENT) K_WARN("init", "cannot keep the old runtime as %s: %s", prev, strerror(errno));
    if (rename(nw, cur)) { K_WARN("init", "cannot make the new runtime the system's: %s", strerror(errno)); return; }
    unlink(trial);
    sync();
    K_INFO("init", "the new runtime passed its trial: it is now %s (the old one: %s)", cur, prev);
    k_seclog(K_SEC_SUCCESS, "Install", "kestrel", "your runtime is now the system's (the old one kept as %s)", prev);
}
