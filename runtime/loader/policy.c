/* Per-program permissions (ADR-0006): the grants a program gets are stored by
 * the system, one file per program, in a directory no program can write.
 *
 *   policy dir   /system/config/permissions      (ADR-0014; $KESTREL_POLICY in tests)
 *   data dir     /users/NAME/appdata/PROGRAM     a program's own folder ("fs" grants)
 *
 * A policy belongs to a program name (installed programs), to one exact
 * program file ("sha256:HEX", the SHA-256 of the .kxe: any change to the
 * file loses the grants) or to a publisher ("key:ID", every program with a
 * valid RSA signature by that key, KST-46). Files: NAME, @sha256-HEX, @key-ID.
 *
 * Grant strings are validated before they are saved; a grant that would let
 * a program write the policy, the installed programs or the system is
 * refused in kld_grants_parse (kld_protected_path). */
#include "core/seclog.h"
#include "loader/loader.h"

#include "core/core.h"
#include "core/paths.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static char g_policy[PATH_MAX];
static char g_data[PATH_MAX];

const char *kld_policy_dir(void) {
    const char *env = getenv("KESTREL_POLICY");
    snprintf(g_policy, sizeof g_policy, "%s", env && *env ? env : k_path(KP_PERMISSIONS));
    return g_policy;
}

const char *kld_data_root(void) {
    snprintf(g_data, sizeof g_data, "%s", k_path(KP_APPDATA));
    return g_data;
}

static int mkdirs(const char *path) {
    char buf[PATH_MAX];
    snprintf(buf, sizeof buf, "%s", path);
    for (char *p = buf + 1; *p; p++) {
        if (*p != '/') continue;
        *p = 0;
        if (mkdir(buf, 0755) && errno != EEXIST) return -errno;
        *p = '/';
    }
    if (mkdir(buf, 0755) && errno != EEXIST) return -errno;
    return 0;
}

bool kld_program_name_ok(const char *name) {
    if (!name || !*name || strlen(name) > 64) return false;
    for (const char *p = name; *p; p++)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= 'A' && *p <= 'Z') || (*p >= '0' && *p <= '9') ||
              *p == '-' || *p == '_'))
            return false;
    return true;
}

int kld_data_dir_path(const char *prog, char *out, size_t n) {
    if (!kld_program_name_ok(prog)) return -EINVAL;
    if (snprintf(out, n, "%s/%s", kld_data_root(), prog) >= (int)n) return -ENAMETOOLONG;
    return 0;
}

int kld_data_dir(const char *prog, char *out, size_t n) {
    int rc = kld_data_dir_path(prog, out, n);
    return rc ? rc : mkdirs(out);
}

int kld_mkdirs(const char *host_path) { return mkdirs(host_path); }

static bool hex_n(const char *s, size_t n) {
    if (strlen(s) != n) return false;
    for (size_t i = 0; i < n; i++)
        if (!((s[i] >= '0' && s[i] <= '9') || (s[i] >= 'a' && s[i] <= 'f'))) return false;
    return true;
}

bool kld_policy_key_ok(const char *key) {
    if (!key) return false;
    if (!strncmp(key, "sha256:", 7)) return hex_n(key + 7, 64);
    if (!strncmp(key, "key:", 4)) return hex_n(key + 4, 16);
    return kld_program_name_ok(key);
}

static void policy_file(const char *prog, char *out, size_t n) {
    const char *colon = strchr(prog, ':');
    int r = colon ? snprintf(out, n, "%s/@%.*s-%s", kld_policy_dir(), (int)(colon - prog), prog, colon + 1)
                  : snprintf(out, n, "%s/%s", kld_policy_dir(), prog);
    if (r >= (int)n) out[0] = 0;
}

bool kld_policy_key_from_file(const char *file, char *key, size_t n) {
    if (file[0] == '@') {
        const char *dash = strchr(file, '-');
        if (!dash) return false;
        snprintf(key, n, "%.*s:%s", (int)(dash - file - 1), file + 1, dash + 1);
    } else snprintf(key, n, "%s", file);
    return kld_policy_key_ok(key);
}

