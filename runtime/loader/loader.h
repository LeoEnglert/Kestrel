/* Kestrel loader: load, verify, map and run .kxe images as domains
 * (KST-24, KST-101, KST-25, KST-26, KST-43, KST-96).
 *
 * The loader is the trusted runtime side of the Isolation ABI
 * (docs/spec/isolation-abi.md, docs/spec/kxe-format.md). For one image it
 *
 *   1. parses the container (verifier/kxe.c) and verifies the code with the
 *      verify-once cache (kv_verify_cached, ADR-0011); nothing is mapped before
 *      the verifier accepted the image;
 *   2. reserves a 4 GiB window at a 4 GiB-aligned base inside one big
 *      PROT_NONE reservation made once per process (guards are never mapped),
 *      and maps the slot table (read-only, offset 0), the code (R+X), rodata
 *      (R), data/bss (RW), the heap and the task stacks at the window offsets
 *      the image declares;
 *   3. fills every slot of the slot table with a trampoline (trampoline.S):
 *      slot 0 RETURN, slot 1 TRAP, slots 16+i the image's imports, linked
 *      only when the import's capability is granted (ADR-0006; an ungranted
 *      import returns -EACCES, an unknown optional one -ENOSYS, an unused slot
 *      kills the domain);
 *   4. starts the program's entry export as a scheduler task on a stack inside
 *      the window (r14 = TCB, r15 = base) and returns when the program returns
 *      through bundle 0 (exit code = rax) or is killed by a fault.
 *
 * Fault containment (KST-25, KST-106): a fault in domain code (guard page,
 * ud2, division, int3, bad slot) is taken by the scheduler's fault handler
 * and kills only that domain; its tasks end, its window and files are
 * released, and everything else keeps running.
 *
 * Runtime API v1 (docs/spec/runtime-api.md): kestrel.krt.{krt_log, krt_yield,
 * krt_now_ms, krt_sleep_ms}, kestrel.mem.grow, kestrel.fs.{open, read, write,
 * close}, kestrel.thread.set_tp.
 *
 * Threading: all functions run on the scheduler's worker thread (before
 * sched_run or from a task), like the scheduler itself. Error convention:
 * 0 / -errno.
 */
#ifndef KESTREL_LOADER_H
#define KESTREL_LOADER_H

#include "sched/sched.h"

#include <stdbool.h>
#include <sys/stat.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct kld_domain kld_domain;
typedef struct kld_stream kld_stream;
typedef struct kld_grants kld_grants;

/* ---- capabilities (ADR-0006) -------------------------------------------- *
 * A grant set is a comma-, space- or newline-separated list:
 *   log              krt_log
 *   time             krt_now_ms, krt_sleep_ms
 *   fs:read[:DIR]    kestrel.fs, read-only, rooted at DIR (own data dir if
 *                    omitted)
 *   fs:write[:DIR]   kestrel.fs, read + write, rooted at DIR
 * Multiple fs grants add roots; a path is reachable iff it resolves under one
 * of them (per-domain chroot). Nothing else is granted: krt_yield,
 * kestrel.mem.grow and kestrel.thread.set_tp need no capability (a domain can
 * only schedule itself, grow its own reserved heap, set its own thread
 * pointer). */
enum {
    KLD_CAP_LOG      = 1u << 0,
    KLD_CAP_TIME     = 1u << 1,
    KLD_CAP_FS_READ  = 1u << 2,
    KLD_CAP_FS_WRITE = 1u << 3,
    KLD_CAP_SPAWN    = 1u << 4,   /* "spawn": start programs (with their own permissions) */
    KLD_CAP_PROCS    = 1u << 5,   /* "procs": list and end any program */
    KLD_CAP_POLICY   = 1u << 6,   /* "policy": read and change permissions */
    KLD_CAP_NET      = 1u << 7,   /* "net": network */
    KLD_CAP_SYSLOG   = 1u << 8,   /* "syslog": read the system log */
    KLD_CAP_UI       = 1u << 9,   /* "ui": windows */
    KLD_CAP_INSTALL  = 1u << 10,  /* "install": add and remove programs in /programs */
    KLD_CAP_USERS    = 1u << 11,  /* "users": manage users (an administrator must be signed in) */
    KLD_CAP_SESSION  = 1u << 12,  /* "session": sign users in (the login program) */
    KLD_CAP_SETTINGS = 1u << 13,  /* "settings": keyboard, time zone (an administrator must be signed in) */
};
#define KLD_MAX_ROOTS 8
#define KLD_EXIT_KILLED 130 /* exit code of a program ended by kill / Ctrl+C */

