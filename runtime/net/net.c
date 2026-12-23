/* Network bring-up: see net.h. IPv4 only for now. */
#include "net/net.h"
#include "core/paths.h"
#include "net/wifi.h"

#include <arpa/inet.h>
#include <netdb.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <net/if.h>
#include <net/route.h>
#include <linux/if_ether.h>
#include <linux/if_packet.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>
#include <time.h>

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static net_status g_st; /* guarded by g_mu */

const char *net_state_name(net_state st) {
    static const char *n[] = {"down", "no network cable / interface", "asking DHCP", "up", "failed"};
    return st <= NET_FAILED ? n[st] : "?";
}

void net_get_status(net_status *out) {
    pthread_mutex_lock(&g_mu);
    *out = g_st;
    pthread_mutex_unlock(&g_mu);
}

static void set_state(net_state st, const char *err) {
    pthread_mutex_lock(&g_mu);
    g_st.state = st;
    snprintf(g_st.error, sizeof g_st.error, "%s", err ? err : "");
    pthread_mutex_unlock(&g_mu);
}

/* Wait for fd readiness: yields inside a task, polls otherwise. */
static int wait_fd(int fd, u32 ev, i64 ms) {
    if (sched_current()) return sched_wait_fd(fd, ev, ms);
    struct pollfd p = {.fd = fd, .events = (short)ev};
    int r = poll(&p, 1, (int)ms);
    return r > 0 ? p.revents : r == 0 ? -ETIMEDOUT : -errno;
}

static void sleep_ms(u64 ms) {
    if (sched_current()) sched_sleep_ms(ms);
    else usleep((useconds_t)(ms * 1000));
}

/* ---- DHCP codec (RFC 2131/2132) ------------------------------------------ */
enum { DHCP_DISCOVER = 1, DHCP_OFFER = 2, DHCP_REQUEST = 3, DHCP_ACK = 5, DHCP_NAK = 6 };
#define DHCP_MAGIC 0x63825363u
#define DHCP_FIXED 236

static void put32(u8 *p, u32 v) { memcpy(p, &v, 4); } /* v already network order */

usize net_dhcp_build(u8 *b, usize cap, int type, u32 xid, const u8 mac[6], u32 req_ip, u32 server) {
    if (cap < 300) return 0;
    memset(b, 0, 300);
    b[0] = 1;  /* BOOTREQUEST */
    b[1] = 1;  /* Ethernet */
    b[2] = 6;  /* hardware address length */
    put32(b + 4, htonl(xid));
    b[10] = 0x80; /* broadcast flag: we have no address yet */
    memcpy(b + 28, mac, 6);
    put32(b + DHCP_FIXED, htonl(DHCP_MAGIC));
    u8 *o = b + DHCP_FIXED + 4;
    *o++ = 53, *o++ = 1, *o++ = (u8)type;
    if (req_ip) *o++ = 50, *o++ = 4, put32(o, req_ip), o += 4;
    if (server) *o++ = 54, *o++ = 4, put32(o, server), o += 4;
    *o++ = 55, *o++ = 5, *o++ = 1, *o++ = 3, *o++ = 6, *o++ = 51, *o++ = 42; /* mask, router, dns, lease, time server */
    *o++ = 12, *o++ = 7, memcpy(o, "kestrel", 7), o += 7;           /* host name */
    *o++ = 61, *o++ = 7, *o++ = 1, memcpy(o, mac, 6), o += 6;       /* client identifier: Ethernet, our address */
    *o++ = 57, *o++ = 2, *o++ = 0x05, *o++ = 0xdc;                  /* we take replies up to 1500 bytes */
    *o++ = 255;
    usize n = (usize)(o - b);
    return n < 300 ? 300 : n; /* BOOTP minimum size */
}

