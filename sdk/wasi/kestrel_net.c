/* Sockets and name resolution for ports, on the runtime's kestrel.sock
 * calls (runtime/loader/kapi_wasi.c). WASI preview 1 has no socket() or
 * connect(); Kestrel offers TCP clients to programs with the permission
 * "net". Data flows through read/write/send/recv/poll as on POSIX.
 *
 * The runtime returns -(WASI errno); a call the program may not make (no
 * "net" permission) returns -13 before any socket exists, which socket() and
 * getaddrinfo() report as EACCES. */
#include <arpa/inet.h>
#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>
#include <wasi/api.h>

#ifdef __kestrel_native__
#define KSOCK(name) __asm__("__kimp_kestrel.sock__" #name)
#else
#define KSOCK(name) __attribute__((import_module("kestrel.sock"), import_name(#name)))
#endif
int __ksock_socket(int family, int type, int nonblock) KSOCK(socket);
int __ksock_connect(int fd, const void *addr, socklen_t len) KSOCK(connect);
int __ksock_sockerr(int fd) KSOCK(sockerr);
int __ksock_name(int fd, int peer, void *addr, socklen_t *len) KSOCK(name);
int __ksock_resolve(const char *name, size_t len, void *out, int max) KSOCK(resolve);
int __ksock_setopt(int fd, int opt, int value) KSOCK(setopt);

#define NO_PERMISSION (-13) /* an unlinked call: the program may not use the network */

static int fail(int r)
{
    errno = -r;
    return -1;
}

int socket(int domain, int type, int protocol)
{
    (void)protocol;
    /* only network sockets come from here (socketpair makes local ones):
     * no need to ask for "net" for what would fail anyway */
    if (domain != AF_INET && domain != AF_INET6) { errno = EAFNOSUPPORT; return -1; }
    int nonblock = (type & SOCK_NONBLOCK) != 0;
    type &= ~(SOCK_NONBLOCK | SOCK_CLOEXEC);
    int r = __ksock_socket(domain, type, nonblock);
    if (r == NO_PERMISSION) { errno = EACCES; return -1; }
    return r < 0 ? fail(r) : r;
}

int connect(int fd, const struct sockaddr *addr, socklen_t len)
{
    int r = __ksock_connect(fd, addr, len);
    return r < 0 ? fail(r) : 0;
}

int bind(int fd, const struct sockaddr *addr, socklen_t len)
{
    (void)fd, (void)addr, (void)len;
    errno = EOPNOTSUPP; /* servers: not yet */
    return -1;
}

int listen(int fd, int backlog)
{
    (void)fd, (void)backlog;
    errno = EOPNOTSUPP;
    return -1;
}

int getsockname(int fd, struct sockaddr *restrict addr, socklen_t *restrict len)
{
    int r = __ksock_name(fd, 0, addr, len);
    return r < 0 ? fail(r) : 0;
}

int getpeername(int fd, struct sockaddr *restrict addr, socklen_t *restrict len)
{
    int r = __ksock_name(fd, 1, addr, len);
    return r < 0 ? fail(r) : 0;
}

int getsockopt(int fd, int level, int name, void *restrict value, socklen_t *restrict len)
{
    int v = 0;
    if (level == SOL_SOCKET && name == SO_ERROR) {
        int r = __ksock_sockerr(fd);
        if (r < 0) return fail(r);
        v = r;
    } else if (level == SOL_SOCKET && name == SO_TYPE) {
        v = SOCK_STREAM;
    }
    if (!value || !len || *len < sizeof v) { errno = EINVAL; return -1; }
    memcpy(value, &v, sizeof v);
    *len = sizeof v;
    return 0;
}

int setsockopt(int fd, int level, int name, const void *value, socklen_t len)
{
    int v = 0;
    if (value && len >= sizeof v) memcpy(&v, value, sizeof v);
    int r = 0;
    if (level == IPPROTO_TCP && name == TCP_NODELAY) r = __ksock_setopt(fd, 1, v);
    else if (level == SOL_SOCKET && name == SO_KEEPALIVE) r = __ksock_setopt(fd, 2, v);
    return r < 0 ? fail(r) : 0; /* other options: accepted, no effect */
}