typedef struct kld_grants {
    uint32_t caps;                            /* KLD_CAP_* bits */
    struct { char *path; char *kpath; bool write; } roots[KLD_MAX_ROOTS]; /* host / Kestrel path */
    uint32_t nroots;
} kld_grants;

/* Parse a grant string ("" = nothing granted). 0, or -EINVAL with a message.
 * Free with kld_grants_free. */
int kld_grants_parse(kld_grants *g, const char *spec, const char *data_dir, char *err, size_t errsize);

/* ---- per-program permissions (policy.c) ----------------------------------- */
const char *kld_policy_dir(void);         /* where the system keeps them */
const char *kld_data_root(void);          /* ~/.kestrel/data */
bool kld_program_name_ok(const char *name); /* [A-Za-z0-9_-]{1,64} */
/* A program's own data folder (created); 0 or -errno. */
int kld_data_dir(const char *prog, char *out, size_t n);
/* Called (on the login program's task) when a user signed in (KST-165). */
void kld_on_login(void (*fn)(const char *user));
/* Settings (KST-166): the desktop tells the runtime how to apply them. */
typedef struct {
    const char *(*keyboard)(void);              /* the layout now */
    bool (*set_keyboard)(const char *layout);
    void (*screen)(int *w, int *h);
    void (*repaint_all)(void);                   /* after a new colour scheme */
    void (*display)(int *screen_w, int *screen_h, int *scale); /* the screen and the scale in use */
    void (*restart)(void);                       /* Kestrel starts again (a new scale) */
} kld_settings_hooks;
typedef struct {
    char saver[32];      /* the screen saver ("" none) */
    int saver_wait_min;  /* after this many idle minutes */
    int monitor_off_min; /* Power Options: the screen off after this many idle minutes (0 never, KST-236) */
    int monitor_off_bat_min; /* the same on batteries */
    bool clock12;        /* the taskbar clock: 1:05 PM */
} kld_session_prefs;
extern kld_session_prefs kld_prefs;
void kld_user_prefs_apply(void);   /* the signed-in user's scheme, mouse, keyboard */
void kld_user_prefs_reset(void);   /* back to the standard ones (log off) */
void kld_system_prefs_apply(void); /* computer name (at start) */
void kld_set_settings_hooks(const kld_settings_hooks *h);
void kld_settings_init(void);                    /* registers kestrel.sys info, set_keyboard, ... */
const char *kld_keyboard_saved(char *buf, size_t n); /* /system/config/keyboard or NULL */
int kld_data_dir_path(const char *prog, char *out, size_t n); /* the same, without making it */
int kld_mkdirs(const char *host_path);
/* Saved grants of a program; false when none are saved (use the default). */
bool kld_policy_get(const char *prog, char *grants, size_t n);
/* The permissions Kestrel ships for its own programs (NULL: none). */
const char *kld_policy_default(const char *prog);
/* Saved permissions, else the shipped default, else "log,time". */
void kld_policy_effective(const char *prog, char *grants, size_t n);
/* Validate and save grants for a program; 0 or -errno with a message. */
int kld_policy_set(const char *prog, const char *grants, char *err, size_t errsize);
int kld_policy_clear(const char *prog);
/* Policy keys: a program name, "sha256:HEX" (one exact file) or "key:ID" (a
 * publisher, KST-46); get/set/clear accept all three. */
bool kld_policy_key_ok(const char *key);
/* The desktop's question (title, text) -> 1 allow, 0 deny (KST-155). */
void kld_set_permission_asker(int (*ask)(const char *title, const char *text));
bool kld_policy_key_from_file(const char *file, char *key, size_t n);
/* SHA-256 of an image as 64 hex digits (the "sha256:" policy key). */
void kld_image_hash(const uint8_t *img, size_t n, char hex[65]);

/* A program file in memory, shared by every domain started from it: its
 * code and read-only data exist once, in a sealed read-only shared memory
 * object that each domain's window maps (the browser and WebKit's two
 * helpers are one 287 MB file: once, not three times). Reference counted;
 * kld_image_prepare may run on a helper thread (sched_offload). */
typedef struct kld_image kld_image;
void kld_domain_hash(const struct kld_domain *d, char hex[65]); /* of its file */
void kld_image_hex(const kld_image *im, char hex[65]);             /* sha-256 of the file */
/* its publisher's key id ("" unsigned): < 0 when the signature does not
 * match (checked once; before kld_image_prepare with release) */