bool net_dhcp_parse(const u8 *b, usize n, u32 xid, int *type, u32 *yiaddr, u32 *server,
                    u32 *netmask, u32 *router, u32 *dns, u32 *lease_s) {
    if (n < DHCP_FIXED + 4 || b[0] != 2) return false;
    u32 x, magic;
    memcpy(&x, b + 4, 4);
    memcpy(&magic, b + DHCP_FIXED, 4);
    if (ntohl(x) != xid || ntohl(magic) != DHCP_MAGIC) return false;
    memcpy(yiaddr, b + 16, 4);
    *type = 0, *server = *netmask = *router = *dns = 0, *lease_s = 0;
    for (usize i = DHCP_FIXED + 4; i < n;) {
        u8 code = b[i++];
        if (code == 0) continue;
        if (code == 255 || i >= n) break;
        u8 len = b[i++];
        if (i + len > n) return false;
        const u8 *v = b + i;
        if (code == 53 && len >= 1) *type = v[0];
        else if (code == 54 && len >= 4) memcpy(server, v, 4);
        else if (code == 1 && len >= 4) memcpy(netmask, v, 4);
        else if (code == 3 && len >= 4) memcpy(router, v, 4);
        else if (code == 6 && len >= 4) memcpy(dns, v, 4);
        else if (code == 51 && len >= 4) { u32 l; memcpy(&l, v, 4); *lease_s = ntohl(l); }
        i += len;
    }
    return *type != 0;
}

/* ---- DNS codec (RFC 1035) ------------------------------------------------ */
usize net_dns_build(u8 *b, usize cap, u16 id, const char *name) {
    usize nl = strlen(name);
    if (nl == 0 || nl > 253 || cap < 12 + nl + 2 + 4) return 0;
    memset(b, 0, 12);
    b[0] = (u8)(id >> 8), b[1] = (u8)id;
    b[2] = 0x01; /* recursion desired */
    b[5] = 1;    /* one question */
    usize o = 12;
    const char *p = name;
    while (*p) {
        const char *dot = strchr(p, '.');
        usize l = dot ? (usize)(dot - p) : strlen(p);
        if (l == 0 || l > 63) return 0;
        b[o++] = (u8)l;
        memcpy(b + o, p, l);
        o += l;
        p += l;
        if (*p == '.') p++;
    }
    b[o++] = 0;
    b[o++] = 0, b[o++] = 1; /* type A */
    b[o++] = 0, b[o++] = 1; /* class IN */
    return o;
}

static usize skip_name(const u8 *b, usize n, usize o) {
    while (o < n) {
        u8 l = b[o];
        if (l == 0) return o + 1;
        if ((l & 0xC0) == 0xC0) return o + 2; /* compression pointer ends the name */
        if (l & 0xC0) return 0;
        o += 1u + l;
    }
    return 0;
}

int net_dns_parse(const u8 *b, usize n, u16 id, u32 *addr) {
    if (n < 12 || ((b[0] << 8) | b[1]) != id || !(b[2] & 0x80)) return -EINVAL;
    int rcode = b[3] & 0x0F;
    if (rcode == 3) return -ENOENT;
    if (rcode) return -EIO;
    int qd = (b[4] << 8) | b[5], an = (b[6] << 8) | b[7];
    usize o = 12;
    for (int i = 0; i < qd; i++) {
        o = skip_name(b, n, o);
        if (!o || o + 4 > n) return -EINVAL;
        o += 4;
    }
    for (int i = 0; i < an; i++) {
        o = skip_name(b, n, o);
        if (!o || o + 10 > n) return -EINVAL;
        int type = (b[o] << 8) | b[o + 1], cls = (b[o + 2] << 8) | b[o + 3];
        usize rdlen = (usize)((b[o + 8] << 8) | b[o + 9]);
        o += 10;
        if (o + rdlen > n) return -EINVAL;
        if (type == 1 && cls == 1 && rdlen == 4) {
            memcpy(addr, b + o, 4);
            return 0;
        }
        o += rdlen; /* CNAME etc.: the A record follows */
    }
    return -ENOENT;
}

