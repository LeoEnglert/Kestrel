/* Kestrel SDK: the mount table (kestrel_posix.c): one file system, Kestrel's,
 * at "/" (unless the named table file exists). */
#ifndef KESTREL_MNTENT_H
#define KESTREL_MNTENT_H
#include <stdio.h>
#ifdef __cplusplus
extern "C" {
#endif
#define MOUNTED "/etc/mtab"
#define _PATH_MOUNTED MOUNTED
#define _PATH_MNTTAB "/etc/fstab"
#define MNTTYPE_IGNORE "ignore"
#define MNTOPT_RO "ro"
#define MNTOPT_RW "rw"
struct mntent {
    char *mnt_fsname, *mnt_dir, *mnt_type, *mnt_opts;
    int mnt_freq, mnt_passno;
};
FILE *setmntent(const char *file, const char *mode);
int endmntent(FILE *f);
struct mntent *getmntent(FILE *f);
struct mntent *getmntent_r(FILE *f, struct mntent *m, char *buf, int len);
int addmntent(FILE *f, const struct mntent *m);
char *hasmntopt(const struct mntent *m, const char *opt);
#ifdef __cplusplus
}
#endif
#endif
