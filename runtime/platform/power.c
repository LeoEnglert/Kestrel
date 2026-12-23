/* The computer's power (KST-236): see power.h. */
#include "platform/power.h"
#include "core/core.h"
#include "core/paths.h"
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define KEEP_SECONDS (30L * 24 * 3600) /* the history: 30 days */
#define SAMPLE_SECONDS 60

static atomic_int g_percent = -1, g_charging;

static const char *sysfs(void)
{
    const char *e = getenv("KESTREL_POWER_SYSFS");
    return e && *e ? e : "/sys/class/power_supply";
}

static bool read_str(const char *dir, const char *name, char *out, size_t cap)
{
    char p[PATH_MAX];
    snprintf(p, sizeof p, "%s/%s", dir, name);
    FILE *f = fopen(p, "r");
    if (!f) return false;
    bool ok = fgets(out, (int)cap, f) != NULL;
    fclose(f);
    if (ok) out[strcspn(out, "\n")] = 0;
    return ok;
}

static long read_long(const char *dir, const char *name, long def)
{
    char v[64];
    if (!read_str(dir, name, v, sizeof v) || !*v) return def;
    return strtol(v, NULL, 10);
}

void power_read(power_state *s)
{
    memset(s, 0, sizeof *s);
    s->percent = s->minutes = s->health = s->cycles = -1;
    snprintf(s->state, sizeof s->state, "unknown");
    DIR *dir = opendir(sysfs());
    bool mains_seen = false;
    if (dir) {
        struct dirent *e;
        while ((e = readdir(dir))) {
            if (e->d_name[0] == '.') continue;
            char d[PATH_MAX], type[32] = "", scope[32] = "";
            snprintf(d, sizeof d, "%s/%s", sysfs(), e->d_name);
            read_str(d, "type", type, sizeof type);
            if (!strcmp(type, "Mains") || !strcmp(type, "USB")) {
                mains_seen = true;
                if (read_long(d, "online", 0) > 0) s->ac = 1;
                continue;
            }
            /* a pen's or a mouse's battery ("Device") is not the computer's */
            if (strcmp(type, "Battery") || (read_str(d, "scope", scope, sizeof scope) && !strcmp(scope, "Device"))) continue;
            if (read_long(d, "present", 1) == 0 || s->battery) continue;
            s->battery = 1;
            s->percent = (int)read_long(d, "capacity", -1);
            char st[32];
            if (read_str(d, "status", st, sizeof st)) {
                for (char *c = st; *c; c++) *c = (char)(*c >= 'A' && *c <= 'Z' ? *c + 32 : *c);
                snprintf(s->state, sizeof s->state, "%.15s", st);
            }
            read_str(d, "manufacturer", s->maker, sizeof s->maker);
            read_str(d, "model_name", s->model, sizeof s->model);
            read_str(d, "technology", s->tech, sizeof s->tech);
            s->cycles = (int)read_long(d, "cycle_count", -1);
            if (s->cycles == 0) s->cycles = -1; /* many batteries report 0: unknown */
            /* energy in µWh, or charge in µAh times the voltage */
            long full = read_long(d, "energy_full", -1), design = read_long(d, "energy_full_design", -1);
            long now = read_long(d, "energy_now", -1), rate = read_long(d, "power_now", -1);
            if (full < 0) {
                long v = read_long(d, "voltage_min_design", -1), vn = read_long(d, "voltage_now", -1);
                if (v <= 0) v = vn;
                long cf = read_long(d, "charge_full", -1), cd = read_long(d, "charge_full_design", -1);
                long cn = read_long(d, "charge_now", -1), cur = read_long(d, "current_now", -1);
                if (v > 0) {
                    double vv = (double)v / 1e6;
                    full = cf >= 0 ? (long)(cf * vv) : -1;
                    design = cd >= 0 ? (long)(cd * vv) : -1;
                    now = cn >= 0 ? (long)(cn * vv) : -1;
                }
                if (cur >= 0 && vn > 0) rate = (long)((double)cur * ((double)vn / 1e6));
            }
            s->full_mwh = full > 0 ? full / 1000 : 0;
            s->design_mwh = design > 0 ? design / 1000 : 0;
            s->now_mwh = now > 0 ? now / 1000 : 0;
            s->rate_mw = rate > 0 ? rate / 1000 : 0;
            if (s->full_mwh && s->design_mwh) s->health = (int)K_MIN(100, s->full_mwh * 100 / s->design_mwh);
            if (s->percent < 0 && s->full_mwh) s->percent = (int)K_MIN(100, s->now_mwh * 100 / s->full_mwh);
            if (s->rate_mw > 0 && !strcmp(s->state, "discharging")) s->minutes = (int)(s->now_mwh * 60 / s->rate_mw);
            if (s->rate_mw > 0 && !strcmp(s->state, "charging") && s->full_mwh > s->now_mwh)
                s->minutes = (int)((s->full_mwh - s->now_mwh) * 60 / s->rate_mw);
        }
        closedir(dir);
    }
    /* no charger reported: a computer without battery runs on mains; a
     * battery that does not discharge is on mains too */
    if (!mains_seen) s->ac = !s->battery || strcmp(s->state, "discharging");
}

