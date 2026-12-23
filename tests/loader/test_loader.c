/* KST-24 / KST-101: the loader verifies, maps and runs a .kxe image; the
 * program returns through the RETURN trampoline with an exit code; the
 * window is released afterwards. */
#include "ltest.h"

#include "verifier/kxe.h"
#include "verifier/verifier.h"

#define CACHE_PATH_LEN 300

typedef struct {
    const char *module;
    const char *name;
    const char *export;
    int expected_exit;
} run_case;

/* ---- helpers ------------------------------------------------------------------ */
static kld_domain *load_module(const char *module, const char *name, const kld_opts *o)
{
    uint8_t *kxe;
    size_t size;
    if (lt_compile(module, name, &kxe, &size)) return NULL;
    char err[512];
    kld_domain *d = kld_load_image(kxe, size, o, err, sizeof err);
    if (!d) fprintf(stderr, "  load %s: %s\n", module, err);
    free(kxe);
    return d;
}

/* Every mapping overlapping [B, B + 4 GiB) must be one PROT_NONE entry. */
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

/* ---- test bodies ---------------------------------------------------------------- */
static void body_run(void *p)
{
    run_case *c = p;
    kld_opts o = { .name = c->name, .grants = "log,time", .auto_release = true };
    kld_domain *d = load_module(c->module, c->name, &o);
    if (!d) { ktest_failed_checks++; return; }
    /* the reaper releases the window: keep it to look at the grown memory */
    kld_domain_set_auto_release(d, false);
    if (strstr(c->module, "hello")) {
        /* hello grew its memory by one page: offset 65536 is now readable */
        uint8_t b[4] = { 1, 1, 1, 1 };
        KCHECK_EQ(kld_mem_read(d, 65536, b, 4), -EFAULT); /* not yet */
        KCHECK_EQ(kld_mem_read(d, 0, b, 4), 0);
    }
    KCHECK_EQ(kld_domain_state(d), KLD_LOADED);
    KCHECK_EQ((long)kld_domain_base(d) & (KV_WINDOW_ALIGN - 1), 0);
    KCHECK(kld_domain_mapped(d));
    KCHECK(!window_is_prot_none(kld_domain_base(d))); /* code, data, heap are mapped */
    int rc = kld_domain_start(d, c->export);
    KCHECK_EQ(rc, 0);
    KCHECK_EQ(kld_domain_start(d, NULL), -EAGAIN);
    int code = kld_domain_wait(d);
    KCHECK_EQ(code, c->expected_exit);
    KCHECK_EQ(code, kld_domain_exit_code(d));
    KCHECK_EQ(kld_domain_state(d), KLD_EXITED);
    KCHECK(kld_domain_mapped(d)); /* kept: auto_release off */
    if (strstr(c->module, "hello")) {
        uint8_t b[4];
        KCHECK_EQ(kld_mem_read(d, 65536, b, 4), 0); /* grown page */
        KCHECK_EQ(kld_mem_read(d, 131072, b, 4), -EFAULT); /* beyond */
        KCHECK(lt_logs_has("hello from a Kestrel domain"));
        KCHECK_EQ(g_lt_logs.n, 2);
        KCHECK_EQ(g_lt_logs.levels[1], 2);
    }
    kld_domain_release(d);
    KCHECK(!kld_domain_mapped(d));
    KCHECK(window_is_prot_none(kld_domain_base(d)));
    kld_domain_free(d);
}

static void body_loop(void *p)
{
    run_case *c = p;
    kld_domain *d = load_module(c->module, c->name, NULL);
    KCHECK(d != NULL);
    if (!d) return;
    KCHECK_EQ(kld_domain_start(d, "twice"), 0); /* twice(0) = 0 */
    KCHECK_EQ(kld_domain_wait(d), 0);
    kld_domain_free(d);
}

static void body_rejects(void *p)
{
    (void)p;
    char err[512];
    uint8_t *kxe;
    size_t size;
    KCHECK_EQ(lt_compile("tests/loader/data/hello.wasm", "reject", &kxe, &size), 0);
    /* verified once and cached in a store; the second load is a cache hit */
    char cache[CACHE_PATH_LEN];
    snprintf(cache, sizeof cache, "%s/verified.cache", lt_tmpdir());
    lt_rmdir(cache);
    kld_opts o = { .name = "reject", .cache_path = cache };
    kld_domain *d = kld_load_image(kxe, size, &o, err, sizeof err);
    KCHECK(d != NULL);
    if (d) { KCHECK(!kld_domain_was_cached(d)); kld_domain_free(d); }
    d = kld_load_image(kxe, size, &o, err, sizeof err);
    KCHECK(d != NULL);
    if (d) { KCHECK(kld_domain_was_cached(d)); kld_domain_free(d); }
    kld_domain_free(NULL); /* NULL is fine */

    /* a changed byte in the code is a different image: verified again and rejected */
    kv_kxe k;
    KCHECK_EQ(kv_kxe_parse(kxe, size, &k).err, KV_KXE_OK);
    kv_kxe_section code;
    for (uint32_t i = 0; i < k.section_count; i++) { kv_kxe_get_section(&k, i, &code); if (code.type == KV_KXE_CODE) break; }
    kxe[code.offset + code.size - 5] ^= 0xff; /* inside the last bundle */
    d = kld_load_image(kxe, size, &o, err, sizeof err);
    KCHECK(d == NULL);
    KCHECK(strstr(err, "verifier") != NULL);

    /* a tampered header is not even a container; so is any other file */
    kxe[40] ^= 1; /* entry_export */
    d = kld_load_image(kxe, size, &o, err, sizeof err);
    KCHECK(d == NULL);
    KCHECK(strstr(err, "not a .kxe image") != NULL);
    d = kld_load_image((const uint8_t *)"hello", 5, &o, err, sizeof err);
    KCHECK(d == NULL);
    KCHECK(kld_load_file("/nonexistent/x.kxe", &o, err, sizeof err) == NULL);
    free(kxe);
}

static void body_bad_import(void *p)
{
    (void)p;
    /* a module importing something the runtime API does not offer is refused */
    char err[512];
    uint8_t *kxe;
    size_t size;
    /* hello.wasm with an unknown import: patch the module name "kestrel.krt" to "kestrel.xxx" */
    KCHECK_EQ(lt_compile("tests/loader/data/hello.wasm", "badimp", &kxe, &size), 0);
    kld_opts o = { .name = "badimp" };
    kld_domain *d = kld_load_image(kxe, size, &o, err, sizeof err);
    KCHECK(d != NULL); /* known API */
    kld_domain_free(d);
    for (size_t i = 0; i + 11 < size; i++) {
        if (!memcmp(kxe + i, "kestrel.krt", 11)) { memcpy(kxe + i, "kestrel.kxx", 11); break; }
    }
    d = kld_load_image(kxe, size, &o, err, sizeof err);
    KCHECK(d == NULL);
    KCHECK(strstr(err, "not part of the runtime API") != NULL);
    free(kxe);
}

KTEST(load_and_run_hello)
{
    run_case c = { "tests/loader/data/hello.wasm", "hello", NULL, 7 };
    int r = 0;
    lt_run(body_run, &c, &r);
    KCHECK_EQ(r, 0);
}

KTEST(run_named_export)
{
    run_case c = { "tests/isolator/data/loop.wasm", "loop-test", "twice", 0 };
    lt_run(body_loop, &c, NULL);
}

KTEST(rejects_unverified_images)
{
    lt_run(body_rejects, NULL, NULL);
}

KTEST(unknown_import_is_refused)
{
    lt_run(body_bad_import, NULL, NULL);
}

KTEST_MAIN()
