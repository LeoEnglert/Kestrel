/* kestrel.sys settings (KST-166): what the Settings program shows and
 * changes. Changing needs the "settings" permission and an administrator.
 *
 *   info(buf, cap)              "key=value\n" lines: version, uptime, memory, cpus,
 *                               screen, keyboard, timezone
 *   set_keyboard(layout)        de / us; applied at once, kept in /system/config/keyboard
 *   timezones(buf, cap)         "Europe/Berlin\n"... (from /system/config/zoneinfo)
 *   set_timezone(name)          /system/config/localtime and .../timezone
 *   power(buf, cap)             the battery and mains, "key=value\n" lines (KST-236)
 *   power_history(s, buf, cap)  the battery's charge of the last s seconds
 */
#include "core/lang.h"
#include "loader/loader_impl.h"
#include "loader/users.h"
#include "core/core.h"
#include "core/paths.h"
#include "gfx/theme.h"
#include "platform/platform.h"
#include "platform/power.h"
#include <dirent.h>
#include <linux/rtc.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/sysinfo.h>
#include <time.h>
#include <unistd.h>

static kld_settings_hooks g_hooks;

void kld_set_settings_hooks(const kld_settings_hooks *h) { g_hooks = *h; }

static int put(kld_domain *d, uint64_t off, uint64_t cap, const char *s, usize len)
{
    if (cap <= len) return (int)len + 1;
    char *p = kld_mem_ptr(d, (uint32_t)off, (usize)len + 1);
    if (!p) return -EFAULT;
    memcpy(p, s, len);
    p[len] = 0;
    return (int)len;
}

static void read_line(const char *path, char *out, size_t n, const char *def)
{
    snprintf(out, n, "%s", def);
    FILE *f = fopen(path, "r");
    if (!f) return;
    if (fgets(out, (int)n, f)) out[strcspn(out, "\r\n")] = 0;
    fclose(f);
}

static void write_line(const char *path, const char *s)
{
    char tmp[PATH_MAX + 8];
    snprintf(tmp, sizeof tmp, "%s.new", path);
    FILE *f = fopen(tmp, "w");
    if (!f) return;
    fprintf(f, "%s\n", s);
    fflush(f);
    fsync(fileno(f));
    fclose(f);
    rename(tmp, path);
}

const char *kld_keyboard_saved(char *buf, size_t n)
{
    char path[PATH_MAX];
    snprintf(path, sizeof path, "%s/keyboard", k_path(KP_CONFIG));
    read_line(path, buf, n, "");
    return buf[0] ? buf : NULL;
}

/* the machine's load for the Task Manager (KST-190): CPU jiffies busy and
 * total since boot (/proc/stat), memory available (/proc/meminfo), and the
 * bytes received and sent by all network devices but lo (/proc/net/dev) */
static void machine_load(unsigned long long *busy, unsigned long long *total, unsigned long long *avail,
                         unsigned long long *rx, unsigned long long *tx)
{
    *busy = *total = *avail = *rx = *tx = 0;
    char line[512];
    FILE *f = fopen("/proc/stat", "r");
    if (f) {
        unsigned long long v[8] = {0};
        if (fgets(line, sizeof line, f) &&
            sscanf(line, "cpu %llu %llu %llu %llu %llu %llu %llu %llu", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7]) >= 4) {
            for (int i = 0; i < 8; i++) *total += v[i];
            *busy = *total - v[3] - v[4]; /* idle and iowait */
        }
        fclose(f);
    }
    if ((f = fopen("/proc/meminfo", "r"))) {
        while (fgets(line, sizeof line, f))
            if (sscanf(line, "MemAvailable: %llu kB", avail) == 1) { *avail *= 1024; break; }
        fclose(f);
    }
    if ((f = fopen("/proc/net/dev", "r"))) {
        while (fgets(line, sizeof line, f)) {
            char *colon = strchr(line, ':');
            if (!colon) continue;
            *colon = 0;
            char *name = line;
            while (*name == ' ') name++;
            if (!strcmp(name, "lo")) continue;
            unsigned long long r, x, skip;
            if (sscanf(colon + 1, "%llu %llu %llu %llu %llu %llu %llu %llu %llu", &r, &skip, &skip, &skip, &skip, &skip,
                       &skip, &skip, &x) == 9) { *rx += r; *tx += x; }
        }
        fclose(f);
    }
}