/* ---- interface configuration (ioctl) --------------------------------------- */
static int if_ioctl(unsigned long req, struct ifreq *ifr) {
    int s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (s < 0) return -errno;
    int rc = ioctl(s, req, ifr) < 0 ? -errno : 0;
    close(s);
    return rc;
}

static int if_up(const char *ifname) {
    struct ifreq ifr = {0};
    snprintf(ifr.ifr_name, IFNAMSIZ, "%s", ifname);
    int rc = if_ioctl(SIOCGIFFLAGS, &ifr);
    if (rc) return rc;
    ifr.ifr_flags |= IFF_UP | IFF_RUNNING;
    return if_ioctl(SIOCSIFFLAGS, &ifr);
}

static int if_set_addr(const char *ifname, unsigned long req, u32 a) {
    struct ifreq ifr = {0};
    snprintf(ifr.ifr_name, IFNAMSIZ, "%s", ifname);
    struct sockaddr_in *sin = (struct sockaddr_in *)&ifr.ifr_addr;
    sin->sin_family = AF_INET;
    sin->sin_addr.s_addr = a;
    return if_ioctl(req, &ifr);
}

static int add_default_route(const char *ifname, u32 gw) {
    struct rtentry rt = {0};
    struct sockaddr_in *dst = (struct sockaddr_in *)&rt.rt_dst;
    struct sockaddr_in *g = (struct sockaddr_in *)&rt.rt_gateway;
    struct sockaddr_in *m = (struct sockaddr_in *)&rt.rt_genmask;
    dst->sin_family = g->sin_family = m->sin_family = AF_INET;
    g->sin_addr.s_addr = gw;
    rt.rt_flags = RTF_UP | RTF_GATEWAY;
    rt.rt_dev = (char *)ifname;
    int s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (s < 0) return -errno;
    int rc = ioctl(s, SIOCADDRT, &rt) < 0 && errno != EEXIST ? -errno : 0;
    close(s);
    return rc;
}

/* First non-loopback interface in /sys/class/net (eth0, enp0s3, ...). */
static bool net_dev_exists(const char *ifname, const char *what) {
    char path[128];
    snprintf(path, sizeof path, "/sys/class/net/%s%s%s", ifname, *what ? "/" : "", what);
    return access(path, F_OK) == 0;
}

/* A wired interface: Ethernet, a USB network adapter or a phone shared over
 * USB (usb0, enx...); not Wi-Fi (it needs a network joined first), not lo. */
static bool find_ethernet(char *name, usize cap, u8 mac[6]) {
    DIR *d = opendir("/sys/class/net");
    if (!d) return false;
    struct dirent *e;
    bool found = false;
    while (!found && (e = readdir(d))) {
        if (e->d_name[0] == '.' || !strcmp(e->d_name, "lo") || strlen(e->d_name) >= IFNAMSIZ) continue;
        if (net_dev_exists(e->d_name, "wireless") || net_dev_exists(e->d_name, "phy80211")) continue;
        struct ifreq ifr = {0};
        memcpy(ifr.ifr_name, e->d_name, strlen(e->d_name) + 1);
        if (if_ioctl(SIOCGIFHWADDR, &ifr) || ifr.ifr_hwaddr.sa_family != 1 /* ARPHRD_ETHER */) continue;
        memcpy(mac, ifr.ifr_hwaddr.sa_data, 6);
        memcpy(name, e->d_name, K_MIN(cap - 1, strlen(e->d_name)) + 1);
        name[cap - 1] = 0;
        found = true;
    }
    closedir(d);
    return found;
}

/* ---- DHCP exchange -------------------------------------------------------- */
/* A packet socket, as dhclient and udhcpc use: before it has an address the
 * interface cannot take a reply sent to the address offered (many routers
 * and access points ignore the broadcast flag and answer that way; an
 * ordinary UDP socket never sees it), and sending needs no address either.
 * IPv4 and UDP headers are written and read here. */
