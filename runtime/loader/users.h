/* Users and the session (KST-165).
 *
 * /system/config/users, one user per line:
 *     NAME:ADMIN:ITERATIONS:SALT_HEX:HASH_HEX:FULL NAME
 * ADMIN is 1 for administrators. The password is never stored: HASH is
 * PBKDF2-HMAC-SHA256(password, salt, ITERATIONS); an empty HASH means no
 * password. The first time Kestrel starts the file is made with one
 * administrator, "user", without a password (signs in by itself).
 *
 * The session is who is signed in: their folder is ~ (/users/NAME). */
#ifndef KESTREL_LOADER_USERS_H
#define KESTREL_LOADER_USERS_H
#include <stdbool.h>
#include <stddef.h>

#define KU_NAME_MAX 32

typedef struct {
    char name[KU_NAME_MAX + 1];
    bool admin;
    bool has_password;
    char full[64];
} ku_user;

/* All users (at most max); the count, or -errno. */
int ku_list(ku_user *out, int max);
int ku_get(const char *name, ku_user *out);          /* 0 or -ENOENT */
bool ku_name_ok(const char *name);
/* 0 when the password is right (or the user has none and it is empty). */
int ku_check(const char *name, const char *password);
int ku_add(const char *name, const char *password, bool admin, const char *full);
int ku_remove(const char *name);                    /* never the last administrator */
int ku_set_password(const char *name, const char *password);
int ku_set_admin(const char *name, bool admin);     /* never the last administrator */
/* PBKDF2-HMAC-SHA256, the first 32 bytes (salt at most 60 bytes). */
void ku_pbkdf2(const char *password, const unsigned char *salt, size_t slen, int iter, unsigned char out[32]);
/* Makes the file (one administrator "user" without password) if missing. */
void ku_init(void);

/* ---- the session ---- */
/* Sign in: ~ becomes /users/NAME (made if missing). */
int ku_session_begin(const char *name);
void ku_session_end(void);
const char *ku_session_user(void);   /* "" when nobody is signed in */
bool ku_session_admin(void);
/* An administrator is signed in, or nobody is where nobody signs in (the
 * console, tests). Never at a login screen (KST-238). */
bool ku_may_administer(void);
/* The desktop asks who signs in (KST-238): until someone has, Kestrel is
 * locked -- nobody has any rights and no program starts but the login
 * screen (and the screen saver). Set once by the desktop; never undone. */
void ku_require_login(void);
bool ku_locked(void);
/* True when the desktop may sign in by itself: exactly one user, no password. */
bool ku_auto_login(char *name, size_t n);
#endif