static int64_t api_info(kld_domain *d, const uint64_t *a)
{
    struct sysinfo si;
    sysinfo(&si);
    char tz[128], kb[32] = "de", path[PATH_MAX];
    snprintf(path, sizeof path, "%s/timezone", k_path(KP_CONFIG));
    read_line(path, tz, sizeof tz, "UTC");
    if (g_hooks.keyboard) snprintf(kb, sizeof kb, "%s", g_hooks.keyboard());
    int sw = 0, sh = 0, pw = 0, ph = 0, scale = 100;
    if (g_hooks.screen) g_hooks.screen(&sw, &sh);
    if (g_hooks.display) g_hooks.display(&pw, &ph, &scale);
    unsigned long long busy, total, avail, rx, tx;
    machine_load(&busy, &total, &avail, &rx, &tx);
    char out[1400];
    int n = snprintf(out, sizeof out,
                     "version=%s\nuptime=%ld\nmem_total=%llu\nmem_free=%llu\ncpus=%ld\nscreen=%dx%d\nkeyboard=%s\ntimezone=%s\nuser=%s\nadmin=%d\ndblclick_ms=%d\nscale=%d\nphysical=%dx%d\n",
                     KESTREL_VERSION, si.uptime, (unsigned long long)si.totalram * si.mem_unit,
                     (unsigned long long)(si.freeram + si.bufferram) * si.mem_unit, sysconf(_SC_NPROCESSORS_ONLN), sw, sh,
                     kb, tz, *ku_session_user() ? ku_session_user() : "user", ku_may_administer(), plat_input.dblclick_ms, scale, pw, ph);
    n += snprintf(out + n, sizeof out - (usize)n, "cpu_busy=%llu\ncpu_total=%llu\nmem_avail=%llu\nnet_rx=%llu\nnet_tx=%llu\n",
                  busy, total, avail ? avail : (unsigned long long)(si.freeram + si.bufferram) * si.mem_unit, rx, tx);
    return put(d, a[0], a[1], out, (usize)n);
}

static int64_t api_set_keyboard(kld_domain *d, const uint64_t *a)
{
    if (!ku_may_administer()) return -EPERM;
    char lay[16];
    int rc = kld_mem_str(d, (uint32_t)a[0], lay, sizeof lay);
    if (rc) return rc;
    if (strcmp(lay, "de") && strcmp(lay, "us")) return -EINVAL;
    if (g_hooks.set_keyboard && !g_hooks.set_keyboard(lay)) return -EINVAL;
    char path[PATH_MAX];
    snprintf(path, sizeof path, "%s/keyboard", k_path(KP_CONFIG));
    write_line(path, lay);
    K_INFO("settings", "keyboard layout: %s", lay);
    return 0;
}

static bool zone_ok(const char *z)
{
    if (!*z || z[0] == '/' || strstr(z, "..") || strlen(z) > 64) return false;
    for (const char *p = z; *p; p++)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || strchr("/_-+", *p)))
            return false;
    return true;
}

static void list_zones(const char *root, const char *rel, char **out, usize *len, usize *cap)
{
    char dir[PATH_MAX];
    snprintf(dir, sizeof dir, "%s%s%s", root, *rel ? "/" : "", rel);
    DIR *dp = opendir(dir);
    if (!dp) return;
    struct dirent *e;
    while ((e = readdir(dp))) {
        if (e->d_name[0] == '.' || strchr(e->d_name, '.')) continue;
        char sub[PATH_MAX / 2], full[PATH_MAX];
        snprintf(sub, sizeof sub, "%s%s%s", rel, *rel ? "/" : "", e->d_name);
        snprintf(full, sizeof full, "%s/%s", root, sub);
        struct stat st;
        if (stat(full, &st)) continue;
        if (S_ISDIR(st.st_mode)) { list_zones(root, sub, out, len, cap); continue; }
        if (!zone_ok(sub) || !strcmp(sub, "localtime") || !strcmp(sub, "posixrules") || !strcmp(sub, "Factory")) continue;
        usize l = strlen(sub);
        if (*len + l + 2 > *cap) *out = k_xrealloc(*out, *cap = (*cap + l + 2) * 2);
        memcpy(*out + *len, sub, l);
        (*out)[*len + l] = '\n';
        *len += l + 1;
    }
    closedir(dp);
}

