/* KST-25: a fault in domain code (guard page, ud2, division) ends only that
 * domain: its tasks, window and files are released, while another domain and
 * a "desktop" task of the runtime keep running. */
#include "ltest.h"
#include "loader/loader_impl.h"

#include <verifier/verifier.h>

#include <signal.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

typedef struct {
    int ticks;
    int crashed_at_tick;   /* tick counter when the faulting domain died */
    bool other_done_before_crash;
} desk;

/* The "desktop": keeps working (sleeping and counting) the whole time. */
static void desktop_task(void *p)
{
    desk *d = p;
    for (int i = 0; i < 40; i++) {
        sched_sleep_ms(2);
        d->ticks++;
    }
}

static kld_domain *load(const char *module, const char *name)
{
    uint8_t *kxe;
    size_t size;
    if (lt_compile(module, name, &kxe, &size)) return NULL;
    char err[512];
    kld_opts o = { .name = name, .grants = "log,time", .auto_release = true };
    kld_domain *d = kld_load_image(kxe, size, &o, err, sizeof err);
    if (!d) fprintf(stderr, "  load %s: %s\n", module, err);
    free(kxe);
    return d;
}

static bool window_is_prot_none(uintptr_t base)
{
    FILE *f = fopen("/proc/self/maps", "r");
    if (!f) return false;
    char line[512];
    int found = 0, bad = 0;
    while (fgets(line, sizeof line, f)) {
        unsigned long lo, hi;
        char perms[8];
        if (sscanf(line, "%lx-%lx %7s", &lo, &hi, perms) != 3) continue;
        if (lo >= base + KV_WINDOW_SIZE || hi <= base) continue;
        found++;
        if (strcmp(perms, "---p") || lo > base || hi < base + KV_WINDOW_SIZE) bad++;
    }
    fclose(f);
    return found && !bad;
}

typedef struct {
    const char *export;   /* crash.wasm export that faults */
    int ticks_before;     /* desktop ticks before the crash */
    desk desk;
} fault_case;

static void body(void *p)
{
    fault_case *c = p;
    kld_domain *good = load("tests/loader/data/hello.wasm", "good");
    kld_domain *bad = load("tests/loader/data/crash.wasm", "bad");
    KCHECK(good && bad);
    if (!good || !bad) return;
    KCHECK(kld_domain_base(good) != kld_domain_base(bad));
    KCHECK_EQ(kld_domain_start(good, NULL), 0);
    KCHECK_EQ(kld_domain_start(bad, c->export), 0);
    sched_spawn(sched_current_sched(), "desktop", desktop_task, &c->desk);
    /* the good domain sleeps 30 ms; let the desktop run a few ticks, then wait
     * for the crash: the good domain is still alive at that moment */
    for (int i = 0; i < 5; i++) sched_sleep_ms(2);
    int code_bad = kld_domain_wait(bad);
    c->ticks_before = c->desk.ticks;
    KCHECK_EQ(kld_domain_state(bad), KLD_KILLED);
    KCHECK_EQ(code_bad, -EFAULT);
    KCHECK_EQ(kld_domain_state(good), KLD_RUNNING); /* not affected */
    KCHECK(!kld_domain_mapped(bad));               /* window released by the reaper */
    KCHECK(window_is_prot_none(kld_domain_base(bad)));
    KCHECK(kld_domain_mapped(good));
    int code_good = kld_domain_wait(good);
    KCHECK_EQ(code_good, 7);
    KCHECK_EQ(kld_domain_state(good), KLD_EXITED);
    /* the desktop outlives the crash and keeps ticking */
    while (c->desk.ticks < 40) sched_sleep_ms(2);
    KCHECK(c->desk.ticks >= 40);
    KCHECK(c->ticks_before < 40);
    KCHECK(lt_logs_has("hello from a Kestrel domain"));
    kld_domain_free(bad);
    kld_domain_free(good);
}

static void body_int3(void *p)
{
    (void)p;
    kld_domain *bad = load("tests/loader/data/crash.wasm", "bad");
    kld_domain *good = load("tests/loader/data/hello.wasm", "good");
    KCHECK(good && bad);
    if (!good || !bad) return;
    /* the first byte past the code section: int3 padding (a bundle start) */
    uint32_t code_size = 0;
    for (uint32_t i = 0; i < bad->k.section_count; i++) {
        kv_kxe_section s;
        kv_kxe_get_section(&bad->k, i, &s);
        if (s.type == KV_KXE_CODE && s.size > code_size) code_size = s.size;
    }
    uintptr_t stack_lo = bad->base + bad->k.mem.stack_area_off;
    KCHECK(mmap((void *)stack_lo, bad->k.mem.stack_size, PROT_READ | PROT_WRITE,
                MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED | MAP_NORESERVE, -1, 0) == (void *)stack_lo);
    sched_domain_entry e = {
        .domain = bad->sd,
        .entry = bad->base + KV_CODE_OFF + code_size,
        .stack_top = (void *)(stack_lo + bad->k.mem.stack_size - 16),
        .arg = NULL,
        .tp = 0,
    };
    bad->started = true;
    bad->state = KLD_RUNNING;
    sched_task *t = sched_spawn_domain_ex(sched_current_sched(), &e, true);
    KCHECK(t != NULL);
    KCHECK_EQ(kld_domain_start(good, NULL), 0);
    /* the int3 is a SIGTRAP in domain code: killed through the scheduler's path */
    KCHECK_EQ(sched_join(t), -EFAULT);
    KCHECK_EQ(bad->fault_sig, SIGTRAP);
    KCHECK_EQ(kld_domain_state(bad), KLD_KILLED);
    KCHECK_EQ(kld_domain_exit_code(bad), -EFAULT);
    KCHECK_EQ(kld_domain_wait(good), 7); /* the other domain is not affected */
    bad->finished = true; /* no reaper task was started for this raw task */
    kld_domain_free(good);
    kld_domain_free(bad);
}

static void run_case(fault_case *c)
{
    lt_run(body, c, NULL);
}

KTEST(guard_page_kills_only_that_domain)
{
    fault_case c = { .export = "guard" };
    run_case(&c);
}

KTEST(ud2_kills_only_that_domain)
{
    fault_case c = { .export = "trap" };
    run_case(&c);
}

KTEST(division_by_zero_kills_only_that_domain)
{
    fault_case c = { .export = "div" };
    run_case(&c);
}

/* KST-106: SIGTRAP (int3) is taken by the scheduler's fault path like SIGILL
 * and SIGFPE. The code pages are filled with int3 past the code, so a task
 * that starts there executes int3 inside the window. */
KTEST(int3_kills_only_that_domain)
{
    lt_run(body_int3, NULL, NULL);
}

KTEST_MAIN()
