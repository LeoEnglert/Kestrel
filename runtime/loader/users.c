/* Users and the session (KST-165): see users.h. */
#include "loader/users.h"
#include "core/core.h"
#include "core/paths.h"
#include "verifier/cache.h"
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <unistd.h>

#define KU_ITER 20000
#define KU_MAX 64

typedef struct {
    ku_user u;
    int iter;
    char salt[33], hash[65];
} ku_rec;

static char g_session[KU_NAME_MAX + 1];
static bool g_session_admin;

static void users_file(char *out, size_t n) { snprintf(out, n, "%s/users", k_path(KP_CONFIG)); }

bool ku_name_ok(const char *u) {
    if (!u || !*u || strlen(u) > KU_NAME_MAX || u[0] == '-') return false;
    for (const char *p = u; *p; p++)
        if (!((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '-' || *p == '_')) return false;
    return strcmp(u, "appdata") != 0;
}

/* ---- PBKDF2-HMAC-SHA256 ---- */
static void hmac(const uint8_t *key, size_t klen, const uint8_t *msg, size_t mlen, uint8_t out[32]) {
    uint8_t k[64] = {0}, ip[64], op[64], inner[32];
    if (klen > 64) kv_sha256_digest(key, klen, k);
    else memcpy(k, key, klen);
    for (int i = 0; i < 64; i++) ip[i] = k[i] ^ 0x36, op[i] = k[i] ^ 0x5c;
    kv_sha256 s;
    kv_sha256_init(&s);
    kv_sha256_update(&s, ip, 64);
    kv_sha256_update(&s, msg, mlen);
    kv_sha256_final(&s, inner);
    kv_sha256_init(&s);
    kv_sha256_update(&s, op, 64);
    kv_sha256_update(&s, inner, 32);
    kv_sha256_final(&s, out);
}

void ku_pbkdf2(const char *pw, const uint8_t *salt, size_t slen, int iter, uint8_t out[32]) {
    uint8_t msg[64], u[32];
    memcpy(msg, salt, slen);
    memcpy(msg + slen, "\0\0\0\1", 4); /* block 1: 32 bytes are all we need */
    hmac((const uint8_t *)pw, strlen(pw), msg, slen + 4, u);
    memcpy(out, u, 32);
    for (int i = 1; i < iter; i++) {
        hmac((const uint8_t *)pw, strlen(pw), u, 32, u);
        for (int j = 0; j < 32; j++) out[j] ^= u[j];
    }
}

static void hex(const uint8_t *b, size_t n, char *out) {
    for (size_t i = 0; i < n; i++) sprintf(out + 2 * i, "%02x", b[i]);
    out[2 * n] = 0;
}

static size_t unhex(const char *s, uint8_t *out, size_t max) {
    size_t n = 0;
    for (; s[0] && s[1] && n < max; s += 2) {
        unsigned v;
        if (sscanf(s, "%2x", &v) != 1) break;
        out[n++] = (uint8_t)v;
    }
    return n;
}

/* ---- the file ---- */
static int load(ku_rec *r, int max) {
    char path[PATH_MAX];
    users_file(path, sizeof path);
    FILE *f = fopen(path, "r");
    if (!f) return -errno;
    char line[512];
    int n = 0;
    while (n < max && fgets(line, sizeof line, f)) {
        line[strcspn(line, "\r\n")] = 0;
        if (!line[0] || line[0] == '#') continue;
        char *field[6] = {0};
        char *p = line;
        for (int i = 0; i < 6 && p; i++) {
            field[i] = p;
            p = i < 5 ? strchr(p, ':') : NULL;
            if (p) *p++ = 0;
        }
        if (!field[4] || !ku_name_ok(field[0])) continue;
        ku_rec *x = &r[n];
        memset(x, 0, sizeof *x);
        snprintf(x->u.name, sizeof x->u.name, "%s", field[0]);
        x->u.admin = field[1][0] == '1';
        x->iter = atoi(field[2]);
        snprintf(x->salt, sizeof x->salt, "%s", field[3]);
        snprintf(x->hash, sizeof x->hash, "%s", field[4]);
        x->u.has_password = x->hash[0] != 0;
        snprintf(x->u.full, sizeof x->u.full, "%s", field[5] ? field[5] : "");
        n++;
    }
    fclose(f);
    return n;
}

static int save(const ku_rec *r, int n) {
    char path[PATH_MAX], tmp[PATH_MAX + 8];
    users_file(path, sizeof path);
    snprintf(tmp, sizeof tmp, "%s.new", path);
    FILE *f = fopen(tmp, "w");
    if (!f) return -errno;
    fchmod(fileno(f), 0600);
    fprintf(f, "# Kestrel users: NAME:ADMIN:ITERATIONS:SALT:PBKDF2-SHA256:FULL NAME (KST-165)\n");
    for (int i = 0; i < n; i++)
        fprintf(f, "%s:%d:%d:%s:%s:%s\n", r[i].u.name, r[i].u.admin, r[i].iter, r[i].salt, r[i].hash, r[i].u.full);
    bool ok = fflush(f) == 0 && fsync(fileno(f)) == 0;
    ok &= fclose(f) == 0;
    if (!ok || rename(tmp, path)) { unlink(tmp); return -EIO; }
    return 0;
}

static int find(const ku_rec *r, int n, const char *name) {
    for (int i = 0; i < n; i++)
        if (!strcmp(r[i].u.name, name)) return i;
    return -1;
}

static void set_pw(ku_rec *x, const char *pw) {
    if (!pw || !*pw) { x->iter = 0; x->salt[0] = x->hash[0] = 0; x->u.has_password = false; return; }
    uint8_t salt[16], h[32];
    if (getrandom(salt, sizeof salt, 0) != (ssize_t)sizeof salt)
        for (size_t i = 0; i < sizeof salt; i++) salt[i] = (uint8_t)(k_now_ns() >> (i % 8 * 8)) ^ (uint8_t)rand();
    x->iter = KU_ITER;
    hex(salt, sizeof salt, x->salt);
    ku_pbkdf2(pw, salt, sizeof salt, x->iter, h);
    hex(h, 32, x->hash);
    x->u.has_password = true;
}

void ku_init(void) {
    ku_rec r[1];
    if (load(r, 1) >= 0) return;
    ku_rec u = {0};
    snprintf(u.u.name, sizeof u.u.name, "user");
    u.u.admin = true;
    set_pw(&u, "");
    save(&u, 1);
    K_INFO("users", "made the first user: 'user', an administrator without a password");
}

int ku_list(ku_user *out, int max) {
    ku_rec r[KU_MAX];
    int n = load(r, KU_MAX);
    if (n < 0) return n;
    for (int i = 0; i < n && i < max; i++) out[i] = r[i].u;
    return n < max ? n : max;
}

int ku_get(const char *name, ku_user *out) {
    ku_rec r[KU_MAX];
    int n = load(r, KU_MAX), i = n < 0 ? -1 : find(r, n, name);
    if (i < 0) return -ENOENT;
    *out = r[i].u;
    return 0;
}

int ku_check(const char *name, const char *pw) {
    ku_rec r[KU_MAX];
    int n = load(r, KU_MAX), i = n < 0 ? -1 : find(r, n, name);
    if (i < 0) { ku_pbkdf2(pw, (const uint8_t *)"x", 1, KU_ITER, (uint8_t[32]){0}); return -EACCES; } /* same time */
    if (!r[i].hash[0]) return *pw ? -EACCES : 0;
    uint8_t salt[16], h[32], want[32];
    size_t sl = unhex(r[i].salt, salt, sizeof salt);
    if (unhex(r[i].hash, want, sizeof want) != 32 || r[i].iter < 1) return -EACCES;
    ku_pbkdf2(pw, salt, sl, r[i].iter, h);
    uint8_t diff = 0;
    for (int j = 0; j < 32; j++) diff |= h[j] ^ want[j];
    return diff ? -EACCES : 0;
}

static int admins(const ku_rec *r, int n) {
    int a = 0;
    for (int i = 0; i < n; i++) a += r[i].u.admin;
    return a;
}

int ku_add(const char *name, const char *pw, bool admin, const char *full) {
    if (!ku_name_ok(name)) return -EINVAL;
    ku_rec r[KU_MAX];
    int n = load(r, KU_MAX);
    if (n < 0) n = 0;
    if (find(r, n, name) >= 0) return -EEXIST;
    if (n == KU_MAX) return -ENOSPC;
    ku_rec *x = &r[n++];
    memset(x, 0, sizeof *x);
    snprintf(x->u.name, sizeof x->u.name, "%s", name);
    x->u.admin = admin;
    snprintf(x->u.full, sizeof x->u.full, "%s", full ? full : "");
    for (char *c = x->u.full; *c; c++) if (*c == ':' || *c == '\n') *c = ' ';
    set_pw(x, pw);
    int rc = save(r, n);
    if (rc) return rc;
    char home[PATH_MAX];
    snprintf(home, sizeof home, "%s/%s", k_path(KP_USERS), name);
    mkdir(home, 0755);
    K_INFO("users", "added %s%s", name, admin ? " (administrator)" : "");
    return 0;
}

int ku_remove(const char *name) {
    ku_rec r[KU_MAX];
    int n = load(r, KU_MAX), i = n < 0 ? -1 : find(r, n, name);
    if (i < 0) return -ENOENT;
    if (r[i].u.admin && admins(r, n) == 1) return -EBUSY;
    if (!strcmp(name, g_session)) return -EBUSY;
    memmove(r + i, r + i + 1, sizeof *r * (size_t)(n - i - 1));
    K_INFO("users", "removed %s (the folder /users/%s stays)", name, name);
    return save(r, n - 1);
}

int ku_set_password(const char *name, const char *pw) {
    ku_rec r[KU_MAX];
    int n = load(r, KU_MAX), i = n < 0 ? -1 : find(r, n, name);
    if (i < 0) return -ENOENT;
    set_pw(&r[i], pw);
    return save(r, n);
}

int ku_set_admin(const char *name, bool admin) {
    ku_rec r[KU_MAX];
    int n = load(r, KU_MAX), i = n < 0 ? -1 : find(r, n, name);
    if (i < 0) return -ENOENT;
    if (r[i].u.admin && !admin && admins(r, n) == 1) return -EBUSY;
    r[i].u.admin = admin;
    int rc = save(r, n);
    if (!rc && !strcmp(name, g_session)) g_session_admin = admin;
    return rc;
}

/* ---- the session ---- */
int ku_session_begin(const char *name) {
    ku_user u;
    if (ku_get(name, &u)) return -ENOENT;
    int rc = k_paths_set_user(name);
    if (rc) return rc;
    snprintf(g_session, sizeof g_session, "%s", name);
    g_session_admin = u.admin;
    K_INFO("users", "%s signed in%s", name, u.admin ? " (administrator)" : "");
    return 0;
}

void ku_session_end(void) {
    if (g_session[0]) K_INFO("users", "%s signed out", g_session);
    g_session[0] = 0;
    g_session_admin = false;
}

const char *ku_session_user(void) { return g_session; }
bool ku_session_admin(void) { return g_session_admin; }
static bool g_require_login;
void ku_require_login(void) { g_require_login = true; }
bool ku_locked(void) { return g_require_login && !g_session[0]; }
bool ku_may_administer(void) { return g_session[0] ? g_session_admin : !g_require_login; }

bool ku_auto_login(char *name, size_t n) {
    /* Users and Passwords: "users must enter a user name and password" off
     * -> /system/config/autologin names who signs in by itself */
    char path[PATH_MAX], who[64] = "";
    snprintf(path, sizeof path, "%s/autologin", k_path(KP_CONFIG));
    FILE *f = fopen(path, "r");
    if (f) {
        if (fgets(who, sizeof who, f)) who[strcspn(who, "\r\n")] = 0;
        fclose(f);
        ku_user u;
        if (*who && ku_get(who, &u) == 0) { snprintf(name, n, "%s", who); return true; }
    }
    ku_rec r[2];
    int c = load(r, 2);
    if (c != 1 || r[0].hash[0]) return false;
    snprintf(name, n, "%s", r[0].u.name);
    return true;
}
