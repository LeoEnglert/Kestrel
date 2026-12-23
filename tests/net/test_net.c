#include "ktest.h"
#include "net/net.h"

#include <arpa/inet.h>
#include <errno.h>
#include <string.h>

static const u8 MAC[6] = {0x52, 0x54, 0, 0x12, 0x34, 0x56};

/* A DHCP server reply built from our own request: op=2, yiaddr, options. */
static usize fake_reply(u8 *b, u32 xid, int type, int truncate_opts) {
    usize n = net_dhcp_build(b, 400, 1, xid, MAC, 0, 0);
    b[0] = 2;
    inet_pton(AF_INET, "10.0.2.15", b + 16);
    u8 *o = b + 240;
    *o++ = 53, *o++ = 1, *o++ = (u8)type;
    *o++ = 54, *o++ = 4, *o++ = 10, *o++ = 0, *o++ = 2, *o++ = 2;
    *o++ = 1, *o++ = 4, *o++ = 255, *o++ = 255, *o++ = 255, *o++ = 0;
    *o++ = 3, *o++ = 4, *o++ = 10, *o++ = 0, *o++ = 2, *o++ = 2;
    *o++ = 6, *o++ = 4, *o++ = 10, *o++ = 0, *o++ = 2, *o++ = 3;
    *o++ = 51, *o++ = 4, *o++ = 0, *o++ = 1, *o++ = 0x51, *o++ = 0x80;
    if (truncate_opts) return (usize)(o - b) - 3; /* lease option cut short */
    *o++ = 255;
    return n > (usize)(o - b) ? n : (usize)(o - b);
}

KTEST(dhcp_request_layout) {
    u8 b[400];
    usize n = net_dhcp_build(b, sizeof b, 3, 0x11223344, MAC, htonl(0x0a00020f), htonl(0x0a000202));
    KCHECK(n >= 300);
    KCHECK_EQ(b[0], 1);
    KCHECK_EQ(b[10], 0x80);                     /* broadcast flag */
    KCHECK(!memcmp(b + 28, MAC, 6));
    KCHECK_EQ(b[240], 53);                      /* message type first */
    KCHECK_EQ(b[242], 3);
    KCHECK_EQ(net_dhcp_build(b, 100, 1, 1, MAC, 0, 0), 0u); /* too small */
}

KTEST(dhcp_parse_ack) {
    u8 b[400];
    usize n = fake_reply(b, 42, 5, 0);
    int type;
    u32 yi, srv, mask, rtr, dns, lease;
    KCHECK(net_dhcp_parse(b, n, 42, &type, &yi, &srv, &mask, &rtr, &dns, &lease));
    KCHECK_EQ(type, 5);
    KCHECK_EQ(ntohl(yi), 0x0a00020fu);
    KCHECK_EQ(ntohl(mask), 0xffffff00u);
    KCHECK_EQ(ntohl(rtr), 0x0a000202u);
    KCHECK_EQ(ntohl(dns), 0x0a000203u);
    KCHECK_EQ(lease, 86400u);
    KCHECK(!net_dhcp_parse(b, n, 43, &type, &yi, &srv, &mask, &rtr, &dns, &lease)); /* other xid */
    KCHECK(!net_dhcp_parse(b, 100, 42, &type, &yi, &srv, &mask, &rtr, &dns, &lease));
    n = fake_reply(b, 42, 5, 1);
    KCHECK(!net_dhcp_parse(b, n, 42, &type, &yi, &srv, &mask, &rtr, &dns, &lease)); /* overrun */
}

KTEST(dns_roundtrip) {
    u8 q[300];
    usize n = net_dns_build(q, sizeof q, 0xBEEF, "example.com");
    KCHECK_EQ(n, 12u + 13 + 4);
    KCHECK_EQ(q[12], 7);
    KCHECK(!memcmp(q + 13, "example", 7));
    u8 bad[300];
    KCHECK_EQ(net_dns_build(bad, sizeof bad, 1, "a..b"), 0u);
    KCHECK_EQ(net_dns_build(bad, sizeof bad, 1, ""), 0u);
    /* answer: question echoed, CNAME then A via compression pointers */
    u8 r[512];
    memcpy(r, q, n);
    r[2] = 0x81, r[3] = 0x80; /* response, no error */
    r[7] = 2;                 /* two answers */
    usize o = n;
    static const u8 cname[] = {0xC0, 12, 0, 5, 0, 1, 0, 0, 0, 60, 0, 6, 3, 'w', 'w', 'w', 0xC0, 12};
    memcpy(r + o, cname, sizeof cname);
    o += sizeof cname;
    static const u8 a[] = {0xC0, 12, 0, 1, 0, 1, 0, 0, 0, 60, 0, 4, 93, 184, 216, 34};
    memcpy(r + o, a, sizeof a);
    o += sizeof a;
    u32 addr = 0;
    KCHECK_EQ(net_dns_parse(r, o, 0xBEEF, &addr), 0);
    KCHECK_EQ(ntohl(addr), 0x5db8d822u);
    KCHECK_EQ(net_dns_parse(r, o, 0xBEEE, &addr), -EINVAL); /* wrong id */
    KCHECK_EQ(net_dns_parse(r, o - 3, 0xBEEF, &addr), -EINVAL); /* truncated */
    r[3] = 0x83;                                                 /* NXDOMAIN */
    KCHECK_EQ(net_dns_parse(r, o, 0xBEEF, &addr), -ENOENT);
}

KTEST(resolve_literals_without_network) {
    u32 a;
    KCHECK_EQ(net_resolve("192.168.1.7", &a), 0);
    KCHECK_EQ(ntohl(a), 0xc0a80107u);
    KCHECK_EQ(net_resolve("localhost", &a), 0);
    /* hosted: names go to Linux's resolver (works offline too: an error, not a hang) */
    int r = net_resolve("example.com", &a);
    KCHECK(r == 0 || r == -EAGAIN || r == -ENOENT || r == -EIO);
    char buf[64];
    KCHECK_EQ(net_http_get("https://example.com/", buf, sizeof buf), -EPROTONOSUPPORT);
}

KTEST_MAIN()
