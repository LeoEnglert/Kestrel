/* Wi-Fi: see wifi.h. wpa_supplicant does the 802.11 and WPA work; this file
 * starts it, asks it over its control socket (one datagram socket per
 * request, so requests from different tasks never mix up their answers)
 * and turns its answers into the short texts of wifi_request. */
#include "net/wifi.h"
#include "net/net.h"
#include "core/paths.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#define CTRL_DIR "/run/wpa"

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static char g_if[16];      /* the station interface ("" while none); guarded by g_mu */
static pid_t g_pid, g_ap_pid;
static unsigned g_seq;

static void get_if(char out[16]) {
    pthread_mutex_lock(&g_mu);
    memcpy(out, g_if, 16);
    pthread_mutex_unlock(&g_mu);
}

static void sleep_ms(u64 ms) {
    if (sched_current()) sched_sleep_ms(ms);
    else usleep((useconds_t)(ms * 1000));
}

static int wait_in(int fd, i64 ms) {
    if (sched_current()) return sched_wait_fd(fd, POLLIN, ms);
    struct pollfd p = {.fd = fd, .events = POLLIN};
    int r = poll(&p, 1, (int)ms);
    return r > 0 ? p.revents : r == 0 ? -ETIMEDOUT : -errno;
}

/* ---- the control socket ----------------------------------------------------- */
/* One command; the answer (NUL-terminated) into out. Returns its length or -errno. */
static int ctrl(const char *cmd, char *out, usize cap) {
    char ifname[16];
    get_if(ifname);
    if (!*ifname) return -ENODEV;
    int s = socket(AF_UNIX, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (s < 0) return -errno;
    struct sockaddr_un me = {.sun_family = AF_UNIX}, to = {.sun_family = AF_UNIX};
    pthread_mutex_lock(&g_mu);
    unsigned seq = g_seq++;
    pthread_mutex_unlock(&g_mu);
    snprintf(me.sun_path, sizeof me.sun_path, CTRL_DIR "/k%d-%u", (int)getpid(), seq);
    snprintf(to.sun_path, sizeof to.sun_path, CTRL_DIR "/%s", ifname);
    unlink(me.sun_path);
    int rc = 0;
    if (bind(s, (struct sockaddr *)&me, sizeof me) || connect(s, (struct sockaddr *)&to, sizeof to) ||
        send(s, cmd, strlen(cmd), 0) < 0) {
        rc = -errno;
    } else {
        for (;;) {
            int w = wait_in(s, 10000); /* SCAN_RESULTS and SAVE_CONFIG are quick; 10 s is plenty */
            if (w < 0) { rc = w; break; }
            ssize_t n = recv(s, out, cap - 1, 0);
            if (n < 0) {
                if (errno == EAGAIN || errno == EINTR) continue;
                rc = -errno;
                break;
            }
            out[n] = 0;
            if (n > 0 && out[0] == '<') continue; /* an event, not our answer */
            rc = (int)n;
            break;
        }
    }
    close(s);
    unlink(me.sun_path);
    return rc;
}

static bool ctrl_ok(const char *cmd) {
    char r[64];
    return ctrl(cmd, r, sizeof r) > 0 && !strncmp(r, "OK", 2);
}

/* "KEY=value" from a STATUS-like answer */
static bool field(const char *text, const char *key, char *out, usize cap) {
    usize kl = strlen(key);
    for (const char *l = text; l && *l;) {
        const char *nl = strchr(l, '\n');
        usize ll = nl ? (usize)(nl - l) : strlen(l);
        if (ll > kl && !strncmp(l, key, kl) && l[kl] == '=') {
            snprintf(out, cap, "%.*s", (int)(ll - kl - 1), l + kl + 1);
            return true;
        }
        l = nl ? nl + 1 : NULL;
    }
    if (cap) *out = 0;
    return false;
}

/* ---- SSIDs: raw bytes <-> wpa_supplicant's forms -------------------------- */
static int hexval(char c) {
    return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

/* the escaped form of scan results (\xNN, \\, \") back to the bytes */
static void unescape(const char *in, char *out, usize cap) {
    usize o = 0;
    for (const char *p = in; *p && o + 1 < cap; p++) {
        if (*p == '\\' && p[1] == 'x' && hexval(p[2]) >= 0 && hexval(p[3]) >= 0) {
            out[o++] = (char)(hexval(p[2]) * 16 + hexval(p[3]));
            p += 3;
        } else if (*p == '\\' && p[1]) {
            p++;
            out[o++] = *p == 'n' ? '\n' : *p == 't' ? '\t' : *p == 'r' ? '\r' : *p == 'e' ? 27 : *p;
        } else {
            out[o++] = *p;
        }
    }
    out[o] = 0;
}

/* GET_NETWORK's ssid: "quoted" or hex */
static void ssid_value(const char *v, char *out, usize cap) {
    usize n = strlen(v);
    while (n && (v[n - 1] == '\n' || v[n - 1] == '\r')) n--;
    if (n >= 2 && v[0] == '"') {
        snprintf(out, cap, "%.*s", (int)(n - 2), v + 1);
        return;
    }
    usize o = 0;
    for (usize i = 0; i + 1 < n && o + 1 < cap; i += 2) {
        int h = hexval(v[i]), l = hexval(v[i + 1]);
        if (h < 0 || l < 0) break;
        out[o++] = (char)(h * 16 + l);
    }
    out[o] = 0;
}

/* the saved network with this SSID: its id, -1 if none; *maxprio: the highest priority */
static int saved_id(const char *ssid, int *maxprio) {
    static char list[8192];
    if (maxprio) *maxprio = 0;
    if (ctrl("LIST_NETWORKS", list, sizeof list) <= 0) return -1;
    int found = -1;
    char *l = strchr(list, '\n'); /* skip the heading */
    while (l && *++l) {
        int id = atoi(l);
        char cmd[64], v[300], name[128];
        snprintf(cmd, sizeof cmd, "GET_NETWORK %d ssid", id);
        if (ctrl(cmd, v, sizeof v) > 0) {
            ssid_value(v, name, sizeof name);
            if (found < 0 && !strcmp(name, ssid)) found = id;
        }
        snprintf(cmd, sizeof cmd, "GET_NETWORK %d priority", id);
        if (maxprio && ctrl(cmd, v, sizeof v) > 0 && atoi(v) > *maxprio) *maxprio = atoi(v);
        l = strchr(l, '\n');
    }
    return found;
}

/* ---- scanning ---------------------------------------------------------------- */
typedef struct { int signal; char sec[8]; char ssid[128]; } seen_t;

static const char *security(const char *flags) {
    if (strstr(flags, "EAP")) return "802.1X";
    if (strstr(flags, "PSK")) return "WPA2"; /* WPA2, or WPA3 in transition mode */
    if (strstr(flags, "SAE")) return "WPA3";
    if (strstr(flags, "WEP")) return "WEP";
    return "open";
}

static int by_signal(const void *a, const void *b) { return ((const seen_t *)b)->signal - ((const seen_t *)a)->signal; }

/* the networks in range, one per SSID (the strongest), strongest first */
static int scan_list(seen_t *seen, int max) {
    static char res[32768];
    if (ctrl("SCAN_RESULTS", res, sizeof res) < 0) return 0;
    int n = 0;
    char *l = strchr(res, '\n');
    while (l && *++l && n < max) {
        char *nl = strchr(l, '\n');
        if (nl) *nl = 0;
        /* bssid \t freq \t signal \t flags \t ssid */
        char *f[5] = {l};
        int k = 1;
        for (char *p = l; *p && k < 5; p++)
            if (*p == '\t') { *p = 0; f[k++] = p + 1; }
        if (k == 5) {
            seen_t s;
            int dbm = atoi(f[2]);
            s.signal = dbm >= 0 ? K_MIN(dbm, 100) : K_CLAMP(2 * (dbm + 100), 0, 100);
            snprintf(s.sec, sizeof s.sec, "%s", security(f[3]));
            unescape(f[4], s.ssid, sizeof s.ssid);
            bool dup = false;
            for (int i = 0; i < n; i++)
                if (!strcmp(seen[i].ssid, s.ssid)) {
                    if (s.signal > seen[i].signal) seen[i] = s;
                    dup = true;
                }
            if (s.ssid[0] && !dup) seen[n++] = s; /* hidden networks have no name */
        }
        l = nl;
    }
    qsort(seen, (size_t)n, sizeof *seen, by_signal);
    return n;
}

/* ---- requests ---------------------------------------------------------------- */
static bool printable(const char *s) {
    for (; *s; s++)
        if ((unsigned char)*s < 0x20 || *s == 0x7f) return false;
    return true;
}

static int connect_to(const char *ssid, const char *pw) {
    usize sl = strlen(ssid);
    if (!sl || sl > 32) return -EINVAL;
    seen_t seen[64];
    int n = scan_list(seen, 64);
    const char *sec = NULL;
    for (int i = 0; i < n; i++)
        if (!strcmp(seen[i].ssid, ssid)) sec = seen[i].sec;
    const char *nl = strchr(pw, '\n');
    if (!sec) sec = !*pw ? "open" : nl ? "802.1X" : "WPA2"; /* not in range now (hidden?): from the password */
    char user[128] = "", pass[128];
    if (nl) {
        snprintf(user, sizeof user, "%.*s", (int)(nl - pw), pw);
        snprintf(pass, sizeof pass, "%s", nl + 1);
    } else {
        snprintf(pass, sizeof pass, "%s", pw);
    }
    if (!printable(user) || !printable(pass)) return -EINVAL;
    if (!strcmp(sec, "WPA2") || !strcmp(sec, "WPA3")) {
        usize pl = strlen(pass);
        if (pl < 8 || pl > 63) return -EINVAL; /* WPA passwords are 8 to 63 characters */
    }
    if (!strcmp(sec, "WEP")) return -EOPNOTSUPP;

    int prio = 0, id = saved_id(ssid, &prio);
    char r[64], cmd[400];
    if (id < 0) {
        if (ctrl("ADD_NETWORK", r, sizeof r) <= 0 || (r[0] < '0' || r[0] > '9')) return -EIO;
        id = atoi(r);
    }
    char hex[70];
    for (usize i = 0; i < sl; i++) snprintf(hex + 2 * i, 3, "%02x", (unsigned char)ssid[i]);
    bool ok = true;
#define SETN(fmt, ...) (snprintf(cmd, sizeof cmd, "SET_NETWORK %d " fmt, id, __VA_ARGS__), ok = ok && ctrl_ok(cmd))
    SETN("ssid %s", hex);
    SETN("scan_ssid %d", n && sec != NULL ? 0 : 1);
    if (!strcmp(sec, "open")) {
        SETN("key_mgmt %s", "NONE");
    } else if (!strcmp(sec, "802.1X")) {
        SETN("key_mgmt %s", "WPA-EAP");
        SETN("eap %s", "PEAP TTLS");
        SETN("identity \"%s\"", user);
        SETN("password \"%s\"", pass);
        SETN("phase2 \"%s\"", "auth=MSCHAPV2");
    } else {
        SETN("key_mgmt %s", "WPA-PSK");
        SETN("psk \"%s\"", pass);
        SETN("ieee80211w %d", 1);
    }
    SETN("priority %d", prio + 1); /* the newest choice wins when several are in range */
#undef SETN
    /* off and on again: that also lifts the pause wpa_supplicant puts on a
     * network after failed tries (a wrong password typed before) */
    snprintf(cmd, sizeof cmd, "DISABLE_NETWORK %d", id);
    ok = ok && ctrl_ok(cmd);
    snprintf(cmd, sizeof cmd, "ENABLE_NETWORK %d", id);
    ok = ok && ctrl_ok(cmd);
    if (!ok) return -EIO;
    if (!ctrl_ok("SAVE_CONFIG")) K_WARN("wifi", "cannot save the networks");
    ctrl_ok("REASSOCIATE");
    K_INFO("wifi", "joining '%s' (%s)", ssid, sec);
    return 0;
}

int wifi_request(const char *cmd, const char *a, const char *b, char *out, usize cap) {
    if (!cap) return -EINVAL;
    *out = 0;
    char ifname[16];
    get_if(ifname);
    if (!strcmp(cmd, "status") && !*ifname) return snprintf(out, cap, "state=none\n");
    if (!*ifname) return -ENODEV;
    if (!strcmp(cmd, "scan")) {
        char r[64];
        int rc = ctrl("SCAN", r, sizeof r);
        return rc < 0 ? rc : 0; /* FAIL-BUSY: a scan is already running, which is fine */
    }
    if (!strcmp(cmd, "list")) {
        seen_t seen[64];
        int n = scan_list(seen, 64);
        usize o = 0;
        for (int i = 0; i < n && o < cap; i++) {
            int saved = saved_id(seen[i].ssid, NULL) >= 0;
            o += (usize)snprintf(out + o, cap - o, "%d\t%s\t%d\t%s\n", seen[i].signal, seen[i].sec, saved, seen[i].ssid);
        }
        return (int)K_MIN(o, cap - 1);
    }
    if (!strcmp(cmd, "connect")) return connect_to(a ? a : "", b ? b : "");
    if (!strcmp(cmd, "forget")) {
        int id = saved_id(a ? a : "", NULL);
        if (id < 0) return -ENOENT;
        char c[64];
        snprintf(c, sizeof c, "REMOVE_NETWORK %d", id);
        if (!ctrl_ok(c)) return -EIO;
        ctrl_ok("SAVE_CONFIG");
        K_INFO("wifi", "forgot '%s'", a);
        return 0;
    }
    if (!strcmp(cmd, "saved")) {
        static char list[8192];
        if (ctrl("LIST_NETWORKS", list, sizeof list) <= 0) return 0;
        usize o = 0;
        char *l = strchr(list, '\n');
        while (l && *++l && o < cap) {
            char c[64], v[300], name[128];
            snprintf(c, sizeof c, "GET_NETWORK %d ssid", atoi(l));
            if (ctrl(c, v, sizeof v) > 0) {
                ssid_value(v, name, sizeof name);
                o += (usize)snprintf(out + o, cap - o, "%s\n", name);
            }
            l = strchr(l, '\n');
        }
        return (int)K_MIN(o, cap - 1);
    }
    if (!strcmp(cmd, "status")) {
        static char st[4096], nets[8192];
        if (ctrl("STATUS", st, sizeof st) <= 0) return snprintf(out, cap, "state=off\n");
        char ws[32], ssid[128], sig[64] = "", rssi[16] = "";
        field(st, "wpa_state", ws, sizeof ws);
        field(st, "ssid", ssid, sizeof ssid);
        const char *state = "disconnected";
        if (!strcmp(ws, "COMPLETED")) state = "connected";
        else if (!strcmp(ws, "SCANNING")) state = "scanning";
        else if (!strcmp(ws, "INTERFACE_DISABLED")) state = "off";
        else if (strstr("AUTHENTICATING ASSOCIATING ASSOCIATED 4WAY_HANDSHAKE GROUP_HANDSHAKE", ws) && *ws) state = "connecting";
        /* a network the supplicant gave up on for now: almost always a wrong password */
        if (strcmp(state, "connected") && ctrl("LIST_NETWORKS", nets, sizeof nets) > 0 && strstr(nets, "[TEMP-DISABLED]"))
            state = "wrong-password";
        if (!strcmp(state, "connected") && ctrl("SIGNAL_POLL", sig, sizeof sig) > 0) field(sig, "RSSI", rssi, sizeof rssi);
        int pct = *rssi ? K_CLAMP(2 * (atoi(rssi) + 100), 0, 100) : 0;
        net_status ns;
        net_get_status(&ns);
        char ip[16] = "";
        if (!strcmp(ns.ifname, ifname) && ns.state == NET_UP) {
            u8 *q = (u8 *)&ns.addr;
            snprintf(ip, sizeof ip, "%u.%u.%u.%u", q[0], q[1], q[2], q[3]);
        }
        return snprintf(out, cap, "state=%s\nssid=%s\nsignal=%d\nip=%s\ninterface=%s\n", state,
                        strcmp(state, "connected") ? "" : ssid, pct, ip, ifname);
    }
    return -EINVAL;
}

bool wifi_link(char ifname[16], u8 mac[6], char *net_id, usize id_cap) {
    char st[4096], ws[32], addr[32];
    if (ctrl("STATUS", st, sizeof st) <= 0) return false;
    field(st, "wpa_state", ws, sizeof ws);
    if (strcmp(ws, "COMPLETED")) return false;
    get_if(ifname);
    field(st, "address", addr, sizeof addr);
    unsigned m[6] = {0};
    if (sscanf(addr, "%x:%x:%x:%x:%x:%x", &m[0], &m[1], &m[2], &m[3], &m[4], &m[5]) == 6)
        for (int i = 0; i < 6; i++) mac[i] = (u8)m[i];
    field(st, "ssid", net_id, id_cap);
    return *ifname != 0;
}

/* ---- starting wpa_supplicant ---------------------------------------------------- */
static bool alive(pid_t p) { return p > 0 && kill(p, 0) == 0; }

static pid_t spawn(const char *path, char *const argv[], const char *log) {
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_addopen(&fa, 1, log, O_WRONLY | O_CREAT | O_APPEND, 0600);
    posix_spawn_file_actions_adddup2(&fa, 1, 2);
    pid_t pid = 0;
    int rc = posix_spawn(&pid, path, &fa, NULL, argv, NULL);
    posix_spawn_file_actions_destroy(&fa);
    if (rc) {
        K_WARN("wifi", "cannot start %s: %s", path, strerror(rc));
        return 0;
    }
    return pid;
}

/* the first wireless interface but `skip` (the test access point) */
static bool find_wireless(char name[16], const char *skip) {
    DIR *d = opendir("/sys/class/net");
    if (!d) return false;
    bool found = false;
    struct dirent *e;
    while (!found && (e = readdir(d))) {
        if (e->d_name[0] == '.' || !strcmp(e->d_name, skip) || strlen(e->d_name) >= 16) continue;
        char p[300];
        snprintf(p, sizeof p, "/sys/class/net/%s/wireless", e->d_name);
        if (access(p, F_OK)) continue;
        snprintf(name, 16, "%s", e->d_name);
        found = true;
    }
    closedir(d);
    return found;
}

/* the test image only (tools/usb/build-usb.sh, KESTREL_WIFITEST): a WPA2
 * access point on the second simulated radio, so the VM test can join it */
static void test_ap(char skip[16]) {
    char conf[PATH_MAX], bin[PATH_MAX], line[128];
    snprintf(conf, sizeof conf, "%s/lib/wifi-test/hostapd.conf", k_path(KP_SYSTEM));
    snprintf(bin, sizeof bin, "%s/lib/wifi-test/hostapd", k_path(KP_SYSTEM));
    FILE *f = fopen(conf, "r");
    if (!f) return;
    while (fgets(line, sizeof line, f))
        if (!strncmp(line, "interface=", 10)) snprintf(skip, 16, "%.*s", (int)strcspn(line + 10, "\r\n"), line + 10);
    fclose(f);
    if (alive(g_ap_pid)) return;
    if (g_ap_pid) { /* it ended: what it said, into the log */
        FILE *lf = fopen("/run/wpa/hostapd.log", "r");
        while (lf && fgets(line, sizeof line, lf)) K_WARN("wifi", "hostapd: %.*s", (int)strcspn(line, "\n"), line);
        if (lf) fclose(lf);
        unlink("/run/wpa/hostapd.log");
    }
    char *argv[] = {"hostapd", conf, NULL};
    g_ap_pid = spawn(bin, argv, "/run/wpa/hostapd.log");
    if (g_ap_pid) K_INFO("wifi", "test access point on %s", skip);
}

static void wifi_task(void *arg) {
    (void)arg;
    char dir[PATH_MAX - 64], conf[PATH_MAX], bin[PATH_MAX], log[PATH_MAX];
    snprintf(dir, sizeof dir, "%s/wifi", k_path(KP_CONFIG));
    snprintf(conf, sizeof conf, "%s/networks.conf", dir);
    snprintf(bin, sizeof bin, "%s/lib/wpa_supplicant", k_path(KP_SYSTEM));
    snprintf(log, sizeof log, "%s/wifi.log", k_path(KP_LOGS));
    if (access(bin, X_OK)) {
        K_INFO("wifi", "no %s: Wi-Fi is off", bin);
        return;
    }
    mkdir(dir, 0700);
    mkdir(CTRL_DIR, 0700);
    if (access(conf, F_OK)) {
        FILE *f = fopen(conf, "w");
        if (f) {
            fputs("# Wi-Fi networks Kestrel remembers (written by wpa_supplicant; only the runtime reads it)\n"
                  "ctrl_interface=" CTRL_DIR "\nupdate_config=1\n", f);
            fclose(f);
        }
        chmod(conf, 0600);
    }
    bool told = false;
    for (;;) {
        char skip[16] = "", ifname[16];
        test_ap(skip);
        if (!alive(g_pid)) {
            pthread_mutex_lock(&g_mu);
            g_if[0] = 0;
            pthread_mutex_unlock(&g_mu);
            if (find_wireless(ifname, skip)) {
                char *argv[] = {"wpa_supplicant", "-i", ifname, "-c", conf, "-D", "nl80211", NULL};
                g_pid = spawn(bin, argv, log);
                if (g_pid) {
                    K_INFO("wifi", "%s: Wi-Fi on (wpa_supplicant %d)", ifname, (int)g_pid);
                    for (int i = 0; i < 50; i++) { /* its control socket */
                        char p[64];
                        snprintf(p, sizeof p, CTRL_DIR "/%s", ifname);
                        if (!access(p, F_OK)) break;
                        sleep_ms(100);
                    }
                    pthread_mutex_lock(&g_mu);
                    snprintf(g_if, sizeof g_if, "%s", ifname);
                    pthread_mutex_unlock(&g_mu);
                    ctrl_ok("SCAN");
                }
                told = false;
            } else if (!told) {
                K_INFO("wifi", "no Wi-Fi adapter (yet)");
                told = true;
            }
        }
        sleep_ms(3000);
    }
}

void wifi_start(sched_t *s) { sched_spawn(s, "wifi", wifi_task, NULL); }