int kld_image_signature(kld_image *im, char signer[17]);
/* the grants of a program: by installed name, else by hash (hex, may be
 * empty) or publisher key */
int kld_policy_grants(const char *name, bool installed, const char *hex, const char *signer, char *grants, size_t gn);
kld_image *kld_image_read(const char *host_path, int *err);     /* NULL: -errno in *err */
kld_image *kld_image_copy(const uint8_t *bytes, usize n);
const uint8_t *kld_image_bytes(const kld_image *im, usize *n);  /* complete until prepared with release */
/* Builds the shared read-only sections. With release, the file's copy of
 * them is given back to the system (the image must have been verified). */
int kld_image_prepare(kld_image *im, bool release);
kld_image *kld_image_ref(kld_image *im);
void kld_image_unref(kld_image *im);
/* live images by file identity (dev, inode, size, mtime, ctime) */
kld_image *kld_image_find(const struct stat *id);
void kld_image_key(kld_image *im, const struct stat *id);

/* The grants of a program image (KST-46): a name policy for installed
 * programs (saved, else the shipped default), else the policy of its exact
 * file, else of its publisher, else "log,time". -EPERM (message in err) when
 * it is signed but the signature does not match. *signer = key id or "". */
int kld_policy_for_image(const uint8_t *img, size_t n, const char *name, bool installed, char *grants, size_t gn,
                         char signer[17], char *err, size_t errsize);
/* Install a verified image as /programs/NAME/NAME.kxe (KST-30); 0 or -errno:
 * -EINVAL bad name, -EEXIST a system program has it, -ENOEXEC not verified. */
int kld_program_install(const uint8_t *image, size_t size, const char *name, char *err, size_t errsize);
int kld_program_remove(const char *name);
/* Your build as the system's (KST-174, administrators): a verified, signed
 * program replaces /system/programs/NAME.kxe (the old one kept in
 * /system/programs.prev); undo puts the old one back; the runtime goes to
 * /system/kestrel.new (trial at the next start); status: "runtime.new",
 * "runtime.trial", "runtime.failed", "runtime.prev", "prev NAME" lines. */
int kld_system_install(const uint8_t *image, size_t size, const char *name, char *err, size_t errsize);
int kld_system_undo(const char *name);
int kld_runtime_install(const uint8_t *image, size_t size, char *err, size_t errsize);
int kld_system_status(char *out, size_t cap);
/* Called (on the scheduler thread) after a program was installed or removed. */
void kld_on_programs_changed(void (*fn)(void *ud), void *ud);
/* Installed programs (/programs) in name order: calls fn for each; `windowed`
 * when the image imports kestrel.ui.window. */
void kld_installed_programs(void (*fn)(const char *name, bool windowed, void *ud), void *ud);
/* True if write access to this (canonical) directory would include the
 * policy, the installed programs or the system. */
bool kld_protected_path(const char *root);
void kld_grants_free(kld_grants *g);

/* ---- runtime init ------------------------------------------------------- */
/* Reserve the window space and register the scheduler fault hook (every
 * fault signal of a domain task, SIGSEGV/SIGBUS/SIGILL/SIGFPE/SIGTRAP, goes
 * through the scheduler's handler and this hook; KST-106). Call once per
 * process on the worker thread before the first kld_load. */
bool kld_runtime_init(sched_t *s);
/* Number of windows that can be loaded at once (all reserved up front). */
usize kld_window_capacity(void);
/* Default cache store for kv_verify_cached (NULL = no cache; the default is
 * no cache). */
void kld_set_cache_path(const char *path);
/* the verify-once store of this runtime in /system/config/verified (ADR-0011) */
void kld_use_verify_store(void);

/* ---- loading ------------------------------------------------------------- */
typedef struct kld_opts {
    const char *name;      /* domain name for logs and the default data dir
                            * (NULL: manifest "name", else the file stem) */
    const char *grants;    /* grant string, NULL = "log,time" */
    const char *data_dir;  /* own data dir for fs:read / fs:write without a
                            * root (NULL: "<cwd>/<name>") */
    const char *cache_path;/* overrides kld_set_cache_path for this load */
    const char *cwd;       /* current folder, a Kestrel path (NULL: the data
                            * folder, else "/") */
    bool auto_release;     /* release the window when the program has ended
                            * (default true); the handle stays valid until
                            * kld_domain_free */
    bool verified;         /* the image already passed the verifier in this
                            * session (kld_launch: the same, unchanged file) */
} kld_opts;