static int cmp_line(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

static int64_t api_timezones(kld_domain *d, const uint64_t *a)
{
    char root[PATH_MAX];
    snprintf(root, sizeof root, "%s/zoneinfo", k_path(KP_CONFIG));
    char *buf = NULL;
    usize len = 0, cap = 0;
    list_zones(root, "", &buf, &len, &cap);
    if (!buf) return put(d, a[0], a[1], "UTC\n", 4);
    /* sorted */
    usize n = 0;
    for (usize i = 0; i < len; i++) n += buf[i] == '\n';
    char **lines = k_xcalloc(n ? n : 1, sizeof *lines);
    usize k = 0;
    for (char *p = buf; k < n; p = strchr(p, '\n') + 1) lines[k++] = p;
    for (usize i = 0; i < len; i++) if (buf[i] == '\n') buf[i] = 0;
    qsort(lines, n, sizeof *lines, cmp_line);
    char *out = k_xmalloc(len + 1);
    usize o = 0;
    for (usize i = 0; i < n; i++) { usize l = strlen(lines[i]); memcpy(out + o, lines[i], l); out[o + l] = '\n'; o += l + 1; }
    int64_t rc = put(d, a[0], a[1], out, o);
    free(out), free(lines), free(buf);
    return rc;
}

static int64_t api_set_timezone(kld_domain *d, const uint64_t *a)
{
    if (!ku_may_administer()) return -EPERM;
    char zone[80];
    int rc = kld_mem_str(d, (uint32_t)a[0], zone, sizeof zone);
    if (rc) return rc;
    if (!zone_ok(zone)) return -EINVAL;
    char from[PATH_MAX], to[PATH_MAX], tmp[PATH_MAX + 8], name[PATH_MAX];
    snprintf(from, sizeof from, "%s/zoneinfo/%s", k_path(KP_CONFIG), zone);
    snprintf(to, sizeof to, "%s/localtime", k_path(KP_CONFIG));
    snprintf(tmp, sizeof tmp, "%s.new", to);
    FILE *in = fopen(from, "rb");
    if (!in) return -ENOENT;
    FILE *out = fopen(tmp, "wb");
    if (!out) { fclose(in); return -errno; }
    char buf[8192];
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, in)) > 0) fwrite(buf, 1, n, out);
    fclose(in);
    fflush(out);
    fsync(fileno(out));
    fclose(out);
    if (rename(tmp, to)) return -errno;
    snprintf(name, sizeof name, "%s/timezone", k_path(KP_CONFIG));
    write_line(name, zone);
    setenv("TZ", to, 1);
    tzset();
    K_INFO("settings", "time zone: %s", zone);
    return 0;
}

/* ---- kestrel.sys.set / get (KST-166) -------------------------------------
 * A user's own settings (no administrator needed), kept by the runtime in
 * /system/config/prefs/USER and applied when they sign in:
 *   scheme        "face=D4D0C8 desktop=..." (Display > Appearance; "" = standard)
 *   dblclick_ms   200..900          swap_buttons 0/1
 *   pointer_speed 1..20             pointer_accel 0/1
 *   repeat_delay  250..1000 (ms)    repeat_rate  2..30 (a second)
 *   language      "en" or "de" (/system/lang/CODE.txt, KST-56)
 *   monitor_off   minutes without input until the screen goes off, 0 never (KST-236)
 *   monitor_off_battery  the same while a laptop runs on its battery
 * The computer's (administrators only):
 *   hostname      the computer's name (/system/config/hostname)
 *   clock         "YYYY-MM-DD HH:MM:SS" local time: sets the system clock
 *                 and the hardware clock */
static const char *const USER_KEYS[] = { "scheme", "dblclick_ms", "swap_buttons", "pointer_speed", "pointer_accel",
                                         "repeat_delay", "repeat_rate", "screensaver", "screensaver_wait", "monitor_off", "monitor_off_battery",
                                         "time_format", "date_format", "decimal", "thousands", "locale", "language" };

kld_session_prefs kld_prefs = { "", 0, 0, 0, false };

static bool user_key(const char *k)
{
    for (usize i = 0; i < K_ARRAY_LEN(USER_KEYS); i++) if (!strcmp(USER_KEYS[i], k)) return true;
    return false;
}

static void prefs_path(char *out, size_t n)
{
    const char *u = *ku_session_user() ? ku_session_user() : "user";
    snprintf(out, n, "%s/prefs/%s", k_path(KP_CONFIG), u);
}

