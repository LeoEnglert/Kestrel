/* Kestrel SDK: the user database (sdk/wasi/kestrel_users.c). A program
 * sees one user: the one it runs for ($USER, $HOME), uid/gid 1000. */
#ifndef KESTREL_PWD_H
#define KESTREL_PWD_H
#include <stdio.h>
#include <sys/types.h>
#ifdef __cplusplus
extern "C" {
#endif
struct passwd {
    char *pw_name, *pw_passwd;
    uid_t pw_uid;
    gid_t pw_gid;
    char *pw_gecos, *pw_dir, *pw_shell;
};
struct passwd *getpwnam(const char *name);
struct passwd *getpwuid(uid_t uid);
int getpwnam_r(const char *name, struct passwd *pw, char *buf, size_t len, struct passwd **res);
int getpwuid_r(uid_t uid, struct passwd *pw, char *buf, size_t len, struct passwd **res);
void setpwent(void);
void endpwent(void);
struct passwd *getpwent(void);
#ifdef __cplusplus
}
#endif
#endif
