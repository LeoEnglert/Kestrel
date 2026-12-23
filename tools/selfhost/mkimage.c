/* mkimage (KST-175): fills a Kestrel disk image (ext4, made by mke2fs) from
 * folders, inside Kestrel. Built with e2fsprogs' library
 * (tools/debian/recipes/e2fsprogs.sh).
 *
 *   mkimage IMAGE DEST=SOURCE...
 *
 * Copies the folder SOURCE into the image at DEST (made when missing), all
 * that is in it. The first SOURCE that gives a path wins: later ones fill in
 * only what is not there yet -- so "/system/programs=~/build/programs" before
 * "/system/programs=/system/programs" puts your build over the system's.
 * Hard links stay one file (WebKit's three names). DEST=- makes the empty
 * folder DEST; a SOURCE that is a file becomes the file DEST; a SOURCE that
 * does not exist is left out (with a note). Programs for Linux (the runtime)
 * stay executable. Unlike mke2fs -d nothing is copied twice: no staging folder. */
#include "config.h"
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "ext2fs/ext2fs.h"
#include "create_inode.h"

static ext2_filsys fs;
static struct { dev_t dev; ino_t ino; ext2_ino_t to; } *g_links;
static int g_nlinks, g_caplinks;
static long g_files, g_skipped;
int no_copy_xattrs = 1; /* create_inode.c asks; mke2fs.c defines it there */

static void fail(const char *what, errcode_t e) {
    fprintf(stderr, "mkimage: %s: %s\n", what, error_message(e));
    exit(1);
}

/* the folder at path in the image, made when missing */
static ext2_ino_t dir_at(const char *path) {
    ext2_ino_t cur = EXT2_ROOT_INO;
    char buf[4096];
    snprintf(buf, sizeof buf, "%s", path);
    for (char *p = strtok(buf, "/"); p; p = strtok(NULL, "/")) {
        ext2_ino_t next;
        if (ext2fs_namei(fs, EXT2_ROOT_INO, cur, p, &next)) {
            errcode_t e = do_mkdir_internal(fs, cur, p, EXT2_ROOT_INO);
            if (e) fail(path, e);
            if ((e = ext2fs_namei(fs, EXT2_ROOT_INO, cur, p, &next))) fail(path, e);
        }
        cur = next;
    }
    return cur;
}

/* name in dir as another name of the file ino */
static void mk_link(ext2_ino_t dir, const char *name, ext2_ino_t ino) {
    errcode_t e = ext2fs_link(fs, dir, name, ino, EXT2_FT_REG_FILE);
    if (e == EXT2_ET_DIR_NO_SPACE) {
        if ((e = ext2fs_expand_dir(fs, dir))) fail(name, e);
        e = ext2fs_link(fs, dir, name, ino, EXT2_FT_REG_FILE);
    }
    if (e) fail(name, e);
    struct ext2_inode in;
    if ((e = ext2fs_read_inode(fs, ino, &in))) fail(name, e);
    in.i_links_count++;
    if ((e = ext2fs_write_inode(fs, ino, &in))) fail(name, e);
}

/* executable: what says so, and Linux programs (Kestrel's files may not keep the x bits) */
static unsigned file_mode(const char *path, const struct stat *st) {
    unsigned m = st->st_mode & 0777 ? st->st_mode & 0777 : 0644;
    FILE *f = fopen(path, "rb");
    char h[4] = "";
    if (f) {
        if (fread(h, 1, 4, f) == 4 && !memcmp(h, "\x7f" "ELF", 4)) m |= 0755;
        fclose(f);
    }
    return m;
}

static ext2_ino_t write_file(ext2_ino_t dir, const char *path, const char *name, const struct stat *st) {
    ext2_ino_t there;
    errcode_t e = do_write_internal(fs, dir, path, name, EXT2_ROOT_INO);
    if (e) fail(path, e);
    if ((e = ext2fs_namei(fs, EXT2_ROOT_INO, dir, name, &there))) fail(path, e);
    struct ext2_inode in;
    if (!ext2fs_read_inode(fs, there, &in)) {
        in.i_mode = LINUX_S_IFREG | file_mode(path, st);
        ext2fs_write_inode(fs, there, &in);
    }
    g_files++;
    return there;
}

