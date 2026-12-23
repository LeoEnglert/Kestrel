/* Loader internals shared by the files of runtime/loader/. Not a public API. */
#ifndef KESTREL_LOADER_IMPL_H
#define KESTREL_LOADER_IMPL_H

#include "loader/loader.h"
#include "verifier/kxe.h"

#include <pthread.h>

#define KLD_PAGE          4096u
#define KLD_MAX_WINDOWS   64u
#define KLD_MAX_FILES     1024u   /* handles per domain (as Linux: 1024): 0..2 stdio, 3.. from open */
#define KLD_FIRST_OPEN    3u
#define KLD_MAX_CHILDREN  16u
#define KLD_NAME_MAX      64

typedef struct kld_file { struct kld_stream *st; bool used; } kld_file;
struct kld_pipe {
    uint8_t *buf;
    usize cap, len, head;
    usize nreaders, nwriters;
    usize refs;            /* creator's references (kld_pipe_unref) */
    bool terminal;         /* a terminal window's pipe (kld_pipe_set_terminal) */
    usize eofs;            /* terminal: end-of-input marks (Ctrl+D) not yet read */
    sched_waitq readq, writq;
};
typedef struct kld_pipe kld_pipe;
struct kld_stream {
    int refs;
    enum { KLD_ST_FD, KLD_ST_PIPE } kind;
    /* KLD_ST_FD */
    int fd;
    bool pollable;   /* epoll accepts the fd (false for regular files) */
    bool socket;     /* a connected socket: send(MSG_NOSIGNAL), never SIGPIPE */
    bool owned;      /* the stream's fd is closed with it (all but the runtime's own 0/1/2) */
    /* KLD_ST_PIPE */
    kld_pipe *pipe;
    bool writer;     /* write end? (else read end) */
};
typedef struct kld_stream kld_stream;

/* ---- stream.c ---- */
sched_waitq *kld_pipe_activity(void); /* woken on every change of any pipe */
kld_pipe *kld_pipe_create(void);
void kld_pipe_unref(kld_pipe *p);
kld_stream *kld_stream_fd_new(int fd);
kld_stream *kld_stream_pipe_end(kld_pipe *p, bool writer);
void kld_stream_ref(kld_stream *st);
void kld_stream_unref(kld_stream *st);
/* Read up to len bytes (blocking the task unless `block` is false): the count,
 * 0 = end of file, -EAGAIN (non-blocking, nothing ready) or -errno. */
int64_t kld_stream_read(kld_stream *st, void *buf, usize len, bool block);
/* Write all len bytes: the count or -errno (-EPIPE: no reader left). */
int64_t kld_stream_write(kld_stream *st, const void *buf, usize len);
int64_t kld_file_io(int fd, int op, void *buf, usize len, int64_t off); /* big transfers, fsync: off the scheduler thread */
usize kld_stream_pending(const kld_stream *st);

typedef struct kld_imp {
    const struct krt_api *api;   /* NULL: not linked (EACCES/ENOSYS stub) */
    const struct krt_api *denied; /* not linked for want of a grant: told once */
    const char *sig;             /* the import's own signature (in the kxe) */
    const char *mod, *name;      /* optional and missing: its name (in the kxe), for the gap log */
    bool optional;
} kld_imp;

struct kld_domain {
    /* image */
    struct kld_image *img;     /* shared with other domains of the same file */
    uint8_t *file;             /* img's bytes (code and rodata given back when released) */
    usize file_size;
    kv_kxe k;
    char name[KLD_NAME_MAX];
    char path[1024];
    bool installed;
    uint32_t denied_told;      /* KLD_CAP_* bits already explained to the user */            /* started by name from /system/programs or /programs */
    char signer[17];           /* publisher key id of a validly signed image, or "" (KST-46) */
    /* the runtime call being dispatched (read by calls that need more than
     * their arguments: env.invoke_*, kestrel.krt.unwind) */
    k_tcb *call_tcb;
    const char *call_sig;
    uint32_t functable_off, functable_size; /* KXE_FUNCTABLE window offset, bytes */
    /* grants */
    kld_grants grants;
    char *data_dir;
    /* window */
    uintptr_t base;          /* B */
    bool mapped;
    bool cached;             /* verify-once cache hit (ADR-0011) */
    usize stack_next;        /* next stack offset in the stack area */
    struct kld_threads *thr; /* threads.c: tasks besides the main one, wait queues */
    uint32_t thread_block;   /* bytes of Wasm globals per task (manifest wasm.thread_block), 0 = no threads */
    u64 heap_cur;            /* bytes mapped RW at heap_off */
    struct kld_dyncode *dyn; /* dyncode.c: verified JIT code region, or NULL */
    bool native_ptrs;        /* runtime-API pointers are window offsets (manifest kestrel.pointers=window) */
    /* scheduler side */
    sched_t *sched;
    sched_domain *sd;
    sched_task *task;
    sched_waitq done_wq;
    int waiters;            /* parent threads blocked in wait() on it (kapi_sys.c child_collect) */
    bool started, finished, auto_release;
    bool kill_requested;   /* killed through kld_domain_kill (not a fault) */
    int id;                /* load id (ps, kill) */
    /* result (written on the worker thread or, for killed, in the signal
     * handler: plain stores only) */
    volatile kld_state state;
    volatile int exit_code;
    /* last fault of the domain (signal handler: plain stores only) */
    volatile int fault_sig;
    volatile uintptr_t fault_pc, fault_addr;
    u32 fault_trace[12]; /* code offsets of return addresses found on the stack at the fault */
    u32 fault_ntrace;
    kld_imp *imports;        /* k.n_imports entries */
    struct kld_wasi *wasi;   /* WASI descriptor table (kapi_wasi.c), made on first use */
    char **argv;            /* program arguments (KST-105), argv[0] = name */
    int argc;
    kld_file files[KLD_MAX_FILES];
    char *cwd;               /* current folder (Kestrel path) */
    char *data_kpath;        /* own data folder (Kestrel path) or NULL */
    struct kld_domain *children[KLD_MAX_CHILDREN]; /* started through kestrel.proc.spawn */
    void *ud;
};