/* the value of key in a "key=value" file (or def) */
static void file_get(const char *path, const char *key, char *out, size_t n, const char *def)
{
    snprintf(out, n, "%s", def);
    FILE *f = fopen(path, "r");
    if (!f) return;
    char line[1024];
    size_t kl = strlen(key);
    while (fgets(line, sizeof line, f))
        if (!strncmp(line, key, kl) && line[kl] == '=') {
            line[strcspn(line, "\r\n")] = 0;
            snprintf(out, n, "%s", line + kl + 1);
        }
    fclose(f);
}

static int file_set(const char *path, const char *key, const char *value)
{
    char *old = NULL;
    size_t len = 0, kl = strlen(key);
    FILE *f = fopen(path, "r");
    if (f) {
        char line[1024];
        while (fgets(line, sizeof line, f)) {
            if (!strncmp(line, key, kl) && line[kl] == '=') continue;
            size_t l = strlen(line);
            old = k_xrealloc(old, len + l + 1);
            memcpy(old + len, line, l + 1);
            len += l;
        }
        fclose(f);
    }
    char tmp[PATH_MAX + 8];
    snprintf(tmp, sizeof tmp, "%s.new", path);
    f = fopen(tmp, "w");
    if (!f) { free(old); return -errno; }
    if (old) fputs(old, f);
    fprintf(f, "%s=%s\n", key, value);
    fflush(f);
    fsync(fileno(f));
    fclose(f);
    free(old);
    return rename(tmp, path) ? -errno : 0;
}

static int clampi(const char *v, int lo, int hi) { int x = atoi(v); return x < lo ? lo : x > hi ? hi : x; }

/* put one user setting into effect */
static void apply_user(const char *key, const char *v)
{
    if (!strcmp(key, "scheme")) {
        theme_reset_scheme();
        theme_set_scheme(v);
        if (g_hooks.repaint_all) g_hooks.repaint_all();
        return;
    }
    if (!strcmp(key, "dblclick_ms")) plat_input.dblclick_ms = clampi(v, 200, 900);
    else if (!strcmp(key, "swap_buttons")) plat_input.swap_buttons = atoi(v) != 0;
    else if (!strcmp(key, "pointer_speed")) plat_input.pointer_speed = clampi(v, 1, 20);
    else if (!strcmp(key, "pointer_accel")) plat_input.pointer_accel = atoi(v) != 0;
    else if (!strcmp(key, "repeat_delay")) plat_input.repeat_delay_ms = clampi(v, 250, 1000);
    else if (!strcmp(key, "repeat_rate")) plat_input.repeat_rate = clampi(v, 2, 30);
    else if (!strcmp(key, "screensaver")) snprintf(kld_prefs.saver, sizeof kld_prefs.saver, "%s", v);
    else if (!strcmp(key, "screensaver_wait")) kld_prefs.saver_wait_min = clampi(v, 0, 600);
    else if (!strcmp(key, "monitor_off")) kld_prefs.monitor_off_min = clampi(v, 0, 600);
    else if (!strcmp(key, "monitor_off_battery")) kld_prefs.monitor_off_bat_min = clampi(v, 0, 600);
    else if (!strcmp(key, "language")) { /* KST-56: the string table; open programs keep their words */
        k_lang_set(v);
        if (g_hooks.repaint_all) g_hooks.repaint_all();
        return;
    }
    else if (!strcmp(key, "time_format")) {
        kld_prefs.clock12 = strchr(v, 'h') && !strchr(v, 'H');
        if (g_hooks.repaint_all) g_hooks.repaint_all();
    }
    else return;
    plat_input.gen++;
}

static const char *user_default(const char *key)
{
    static const struct { const char *k, *v; } D[] = {
        {"scheme", ""}, {"dblclick_ms", "500"}, {"swap_buttons", "0"}, {"pointer_speed", "10"},
        {"pointer_accel", "0"}, {"repeat_delay", "500"}, {"repeat_rate", "30"}, {"screensaver", ""},
        {"screensaver_wait", "15"}, {"monitor_off", "0"}, {"monitor_off_battery", "0"}, {"time_format", "HH:mm:ss"}, {"date_format", "dd.MM.yyyy"}, {"decimal", ","},
        {"thousands", "."}, {"locale", "de-DE"}, {"language", "en"},
    };
    for (usize i = 0; i < K_ARRAY_LEN(D); i++) if (!strcmp(D[i].k, key)) return D[i].v;
    return "";
}