/* Load and verify an image. Returns NULL and a message in err on failure
 * (bad container, verifier rejection, out of windows). The image bytes are
 * copied; the domain is not started. */
/* Start a program by name or path with its own permissions (launch.c). The
 * streams become its stdin/stdout/stderr (NULL: the runtime's own). On
 * failure NULL with a reason in err ("program not found", verifier, ...). */
kld_domain *kld_launch(const char *name, int argc, const char *const *argv, const char *cwd,
                       kld_stream *in, kld_stream *out, kld_stream *err, char *errbuf, size_t errsize);
/* Install built programs (*.kxe in src) into /system/programs; the hosted
 * runtime installs build/programs (next to its binary) at start. Returns the
 * number of failures, -1 if src is missing. */
int kld_install_programs(const char *src);
int kld_install_built_programs(void);
/* Host path of a program; installed = found in /system/programs or /programs. */
int kld_find_program(const char *name, const char *cwd, char *host, size_t n, bool *installed);
kld_domain *kld_load_file(const char *path, const kld_opts *opts, char *err, size_t errsize);
kld_domain *kld_load_image(const uint8_t *bytes, usize size, const kld_opts *opts, char *err, size_t errsize);
/* load a domain from a verified image (takes its own reference to it) */
kld_domain *kld_load_shared(kld_image *im, const kld_opts *opts, char *err, size_t errsize);


/* ---- streams (KST-97) -----------------------------------------------------
 * A domain's handles 0, 1, 2 are its stdin, stdout, stderr: streams handed to
 * it by its starter. read/write/close need no capability (a handle is only
 * obtainable through the checked entry points open and set_stdio, ADR-0006);
 * open needs `fs`. */
typedef struct kld_stream kld_stream;
typedef struct kld_pipe kld_pipe;
/* Reference-counted host descriptor (file, terminal; read waits for readiness
 * in the scheduler). */
kld_stream *kld_stream_fd_new(int fd);
/* The same for a connected, non-blocking socket (writes never raise SIGPIPE). */
kld_stream *kld_stream_socket_new(int fd);
/* A pipe between two tasks of the runtime (64 KiB buffer): the read end blocks
 * while it is empty and writers exist, the write end while it is full; the
 * last released write end gives the readers end of file, the last released
 * read end gives the writers -EPIPE. */
kld_pipe *kld_pipe_create(void);
kld_stream *kld_stream_pipe_end(kld_pipe *p, bool writer);
/* Marks a terminal window's pipe: programs see its ends as a terminal (WASI:
 * a character device, line-buffered), other pipes as plain pipes. */
void kld_pipe_set_terminal(kld_pipe *p);
/* A terminal: a terminal window's pipe end or a host tty. */
bool kld_stream_is_terminal(const kld_stream *st);
/* Drops the creator's reference; the pipe is freed once no end is left. */
void kld_pipe_unref(kld_pipe *p);
void kld_stream_ref(kld_stream *st);
void kld_stream_unref(kld_stream *st);
/* Blocks (from a task). Up to `len` bytes: count, 0 = end of file, -EAGAIN
 * (block false, nothing ready), -errno. */
int64_t kld_stream_read(kld_stream *st, void *buf, usize len, bool block);
/* Blocks (from a task). Writes everything: the count or -errno (-EPIPE). */
int64_t kld_stream_write(kld_stream *st, const void *buf, usize len);
/* The host descriptor of a descriptor stream, -1 for a pipe end. */
int kld_stream_fd(const kld_stream *st);
/* Bytes waiting on a pipe's read end (0 for descriptors). */
usize kld_stream_pending(const kld_stream *st);
/* The domain's stdin/stdout/stderr for the following start (NULL = the
 * runtime's own fd 0/1/2). The loader takes a reference of each; they are
 * released when the domain ends. */
void kld_domain_set_stdio(kld_domain *d, kld_stream *in, kld_stream *out, kld_stream *err);

/* ---- running ------------------------------------------------------------- */
typedef enum {
    KLD_LOADED,     /* mapped, not started */
    KLD_RUNNING,    /* a task of the domain is alive */
    KLD_EXITED,     /* program returned through the RETURN slot */
    KLD_TRAPPED,    /* program called the TRAP slot or an unused slot */
    KLD_KILLED,     /* fault in domain code (guard page, ud2, division) */
} kld_state;

