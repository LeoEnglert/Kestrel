/* File system layout: see paths.h and ADR-0014. */
#include "core/paths.h"

#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static char g_paths[KP_COUNT][PATH_MAX];
static bool g_init, g_os;

static void mkdirs(const char *path) {
    char buf[PATH_MAX];
    snprintf(buf, sizeof buf, "%s", path);
    for (char *p = buf + 1; *p; p++) {
        if (*p != '/') continue;
        *p = 0;
        mkdir(buf, 0755);
        *p = '/';
    }
    mkdir(buf, 0755);
}

static bool valid_user(const char *u) {
    if (!u || !*u || strlen(u) > 32 || u[0] == '.') return false;
    for (const char *p = u; *p; p++)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') || *p == '-' || *p == '_'))
            return false;
    return true;
}

static char g_root[PATH_MAX];

void k_paths_init(bool os) {
    g_init = true;
    g_os = os;
    char root[PATH_MAX];
    const char *env = getenv("KESTREL_ROOT");
    if (os) snprintf(root, sizeof root, "%s", "");
    else if (env && *env) snprintf(root, sizeof root, "%s", env);
    else {
        const char *home = getenv("HOME");
        snprintf(root, sizeof root, "%s/.kestrel/root", home && *home ? home : ".");
    }
    while (strlen(root) > 1 && root[strlen(root) - 1] == '/') root[strlen(root) - 1] = 0;
    snprintf(g_root, sizeof g_root, "%s", root);
    const char *user = getenv("KESTREL_USER");
    if (!valid_user(user)) user = "user";
    static const char *const rel[KP_COUNT] = {
        [KP_ROOT] = "", [KP_SYSTEM] = "/system", [KP_RUNTIME] = "/system/kestrel",
        [KP_SYSTEM_PROGRAMS] = "/system/programs", [KP_CONFIG] = "/system/config",
        [KP_PERMISSIONS] = "/system/config/permissions", [KP_LOGS] = "/system/logs",
        [KP_SDK] = "/system/sdk",
        [KP_PROGRAMS] = "/programs", [KP_USERS] = "/users",
    };
    for (int i = 0; i < KP_COUNT; i++) {
        int n;
        if (i == KP_HOME) n = snprintf(g_paths[i], PATH_MAX, "%s/users/%s", root, user);
        else if (i == KP_APPDATA) n = snprintf(g_paths[i], PATH_MAX, "%s/users/%s/appdata", root, user);
        else n = snprintf(g_paths[i], PATH_MAX, "%s%s", root, rel[i]);
        if (n < 0 || n >= PATH_MAX) { fprintf(stderr, "kestrel: root path too long: %s\n", root); exit(1); }
    }
    if (!g_paths[KP_ROOT][0]) snprintf(g_paths[KP_ROOT], PATH_MAX, "/");
    for (int i = KP_SYSTEM; i < KP_COUNT; i++)
        if (i != KP_RUNTIME) mkdirs(g_paths[i]);
    setenv("HOME", g_paths[KP_HOME], 1);
}

/* The signed-in user (KST-165): ~ is /users/NAME from now on. */
int k_paths_set_user(const char *user) {
    if (!g_init) k_paths_init(false);
    if (!valid_user(user)) return -EINVAL;
    if (strlen(g_root) + strlen(user) + 16 >= PATH_MAX) return -ENAMETOOLONG;
    int n1 = snprintf(g_paths[KP_HOME], PATH_MAX, "%s/users/%s", g_root, user);
    int n2 = snprintf(g_paths[KP_APPDATA], PATH_MAX, "%s/users/%s/appdata", g_root, user);
    if (n1 < 0 || n2 < 0) return -ENAMETOOLONG;
    mkdirs(g_paths[KP_HOME]);
    mkdirs(g_paths[KP_APPDATA]);
    setenv("HOME", g_paths[KP_HOME], 1);
    if (chdir(g_paths[KP_HOME]) < 0) return -errno;
    return 0;
}

const char *k_path(k_path_id id) {
    if (!g_init) k_paths_init(false);
    return id >= 0 && id < KP_COUNT ? g_paths[id] : g_paths[KP_ROOT];
}

void k_path_join(k_path_id id, const char *rel, char *out, usize n) {
    const char *base = k_path(id);
    while (*rel == '/') rel++;
    if (!strcmp(base, "/")) snprintf(out, n, "/%s", rel);
    else snprintf(out, n, "%s%s%s", base, *rel ? "/" : "", rel);
}

bool k_paths_os(void) { return k_path(KP_ROOT) && g_os; }

void k_path_to_host(const char *kpath, char *out, usize n) { k_path_join(KP_ROOT, kpath, out, n); }

bool k_path_from_host(const char *host, char *out, usize n) {
    const char *root = k_path(KP_ROOT);
    if (!strcmp(root, "/")) { snprintf(out, n, "%s", host); return host[0] == '/'; }
    usize rl = strlen(root);
    if (strncmp(host, root, rl) || (host[rl] && host[rl] != '/')) return false;
    snprintf(out, n, "%s", host[rl] ? host + rl : "/");
    return true;
}

bool k_path_normalize(const char *cwd, const char *path, char *out, usize n) {
    char buf[PATH_MAX * 2];
    if (path[0] == '/') snprintf(buf, sizeof buf, "%s", path);
    else if (snprintf(buf, sizeof buf, "%s/%s", cwd && *cwd ? cwd : "/", path) >= (int)sizeof buf) return false;
    if (n < 2) return false;
    usize len = 0;
    out[0] = 0;
    for (char *p = buf; *p;) {
        while (*p == '/') p++;
        char *s = p;
        while (*p && *p != '/') p++;
        usize cl = (usize)(p - s);
        if (!cl || (cl == 1 && s[0] == '.')) continue;
        if (cl == 2 && s[0] == '.' && s[1] == '.') {
            while (len && out[len - 1] != '/') len--;
            if (len) len--; /* drop the slash too */
            out[len] = 0;
            continue;
        }
        if (len + 1 + cl + 1 > n) return false;
        out[len++] = '/';
        memcpy(out + len, s, cl);
        len += cl;
        out[len] = 0;
    }
    if (!len) snprintf(out, n, "/");
    return true;
}
