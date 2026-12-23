/* cc: compile C into a Kestrel program (KST-29).
 *
 *     cc hello.c                 -> hello.kxe (in the current folder)
 *     cc -o tool.kxe a.c b.c     -> tool.kxe
 *     cc -c a.c / -E / -S        -> passed to wcc unchanged
 *
 * Unix-style, cc only runs three programs: wcc (xcc's C compiler, C ->
 * WebAssembly with its own C library from /system/sdk/c), isolate
 * (WebAssembly -> .kxe) and sign (signs it with your key, KST-46, so
 * `allow key:ID ...` can give your programs permissions). All are verified
 * programs like cc itself; the loader verifies the result before it runs. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#ifndef K_IMPORT
#ifdef __kestrel_native__
#define K_IMPORT(mod, fn) __asm__("__kimp_" mod "__" fn)
#else
#define K_IMPORT(mod, fn) __attribute__((import_module(mod), import_name(fn)))
#endif
#endif
int k_spawn(const char *const *argv, int count, const int *stdio) K_IMPORT("kestrel.proc", "spawn");
int k_wait(int proc) K_IMPORT("kestrel.proc", "wait");

static int run(const char *const *argv, int argc)
{
    static const int inherit[3] = { -1, -1, -1 };
    int p = k_spawn(argv, argc, inherit);
    if (p < 0) {
        fprintf(stderr, "cc: cannot start %s (%s)\n", argv[0], p == -13 ? "permission denied: allow cc spawn" : "error");
        return 1;
    }
    return k_wait(p);
}

static int ends_with(const char *s, const char *t)
{
    size_t a = strlen(s), b = strlen(t);
    return a >= b && !strcmp(s + a - b, t);
}

int main(int argc, char **argv)
{
    if (argc < 2 || !strcmp(argv[1], "-h") || !strcmp(argv[1], "--help")) {
        fprintf(argc < 2 ? stderr : stdout,
                "usage: cc [-o program.kxe] [-I dir] [-D name] file.c ...\n"
                "  compiles C into a Kestrel program; -c, -E, -S go to wcc\n"
                "  headers and examples: /system/sdk\n");
        return argc < 2 ? 2 : 0;
    }
    const char **wargv = calloc((size_t)argc + 4, sizeof *wargv);
    int wn = 0, only_wcc = 0;
    const char *out = NULL, *first_src = NULL;
    wargv[wn++] = "wcc";
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-o") && i + 1 < argc) { out = argv[++i]; continue; }
        if (!strcmp(argv[i], "-c") || !strcmp(argv[i], "-E") || !strcmp(argv[i], "-S")) only_wcc = 1;
        if (!first_src && argv[i][0] != '-' && ends_with(argv[i], ".c")) first_src = argv[i];
        wargv[wn++] = argv[i];
    }
    if (only_wcc || (out && ends_with(out, ".wasm"))) {
        if (out) { wargv[wn++] = "-o"; wargv[wn++] = out; }
        return run(wargv, wn);
    }
    /* the program's name: -o, else the first source without .c */
    char outbuf[512], name[128], tmp[600];
    if (!out) {
        if (!first_src) { fprintf(stderr, "cc: no .c file\n"); return 2; }
        const char *b = strrchr(first_src, '/') ? strrchr(first_src, '/') + 1 : first_src;
        snprintf(outbuf, sizeof outbuf, "%.*s.kxe", (int)(strlen(b) - 2), b); /* in the current folder */
        out = outbuf;
    } else if (!ends_with(out, ".kxe")) {
        snprintf(outbuf, sizeof outbuf, "%s.kxe", out);
        out = outbuf;
    }
    const char *base = strrchr(out, '/') ? strrchr(out, '/') + 1 : out;
    snprintf(name, sizeof name, "%.*s", (int)(strlen(base) - 4), base);
    snprintf(tmp, sizeof tmp, "%.*s.wasm", (int)(strlen(out) - 4), out);
    wargv[wn++] = "-o";
    wargv[wn++] = tmp;
    int rc = run(wargv, wn);
    if (rc) return rc;
    const char *iargv[] = { "isolate", "-n", name, "-o", out, tmp };
    rc = run(iargv, 6);
    unlink(tmp);
    if (rc) return rc;
    const char *sargv[] = { "sign", out };
    if (run(sargv, 2)) fprintf(stderr, "cc: %s is not signed\n", out);
    return 0;
}
