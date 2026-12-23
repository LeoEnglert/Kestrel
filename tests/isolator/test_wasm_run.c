/* End-to-end test of the isolator (KST-23): compile the committed test module
 * with iso_wasm_compile, check the image with the loader's parser and the
 * verifier, map it into a private 4 GiB-aligned window exactly as the
 * runtime would, and execute the generated code natively on the host.
 *
 * The test provides the runtime side: a slot table with C trampolines for the
 * imports, a TCB whose yield stub refills the fuel, a domain stack in the
 * window and a setjmp/longjmp RETURN trampoline. */
#include "ktest.h"
#include "isolator/iso_wasm.h"
#include "verifier/kxe.h"
#include "verifier/verifier.h"

#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>

static uint8_t *read_file(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *d = malloc((size_t)n + 1);
    if (d && fread(d, 1, (size_t)n, f) != (size_t)n) { free(d); d = NULL; }
    fclose(f);
    *len = d ? (size_t)n : 0;
    return d;
}

/* ---- runtime side -------------------------------------------------------- */
static jmp_buf g_return;
static unsigned long g_logs, g_yields;
static char g_last_msg[128];
static int g_last_level;
static uint8_t *g_base;
static uint32_t g_heap_off; /* linear memory's window offset */
static long g_result_ret;

/* Called through bundle 0 (`call [r15]`) when the entry returns; rax = result. */
static void return_trampoline(void)
{
    register long rax asm("rax");
    __asm__ volatile("" : "=r"(rax));
    g_result_ret = rax;
    longjmp(g_return, 1);
}

/* Slot 16 + 0: krt_log(level, ptr): reads the string from the window. */
static void krt_log(int level, uint32_t ptr)
{
    g_logs++;
    g_last_level = level;
    snprintf(g_last_msg, sizeof g_last_msg, "%s", (const char *)(g_base + g_heap_off + ptr)); /* pointer = linear memory offset */
}

/* Slot 16 + 1: krt_yield() */
static void krt_yield(void) { g_yields++; }

/* kestrel.mem.grow(delta pages): not exercised, refuses */
static int krt_grow(int delta) { (void)delta; return -1; }

/* The yield stub (TCB + 8): entered with `call [r14+8]`; preserves every
 * register (naked) and refills the fuel. */
void yield_stub(void);
__attribute__((naked)) void yield_stub(void)
{
    __asm__ volatile("movq $1000, (%r14)\n\tret");
}

/* First domain instruction: rdi = base, rsi = tcb, rdx = entry, rcx = stack
 * top, r8 = first argument (goes to rdi per System V). */
void domain_enter(uint64_t base, uint64_t tcb, uint64_t entry, uint64_t stack_top, uint64_t arg);
__attribute__((naked)) void domain_enter(uint64_t base, uint64_t tcb, uint64_t entry, uint64_t stack_top, uint64_t arg)
{
    __asm__ volatile(
        "movq %rdx, %rbp\n\t" /* entry (rbp is unused by domain code) */
        "movq %rcx, %rsp\n\t"
        "andq $-16, %rsp\n\t"
        "movq %rdi, %r15\n\t"
        "movq %rsi, %r14\n\t"
        "leaq 65536(%rdi), %rax\n\t"
        "pushq %rax\n\t"
        "movq %r8, %rdi\n\t"
        "xorl %eax, %eax\n\txorl %ecx, %ecx\n\txorl %edx, %edx\n\txorl %esi, %esi\n\t"
        "xorl %r8d, %r8d\n\txorl %r9d, %r9d\n\txorl %r10d, %r10d\n\txorl %r11d, %r11d\n"
        "pxor %xmm0, %xmm0\n\tpxor %xmm1, %xmm1\n"
        "jmp *%rbp");
}

static long run_export(uint8_t *base, uint64_t tcb_addr, uint32_t code_off, long arg)
{
    g_result_ret = -1;
    if (setjmp(g_return) == 0) {
        uint64_t stack_top = (uint64_t)(base + ISO_W_STACK_OFF + 0x100000); /* top of the first stack in the area */
        domain_enter((uint64_t)base, tcb_addr, (uint64_t)base + 0x10000 + code_off, stack_top, (uint64_t)arg);
    }
    return g_result_ret;
}

/* ---- a loaded image ---- */
typedef struct {
    uint8_t *kxe;
    kv_kxe k;
    uint8_t *raw, *window, *tcb;
    size_t reserve;
} domain;

