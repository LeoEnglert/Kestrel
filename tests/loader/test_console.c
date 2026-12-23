/* KST-96: console mode runs programs without any GUI and reports exit codes
 * (in-process: kld_console_main with a synthetic argv). */
#include "ltest.h"
#include <stdio.h>
#include "loader/loader.h"

#include <sys/stat.h>
#include <unistd.h>

static char g_hello[512], g_crash[512];

static void build_images(void)
{
    if (!g_hello[0]) {
        snprintf(g_hello, sizeof g_hello, "%s/hello.kxe", lt_tmpdir());
        snprintf(g_crash, sizeof g_crash, "%s/crash.kxe", lt_tmpdir());
        uint8_t *kxe;
        size_t size;
        KCHECK_EQ(lt_compile("tests/loader/data/hello.wasm", "hello", &kxe, &size), 0);
        FILE *f = fopen(g_hello, "wb");
        KCHECK(f != NULL);
        if (f) { fwrite(kxe, 1, size, f); fclose(f); }
        free(kxe);
        KCHECK_EQ(lt_compile("tests/loader/data/crash.wasm", "crash", &kxe, &size), 0);
        f = fopen(g_crash, "wb");
        KCHECK(f != NULL);
        if (f) { fwrite(kxe, 1, size, f); fclose(f); }
        free(kxe);
    }
}

static inline int console(const char *prog, const char *extra_opt, const char *extra_val)
{
    char argv0[] = "kestrel", c[] = "--console", run[] = "--run";
    char *argv[8] = { argv0, c, run, (char *)prog, NULL, NULL, NULL, NULL };
    int n = 4;
    if (extra_opt) { argv[n++] = (char *)extra_opt; argv[n++] = (char *)extra_val; }
    return kld_console_main(n, argv);
}

/* Console runs its own scheduler from the main thread (not inside a task). */
KTEST(console_mode)
{
    build_images();
    /* the loader is initialised again by the console on its own scheduler */
    KCHECK_EQ(console(g_hello, NULL, NULL), 7);
    KCHECK_EQ(console(g_hello, "--perms", ""), 99);       /* nothing granted: time calls fail */
    KCHECK_EQ(console(g_crash, NULL, NULL), -EFAULT);      /* main reads out of bounds (KST-109) */
    KCHECK_EQ(console(g_crash, "--perms", "log"), -EFAULT);
    char trap[600];
    snprintf(trap, sizeof trap, "%s@trap", g_crash);
    KCHECK_EQ(console(trap, NULL, NULL), -EFAULT);          /* a crashing export kills only itself */
    KCHECK_EQ(console("/nonexistent.kxe", NULL, NULL), 1);
    KCHECK_EQ(console(g_hello, "--bogus", "x"), 2);        /* usage error */
}

KTEST_MAIN()
