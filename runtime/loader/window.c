/* Domain windows (isolation-abi.md §3.1): one big PROT_NONE reservation made
 * once per process, windows placed at STRIDE intervals inside it, so a 4 GiB
 * window is always surrounded by unmapped guards that no mmap(NULL, ...) of
 * the runtime or a library can land in.
 *
 * Owner of g_windows: the loader, written once in kld_window_init and then
 * only on the scheduler's worker thread (window alloc / release). */
#include "loader/loader_impl.h"

#include "verifier/verifier.h"

#include <stdio.h>
#include <sys/mman.h>
#include <unistd.h>

static struct {
    uint8_t *reserve;    /* PROT_NONE, MAP_NORESERVE: address space only */
    usize reserve_size;
    uintptr_t first;     /* base of window 0 */
    bool used[KLD_MAX_WINDOWS];
    bool ready;
} g_windows;

bool kld_window_init(void)
{
    if (g_windows.ready) return true;
    /* slack for the alignment below (STRIDE) + GUARD_BELOW before window 0
     * + KLD_MAX_WINDOWS windows at STRIDE + GUARD_ABOVE after the last. */
    usize len = KV_WINDOW_STRIDE + KV_GUARD_BELOW + (usize)KLD_MAX_WINDOWS * KV_WINDOW_STRIDE + KV_GUARD_ABOVE;
    uint8_t *r = mmap(NULL, len, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (r == MAP_FAILED) {
        K_ERROR("loader", "window reservation of %zu bytes failed: %m", len);
        return false;
    }
    g_windows.reserve = r;
    g_windows.reserve_size = len;
    g_windows.first = K_ALIGN_UP((uintptr_t)r + KV_GUARD_BELOW, KV_WINDOW_STRIDE);
    g_windows.ready = true;
    kld_prof_start(g_windows.first); /* KESTREL_PROF only */
    K_DEBUG("loader", "window space: %zu windows at stride 8 GiB from %#lx", (usize)KLD_MAX_WINDOWS,
            (unsigned long)g_windows.first);
    return true;
}

uintptr_t kld_window_alloc(void)
{
    if (!kld_window_init()) return 0;
    for (usize i = 0; i < KLD_MAX_WINDOWS; i++) {
        if (g_windows.used[i]) continue;
        uintptr_t base = g_windows.first + i * KV_WINDOW_STRIDE;
        if (base + KV_WINDOW_SIZE > (uintptr_t)g_windows.reserve + g_windows.reserve_size) return 0;
        /* The whole window is PROT_NONE (part of the reservation): map it
         * explicitly so that a released window is indistinguishable from a
         * never used one and nothing else can ever map into it. */
        if (mmap((void *)base, KV_WINDOW_SIZE, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED | MAP_NORESERVE,
                 -1, 0) != (void *)base)
            return 0;
        g_windows.used[i] = true;
        return base;
    }
    return 0;
}

void kld_window_release(uintptr_t base)
{
    if (!base) return;
    /* Back to one PROT_NONE mapping: every page of code, data, heap and
     * stacks of the domain is gone. The reservation stays ours. */
    if (mmap((void *)base, KV_WINDOW_SIZE, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED | MAP_NORESERVE,
             -1, 0) != (void *)base)
        k_panic("window release mmap failed");
    for (usize i = 0; i < KLD_MAX_WINDOWS; i++) {
        if (g_windows.first + i * KV_WINDOW_STRIDE == base) {
            g_windows.used[i] = false;
            return;
        }
    }
}

bool kld_window_contains(uintptr_t addr)
{
    if (!g_windows.ready) return false;
    return addr >= (uintptr_t)g_windows.reserve && addr < (uintptr_t)g_windows.reserve + g_windows.reserve_size;
}

usize kld_window_capacity(void) { return KLD_MAX_WINDOWS; }