/* ---- window.c ---- */
bool kld_window_init(void);
uintptr_t kld_window_alloc(void);
void kld_window_release(uintptr_t base);  /* back to PROT_NONE */
bool kld_window_contains(uintptr_t addr);

/* ---- fault.c ---- */
bool kld_fault_in_trampoline(uintptr_t pc);
sched_fault_action kld_fault_hook(const sched_fault_info *fi, void *ud);
/* Mark the domain killed (async-signal-safe: plain stores only). */
void kld_domain_mark_killed(kld_domain *d, int code);
/* One-line description of the fault that killed the domain (worker thread). */
void kld_fault_describe(const kld_domain *d, char *buf, usize n);

/* ---- trampoline.S / loader.c ---- */
/* Called by kld_slot_common on the task's private runtime stack: args[0..5]
 * = the domain's rdi, rsi, rdx, rcx, r8, r9, fargs[0..7] = xmm0..7 (raw
 * bits). Slots 0/1 and unused slots never return. */
int64_t kld_slot_dispatch(k_tcb *tcb, uint32_t slot, const uint64_t *args, const uint64_t *fargs);
/* Slot 0 (RETURN, value = rax, fvalue = xmm0), 1 (TRAP, value = edi) or an
 * unused slot: ends the calling task, or for RETURN inside kld_call_domain
 * ends that call; never returns. */
K_NORETURN void kld_slot_end(k_tcb *tcb, uint32_t slot, uint64_t value, uint64_t fvalue);
/* Run domain code from inside a runtime call (isolation-abi.md 8.4): the
 * function at code offset `code_off` with parameters `psig` ("iidl", Wasm
 * letters) and values args[] (raw 64-bit), on the task's domain stack below
 * the caller's frame. 0 with *res (rax) and *fres (xmm0) when it returned;
 * 1 when kld_unwind() ended it; -errno when it could not start. */
int kld_call_domain(kld_domain *d, k_tcb *tcb, uint32_t code_off, const char *psig, const uint64_t *args, uint64_t *res,
                    uint64_t *fres);
/* End the innermost kld_call_domain of the task (longjmp of a program):
 * returns false when none is in progress. */
bool kld_unwind(k_tcb *tcb);
/* trampoline.S: enter domain code for kld_call_domain; never returns. */
extern unsigned char kld_cpu_avx; /* trampoline.S: vzeroupper only with AVX */
K_NORETURN void kld_domain_jump(k_tcb *tcb, uintptr_t entry, uint64_t *rsp, const uint64_t *regs, const uint64_t *fregs);

/* ---- kapi.c ---- */
void kld_files_close_all(kld_domain *d);
/* Deliver a krt_log line to the sink. */
void kld_set_log_sink_call(kld_domain *d, int level, const char *msg);
/* The runtime's import table: authoritative signature and capability. */
#define KLD_MAX_ARGS 12 /* parameters of a runtime call (6 in registers, the rest on the stack) */
typedef struct krt_api {
    const char *module, *name, *sig;   /* sig as the kxe writes it ('p' for pointers) */
    uint32_t cap;                      /* KLD_CAP_* bit, 0 = always linked */
    int64_t (*fn)(kld_domain *d, const uint64_t *a);
} krt_api;
const krt_api *kld_api_lookup(const char *module, const char *name, const char *sig, bool *sig_ok);
/* Resolve a domain path to a host path under a granted root; `write` when
 * the open mode writes, `create` allows a new file in an existing directory.
 * 0, -EACCES (no fs grant at all, path outside every granted root, ".."). */
