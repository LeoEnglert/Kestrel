/* Live USB (KST-176): the first process of the live stick.
 *
 * The stick boots with the Linux kernel of the computer's distributor (the
 * firmware trusts its signature under Secure Boot) and this program as
 * `init` inside the start RAM disk. It loads the few drivers the kernel
 * keeps outside itself (the USB stick, sound, wireless), finds the stick's
 * Kestrel partition, and hands over to Kestrel (/system/kestrel), which
 * then is process 1 as on any Kestrel disk. Nothing is installed on the
 * computer. Static, no libraries: the RAM disk holds nothing else. */
#define _GNU_SOURCE
#include <stdbool.h>
#include <dirent.h>
#include <fnmatch.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/reboot.h>
#include <time.h>
#include <sys/syscall.h>
#include <unistd.h>

static FILE *g_log, *g_tty;
static char g_tried[16][32];
static int g_ntried;

static void say(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vfprintf(g_log, fmt, ap);
    va_end(ap);
    fputc('\n', g_log);
    fflush(g_log);
    if (g_tty) {
        va_start(ap, fmt);
        vfprintf(g_tty, fmt, ap);
        va_end(ap);
        fputs("\r\n", g_tty);
    }
}

static int load_module(const char *path)
{
    int fd = open(path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return -1;
    int rc = (int)syscall(__NR_finit_module, fd, "", 0);
    int e = errno;
    close(fd);
    errno = e;
    return rc;
}

/* the drivers, each after the ones it needs (the list was made on the
 * computer that built the stick) */
static void load_modules(void)
{
    FILE *f = fopen("/modules.list", "r");
    if (!f) {
        say("live: no module list");
        return;
    }
    char name[128];
    while (fgets(name, sizeof name, f)) {
        name[strcspn(name, "\r\n")] = 0;
        if (!*name) continue;
        char path[192];
        snprintf(path, sizeof path, "/m/%s.ko", name);
        if (load_module(path) && errno != EEXIST) say("live: driver %s: %s", name, strerror(errno));
    }
    fclose(f);
}

/* ---- the drivers for this computer's hardware (as udev does) ----------------
 * modules.alias: "PATTERN m/path.ko" (which hardware a driver serves),
 * modules.dep: "m/path.ko: m/needed.ko ..." (load order). Every device in
 * /sys has a "modalias"; the drivers whose pattern matches are loaded, with
 * what they need. In rounds: a loaded bus driver shows more devices. */
typedef struct { char *pattern, *path; } alias_t;
static alias_t *g_alias;
static int g_nalias;
static char *g_dep_text;
static char **g_loaded;
static int g_nloaded, g_loaded_cap;

static char *slurp(const char *path) {
    FILE *f = fopen(path, "r");
    if (!f) return NULL;
    size_t cap = 1 << 16, len = 0, n;
    char *b = malloc(cap);
    while (b && (n = fread(b + len, 1, cap - len - 1, f)) > 0)
        if ((len += n) + 1 >= cap) b = realloc(b, cap *= 2);
    fclose(f);
    if (b) b[len] = 0;
    return b;
}

static int was_loaded(const char *path) {
    for (int i = 0; i < g_nloaded; i++)
        if (!strcmp(g_loaded[i], path)) return 1;
    return 0;
}

static int load_path(const char *path, int depth) {
    if (was_loaded(path) || depth > 16) return 0;
    if (g_nloaded == g_loaded_cap) g_loaded = realloc(g_loaded, sizeof *g_loaded * (size_t)(g_loaded_cap = g_loaded_cap * 2 + 64));
    g_loaded[g_nloaded++] = strdup(path);
    /* first what it needs: its modules.dep line */
    size_t pl = strlen(path);
    for (char *l = g_dep_text; l && *l;) {
        char *nl = strchr(l, '\n');
        if (!strncmp(l, path, pl) && l[pl] == ':') {
            char line[4096];
            snprintf(line, sizeof line, "%.*s", (int)((nl ? nl : l + strlen(l)) - l - pl - 1), l + pl + 1);
            for (char *t = line; *t;) { /* the words, one by one (load_path uses no strtok) */
                while (*t == ' ') t++;
                if (!*t) break;
                char dep[256];
                size_t n = strcspn(t, " ");
                snprintf(dep, sizeof dep, "%.*s", (int)n, t);
                load_path(dep, depth + 1);
                t += n;
            }
            break;
        }
        l = nl ? nl + 1 : NULL;
    }
    char abs[300];
    snprintf(abs, sizeof abs, "/%s", path);
    if (load_module(abs) && errno != EEXIST && errno != ENODEV && errno != ENOENT)
        say("live: driver %s: %s", path, strerror(errno));
    return 1;
}

static int coldplug_dir(const char *dir, int depth) {
    if (depth > 12) return 0;
    DIR *d = opendir(dir);
    if (!d) return 0;
    int loaded = 0;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.' || e->d_type == DT_LNK) continue;
        char path[1024];
        snprintf(path, sizeof path, "%s/%s", dir, e->d_name);
        if (e->d_type == DT_DIR) loaded += coldplug_dir(path, depth + 1);
        else if (!strcmp(e->d_name, "modalias")) {
            char ma[512] = "";
            FILE *f = fopen(path, "r");
            if (f) {
                if (fgets(ma, sizeof ma, f)) ma[strcspn(ma, "\n")] = 0;
                fclose(f);
            }
            for (int i = 0; *ma && i < g_nalias; i++)
                if (!fnmatch(g_alias[i].pattern, ma, 0)) loaded += load_path(g_alias[i].path, 0);
        }
    }
    closedir(d);
    return loaded;
}