static int dhcp_socket(const char *ifname, int *ifindex) {
    *ifindex = (int)if_nametoindex(ifname);
    if (!*ifindex) return -ENODEV;
    int s = socket(AF_PACKET, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, htons(ETH_P_IP));
    if (s < 0) return -errno;
    struct sockaddr_ll a = {.sll_family = AF_PACKET, .sll_protocol = htons(ETH_P_IP), .sll_ifindex = *ifindex};
    if (bind(s, (struct sockaddr *)&a, sizeof a) < 0) {
        int e = -errno;
        close(s);
        return e;
    }
    return s;
}

static u16 ip_checksum(const u8 *p, usize n) {
    u32 sum = 0;
    for (usize i = 0; i + 1 < n; i += 2) sum += (u32)p[i] << 8 | p[i + 1];
    if (n & 1) sum += (u32)p[n - 1] << 8;
    while (sum >> 16) sum = (sum & 0xffff) + (sum >> 16);
    return (u16)~sum;
}

/* msg as a UDP datagram 0.0.0.0:68 -> 255.255.255.255:67, to every station */
static int dhcp_send(int s, int ifindex, const u8 *msg, usize len) {
    u8 pkt[28 + 600];
    if (len > sizeof pkt - 28) return -EMSGSIZE;
    usize tot = 28 + len;
    memset(pkt, 0, 28);
    pkt[0] = 0x45;                       /* IPv4, 20-byte header */
    pkt[2] = (u8)(tot >> 8), pkt[3] = (u8)tot;
    pkt[8] = 64;                         /* TTL */
    pkt[9] = 17;                         /* UDP */
    memset(pkt + 16, 0xff, 4);           /* to 255.255.255.255, from 0.0.0.0 */
    u16 c = ip_checksum(pkt, 20);
    pkt[10] = (u8)(c >> 8), pkt[11] = (u8)c;
    pkt[20] = 0, pkt[21] = 68, pkt[22] = 0, pkt[23] = 67;
    pkt[24] = (u8)((8 + len) >> 8), pkt[25] = (u8)(8 + len); /* UDP checksum 0: none (allowed for IPv4) */
    memcpy(pkt + 28, msg, len);
    struct sockaddr_ll to = {.sll_family = AF_PACKET, .sll_protocol = htons(ETH_P_IP), .sll_ifindex = ifindex, .sll_halen = 6};
    memset(to.sll_addr, 0xff, 6);
    return sendto(s, pkt, tot, 0, (struct sockaddr *)&to, sizeof to) < 0 ? -errno : 0;
}

/* an IPv4 packet: the payload of a UDP datagram to port 68, or NULL */
static const u8 *dhcp_payload(const u8 *p, usize n, usize *len) {
    if (n < 28 || (p[0] >> 4) != 4 || p[9] != 17) return NULL;
    usize ihl = (usize)(p[0] & 15) * 4, tot = (usize)p[2] << 8 | p[3];
    if (ihl < 20 || tot > n || tot < ihl + 8 || ((p[6] & 0x3f) | p[7])) return NULL; /* fragments: no */
    const u8 *u = p + ihl;
    if (u[2] != 0 || u[3] != 68) return NULL;
    usize ul = (usize)u[4] << 8 | u[5];
    if (ul < 8 || ul > tot - ihl) return NULL;
    *len = ul - 8;
    return u + 8;
}

static u32 g_dhcp_ntp; /* the time server the DHCP server named (option 42), 0 if none */

/* the first address of option `code` in a DHCP message, 0 if absent */
static u32 dhcp_option_addr(const u8 *b, usize n, u8 code) {
    for (usize i = DHCP_FIXED + 4; i + 1 < n;) {
        u8 c = b[i++];
        if (c == 0) continue;
        if (c == 255) break;
        u8 len = b[i++];
        if (i + len > n) break;
        if (c == code && len >= 4) { u32 v; memcpy(&v, b + i, 4); return v; }
        i += len;
    }
    return 0;
}