int kld_fs_resolve(kld_domain *d, const char *path, bool write, bool create, char *out, usize outsize);
/* Open a domain path with the kernel enforcing the root boundary; fd or -errno. */
int kld_fs_open(kld_domain *d, const char *path, int oflags, bool write);
/* Copy a NUL-terminated string at linear-memory offset `off` into buf
 * (truncated to fit, always terminated). -EFAULT when `off` is outside the
 * mapped heap. */
int kld_mem_str(kld_domain *d, uint32_t off, char *buf, usize bufsize);
/* kapi.c: file operations inside the domain's roots (-errno on failure) */
int kld_fs_mkdir(kld_domain *d, const char *path);
int kld_fs_remove(kld_domain *d, const char *path);
/* A program used something it has no permission for (KST-154/155). With
 * the desktop the user is asked (Allow / Deny); allowed: saved for the
 * installed name, the signing key or the exact file, given to the running
 * program, true. Else the program's error output and the log say how to
 * allow it. Once per permission and run. */
bool kld_request_permission(kld_domain *d, uint32_t cap);
/* 0 when kld_fs_remove would be allowed for path (ignoring whether a folder
 * is empty), else -EACCES / -ENOENT: lets rm -r check before it deletes. */
int kld_fs_removable(kld_domain *d, const char *path);
int kld_fs_rename(kld_domain *d, const char *from, const char *to);
int kld_file_add(kld_domain *d, struct kld_stream *st); /* new handle (takes the reference) or -EMFILE */
void kld_file_close(kld_domain *d, int h);              /* closes an open handle (not stdio) */
/* kapi_wasi.c: wasi_snapshot_preview1 */
extern const krt_api *const kld_api_wasi;
extern const usize kld_api_wasi_count;
void kld_wasi_free(kld_domain *d);
struct kld_stream *kld_file_stream(kld_domain *d, int64_t h); /* NULL if not open */
/* kapi_sys.c: the import table's second half (fs extras, proc, policy, net, sys) */
void kld_children_release(kld_domain *d); /* orphans are freed when they end */
/* More import tables (the window API lives with the UI: ui/kapi_ui.c), and
 * hooks run when a domain has ended (before its window is released). */
void kld_api_register(const krt_api *table, usize n);
void kld_on_domain_end(void (*fn)(kld_domain *d));
extern const krt_api kld_api_sys[];
extern const usize kld_api_sys_count;
/* Linear-memory pointer check: host address of [off, off+len) or NULL. */
void *kld_mem_ptr(kld_domain *d, uint32_t off, usize len);
/* [addr, addr + len) inside one of the domain's mapped task stacks */
bool kld_stack_contains(const kld_domain *d, uintptr_t addr, usize len);
/* ---- dyncode.c (KST-220) ---- */
int kld_dyncode_map(kld_domain *d);
void kld_dyncode_free(kld_domain *d);
void kld_dyncode_clone(kld_domain *c, const kld_domain *d);
int64_t kld_api_code_install(kld_domain *d, const uint64_t *a);
/* loader.c: map the next task stack of the stack area (top in *top) */
int kld_stack_alloc(kld_domain *d, uintptr_t *top);
/* fork (KST-195): a copy of d (image, grants, files, memory) whose one task
 * resumes right after task tcb's current runtime call with result 0; NULL
 * and *rc = -errno when it cannot be made. Started, auto-released. */
kld_domain *kld_domain_fork(kld_domain *d, k_tcb *tcb, int *rc);
void kld_wasi_clone(kld_domain *to, kld_domain *from); /* kapi_wasi.c */
int kld_wasi_give(kld_domain *from, int fd, kld_domain *to, int to_fd); /* kapi_wasi.c: spawn_fds */
/* threads.c (KST-194) */
extern const krt_api kld_api_threads[];
extern const usize kld_api_threads_count;
void kld_thread_block(kld_domain *d, uintptr_t *top, uint64_t *tp); /* globals block below the stack top */
bool kld_thread_is_main(kld_domain *d);
uint32_t kld_thread_count(const kld_domain *d);
void kld_thread_end(kld_domain *d);
void kld_threads_free(kld_domain *d);

void kld_prof_start(uintptr_t first_window); /* prof.c: KESTREL_PROF=FILE */


/* ADR-0011: verify through the verify-once store at path (NULL: verify) */
kv_result kld_verify_with_store(const char *path, const uint8_t *file, size_t size, bool *cached);
const char *kld_verify_store_path(void);
/* kapi_wasi.c: does fn only answer "not supported"? (gap telemetry, KST-51) */
bool kld_wasi_is_stub(int64_t (*fn)(kld_domain *, const uint64_t *));
#endif