/* Start the program on a new in-window stack: `export` names an export
 * (NULL = the image's entry export). The task ends by returning (exit code =
 * the entry's i32/i64 result), trapping or being killed. 0 or -errno
 * (-ENOENT no such export, -ENOMEM no stack left, -EAGAIN already started).
 * kld_domain_start runs the program with argv = { name }; kld_domain_start_argv
 * (KST-105) passes `argc`/`argv` (argv[0] = the name; argc 0 = { name }),
 * readable by the program through kestrel.args.load. */
int kld_domain_start(kld_domain *d, const char *export);
int kld_domain_start_argv(kld_domain *d, const char *export, int argc, const char *const *argv);
/* Change opts.auto_release after loading (before or after the start). */
void kld_domain_set_auto_release(kld_domain *d, bool on);
/* Blocks (from a task) until the program ended; returns the exit code
 * (negative errno-like values for KLD_TRAPPED / KLD_KILLED: -EFAULT, or
 * -EPROTO for an invalid slot). */
int kld_domain_wait(kld_domain *d);
bool kld_domain_finished(const kld_domain *d); /* started and ended */
/* A folder's entries as the domain may see them: "d name\n" / "f name\n"
 * lines, sorted; *out malloc'd. Returns the length or -errno. */
int64_t kld_fs_list(kld_domain *d, const char *path, char **out);
/* The domain's current folder (a Kestrel path). */
const char *kld_domain_cwd(const kld_domain *d);
kld_state kld_domain_state(const kld_domain *d);
int kld_domain_exit_code(const kld_domain *d);
const char *kld_domain_name(const kld_domain *d);
/* Load id (1, 2, ...; `ps`/`kill` of the shell) and enumeration of every loaded
 * domain (kld_domain_at(i) for i in 0..kld_window_capacity(), NULL = free slot;
 * valid until the domain is freed). */
int kld_domain_id(const kld_domain *d);
kld_domain *kld_domain_at(int i);
/* Kill a running program (like SIGKILL: its tasks end at their next dispatch,
 * exit code -EFAULT, state KLD_KILLED). False when it is not running. */
bool kld_domain_kill(kld_domain *d);

/* memguard.c: no program takes the system's memory (start once, by main) */
void kld_memguard_start(sched_t *s);
bool kld_memguard_allows(u64 add);
/* Ctrl+C: end every running program d started (and what those started);
 * d itself keeps running. Returns how many were ended. */
int kld_kill_children(kld_domain *d);
/* Has d started a program that is still running? */
bool kld_children_running(const kld_domain *d);
/* One-line description of the fault that killed the domain (worker thread). */
void kld_domain_fault_describe(const kld_domain *d, char *buf, usize n);
/* Did the program end by a fault or a trap (not by returning, not killed on
 * request)? For the crash report (KST-50). */
bool kld_domain_crashed(const kld_domain *d);
/* Window base B (r15) of the domain; for tests and diagnostics. */
uintptr_t kld_domain_base(const kld_domain *d);
/* True while the window is mapped (between load and release). */
bool kld_domain_mapped(const kld_domain *d);
/* True when the verifier's decision came from the verify-once cache
 * (ADR-0011); false after a full verification. */
bool kld_domain_was_cached(const kld_domain *d);
/* Copy `len` bytes out of / into the domain's linear memory at offset
 * `off` (the pointer kind the runtime API uses). -EINVAL/-EFAULT when the
 * range is not inside the currently mapped heap. */
int kld_mem_read(const kld_domain *d, uint32_t off, void *buf, usize len);
int kld_mem_write(kld_domain *d, uint32_t off, const void *buf, usize len);
/* Release the window and the scheduler's domain record once no task of the
 * domain runs (automatic with opts.auto_release). Safe to call twice. */
void kld_domain_release(kld_domain *d);
/* Free the handle. The domain must have been released (a running domain is
 * killed first). */
void kld_domain_free(kld_domain *d);

/* ---- logs ----------------------------------------------------------------- */
/* Called for every krt_log of a domain. The default sink forwards to k_log
 * (module = domain name, level 0..3 = debug..error). */
typedef void (*kld_log_fn)(const kld_domain *d, int level, const char *msg);
void kld_set_log_sink(kld_log_fn fn);

/* ---- console mode (KST-96) ----------------------------------------------- */
/* `kestrel --console [--run IMAGE [--perms GRANTS]] [--cache FILE]`: runs the
 * loader on a scheduler without any GUI, prints runtime logs to the terminal
 * and the exit code of every program. Returns the process exit status. */
int kld_console_main(int argc, char **argv);

#ifdef __cplusplus
}
#endif
#endif