static void copy_tree(ext2_ino_t dir, const char *src) {
    DIR *d = opendir(src);
    if (!d) { fprintf(stderr, "mkimage: %s: %s\n", src, strerror(errno)); exit(1); }
    struct dirent *de;
    while ((de = readdir(d))) {
        if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, "..")) continue;
        char path[4096];
        snprintf(path, sizeof path, "%s/%s", src, de->d_name);
        struct stat st;
        if (lstat(path, &st)) continue;
        ext2_ino_t there;
        bool exists = !ext2fs_namei(fs, EXT2_ROOT_INO, dir, de->d_name, &there);
        if (S_ISDIR(st.st_mode)) {
            if (!exists) {
                errcode_t e = do_mkdir_internal(fs, dir, de->d_name, EXT2_ROOT_INO);
                if (e) fail(path, e);
                if ((e = ext2fs_namei(fs, EXT2_ROOT_INO, dir, de->d_name, &there))) fail(path, e);
            }
            copy_tree(there, path);
            continue;
        }
        if (!S_ISREG(st.st_mode)) continue;
        if (exists) { g_skipped++; continue; } /* an earlier source gave it */
        int i = 0;
        if (st.st_nlink > 1)
            while (i < g_nlinks && (g_links[i].dev != st.st_dev || g_links[i].ino != st.st_ino)) i++;
        if (st.st_nlink > 1 && i < g_nlinks) { mk_link(dir, de->d_name, g_links[i].to); continue; }
        there = write_file(dir, path, de->d_name, &st);
        if (st.st_nlink > 1) {
            if (g_nlinks == g_caplinks) {
                g_caplinks = g_caplinks ? g_caplinks * 2 : 16;
                g_links = realloc(g_links, sizeof *g_links * (size_t)g_caplinks);
                if (!g_links) exit(1);
            }
            g_links[g_nlinks].dev = st.st_dev, g_links[g_nlinks].ino = st.st_ino, g_links[g_nlinks++].to = there;
        }
    }
    closedir(d);
}

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: mkimage IMAGE DEST=SOURCE... (DEST=- : an empty folder; the first source of a path wins)\n");
        return 2;
    }
    add_error_table(&et_ext2_error_table);
    errcode_t e = ext2fs_open(argv[1], EXT2_FLAG_RW | EXT2_FLAG_64BITS, 0, 0, unix_io_manager, &fs);
    if (e) fail(argv[1], e);
    if ((e = ext2fs_read_bitmaps(fs))) fail("bitmaps", e);
    for (int i = 2; i < argc; i++) {
        char *eq = strchr(argv[i], '=');
        if (!eq) { fprintf(stderr, "mkimage: %s: DEST=SOURCE\n", argv[i]); return 2; }
        *eq = 0;
        const char *src = eq + 1;
        struct stat st;
        if (!strcmp(src, "-")) { dir_at(argv[i]); continue; }
        if (stat(src, &st)) { printf("mkimage: %s: not there, left out\n", src); continue; }
        printf("mkimage: %s <- %s\n", argv[i], src);
        fflush(stdout);
        if (S_ISDIR(st.st_mode)) { copy_tree(dir_at(argv[i]), src); continue; }
        char parent[4096];
        snprintf(parent, sizeof parent, "%s", argv[i]);
        char *slash = strrchr(parent, '/');
        const char *name = slash ? slash + 1 : parent;
        if (slash) *slash = 0;
        ext2_ino_t dir = dir_at(parent), there;
        if (!ext2fs_namei(fs, EXT2_ROOT_INO, dir, name, &there)) { g_skipped++; continue; }
        write_file(dir, src, name, &st);
    }
    if ((e = ext2fs_close_free(&fs))) fail("closing the image", e);
    printf("mkimage: %ld files written, %ld left out (given before)\n", g_files, g_skipped);
    return 0;
}