/* Send msg and wait for a reply of one of the wanted types (retries with
 * backoff). Returns the reply type or -errno. */
static int dhcp_exchange(int s, int ifindex, const u8 *msg, usize len, u32 xid, int want1, int want2,
                         u32 *yi, u32 *srv, u32 *mask, u32 *rtr, u32 *dns, u32 *lease) {
    for (int attempt = 0; attempt < 6; attempt++) {
        int e = dhcp_send(s, ifindex, msg, len);
        if (e < 0) return e;
        u64 deadline = k_now_ms() + (1000u << K_MIN(attempt, 3));
        for (;;) {
            i64 left = (i64)(deadline - k_now_ms());
            if (left <= 0) break;
            int r = wait_fd(s, EPOLLIN, left);
            if (r == -ETIMEDOUT) break;
            if (r < 0) return r;
            u8 buf[2048];
            ssize_t n = recv(s, buf, sizeof buf, 0);
            if (n <= 0) continue;
            usize pl;
            const u8 *pay = dhcp_payload(buf, (usize)n, &pl);
            int type;
            if (!pay || !net_dhcp_parse(pay, pl, xid, &type, yi, srv, mask, rtr, dns, lease)) continue;
            if (type == want1 || type == want2) {
                g_dhcp_ntp = dhcp_option_addr(pay, pl, 42);
                return type;
            }
        }
    }
    return -ETIMEDOUT;
}

static int dhcp_configure(const char *ifname, const u8 mac[6]) {
    int ifindex;
    int s = dhcp_socket(ifname, &ifindex);
    if (s < 0) return s;
    u32 xid = (u32)k_now_ns() ^ ((u32)mac[5] << 24 | (u32)mac[4] << 16);
    u8 msg[400];
    u32 yi, srv, mask, rtr, dns, lease;
    usize len = net_dhcp_build(msg, sizeof msg, DHCP_DISCOVER, xid, mac, 0, 0);
    int r = dhcp_exchange(s, ifindex, msg, len, xid, DHCP_OFFER, -1, &yi, &srv, &mask, &rtr, &dns, &lease);
    if (r < 0) { close(s); return r; }
    len = net_dhcp_build(msg, sizeof msg, DHCP_REQUEST, xid, mac, yi, srv);
    u32 yi2;
    r = dhcp_exchange(s, ifindex, msg, len, xid, DHCP_ACK, DHCP_NAK, &yi2, &srv, &mask, &rtr, &dns, &lease);
    close(s);
    if (r < 0) return r;
    if (r == DHCP_NAK) return -EACCES;
    if (!mask) mask = htonl(0xFFFFFF00u);
    int rc = if_set_addr(ifname, SIOCSIFADDR, yi2);
    if (!rc) rc = if_set_addr(ifname, SIOCSIFNETMASK, mask);
    if (!rc && rtr) rc = add_default_route(ifname, rtr);
    if (rc) return rc;
    pthread_mutex_lock(&g_mu);
    g_st.addr = yi2, g_st.netmask = mask, g_st.gateway = rtr, g_st.dns = dns;
    g_st.lease_s = lease;
    pthread_mutex_unlock(&g_mu);
    return 0;
}

static void ip_str(u32 a, char *out) { inet_ntop(AF_INET, &a, out, 16); }

/* wait up to ms, but stop early when the interface went away (a phone
 * unplugged); true if it is still there */
static char g_wifi_net[128]; /* Wi-Fi: the network the address is for ("" on a cable) */

/* still usable: a cable's interface is there; Wi-Fi is still joined to
 * the same network */
static bool still_up(const char *ifname) {
    if (!net_dev_exists(ifname, "")) return false;
    if (!*g_wifi_net) return true;
    char wi[16], id[128];
    u8 mac[6];
    return wifi_link(wi, mac, id, sizeof id) && !strcmp(wi, ifname) && !strcmp(id, g_wifi_net);
}

