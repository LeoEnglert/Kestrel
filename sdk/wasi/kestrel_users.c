/* Users and groups for WASI programs (KST-196): one user, the one the
 * program runs for ($USER, $HOME from Kestrel), uid/gid 1000; root is
 * known by name and number so tools that print owners work. */
#include <errno.h>
#include <grp.h>
#include <pwd.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define UID 1000

uid_t getuid(void) { return UID; }
uid_t geteuid(void) { return UID; }
gid_t getgid(void) { return UID; }
gid_t getegid(void) { return UID; }
int getgroups(int n, gid_t list[]) { if (n > 0) list[0] = UID; return 1; }
int setuid(uid_t u) { if (u == UID) return 0; errno = EPERM; return -1; }
int seteuid(uid_t u) { return setuid(u); }
int setgid(gid_t g) { if (g == UID) return 0; errno = EPERM; return -1; }
int setegid(gid_t g) { return setgid(g); }

static struct passwd me, root_pw;
static char shell[] = "/system/programs/shell", x[] = "x", rootname[] = "root", rootdir[] = "/";

static struct passwd *user(void)
{
    me.pw_name = getenv("USER") ? getenv("USER") : "user";
    me.pw_passwd = x;
    me.pw_uid = UID;
    me.pw_gid = UID;
    me.pw_gecos = me.pw_name;
    me.pw_dir = getenv("HOME") ? getenv("HOME") : rootdir;
    me.pw_shell = shell;
    return &me;
}

static struct passwd *root(void)
{
    root_pw = (struct passwd){ rootname, x, 0, 0, rootname, rootdir, shell };
    return &root_pw;
}

struct passwd *getpwnam(const char *name)
{
    if (!strcmp(name, user()->pw_name)) return &me;
    if (!strcmp(name, "root")) return root();
    return NULL;
}

struct passwd *getpwuid(uid_t uid) { return uid == UID ? user() : uid == 0 ? root() : NULL; }

static int copy_pw(struct passwd *src, struct passwd *pw, char *buf, size_t len, struct passwd **res)
{
    *res = NULL;
    if (!src) return 0;
    char *fields[5] = { src->pw_name, src->pw_passwd, src->pw_gecos, src->pw_dir, src->pw_shell };
    char **dst[5] = { &pw->pw_name, &pw->pw_passwd, &pw->pw_gecos, &pw->pw_dir, &pw->pw_shell };
    size_t used = 0;
    for (int i = 0; i < 5; i++) {
        size_t n = strlen(fields[i]) + 1;
        if (used + n > len) return ERANGE;
        memcpy(buf + used, fields[i], n);
        *dst[i] = buf + used;
        used += n;
    }
    pw->pw_uid = src->pw_uid;
    pw->pw_gid = src->pw_gid;
    *res = pw;
    return 0;
}

int getpwnam_r(const char *name, struct passwd *pw, char *buf, size_t len, struct passwd **res)
{
    return copy_pw(getpwnam(name), pw, buf, len, res);
}
int getpwuid_r(uid_t uid, struct passwd *pw, char *buf, size_t len, struct passwd **res)
{
    return copy_pw(getpwuid(uid), pw, buf, len, res);
}

static int pw_next;
void setpwent(void) { pw_next = 0; }
void endpwent(void) { pw_next = 0; }
struct passwd *getpwent(void) { return pw_next == 0 ? (pw_next++, root()) : pw_next == 1 ? (pw_next++, user()) : NULL; }

static struct group grp_users, grp_root;
static char users[] = "users";
static char *members[2];

static struct group *group_of(gid_t gid)
{
    if (gid == 0) { grp_root = (struct group){ rootname, x, 0, members + 1 }; return &grp_root; }
    if (gid != UID) return NULL;
    members[0] = user()->pw_name;
    members[1] = NULL;
    grp_users = (struct group){ users, x, UID, members };
    return &grp_users;
}

struct group *getgrgid(gid_t gid) { return group_of(gid); }
struct group *getgrnam(const char *name)
{
    return !strcmp(name, "users") ? group_of(UID) : !strcmp(name, "root") ? group_of(0) : NULL;
}

static int copy_gr(struct group *src, struct group *gr, char *buf, size_t len, struct group **res)
{
    *res = NULL;
    if (!src) return 0;
    size_t a = strlen(src->gr_name) + 1, b = strlen(src->gr_passwd) + 1, need = a + b + 2 * sizeof(char *) + 8;
    if (need > len) return ERANGE;
    char **mem = (char **)(((uintptr_t)buf + 7) & ~(uintptr_t)7);
    char *p = (char *)(mem + 1);
    mem[0] = NULL;
    memcpy(p, src->gr_name, a);
    memcpy(p + a, src->gr_passwd, b);
    *gr = (struct group){ p, p + a, src->gr_gid, mem };
    *res = gr;
    return 0;
}
int getgrnam_r(const char *name, struct group *gr, char *buf, size_t len, struct group **res)
{
    return copy_gr(getgrnam(name), gr, buf, len, res);
}
int getgrgid_r(gid_t gid, struct group *gr, char *buf, size_t len, struct group **res)
{
    return copy_gr(getgrgid(gid), gr, buf, len, res);
}

static int gr_next;
void setgrent(void) { gr_next = 0; }
void endgrent(void) { gr_next = 0; }
struct group *getgrent(void) { return gr_next < 2 ? group_of(gr_next++ ? UID : 0) : NULL; }

int getgrouplist(const char *u, gid_t g, gid_t *groups, int *n)
{
    (void)u;
    int want = g == UID ? 1 : 2;
    if (*n < want) { *n = want; return -1; }
    groups[0] = g;
    if (want == 2) groups[1] = UID;
    *n = want;
    return want;
}