static int domain_load(domain *d, const char *path, const char *name)
{
    size_t len;
    uint8_t *wasm = read_file(path, &len);
    if (!wasm) return -1;
    iso_wasm_options opt = { 0, name, 0, NULL };
    char err[512];
    int rc = iso_wasm_compile(wasm, len, &opt, &d->kxe, &len, err, sizeof err);
    free(wasm);
    if (rc) { fprintf(stderr, "  compile %s: %s\n", path, err); return -1; }
    kv_kxe_result kr = kv_kxe_parse(d->kxe, len, &d->k);
    if (kr.err) { fprintf(stderr, "  kxe %s: %s at %llu\n", path, kv_kxe_err_name(kr.err), (unsigned long long)kr.offset); return -1; }
    kv_result vr = kv_kxe_verify_code(&d->k);
    if (vr.rule != KV_OK) { fprintf(stderr, "  verifier %s: %s at %u\n", path, kv_rule_name(vr.rule), vr.offset); return -1; }
    /* map a window: 8 GiB reservation, 4 GiB-aligned base, like the runtime */
    d->reserve = 8ull << 30;
    d->raw = mmap(NULL, d->reserve, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
    if (d->raw == MAP_FAILED) return -1;
    uint64_t base = ((uint64_t)d->raw + (1ull << 32) - 1) & ~((1ull << 32) - 1);
    d->window = (uint8_t *)base;
    g_base = d->window;
    g_heap_off = d->k.mem.heap_off;
    if (mmap(d->window, 0x10000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) != d->window) return -1;
    for (uint32_t i = 0; i < d->k.section_count; i++) {
        kv_kxe_section s;
        kv_kxe_get_section(&d->k, i, &s);
        if (!s.win_off) continue;
        int prot = PROT_READ | ((s.flags & KV_KXE_SECT_W) ? PROT_WRITE : 0) | (s.type == KV_KXE_CODE ? PROT_EXEC : 0);
        size_t pages = ((s.mem_size ? s.mem_size : 0x1000u) + 0xfff) & ~0xfffull;
        uint8_t *p = mmap(d->window + s.win_off, pages, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0);
        if (p != d->window + s.win_off) return -1;
        if (s.size) memcpy(d->window + s.win_off, d->k.file + s.offset, s.size);
        if (mprotect(d->window + s.win_off, pages, prot)) return -1; /* then drop write access, like the loader */
    }
    if (mmap(d->window + d->k.mem.heap_off, (d->k.mem.heap_initial + 0xfff) & ~0xfffull, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED,
             -1, 0) != d->window + d->k.mem.heap_off) return -1;
    if (mmap(d->window + d->k.mem.stack_area_off, 0x200000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) !=
        d->window + d->k.mem.stack_area_off) return -1;
    /* slot table: 0 = RETURN, 16+i = imports */
    uint64_t *slots = (uint64_t *)d->window;
    slots[0] = (uint64_t)return_trampoline;
    for (uint32_t i = 0; i < d->k.n_imports; i++) {
        kv_kxe_import imp;
        const char *mod, *nm;
        if (kv_kxe_get_import(&d->k, i, &imp).err != KV_KXE_OK) return -1;
        kv_kxe_string(&d->k, imp.module, &mod);
        kv_kxe_string(&d->k, imp.name, &nm);
        if (!strcmp(nm, "krt_log")) slots[16 + i] = (uint64_t)krt_log;
        else if (!strcmp(nm, "krt_yield")) slots[16 + i] = (uint64_t)krt_yield;
        else if (!strcmp(nm, "grow")) slots[16 + i] = (uint64_t)krt_grow;
        else fprintf(stderr, "  unhandled import %s.%s\n", mod, nm);
    }
    d->tcb = mmap(NULL, 0x1000, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (d->tcb == MAP_FAILED) return -1;
    int64_t *t = (int64_t *)d->tcb;
    t[0] = 100000; /* fuel */
    t[1] = (int64_t)yield_stub;
    return 0;
}

static long domain_run(domain *d, const char *export_name, long arg)
{
    for (uint32_t i = 0; i < d->k.n_exports; i++) {
        kv_kxe_export ex;
        const char *nm;
        kv_kxe_get_export(&d->k, i, &ex);
        kv_kxe_string(&d->k, ex.name, &nm);
        if (!strcmp(nm, export_name)) {
            long r = run_export(d->window, (uint64_t)d->tcb, ex.code_off, arg);
            const char *sig;
            kv_kxe_string(&d->k, ex.sig, &sig);
            return sig[0] == 'i' ? (long)(int32_t)r : r; /* i32 results: the low 32 bits */
        }
    }
    fprintf(stderr, "  no export %s\n", export_name);
    return -1;
}

static void domain_free(domain *d)
{
    free(d->kxe);
    if (d->raw) munmap(d->raw, d->reserve);
    if (d->tcb && d->tcb != MAP_FAILED) munmap(d->tcb, 0x1000);
}

/* ---- tests ---- */
#define K_ARRAY_LEN_(a) (sizeof(a) / sizeof((a)[0]))
#include "ops_expected.inc"

KTEST(ops_module_results)
{
    domain d;
    memset(&d, 0, sizeof d);
    KCHECK_EQ(domain_load(&d, "tests/isolator/data/ops.wasm", "ops-test"), 0);
    int bad = 0;
    for (size_t i = 0; i < K_ARRAY_LEN_(ops_cases); i++) {
        long r = domain_run(&d, ops_cases[i].name, 0);
        if (r != ops_cases[i].expected) {
            if (bad++ < 40) fprintf(stderr, "  %s: got %ld (0x%lx), expected %lld\n", ops_cases[i].name, r, r, ops_cases[i].expected);
            ktest_failed_checks++;
        }
    }
    domain_free(&d);
}

KTEST(loop_module_runs)
{
    domain d;
    memset(&d, 0, sizeof d);
    KCHECK_EQ(domain_load(&d, "tests/isolator/data/loop.wasm", "loop-test"), 0);
    if (!d.kxe) return;
    /* $entry: copies the data segment into linear memory, returns 0 */
    KCHECK_EQ(domain_run(&d, "$entry", 0), 0);
    KCHECK_STR((const char *)(d.window + d.k.mem.heap_off), "hello from kestrel wasm\n");
    /* main(10): ten log lines through krt_log, one indirect call per iteration */
    g_logs = 0;
    KCHECK_EQ(domain_run(&d, "main", 10), 10);
    KCHECK_EQ(g_logs, 10);
    KCHECK_STR(g_last_msg, "hello from kestrel wasm\n");
    KCHECK_EQ(g_last_level, 2); /* last iteration: n = 1 -> twice(1) = 2 -> log_line(2) */
    /* twice(21) = 42 (exported directly) */
    KCHECK_EQ(domain_run(&d, "twice", 21), 42);
    KCHECK_EQ(g_yields, 10); /* the module's krt_yield import, once per iteration */
    domain_free(&d);
}

KTEST_MAIN()