static bool wait_while_present(const char *ifname, u64 ms) {
    for (u64 t = 0; t < ms; t += 2000) {
        if (!still_up(ifname)) return false;
        sleep_ms(K_MIN(2000u, ms - t));
    }
    return still_up(ifname);
}

/* ---- the clock from the network (SNTP, RFC 4330; KST-122) ----------------------
 * Laptops from the live stick may have a clock that is wrong or keeps local
 * time; once there is an address Kestrel asks a time server (the one DHCP
 * named, else pool.ntp.org) and corrects the clock when it is off by more
 * than a second. Only when Kestrel is the system (PID 1): a hosted Kestrel
 * leaves its computer's clock alone. */
#define NTP_UNIX_OFFSET 2208988800ull /* 1900 -> 1970 */

static double ntp_time(const u8 *p) {
    u32 sec = (u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3];
    u32 frac = (u32)p[4] << 24 | (u32)p[5] << 16 | (u32)p[6] << 8 | p[7];
    return (double)sec - (double)NTP_UNIX_OFFSET + (double)frac / 4294967296.0;
}

static double now_real(void) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

/* the clock's error in seconds (server minus local) */
static int sntp_offset(u32 server, double *offset) {
    int s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (s < 0) return -errno;
    struct sockaddr_in to = {.sin_family = AF_INET, .sin_port = htons(123), .sin_addr.s_addr = server};
    int rc = -ETIMEDOUT;
    for (int attempt = 0; attempt < 3 && rc == -ETIMEDOUT; attempt++) {
        u8 q[48] = {0x23}; /* LI 0, version 4, mode 3 (client) */
        double t1 = now_real();
        u64 t1n = (u64)(t1 + (double)NTP_UNIX_OFFSET);
        q[40] = (u8)(t1n >> 24), q[41] = (u8)(t1n >> 16), q[42] = (u8)(t1n >> 8), q[43] = (u8)t1n;
        if (sendto(s, q, sizeof q, 0, (struct sockaddr *)&to, sizeof to) < 0) { rc = -errno; break; }
        u64 deadline = k_now_ms() + 2000;
        for (;;) {
            i64 left = (i64)(deadline - k_now_ms());
            if (left <= 0) break;
            if (wait_fd(s, EPOLLIN, left) < 0) break;
            u8 r[68];
            ssize_t n = recv(s, r, sizeof r, 0);
            double t4 = now_real();
            if (n < 48 || (r[0] & 7) != 4 || r[1] == 0 || r[1] > 15) continue; /* a server's answer, synchronised */
            if (memcmp(r + 24, q + 40, 4)) continue;                           /* to our question */
            double t2 = ntp_time(r + 32), t3 = ntp_time(r + 40);
            *offset = ((t2 - t1) + (t3 - t4)) / 2;
            rc = 0;
            break;
        }
    }
    close(s);
    return rc;
}

static void sntp_sync(void) {
    if (getpid() != 1) return;
    u32 server = g_dhcp_ntp;
    if (!server && net_resolve("pool.ntp.org", &server)) {
        K_INFO("net", "clock: no time server reachable");
        return;
    }
    double off = 0;
    char a[16];
    ip_str(server, a);
    int rc = sntp_offset(server, &off);
    if (rc) { K_INFO("net", "clock: no answer from time server %s", a); return; }
    if (off > -1 && off < 1) { K_INFO("net", "clock: right (%.3f s off, time server %s)", off, a); return; }
    double t = now_real() + off;
    struct timespec ts = {(time_t)t, (long)((t - (double)(time_t)t) * 1e9)};
    if (clock_settime(CLOCK_REALTIME, &ts)) K_WARN("net", "clock: cannot set: %s", strerror(errno));
    else K_INFO("net", "clock: corrected by %.1f s (time server %s)", off, a);
}

/* Kestrel's network: looks for a wired interface all the time (a phone
 * shared over USB or a USB adapter may be plugged in later), configures it
 * by DHCP, renews, and starts over when it goes away. */