void power_cached(int *percent, int *charging)
{
    *percent = atomic_load(&g_percent);
    *charging = atomic_load(&g_charging);
}

int power_format(const power_state *s, char *out, size_t cap)
{
    int n = snprintf(out, cap,
                     "battery=%d\npercent=%d\nac=%d\nstate=%s\nminutes=%d\nhealth=%d\nfull_mwh=%ld\ndesign_mwh=%ld\n"
                     "now_mwh=%ld\nrate_mw=%ld\ncycles=%d\nmaker=%s\nmodel=%s\ntechnology=%s\n",
                     s->battery, s->percent, s->ac, s->state, s->minutes, s->health, s->full_mwh, s->design_mwh,
                     s->now_mwh, s->rate_mw, s->cycles, s->maker, s->model, s->tech);
    return n < 0 ? 0 : (int)K_MIN((size_t)n, cap ? cap - 1 : 0);
}

static void log_path(char *p, size_t cap) { snprintf(p, cap, "%s/battery.log", k_path(KP_LOGS)); }

static char *read_file(const char *p, size_t *len)
{
    FILE *f = fopen(p, "rb");
    if (!f) return NULL;
    char *b = NULL;
    size_t n = 0, c = 0;
    for (;;) {
        if (n + 4096 + 1 > c) {
            c = c ? c * 2 : 65536;
            char *nb = realloc(b, c);
            if (!nb) { free(b); fclose(f); return NULL; }
            b = nb;
        }
        size_t r = fread(b + n, 1, 4096, f);
        n += r;
        if (r < 4096) break;
    }
    fclose(f);
    b[n] = 0;
    *len = n;
    return b;
}

char *power_history(long seconds, size_t *len)
{
    char p[PATH_MAX];
    log_path(p, sizeof p);
    size_t n;
    char *b = read_file(p, &n);
    if (!b) return NULL;
    long since = (long)time(NULL) - seconds;
    char *s = b;
    while (*s) { /* skip what is older; complete lines only */
        long t = strtol(s, NULL, 10);
        if (t >= since) break;
        char *nl = strchr(s, '\n');
        if (!nl) { *s = 0; break; }
        s = nl + 1;
    }
    char *end = strrchr(s, '\n');
    if (end) end[1] = 0;
    else *s = 0;
    *len = strlen(s);
    memmove(b, s, *len + 1);
    return b;
}

/* adds a line; once the log is twice what 30 days need, only those stay */
static void record(const power_state *s)
{
    char p[PATH_MAX];
    log_path(p, sizeof p);
    FILE *f = fopen(p, "a");
    if (!f) return;
    fprintf(f, "%ld %d %s\n", (long)time(NULL), s->percent, s->state[0] ? s->state : "unknown");
    long size = ftell(f);
    fclose(f);
    if (size < 2L * (KEEP_SECONDS / SAMPLE_SECONDS) * 24) return;
    size_t n;
    char *keep = power_history(KEEP_SECONDS, &n);
    if (!keep) return;
    char tmp[PATH_MAX + 8];
    snprintf(tmp, sizeof tmp, "%s.new", p);
    FILE *t = fopen(tmp, "w");
    if (t && fwrite(keep, 1, n, t) == n && !fclose(t)) rename(tmp, p);
    else { if (t) fclose(t); unlink(tmp); }
    free(keep);
}

static void *power_main(void *arg)
{
    (void)arg;
    long last = 0;
    char last_state[16] = "";
    for (;;) {
        power_state s;
        power_read(&s);
        atomic_store(&g_percent, s.battery ? s.percent : -1);
        atomic_store(&g_charging, s.battery && (s.ac || !strcmp(s.state, "charging")));
        long now = (long)time(NULL);
        /* a line a minute, and one at once when it is plugged in or out */
        if (s.battery && s.percent >= 0 && (now - last >= SAMPLE_SECONDS || strcmp(last_state, s.state))) {
            record(&s);
            last = now;
            memcpy(last_state, s.state, sizeof last_state);
        }
        sleep(10);
    }
    return NULL;
}

void power_start(void)
{
    static atomic_int started;
    if (atomic_exchange(&started, 1)) return;
    power_state s;
    power_read(&s);
    atomic_store(&g_percent, s.battery ? s.percent : -1);
    atomic_store(&g_charging, s.battery && (s.ac || !strcmp(s.state, "charging")));
    if (s.battery) K_INFO("power", "battery %d%% (%s), health %d%%", s.percent, s.state, s.health);
    pthread_t th;
    if (pthread_create(&th, NULL, power_main, NULL) == 0) pthread_detach(th);
}