bool kld_policy_get(const char *prog, char *grants, size_t n) {
    if (!kld_policy_key_ok(prog) || n == 0) return false;
    char path[PATH_MAX];
    policy_file(prog, path, sizeof path);
    FILE *f = fopen(path, "r");
    if (!f) return false;
    size_t got = fread(grants, 1, n - 1, f);
    fclose(f);
    grants[got] = 0;
    while (got && (grants[got - 1] == '\n' || grants[got - 1] == ' ')) grants[--got] = 0;
    return true;
}

/* Shipped permissions of the programs in /system/programs (ADR-0006,
 * ADR-0015). "~" is the user's folder. */
static const struct { const char *prog, *grants; } DEFAULTS[] = {
    {"shell", "log time fs:read:/ fs:write:~ spawn"},
    {"ls", "time fs:read:/"},
    {"cat", "fs:read:/"},
    {"mkdir", "fs:read:/ fs:write:~"},
    {"rm", "fs:read:/ fs:write:~"},
    {"mv", "fs:read:/ fs:write:~"},
    {"cp", "fs:read:/ fs:write:~"},
    {"rmdir", "fs:read:/ fs:write:~"},
    {"touch", "fs:read:/ fs:write:~"},
    {"head", "fs:read:/"},
    {"tail", "fs:read:/"},
    {"wc", "fs:read:/"},
    {"grep", "fs:read:/"},
    {"find", "fs:read:/"},
    {"sort", "fs:read:/"},
    {"uniq", "fs:read:/"},
    {"du", "fs:read:/"},
    {"df", "fs:read:/"},
    {"tree", "fs:read:/"},
    {"which", "fs:read:/"},
    {"date", "time"},
    {"sleep", "time"},
    {"install", "log fs:read:/ install policy"},
    {"sysupdate", "fs:read:/ install"},   /* your build as the system's (KST-174) */
    {"mke2fs", "fs:read:/ fs:write:~"},      /* make image: a disk image of your build (KST-175) */
    {"mkimage", "fs:read:/ fs:write:~"},
    {"uninstall", "fs:read:/ install policy"},
    {"ps", "procs"},
    {"kill", "procs"},
    {"allow", "policy fs:read:/"},
    {"net", "net"},
    {"log", "syslog"},
    {"notes", "log time fs:read:/ fs:write:~ ui"},
    {"ide", "log time fs:read:/ fs:write:~ ui spawn"},
    {"welcome", "fs:write:~ ui spawn"},
    {"scrnsave", "time ui"},
    {"cube", "time fs:read:/ ui"}, /* the GPU demo (KST-231): its window, the GPU through it */
    {"k3d-demo", "time fs:read:/ ui"}, /* k3d's demo (KST-233) */
    {"run", "fs:read:/ fs:write:~ ui spawn"},       /* Start > Run...: its history in its data folder */
    {"help", "ui"},
    {"calc", "ui"},                                  /* Calculator (KST-167) */
    {"imageview", "fs:read:/ ui"},                   /* Image Viewer (KST-167) */
    {"paint", "fs:read:/ fs:write:~ ui"},            /* Paint (KST-167) */
    {"eventvwr", "ui syslog policy fs:read:/system/programs fs:read:/programs"}, /* Event Viewer (KST-73): the security log, permissions */
    {"feedback", "ui syslog fs:read:~ fs:write:~ fs:read:/system/logs"}, /* Feedback (KST-49): screenshot, outbox, logs */
    {"taskmgr", "time ui procs"}, /* Task Manager: the programs, their load, End Process */
    {"search", "time fs:read:/ ui spawn"}, /* its "show at startup" in ~/appdata/welcome */
    {"login", "ui session"},  /* the only program that signs users in */
    {"users", "users"},
    {"passwd", "users"},
    {"settings", "time fs:read:/ fs:write:~ ui spawn settings users policy net install"},
    {"desktop", "time fs:read:/ fs:write:~ ui spawn"}, /* the desktop and its icons */
    {"explorer", "log time fs:read:/ fs:write:~ ui spawn"},
    {"terminal", "ui spawn"}, /* the shell window: it only starts the shell */
    {"sqlite3", "log time fs:read:/ fs:write:~"},
    {"wasitest", "time fs:read:/ fs:write:~ spawn"},
    {"curl", "log time fs:read:/ fs:write:~ net"},
    {"kbench", "time"}, /* make bench (KST-60): the clock */
    {"cc", "log time fs:read:/ fs:write:~ spawn"},
    {"wcc", "time fs:read:/ fs:write:~"},
    /* kestrel-cc's steps (KST-173): they read the sources and the SDK, write next to them */
    {"cc1", "time fs:read:/ fs:write:~"},
    {"cc1plus", "time fs:read:/ fs:write:~"},
    {"krewrite", "fs:read:/ fs:write:~"},
    {"as", "time fs:read:/ fs:write:~"},
    {"ld", "time fs:read:/ fs:write:~"},
    {"kxepack", "time fs:read:/ fs:write:~"},
    {"kverify", "fs:read:/"},
    {"make", "time fs:read:/ fs:write:~ spawn"}, /* KST-172: runs the recipes' programs, each with its own permissions */
    {"isolate", "time fs:read:/ fs:write:~"},
    {"sign", "log time fs:read:/ fs:write:~"}, /* its key: ~/appdata/sign, private to it */
    /* rebuilt from Debian (KST-197) */
    {"bc", "time fs:read:/"},
    {"dc", "time fs:read:/"},
    {"lua", "time fs:read:/ fs:write:~"},
    {"luac", "time fs:read:/ fs:write:~"},
    {"glibcheck", "time fs:read:/ fs:write:~"},
    {"netcheck", "time fs:read:/ net"},
    /* the web browser on WPE WebKit (KST-199, KST-200): the window program
     * starts the engine's two helpers; only the network helper reaches the
     * network, the web helper (the page's code) gets files to read and
     * nothing else */
    {"browser", "time fs:read:/ fs:write:~ ui spawn"},
    {"WPEWebProcess", "time fs:read:/"},
    {"WPENetworkProcess", "time fs:read:/ fs:write:~ net"},
    {"jsc", "time fs:read:/"},
};

