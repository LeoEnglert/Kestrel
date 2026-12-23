/* Kestrel SDK: struct sockaddr_un with sun_path (Linux layout), replacing
 * wasi-libc's (which has only the family). Paths are not offered yet:
 * local sockets come from socketpair. */
#ifndef __wasilibc___struct_sockaddr_un_h
#define __wasilibc___struct_sockaddr_un_h
#include <__typedef_sa_family_t.h>
struct sockaddr_un {
    __attribute__((aligned(__BIGGEST_ALIGNMENT__))) sa_family_t sun_family;
    char sun_path[108];
};
#endif