static void coldplug(void) {
    char *text = slurp("/modules.alias");
    g_dep_text = slurp("/modules.dep");
    if (!text || !g_dep_text) return;
    for (char *l = strtok(text, "\n"); l; l = strtok(NULL, "\n")) {
        char *sp = strchr(l, ' ');
        if (!sp) continue;
        *sp = 0;
        g_alias = realloc(g_alias, sizeof *g_alias * (size_t)(g_nalias + 1));
        g_alias[g_nalias++] = (alias_t){l, sp + 1};
    }
    int total = 0;
    for (int round = 0; round < 6; round++) {
        int n = coldplug_dir("/sys/devices", 0);
        total += n;
        if (!n && round >= 2) break;
        syscall(__NR_nanosleep, &(struct timespec){0, 300000000L}, NULL);
    }
    say("live: %d drivers for this computer's hardware", total);
}

static void mount_fs(const char *src, const char *dst, const char *type, unsigned long flags)
{
    mkdir(dst, 0755);
    if (mount(src, dst, type, flags, NULL)) say("live: cannot mount %s: %s", dst, strerror(errno));
}

/* a device name that is a numbered partition of a disk */
static int is_partition(const char *n)
{
    const char *p = n;
    if (!strncmp(n, "sd", 2)) p = n + 2 + strspn(n + 2, "abcdefghijklmnopqrstuvwxyz"); /* sd, sda, sdaa... */
    else if (!strncmp(n, "mmcblk", 6) || !strncmp(n, "nvme", 4)) {
        p = strchr(n, 'p');
        if (!p) return 0;
        p++;
    } else return 0;
    if (!*p) return 0;
    for (; *p; p++)
        if (*p < '0' || *p > '9') return 0;
    return 1;
}

static int try_root(const char *dev)
{
    int is_new = 1;
    for (int i = 0; i < g_ntried; i++) is_new &= strcmp(g_tried[i], dev) != 0;
    int rc = mount(dev, "/root", "ext4", 0, "");
    int err = errno;
    bool ok = rc == 0 && !access("/root/system/kestrel", X_OK);
    if (is_new && g_ntried < 16) {
        snprintf(g_tried[g_ntried++], sizeof g_tried[0], "%.31s", dev);
        if (!ok) say("live: %s: %s", dev, rc ? strerror(err) : "no Kestrel on it");
    }
    if (rc) return 0;
    if (ok) return 1;
    umount("/root");
    return 0;
}

/* removes everything below the open directory fd (the start RAM disk: its
 * memory is given back once Kestrel runs) */
static void rm_tree(int fd)
{
    DIR *d = fdopendir(dup(fd));
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        if (e->d_type == DT_DIR) {
            int s = openat(fd, e->d_name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
            if (s >= 0) {
                rm_tree(s);
                close(s);
            }
            unlinkat(fd, e->d_name, AT_REMOVEDIR);
        } else
            unlinkat(fd, e->d_name, 0);
    }
    closedir(d);
}