const char *kld_policy_default(const char *prog) {
    for (size_t i = 0; i < sizeof DEFAULTS / sizeof DEFAULTS[0]; i++)
        if (!strcmp(DEFAULTS[i].prog, prog)) return DEFAULTS[i].grants;
    return NULL;
}

void kld_policy_effective(const char *prog, char *grants, size_t n) {
    if (kld_policy_get(prog, grants, n)) return;
    const char *def = kld_policy_default(prog);
    snprintf(grants, n, "%s", def ? def : "log,time");
}

int kld_policy_set(const char *prog, const char *grants, char *err, size_t errsize) {
    if (!kld_policy_key_ok(prog)) {
        snprintf(err, errsize, "bad program name '%s'", prog ? prog : "");
        return -EINVAL;
    }
    char data[PATH_MAX];
    int rc = strchr(prog, ':') ? 0 : kld_data_dir(prog, data, sizeof data); /* hash / publisher: no data folder */
    if (rc) {
        snprintf(err, errsize, "data folder: %s", strerror(-rc));
        return rc;
    }
    kld_grants g;
    rc = kld_grants_parse(&g, grants, strchr(prog, ':') ? NULL : data, err, errsize);
    if (rc) return rc;
    kld_grants_free(&g);
    if ((rc = mkdirs(kld_policy_dir()))) {
        snprintf(err, errsize, "policy folder: %s", strerror(-rc));
        return rc;
    }
    char path[PATH_MAX], tmp[PATH_MAX + 8];
    policy_file(prog, path, sizeof path);
    snprintf(tmp, sizeof tmp, "%s.new", path);
    FILE *f = fopen(tmp, "w");
    bool ok = f && fprintf(f, "%s\n", grants) >= 0;
    if (f && fclose(f)) ok = false;
    if (!ok || rename(tmp, path)) {
        unlink(tmp);
        snprintf(err, errsize, "cannot save: %s", strerror(errno));
        return -EIO;
    }
    k_seclog(K_SEC_INFO, "Policy", prog, "permissions set to: %s", *grants ? grants : "(none)");
    return 0;
}