static void net_task(void *arg) {
    (void)arg;
    if (if_up("lo")) K_WARN("net", "cannot bring up loopback");
    char ifname[16];
    u8 mac[6];
    bool told = false;
    for (;;) {
        g_wifi_net[0] = 0;
        if (!find_ethernet(ifname, sizeof ifname, mac) && !wifi_link(ifname, mac, g_wifi_net, sizeof g_wifi_net)) {
            g_wifi_net[0] = 0;
            set_state(NET_NO_LINK, "no network cable, phone (USB tethering) or Wi-Fi");
            if (!told) K_INFO("net", "no network interface yet: waiting for one"), told = true;
            sleep_ms(2000);
            continue;
        }
        told = false;
        pthread_mutex_lock(&g_mu);
        snprintf(g_st.ifname, sizeof g_st.ifname, "%s", ifname);
        memcpy(g_st.mac, mac, 6);
        pthread_mutex_unlock(&g_mu);
        int rc = if_up(ifname);
        if (rc) {
            set_state(NET_FAILED, strerror(-rc));
            K_WARN("net", "%s: cannot bring up: %s", ifname, strerror(-rc));
            wait_while_present(ifname, 30000);
            continue;
        }
        if (*g_wifi_net) K_INFO("net", "%s: joined Wi-Fi '%s', asking for an address", ifname, g_wifi_net);
        else K_INFO("net", "%s: found, asking for an address", ifname);
        for (;;) {
            set_state(NET_DHCP, NULL);
            rc = dhcp_configure(ifname, mac);
            if (rc) {
                set_state(NET_FAILED, rc == -ETIMEDOUT ? "no answer from a DHCP server" : strerror(-rc));
                K_WARN("net", "%s: DHCP failed: %s; retrying in 30 s", ifname, strerror(-rc));
                if (!wait_while_present(ifname, 30000)) break;
                continue;
            }
            net_status st;
            net_get_status(&st);
            char a[16], g[16], d[16];
            ip_str(st.addr, a), ip_str(st.gateway, g), ip_str(st.dns, d);
            set_state(NET_UP, NULL);
            K_INFO("net", "%s: address %s, gateway %s, DNS %s, lease %u s", ifname, a, g, d, st.lease_s);
            static bool clock_done;
            if (!clock_done) clock_done = true, sntp_sync(); /* once per start */
            /* renew at half the lease (at least every minute, at most daily) */
            u64 half = st.lease_s ? st.lease_s / 2 : 3600;
            if (!wait_while_present(ifname, K_CLAMP(half, 60u, 86400u) * 1000)) break;
        }
        K_INFO("net", "%s: gone", ifname);
        set_state(NET_NO_LINK, "the network went away");
    }
}

void net_start(sched_t *s) {
    sched_spawn(s, "net", net_task, NULL);
    wifi_start(s);
}