int main(void)
{
    g_log = fopen("/dev/console", "a+");
    if (!g_log) return 1;
    setvbuf(g_log, NULL, _IONBF, 0);
    say("live: Kestrel live stick");
    mount_fs("devtmpfs", "/dev", "devtmpfs", MS_NOSUID);
    { /* also to the serial port, where a test computer can read it */
        int s = open("/dev/ttyS0", O_WRONLY | O_NDELAY | O_NOCTTY);
        if (s >= 0) {
            FILE *t = fdopen(s, "w");
            setvbuf(t, NULL, _IONBF, 0);
            fputs("live: Kestrel live stick\r\n", t);
            g_tty = t;
        }
    }
    mount_fs("proc", "/proc", "proc", MS_NOSUID | MS_NODEV | MS_NOEXEC);
    mount_fs("sysfs", "/sys", "sysfs", MS_NOSUID | MS_NODEV | MS_NOEXEC);
    mkdir("/root", 0755);
    load_modules();
    coldplug();


/* the stick's Kestrel partition (a USB stick may need a moment) */
    int found = 0;
    for (int round = 0; round < 100 && !found; round++) {
        DIR *d = opendir("/dev");
        struct dirent *e;
        while (d && (e = readdir(d)) && !found)
            if (is_partition(e->d_name)) {
                char dev[300];
                snprintf(dev, sizeof dev, "/dev/%s", e->d_name);
                found = try_root(dev);
            }
        if (d) closedir(d);
        if (!found) syscall(__NR_nanosleep, &(struct timespec){0, 200000000L}, NULL);
#ifdef KESTREL_LIVE_DEBUG
        if (!found && round % 25 == 24) {
            DIR *dd = opendir("/dev");
            struct dirent *x;
            char names[512] = "";
            while (dd && (x = readdir(dd)))
                if (x->d_name[0] != '.' && !strchr(x->d_name, '/')) strncat(names, x->d_name, sizeof names - strlen(names) - 2);
            if (dd) closedir(dd);
            say("live: /dev holds: %s", names);
        }
#endif
    }
    for (;;) {
        if (found) break;
        say("live: the Kestrel files were not found on any disk; restarting in 10 seconds");
        syscall(__NR_nanosleep, &(struct timespec){10, 0}, NULL);
        syscall(__NR_reboot, 0xfee1deadUL, 672274793UL, 0x01234567UL, NULL);
    }
    say("live: starting Kestrel");
    if (chdir("/root")) {
        say("live: cannot enter the Kestrel partition: %s", strerror(errno));
        for (;;) syscall(__NR_pause);
    }
    int old = open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC); /* the start RAM disk (opened before the change) */
    if (chroot(".") || chdir("/")) {
        say("live: cannot change root: %s", strerror(errno));
        for (;;) syscall(__NR_pause);
    }
    if (old >= 0) { /* its files are not needed any more: their memory is given back */
        static const char *const keep[] = {"dev", "proc", "sys", "root", "lib"};
        /* dev, proc, sys: still mounted, nothing to free there; root: the folder
         * Kestrel was entered through, now the root of this process; lib: the
         * firmware, which the kernel looks up here (not in Kestrel's root),
         * also later: Wi-Fi drivers load theirs while starting the radio */
        DIR *td = fdopendir(dup(old));
        if (td) {
            struct dirent *e;
            while ((e = readdir(td))) {
                bool kept = false;
                for (int i = 0; i < 5; i++) kept |= !strcmp(e->d_name, keep[i]);
                if (e->d_name[0] == '.' || kept) continue;
                if (e->d_type != DT_REG) {
                    int s = openat(dirfd(td), e->d_name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
                    if (s >= 0) {
                        rm_tree(s);
                        close(s);
                    }
                    unlinkat(dirfd(td), e->d_name, AT_REMOVEDIR);
                } else
                    unlinkat(dirfd(td), e->d_name, 0);
            }
            closedir(td);
        }
        close(old);
    }
    int con = dup(fileno(g_log));
    dup2(con, 0), dup2(con, 1), dup2(con, 2);
    if (con > 2) close(con);
    char *argv[] = {"/system/kestrel", NULL};
    char *envp[] = {"HOME=/users/user", NULL};
    execve(argv[0], argv, envp);
    dprintf(2, "live: cannot start Kestrel: %s\r\n", strerror(errno));
    for (;;) syscall(__NR_pause);
}
