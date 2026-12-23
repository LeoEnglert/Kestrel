/* Kestrel SDK: the DNS resolver interface (sdk/wasi/kestrel_net.c). Name
 * lookups go through getaddrinfo (the runtime resolves); raw queries
 * (res_query: SRV, MX, TXT records) are not offered yet and fail with
 * h_errno = NO_RECOVERY. dn_expand/dn_skipname work on DNS messages. */
#ifndef KESTREL_RESOLV_H
#define KESTREL_RESOLV_H
#include <arpa/nameser.h>
#include <netinet/in.h>
#ifdef __cplusplus
extern "C" {
#endif
int res_init(void);
int res_query(const char *name, int cls, int type, unsigned char *answer, int len);
int res_search(const char *name, int cls, int type, unsigned char *answer, int len);
int res_mkquery(int op, const char *name, int cls, int type, const unsigned char *data, int datalen,
                const unsigned char *newrr, unsigned char *buf, int buflen);
int res_send(const unsigned char *msg, int msglen, unsigned char *answer, int anslen);
int dn_expand(const unsigned char *msg, const unsigned char *eom, const unsigned char *src, char *dst, int dstlen);
int dn_skipname(const unsigned char *src, const unsigned char *eom);
#ifdef __cplusplus
}
#endif
#endif