/* ---- resolver and HTTP ------------------------------------------------------ */
int net_resolve(const char *host, u32 *addr_out) {
    struct in_addr in;
    if (inet_pton(AF_INET, host, &in) == 1) {
        *addr_out = in.s_addr;
        return 0;
    }
    if (!strcmp(host, "localhost")) {
        *addr_out = htonl(INADDR_LOOPBACK);
        return 0;
    }
    net_status st;
    net_get_status(&st);
    if (!k_paths_os()) { /* hosted: Linux owns the network and its resolver (a short blocking call) */
        struct addrinfo hints = {.ai_family = AF_INET, .ai_socktype = SOCK_STREAM}, *res;
        int e = getaddrinfo(host, NULL, &hints, &res);
        if (e) return e == EAI_AGAIN ? -EAGAIN : e == EAI_NONAME || e == EAI_NODATA ? -ENOENT : -EIO;
        *addr_out = ((struct sockaddr_in *)res->ai_addr)->sin_addr.s_addr;
        freeaddrinfo(res);
        return 0;
    }
    if (st.state != NET_UP || !st.dns) return -ENETUNREACH;
    int s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (s < 0) return -errno;
    struct sockaddr_in to = {.sin_family = AF_INET, .sin_port = htons(53), .sin_addr.s_addr = st.dns};
    if (connect(s, (struct sockaddr *)&to, sizeof to) < 0) {
        int e = -errno;
        close(s);
        return e;
    }
    u16 id = (u16)k_now_ns();
    u8 q[300], r[1500];
    usize ql = net_dns_build(q, sizeof q, id, host);
    if (!ql) {
        close(s);
        return -EINVAL;
    }
    int rc = -ETIMEDOUT;
    for (int attempt = 0; attempt < 3 && rc == -ETIMEDOUT; attempt++) {
        if (send(s, q, ql, 0) < 0) { rc = -errno; break; }
        u64 deadline = k_now_ms() + 1500;
        for (;;) {
            i64 left = (i64)(deadline - k_now_ms());
            if (left <= 0) break;
            int w = wait_fd(s, EPOLLIN, left);
            if (w == -ETIMEDOUT) break;
            if (w < 0) { rc = w; break; }
            ssize_t n = recv(s, r, sizeof r, 0);
            if (n <= 0) continue;
            int pr = net_dns_parse(r, (usize)n, id, addr_out);
            if (pr == -EINVAL) continue; /* not ours / garbage: keep waiting */
            rc = pr;
            break;
        }
    }
    close(s);
    return rc;
}

i64 net_http_get(const char *url, char *out, usize cap) {
    if (cap < 2) return -EINVAL;
    if (!strncmp(url, "http://", 7)) url += 7;
    else if (strstr(url, "://")) return -EPROTONOSUPPORT; /* https needs TLS (curl port) */
    char host[256];
    const char *path = strchr(url, '/');
    usize hl = path ? (usize)(path - url) : strlen(url);
    if (hl == 0 || hl >= sizeof host) return -EINVAL;
    memcpy(host, url, hl);
    host[hl] = 0;
    if (!path) path = "/";
    int port = 80;
    char *colon = strchr(host, ':');
    if (colon) {
        *colon = 0;
        port = atoi(colon + 1);
        if (port <= 0 || port > 65535) return -EINVAL;
    }
    u32 addr;
    int rc = net_resolve(host, &addr);
    if (rc) return rc;
    int s = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (s < 0) return -errno;
    struct sockaddr_in to = {.sin_family = AF_INET, .sin_port = htons((u16)port), .sin_addr.s_addr = addr};
    i64 result = 0;
    if (connect(s, (struct sockaddr *)&to, sizeof to) < 0 && errno != EINPROGRESS) {
        result = -errno;
        goto done;
    }
    int w = wait_fd(s, EPOLLOUT, 10000);
    int err = 0;
    socklen_t el = sizeof err;
    if (w < 0 || getsockopt(s, SOL_SOCKET, SO_ERROR, &err, &el) || err) {
        result = w < 0 ? w : -(err ? err : EIO);
        goto done;
    }
    char req[600];
    int rl = snprintf(req, sizeof req,
                      "GET %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: Kestrel/0.2\r\nConnection: close\r\n\r\n",
                      path, host);
    if (rl < 0 || (usize)rl >= sizeof req || send(s, req, (usize)rl, MSG_NOSIGNAL) != rl) {
        result = -EIO;
        goto done;
    }
    usize got = 0;
    while (got < cap - 1) {
        w = wait_fd(s, EPOLLIN, 10000);
        if (w < 0) { result = got ? 0 : w; break; }
        ssize_t n = recv(s, out + got, cap - 1 - got, 0);
        if (n == 0) break;
        if (n < 0) {
            if (errno == EAGAIN) continue;
            result = -errno;
            break;
        }
        got += (usize)n;
    }
    out[got] = 0;
    if (result == 0) result = (i64)got;
done:
    close(s);
    return result;
}
