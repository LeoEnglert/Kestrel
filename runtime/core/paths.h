/* The Kestrel file system layout (ADR-0014). Every path the runtime uses
 * comes from here. As the OS (PID 1) the tree starts at "/"; hosted on
 * Linux it starts at $KESTREL_ROOT (default ~/.kestrel/root). */
#ifndef KESTREL_CORE_PATHS_H
#define KESTREL_CORE_PATHS_H

#include "core/core.h"

typedef enum {
    KP_ROOT,            /* "/" or the hosted root */
    KP_SYSTEM,          /* /system */
    KP_RUNTIME,         /* /system/kestrel */
    KP_SYSTEM_PROGRAMS, /* /system/programs */
    KP_CONFIG,          /* /system/config */
    KP_PERMISSIONS,     /* /system/config/permissions */
    KP_LOGS,            /* /system/logs */
    KP_SDK,             /* /system/sdk: headers, libraries, examples for cc */
    KP_PROGRAMS,        /* /programs */
    KP_USERS,           /* /users */
    KP_HOME,            /* /users/NAME */
    KP_APPDATA,         /* /users/NAME/appdata */
    KP_COUNT
} k_path_id;

/* Decide the root at start-up, before threads (tests call it again after
 * changing $KESTREL_ROOT). `os` = Kestrel is the operating system (PID 1).
 * Creates the directories and sets $HOME to the user's folder. */
void k_paths_init(bool os);
/* Switch ~ to /users/USER (made if missing) and go there. 0 or -errno. */
int k_paths_set_user(const char *user);
/* Absolute host path (stable pointer). Initialises hosted mode on first use. */
const char *k_path(k_path_id id);
/* Path of `rel` inside the Kestrel tree ("/users/x" -> host path), into out. */
void k_path_join(k_path_id id, const char *rel, char *out, usize n);
/* Kestrel path -> host path (hosted: below the root). */
void k_path_to_host(const char *kpath, char *out, usize n);
/* Host path -> Kestrel path; false when it lies outside the Kestrel tree. */
bool k_path_from_host(const char *host, char *out, usize n);
/* Lexical normalisation of `path` (relative to the Kestrel path `cwd`):
 * absolute, no "." / ".." / empty components ("/" for the root; ".." at the
 * root stays there). False when the result does not fit. */
bool k_path_normalize(const char *cwd, const char *path, char *out, usize n);
/* True if Kestrel is the OS (paths start at "/"). */
bool k_paths_os(void);

#endif