/* send/recv: wasi-libc's refuse MSG_NOSIGNAL and MSG_DONTWAIT; a write to a
 * closed connection never raises a signal on Kestrel anyway. */
ssize_t send(int fd, const void *buf, size_t len, int flags)
{
    (void)flags;
    return write(fd, buf, len);
}

ssize_t recv(int fd, void *restrict buf, size_t len, int flags)
{
    __wasi_iovec_t iov = { .buf = buf, .buf_len = len };
    size_t got;
    __wasi_roflags_t ro;
    __wasi_errno_t e = __wasi_sock_recv(fd, &iov, 1, (__wasi_riflags_t)(flags & (MSG_PEEK | MSG_WAITALL)), &got, &ro);
    if (e) { errno = e; return -1; }
    return (ssize_t)got;
}

ssize_t sendto(int fd, const void *buf, size_t len, int flags, const struct sockaddr *addr, socklen_t alen)
{
    (void)addr, (void)alen; /* connected TCP sockets only */
    return send(fd, buf, len, flags);
}

ssize_t recvfrom(int fd, void *restrict buf, size_t len, int flags, struct sockaddr *restrict addr,
                 socklen_t *restrict alen)
{
    ssize_t n = recv(fd, buf, len, flags);
    if (n >= 0 && addr && alen) getpeername(fd, addr, alen);
    return n;
}

/* ---- names ---------------------------------------------------------------------- */
int h_errno;

static int service_port(const char *service, int flags, int *port)
{
    if (!service) { *port = 0; return 0; }
    char *end;
    long v = strtol(service, &end, 10);
    if (*service && !*end) {
        if (v < 0 || v > 65535) return EAI_SERVICE;
        *port = (int)v;
        return 0;
    }
    if (flags & AI_NUMERICSERV) return EAI_NONAME;
    static const struct { const char *name; int port; } known[] = {
        {"http", 80}, {"https", 443}, {"ftp", 21}, {"ssh", 22}, {"smtp", 25}, {"pop3", 110},
        {"imap", 143}, {"imaps", 993}, {"pop3s", 995}, {"submission", 587}, {"gopher", 70},
    };
    for (size_t i = 0; i < sizeof known / sizeof known[0]; i++)
        if (!strcmp(service, known[i].name)) { *port = known[i].port; return 0; }
    return EAI_SERVICE;
}

/* One entry with its address in the same allocation. */
static struct addrinfo *entry(int family, int socktype, const void *addr, int port)
{
    size_t alen = family == AF_INET ? sizeof(struct sockaddr_in) : sizeof(struct sockaddr_in6);
    struct addrinfo *ai = calloc(1, sizeof *ai + alen);
    if (!ai) return NULL;
    ai->ai_family = family;
    ai->ai_socktype = socktype;
    ai->ai_protocol = IPPROTO_TCP;
    ai->ai_addrlen = (socklen_t)alen;
    ai->ai_addr = (struct sockaddr *)(ai + 1);
    if (family == AF_INET) {
        struct sockaddr_in *in = (struct sockaddr_in *)ai->ai_addr;
        in->sin_family = AF_INET;
        in->sin_port = htons((uint16_t)port);
        memcpy(&in->sin_addr, addr, 4);
    } else {
        struct sockaddr_in6 *in6 = (struct sockaddr_in6 *)ai->ai_addr;
        in6->sin6_family = AF_INET6;
        in6->sin6_port = htons((uint16_t)port);
        memcpy(&in6->sin6_addr, addr, 16);
    }
    return ai;
}

