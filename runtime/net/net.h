/* Network bring-up when Kestrel owns the machine: loopback, the first
 * Ethernet interface, DHCP (address, netmask, gateway, DNS server), plus a
 * small DNS resolver and an HTTP GET for diagnostics. No Linux userland
 * tools are involved; everything here talks to the kernel directly.
 *
 * Blocking calls yield to the scheduler when made from a task. */
#ifndef KESTREL_NET_H
#define KESTREL_NET_H

#include "core/core.h"
#include "sched/sched.h"

typedef enum { NET_DOWN, NET_NO_LINK, NET_DHCP, NET_UP, NET_FAILED } net_state;

typedef struct {
    net_state state;
    char ifname[16];
    u8 mac[6];
    u32 addr, netmask, gateway, dns; /* IPv4, network byte order */
    u32 lease_s;
    char error[96];
} net_status;

/* Spawn the "net" task: configures the network and renews the lease. */
void net_start(sched_t *s);
/* Snapshot of the current state (thread-safe). */
void net_get_status(net_status *out);
const char *net_state_name(net_state st);
/* Resolve an IPv4 address (dotted quad or name via the DHCP DNS server).
 * Returns 0 or -errno. */
int net_resolve(const char *host, u32 *addr_out);
/* HTTP/1.0 GET http://host[:port]/path; writes up to cap-1 bytes of the
 * response (status line, headers, body) to out. Returns bytes or -errno. */
i64 net_http_get(const char *url, char *out, usize cap);

/* DHCP / DNS message codecs (pure, unit-tested). */
usize net_dhcp_build(u8 *buf, usize cap, int type, u32 xid, const u8 mac[6], u32 req_ip, u32 server);
/* Parses a DHCP reply for xid; fills type (2 offer, 5 ack, 6 nak) and the
 * leased values. Returns false if it is not a valid reply for us. */
bool net_dhcp_parse(const u8 *buf, usize n, u32 xid, int *type, u32 *yiaddr, u32 *server,
                    u32 *netmask, u32 *router, u32 *dns, u32 *lease_s);
usize net_dns_build(u8 *buf, usize cap, u16 id, const char *name);
/* Returns 0 and the first A record, -ENOENT for no record, -EINVAL if malformed. */
int net_dns_parse(const u8 *buf, usize n, u16 id, u32 *addr);

#endif
