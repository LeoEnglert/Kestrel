/* Kestrel runtime core: basic types, logging, panics, checked allocation, time.
 * Every other runtime module may depend on this header; it depends on nothing
 * but libc. */
#ifndef KESTREL_CORE_H
#define KESTREL_CORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define KESTREL_VERSION "0.9 (Sprint 9)"

typedef uint8_t  u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int8_t   i8;
typedef int16_t  i16;
typedef int32_t  i32;
typedef int64_t  i64;
typedef size_t   usize;

#define K_ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))
#define K_MIN(a, b) ((a) < (b) ? (a) : (b))
#define K_MAX(a, b) ((a) > (b) ? (a) : (b))
#define K_CLAMP(x, lo, hi) K_MIN(K_MAX((x), (lo)), (hi))
#define K_CONTAINER_OF(ptr, type, member) \
    ((type *)((char *)(ptr) - offsetof(type, member)))
#define K_ALIGN_UP(x, a) (((x) + ((a) - 1)) & ~((__typeof__(x))(a) - 1))
#define K_LIKELY(x)   __builtin_expect(!!(x), 1)
#define K_UNLIKELY(x) __builtin_expect(!!(x), 0)
#define K_NORETURN __attribute__((noreturn))
#define K_PRINTF(f, a) __attribute__((format(printf, f, a)))

/* ---- logging ---------------------------------------------------------- */
typedef enum { K_LOG_DEBUG, K_LOG_INFO, K_LOG_WARN, K_LOG_ERROR } k_log_level;

/* Minimum level that is printed (default K_LOG_INFO, env KESTREL_LOG=debug). */
void k_log_set_level(k_log_level lvl);
void k_log(k_log_level lvl, const char *module, const char *fmt, ...) K_PRINTF(3, 4);

/* Also append every log line to fd (the boot log file); -1 stops it. */
void k_log_set_fd(int fd);
/* Copy the most recent log lines (whole lines, oldest first) into out;
 * returns the byte count. The ring keeps the last 64 KiB. */
usize k_log_snapshot(char *out, usize cap);
/* Called once by k_panic before abort (e.g. to save a panic record). */
void k_set_panic_hook(void (*hook)(void));

#define K_DEBUG(mod, ...) k_log(K_LOG_DEBUG, mod, __VA_ARGS__)
#define K_INFO(mod, ...)  k_log(K_LOG_INFO, mod, __VA_ARGS__)
#define K_WARN(mod, ...)  k_log(K_LOG_WARN, mod, __VA_ARGS__)
#define K_ERROR(mod, ...) k_log(K_LOG_ERROR, mod, __VA_ARGS__)

/* ---- panics and assertions -------------------------------------------- */
/* Print message + backtrace and abort. Used for runtime (trusted) bugs only;
 * faults in app domains are handled by killing the domain instead. */
K_NORETURN void k_panic_at(const char *file, int line, const char *fmt, ...) K_PRINTF(3, 4);
#define k_panic(...) k_panic_at(__FILE__, __LINE__, __VA_ARGS__)
#define K_ASSERT(cond) \
    do { if (K_UNLIKELY(!(cond))) k_panic("assertion failed: %s", #cond); } while (0)

/* ---- allocation (never return NULL; panic on OOM) ---------------------- */
void *k_xmalloc(usize n);
void *k_xcalloc(usize count, usize size);
void *k_xrealloc(void *p, usize n);
char *k_xstrdup(const char *s);
#define K_NEW(T) ((T *)k_xcalloc(1, sizeof(T)))

/* ---- time ------------------------------------------------------------- */
u64 k_now_ns(void); /* CLOCK_MONOTONIC */
static inline u64 k_now_ms(void) { return k_now_ns() / 1000000u; }

#endif