int getaddrinfo(const char *restrict node, const char *restrict service, const struct addrinfo *restrict hints,
                struct addrinfo **restrict res)
{
    int flags = hints ? hints->ai_flags : 0;
    int family = hints ? hints->ai_family : AF_UNSPEC;
    int socktype = hints && hints->ai_socktype ? hints->ai_socktype : SOCK_STREAM;
    if (family != AF_UNSPEC && family != AF_INET && family != AF_INET6) return EAI_FAMILY;
    if (socktype != SOCK_STREAM) return EAI_SOCKTYPE;
    if (!node && !service) return EAI_NONAME;
    int port, rc = service_port(service, flags, &port);
    if (rc) return rc;
    unsigned char v4[8][4], v6[16];
    int n4 = 0;
    bool is_v6 = false;
    if (!node) {
        uint32_t a = htonl((flags & AI_PASSIVE) ? INADDR_ANY : INADDR_LOOPBACK);
        memcpy(v4[0], &a, 4);
        n4 = 1;
    } else if (inet_pton(AF_INET, node, v4[0]) == 1) {
        n4 = 1;
    } else if (inet_pton(AF_INET6, node, v6) == 1) {
        is_v6 = true;
    } else if (flags & AI_NUMERICHOST) {
        return EAI_NONAME;
    } else {
        int r = __ksock_resolve(node, strlen(node), v4, 8);
        if (r == NO_PERMISSION) { errno = EACCES; return EAI_SYSTEM; }
        if (r < 0) return r == -ETIMEDOUT || r == -ENETUNREACH || r == -EAGAIN ? EAI_AGAIN : EAI_NONAME;
        if (r == 0) return EAI_NONAME;
        n4 = r;
    }
    if (is_v6 ? family == AF_INET : family == AF_INET6) return EAI_NONAME;
    struct addrinfo *head = NULL, **tail = &head;
    for (int i = 0; i < (is_v6 ? 1 : n4); i++) {
        struct addrinfo *ai = is_v6 ? entry(AF_INET6, socktype, v6, port) : entry(AF_INET, socktype, v4[i], port);
        if (!ai) { freeaddrinfo(head); return EAI_MEMORY; }
        *tail = ai;
        tail = &ai->ai_next;
    }
    if ((flags & AI_CANONNAME) && head) head->ai_canonname = strdup(node ? node : "localhost");
    *res = head;
    return 0;
}

void freeaddrinfo(struct addrinfo *ai)
{
    while (ai) {
        struct addrinfo *next = ai->ai_next;
        free(ai->ai_canonname);
        free(ai);
        ai = next;
    }
}

const char *gai_strerror(int code)
{
    switch (code) {
    case EAI_BADFLAGS: return "Invalid flags";
    case EAI_NONAME: return "Name does not resolve";
    case EAI_AGAIN: return "Temporary failure in name resolution";
    case EAI_FAIL: return "Non-recoverable failure in name resolution";
    case EAI_FAMILY: return "Unrecognized address family";
    case EAI_SOCKTYPE: return "Unrecognized socket type";
    case EAI_SERVICE: return "Unrecognized service";
    case EAI_MEMORY: return "Out of memory";
    case EAI_SYSTEM: return "System error";
    case EAI_OVERFLOW: return "Overflow";
    default: return "Unknown error";
    }
}

int getnameinfo(const struct sockaddr *restrict sa, socklen_t salen, char *restrict host, socklen_t hostlen,
                char *restrict serv, socklen_t servlen, int flags)
{
    const void *addr;
    int port;
    if (sa->sa_family == AF_INET && salen >= sizeof(struct sockaddr_in)) {
        addr = &((const struct sockaddr_in *)sa)->sin_addr;
        port = ntohs(((const struct sockaddr_in *)sa)->sin_port);
    } else if (sa->sa_family == AF_INET6 && salen >= sizeof(struct sockaddr_in6)) {
        addr = &((const struct sockaddr_in6 *)sa)->sin6_addr;
        port = ntohs(((const struct sockaddr_in6 *)sa)->sin6_port);
    } else {
        return EAI_FAMILY;
    }
    if (host && hostlen) {
        if (flags & NI_NAMEREQD) return EAI_NONAME; /* no reverse lookup */
        if (!inet_ntop(sa->sa_family, addr, host, hostlen)) return EAI_OVERFLOW;
    }
    if (serv && servlen && snprintf(serv, servlen, "%d", port) >= (int)servlen) return EAI_OVERFLOW;
    return 0;
}

