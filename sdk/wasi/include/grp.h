/* Kestrel SDK: groups (sdk/wasi/kestrel_users.c): one group, "users", 1000. */
#ifndef KESTREL_GRP_H
#define KESTREL_GRP_H
#include <sys/types.h>
#ifdef __cplusplus
extern "C" {
#endif
struct group { char *gr_name, *gr_passwd; gid_t gr_gid; char **gr_mem; };
struct group *getgrnam(const char *name);
struct group *getgrgid(gid_t gid);
int getgrnam_r(const char *name, struct group *gr, char *buf, size_t len, struct group **res);
int getgrgid_r(gid_t gid, struct group *gr, char *buf, size_t len, struct group **res);
void setgrent(void);
void endgrent(void);
struct group *getgrent(void);
int getgrouplist(const char *user, gid_t group, gid_t *groups, int *ngroups);
#ifdef __cplusplus
}
#endif
#endif