int kld_policy_clear(const char *prog) {
    if (!kld_policy_key_ok(prog)) return -EINVAL;
    char path[PATH_MAX];
    policy_file(prog, path, sizeof path);
    if (unlink(path)) return errno == ENOENT ? 0 : -errno; /* nothing was saved */
    k_seclog(K_SEC_INFO, "Policy", prog, "permissions back to the default");
    return 0;
}

/* True when a program allowed to write `root` could change what programs
 * may do: the policy, the installed programs, the system files. */
bool kld_protected_path(const char *root) {
    const char *prot[4];
    prot[0] = kld_policy_dir();
    prot[1] = k_path(KP_SYSTEM);
    prot[2] = k_path(KP_PROGRAMS);
    prot[3] = getenv("KESTREL_APPS"); /* tests / alternative installs */
    size_t rl = strlen(root);
    for (int i = 0; i < 4; i++) {
        if (!prot[i]) continue;
        char real[PATH_MAX];
        const char *p = realpath(prot[i], real) ? real : prot[i];
        /* root contains p (p == root or p below root) */
        if (!strncmp(p, root, rl) && (rl == 1 || p[rl] == 0 || p[rl] == '/')) return true;
        /* or root lies inside p (writing into /system/... is refused too) */
        size_t pl = strlen(p);
        if (pl < rl && !strncmp(p, root, pl) && (pl == 1 || root[pl] == '/')) return true;
    }
    return false;
}

/* ---- grants of an image (KST-46) --------------------------------------------- */
#include "verifier/cache.h"
#include "verifier/kxe.h"

void kld_image_hash(const uint8_t *img, size_t n, char hex[65]) {
    uint8_t d[32];
    kv_sha256_digest(img, n, d);
    static const char H[] = "0123456789abcdef";
    for (int i = 0; i < 32; i++) hex[2 * i] = H[d[i] >> 4], hex[2 * i + 1] = H[d[i] & 15];
    hex[64] = 0;
}

int kld_policy_grants(const char *name, bool installed, const char *hex, const char *signer, char *grants, size_t gn) {
    if (installed) {
        if (kld_policy_get(name, grants, gn)) return 0;
        const char *def = kld_policy_default(name);
        if (def) { snprintf(grants, gn, "%s", def); return 0; }
    }
    char key[80];
    if (hex && hex[0]) {
        snprintf(key, sizeof key, "sha256:%s", hex);
        if (kld_policy_get(key, grants, gn)) return 0;
    }
    if (signer[0]) {
        snprintf(key, sizeof key, "key:%s", signer);
        if (kld_policy_get(key, grants, gn)) return 0;
    }
    snprintf(grants, gn, "log,time");
    return 0;
}

int kld_policy_for_image(const uint8_t *img, size_t n, const char *name, bool installed, char *grants, size_t gn,
                         char signer[17], char *err, size_t errsize) {
    signer[0] = 0;
    kv_kxe k;
    if (kv_kxe_parse(img, n, &k).err == KV_KXE_OK) {
        int p = kv_kxe_publisher(&k, signer);
        if (p < 0) {
            snprintf(err, errsize, "the signature does not match: the program was changed after it was signed");
            return -EPERM;
        }
    } /* a broken image is refused by the loader with a precise message */
    if (installed) {
        if (kld_policy_get(name, grants, gn)) return 0;
        const char *def = kld_policy_default(name);
        if (def) { snprintf(grants, gn, "%s", def); return 0; }
    }
    char key[80], hex[65];
    kld_image_hash(img, n, hex);
    snprintf(key, sizeof key, "sha256:%s", hex);
    if (kld_policy_get(key, grants, gn)) return 0;
    if (signer[0]) {
        snprintf(key, sizeof key, "key:%s", signer);
        if (kld_policy_get(key, grants, gn)) return 0;
    }
    snprintf(grants, gn, "log,time");
    return 0;
}
