/* Kestrel SDK: network interface names (sdk/wasi/kestrel_posix.c). Programs
 * do not see interfaces: only the loopback "lo" (1) is known. */
#ifndef KESTREL_NET_IF_H
#define KESTREL_NET_IF_H
#ifdef __cplusplus
extern "C" {
#endif
#define IF_NAMESIZE 16
#define IFNAMSIZ IF_NAMESIZE
struct if_nameindex { unsigned int if_index; char *if_name; };
unsigned int if_nametoindex(const char *name);
char *if_indextoname(unsigned int index, char *name);
struct if_nameindex *if_nameindex(void);
void if_freenameindex(struct if_nameindex *list);
#ifdef __cplusplus
}
#endif
#endif