void kld_user_prefs_apply(void)
{
    char path[PATH_MAX], v[1024];
    prefs_path(path, sizeof path);
    for (usize i = 0; i < K_ARRAY_LEN(USER_KEYS); i++) {
        file_get(path, USER_KEYS[i], v, sizeof v, user_default(USER_KEYS[i]));
        apply_user(USER_KEYS[i], v);
    }
}

void kld_user_prefs_reset(void)
{
    for (usize i = 0; i < K_ARRAY_LEN(USER_KEYS); i++) apply_user(USER_KEYS[i], user_default(USER_KEYS[i]));
}

void kld_system_prefs_apply(void)
{
    char path[PATH_MAX], name[128];
    snprintf(path, sizeof path, "%s/hostname", k_path(KP_CONFIG));
    read_line(path, name, sizeof name, "");
    if (*name && getpid() == 1 && sethostname(name, strlen(name))) K_WARN("settings", "cannot set the computer name");
}

static bool hostname_ok(const char *h)
{
    if (!*h || strlen(h) > 63 || *h == '-') return false;
    for (const char *p = h; *p; p++)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '-')) return false;
    return true;
}

static int set_clock(const char *v)
{
    struct tm tm = {0};
    if (sscanf(v, "%d-%d-%d %d:%d:%d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday, &tm.tm_hour, &tm.tm_min, &tm.tm_sec) != 6)
        return -EINVAL;
    tm.tm_year -= 1900, tm.tm_mon -= 1, tm.tm_isdst = -1;
    time_t t = mktime(&tm);
    if (t == (time_t)-1 || tm.tm_year < 100 || tm.tm_year > 200) return -EINVAL;
    struct timespec ts = { t, 0 };
    if (clock_settime(CLOCK_REALTIME, &ts)) return -errno;
    int fd = open("/dev/rtc0", O_RDONLY | O_CLOEXEC); /* the hardware clock keeps UTC */
    if (fd >= 0) {
        struct tm u;
        gmtime_r(&t, &u);
        struct rtc_time rt = { u.tm_sec, u.tm_min, u.tm_hour, u.tm_mday, u.tm_mon, u.tm_year, 0, 0, 0 };
        ioctl(fd, RTC_SET_TIME, &rt);
        close(fd);
    }
    K_INFO("settings", "clock set to %s", v);
    return 0;
}

static int64_t api_set(kld_domain *d, const uint64_t *a)
{
    char key[32], v[1024];
    int rc = kld_mem_str(d, (uint32_t)a[0], key, sizeof key);
    if (!rc) rc = kld_mem_str(d, (uint32_t)a[1], v, sizeof v);
    if (rc) return rc;
    if (strchr(v, '\n')) return -EINVAL;
    if (user_key(key)) {
        char path[PATH_MAX], dir[PATH_MAX];
        snprintf(dir, sizeof dir, "%s/prefs", k_path(KP_CONFIG));
        mkdir(dir, 0700);
        prefs_path(path, sizeof path);
        if ((rc = file_set(path, key, v))) return rc;
        apply_user(key, v);
        return 0;
    }
    if (!ku_may_administer()) return -EPERM;
    if (!strcmp(key, "hostname")) {
        if (!hostname_ok(v)) return -EINVAL;
        char path[PATH_MAX];
        snprintf(path, sizeof path, "%s/hostname", k_path(KP_CONFIG));
        write_line(path, v);
        if (getpid() == 1 && sethostname(v, strlen(v))) return -errno;
        return 0;
    }
    if (!strcmp(key, "clock")) return set_clock(v);
    if (!strcmp(key, "scale")) { /* the whole screen: "auto" or 100..300 percent; from the next start */
        int pct = atoi(v);
        if (strcmp(v, "auto") && pct != 100 && pct != 125 && pct != 150 && pct != 175 && pct != 200 && pct != 300)
            return -EINVAL;
        char path[PATH_MAX], line[32];
        snprintf(path, sizeof path, "%s/display", k_path(KP_CONFIG));
        if (strcmp(v, "auto")) snprintf(line, sizeof line, "scale=%d", pct);
        else snprintf(line, sizeof line, "scale=auto");
        write_line(path, line);
        K_INFO("settings", "display %s (from the next start)", line);
        return 0;
    }
    if (!strcmp(key, "restart")) { /* every program ends; Kestrel starts again (not the computer) */
        if (!g_hooks.restart) return -ENOSYS;
        g_hooks.restart();
        return 0;
    }
    if (!strcmp(key, "autologin")) { /* "" = everybody signs in with a password */
        char path[PATH_MAX];
        snprintf(path, sizeof path, "%s/autologin", k_path(KP_CONFIG));
        if (!*v) { unlink(path); return 0; }
        ku_user u;
        if (ku_get(v, &u)) return -ENOENT;
        write_line(path, v);
        return 0;
    }
    if (!strcmp(key, "keyboard") || !strcmp(key, "timezone")) return -EINVAL; /* their own calls */
    return -ENOENT;
}

static int64_t api_get(kld_domain *d, const uint64_t *a)
{
    char key[32], v[1024], path[PATH_MAX];
    int rc = kld_mem_str(d, (uint32_t)a[0], key, sizeof key);
    if (rc) return rc;
    if (user_key(key)) {
        prefs_path(path, sizeof path);
        file_get(path, key, v, sizeof v, user_default(key));
    } else if (!strcmp(key, "hostname")) {
        snprintf(path, sizeof path, "%s/hostname", k_path(KP_CONFIG));
        read_line(path, v, sizeof v, "kestrel");
    } else if (!strcmp(key, "scale")) {
        char path2[PATH_MAX];
        snprintf(path2, sizeof path2, "%s/display", k_path(KP_CONFIG));
        file_get(path2, "scale", v, sizeof v, "auto");
    } else if (!strcmp(key, "autologin")) {
        snprintf(path, sizeof path, "%s/autologin", k_path(KP_CONFIG));
        read_line(path, v, sizeof v, "");
    } else return -ENOENT;
    return put(d, a[1], a[2], v, strlen(v));
}

/* ---- kestrel.sys.devices: "Category\tName\n" lines (Device Manager) ---- */
static void add_dev(char **out, usize *len, const char *cat, const char *name)
{
    usize n = strlen(cat) + strlen(name) + 2;
    *out = k_xrealloc(*out, *len + n + 1);
    snprintf(*out + *len, n + 1, "%s\t%s\n", cat, name);
    *len += n;
}

static bool read_small(const char *path, char *buf, size_t n)
{
    FILE *f = fopen(path, "r");
    if (!f) return false;
    bool ok = fgets(buf, (int)n, f) != NULL;
    fclose(f);
    if (ok) buf[strcspn(buf, "\r\n")] = 0;
    return ok;
}

static int64_t api_devices(kld_domain *d, const uint64_t *a)
{
    char *out = NULL, line[512], name[300], path[PATH_MAX];
    usize len = 0;
    FILE *f = fopen("/proc/cpuinfo", "r");
    if (f) {
        while (fgets(line, sizeof line, f))
            if (!strncmp(line, "model name", 10) && strchr(line, ':')) {
                char *v = strchr(line, ':') + 1;
                while (*v == ' ') v++;
                v[strcspn(v, "\n")] = 0;
                add_dev(&out, &len, "Processors", v);
            }
        fclose(f);
    }
    DIR *dp = opendir("/sys/block");
    struct dirent *e;
    while (dp && (e = readdir(dp))) {
        if (e->d_name[0] == '.' || !strncmp(e->d_name, "loop", 4) || !strncmp(e->d_name, "ram", 3) || !strncmp(e->d_name, "zram", 4)) continue;
        char size[32] = "0", model[128] = "";
        snprintf(path, sizeof path, "/sys/block/%s/size", e->d_name);
        read_small(path, size, sizeof size);
        snprintf(path, sizeof path, "/sys/block/%s/device/model", e->d_name);
        read_small(path, model, sizeof model);
        double gb = atof(size) * 512.0 / 1e9;
        snprintf(name, sizeof name, "%s%s%s (%.1f GB)", *model ? model : "Disk ", *model ? " - " : "", e->d_name, gb);
        add_dev(&out, &len, strncmp(e->d_name, "sr", 2) ? "Disk drives" : "DVD/CD-ROM drives", name);
    }
    if (dp) closedir(dp);
    char drv[PATH_MAX] = "";
    ssize_t n = readlink("/sys/class/drm/card0/device/driver", drv, sizeof drv - 1);
    if (n > 0) { drv[n] = 0; snprintf(name, sizeof name, "%s graphics", strrchr(drv, '/') ? strrchr(drv, '/') + 1 : drv); add_dev(&out, &len, "Display adapters", name); }
    int sw = 0, sh = 0;
    if (g_hooks.screen) g_hooks.screen(&sw, &sh);
    snprintf(name, sizeof name, "Screen (%d x %d)", sw, sh);
    add_dev(&out, &len, "Monitors", name);
    f = fopen("/proc/bus/input/devices", "r");
    if (f) {
        char dev[256] = "";
        while (fgets(line, sizeof line, f)) {
            if (!strncmp(line, "N: Name=", 8)) { snprintf(dev, sizeof dev, "%.250s", line + 8); dev[strcspn(dev, "\n")] = 0; if (*dev == '"') { memmove(dev, dev + 1, strlen(dev)); dev[strcspn(dev, "\"")] = 0; } }
            else if (!strncmp(line, "H: Handlers=", 12) && *dev) {
                if (strstr(line, "mouse")) add_dev(&out, &len, "Mice and other pointing devices", dev);
                else if (strstr(line, "kbd") && strstr(line, "event") && !strstr(dev, "Power") && !strstr(dev, "Video")) add_dev(&out, &len, "Keyboards", dev);
                *dev = 0;
            }
        }
        fclose(f);
    }
    dp = opendir("/sys/class/net");
    while (dp && (e = readdir(dp))) {
        if (e->d_name[0] == '.' || !strcmp(e->d_name, "lo")) continue;
        snprintf(path, sizeof path, "/sys/class/net/%s/device/driver", e->d_name);
        n = readlink(path, drv, sizeof drv - 1);
        if (n > 0) drv[n] = 0; else snprintf(drv, sizeof drv, "virtual");
        snprintf(name, sizeof name, "%s (%s)", e->d_name, strrchr(drv, '/') ? strrchr(drv, '/') + 1 : drv);
        add_dev(&out, &len, "Network adapters", name);
    }
    if (dp) closedir(dp);
    f = fopen("/proc/asound/cards", "r");
    if (f) {
        while (fgets(line, sizeof line, f)) {
            char *c = strstr(line, "]: ");
            if (c) { c += 3; c[strcspn(c, "\n")] = 0; add_dev(&out, &len, "Sound, video and game controllers", c); }
        }
        fclose(f);
    }
    struct sysinfo si;
    sysinfo(&si);
    snprintf(name, sizeof name, "Memory (%llu MB)", (unsigned long long)si.totalram * si.mem_unit >> 20);
    add_dev(&out, &len, "System devices", name);
    int64_t rc = put(d, a[0], a[1], out ? out : "", len);
    free(out);
    return rc;
}

static int64_t api_power(kld_domain *d, const uint64_t *a)
{
    power_state st;
    power_read(&st);
    char out[700];
    int n = power_format(&st, out, sizeof out);
    return put(d, a[0], a[1], out, (usize)n);
}

static int64_t api_power_history(kld_domain *d, const uint64_t *a)
{
    long secs = (long)(int32_t)a[0];
    if (secs <= 0) return -EINVAL;
    size_t n = 0;
    char *h = power_history(secs, &n);
    int rc = put(d, a[1], a[2], h ? h : "", h ? (usize)n : 0);
    free(h);
    return rc;
}

static const krt_api g_settings_api[] = {
    { "kestrel.sys", "devices",      "i:pi",  0,                 api_devices },
    { "kestrel.sys", "set",          "i:pp",  KLD_CAP_SETTINGS,  api_set },
    { "kestrel.sys", "get",          "i:ppi", 0,                 api_get },
    { "kestrel.sys", "info",         "i:pi", 0,                 api_info },
    { "kestrel.sys", "set_keyboard", "i:p",  KLD_CAP_SETTINGS,  api_set_keyboard },
    { "kestrel.sys", "timezones",    "i:pi", 0,                 api_timezones },
    { "kestrel.sys", "set_timezone", "i:p",  KLD_CAP_SETTINGS,  api_set_timezone },
    { "kestrel.sys", "power",        "i:pi", 0,                 api_power },
    { "kestrel.sys", "power_history", "i:ipi", 0,               api_power_history },
};

void kld_settings_init(void)
{
    static bool done;
    if (!done) done = true, kld_api_register(g_settings_api, K_ARRAY_LEN(g_settings_api));
}