struct hostent *gethostbyname(const char *name)
{
    static struct in_addr addr;
    static char *addrs[2] = { (char *)&addr, NULL };
    static char *aliases[1] = { NULL };
    static char hname[256];
    static struct hostent he = { hname, aliases, AF_INET, 4, addrs };
    struct addrinfo hints = { .ai_family = AF_INET, .ai_socktype = SOCK_STREAM }, *res;
    int rc = getaddrinfo(name, NULL, &hints, &res);
    if (rc) { h_errno = rc == EAI_AGAIN ? TRY_AGAIN : HOST_NOT_FOUND; return NULL; }
    addr = ((struct sockaddr_in *)res->ai_addr)->sin_addr;
    snprintf(hname, sizeof hname, "%s", name);
    freeaddrinfo(res);
    return &he;
}

struct servent *getservbyname(const char *name, const char *proto)
{
    static char sname[32];
    static char *aliases[1] = { NULL };
    static struct servent se = { sname, aliases, 0, "tcp" };
    int port;
    (void)proto;
    if (service_port(name, 0, &port) || !port) return NULL;
    snprintf(sname, sizeof sname, "%s", name);
    se.s_port = htons((uint16_t)port);
    return &se;
}

struct protoent *getprotobyname(const char *name)
{
    static char *aliases[1] = { NULL };
    static struct protoent tcp = { "tcp", aliases, IPPROTO_TCP };
    return name && !strcmp(name, "tcp") ? &tcp : NULL;
}

/* ---- resolver (resolv.h): raw queries not offered yet ---- */
#include <resolv.h>

int res_init(void) { return 0; }
int res_query(const char *name, int cls, int type, unsigned char *answer, int len)
{
    (void)name, (void)cls, (void)type, (void)answer, (void)len;
    h_errno = NO_RECOVERY;
    errno = ENOSYS;
    return -1;
}
int res_search(const char *name, int cls, int type, unsigned char *answer, int len)
{
    return res_query(name, cls, type, answer, len);
}
int res_mkquery(int op, const char *name, int cls, int type, const unsigned char *data, int datalen,
                const unsigned char *newrr, unsigned char *buf, int buflen)
{
    (void)op, (void)name, (void)cls, (void)type, (void)data, (void)datalen, (void)newrr, (void)buf, (void)buflen;
    errno = ENOSYS;
    return -1;
}
int res_send(const unsigned char *msg, int msglen, unsigned char *answer, int anslen)
{
    (void)msg, (void)msglen, (void)answer, (void)anslen;
    errno = ENOSYS;
    return -1;
}

/* a (compressed) name in a DNS message into dotted text; returns the bytes
 * it takes at src, or -1 */
int dn_expand(const unsigned char *msg, const unsigned char *eom, const unsigned char *src, char *dst, int dstlen)
{
    const unsigned char *p = src;
    char *out = dst, *end = dst + (dstlen > 254 ? 254 : dstlen);
    int used = -1;
    if (p == eom || dstlen <= 0) return -1;
    for (int hops = 0; hops < eom - msg; hops += 2) {
        if (*p & 0xc0) { /* a pointer to an earlier name */
            if (p + 1 == eom) return -1;
            int at = ((p[0] & 0x3f) << 8) | p[1];
            if (used < 0) used = (int)(p + 2 - src);
            if (at >= eom - msg) return -1;
            p = msg + at;
        } else if (*p) {
            if (out != dst) *out++ = '.';
            int n = *p++;
            if (n >= eom - p || n >= end - out) return -1;
            while (n--) *out++ = (char)*p++;
        } else {
            *out = 0;
            return used < 0 ? (int)(p + 1 - src) : used;
        }
    }
    return -1;
}

int dn_skipname(const unsigned char *src, const unsigned char *eom)
{
    const unsigned char *p = src;
    while (p < eom) {
        if (!*p) return (int)(p - src + 1);
        if (*p >= 192) return p + 1 < eom ? (int)(p - src + 2) : -1;
        p += *p + 1;
    }
    return -1;
}
