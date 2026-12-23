/* cc: kestrel-cc inside Kestrel (KST-173) -- C and C++ into verified
 * native Kestrel programs, the same way tools/kcc/kcc.py does it on the
 * build machine, with programs that run inside Kestrel:
 *
 *     cc hello.c                 -> hello.kxe (in the current folder)
 *     cc -o tool.kxe a.c b.cpp   -> tool.kxe
 *     cc -c a.c [-o a.o]         -> an object file
 *     cc -S a.c                  -> gcc's assembly
 *     cc -fsyntax-only a.c       -> only gcc's errors and warnings (the IDE's live check)
 *     options: -O0..-O3 -Os -g -w -Wall -I DIR -D NAME[=V] -U NAME -L DIR -lNAME
 *              --name=NAME --heap-mb=N --keep (the work folder stays)
 *
 * Each step is its own verified program (Unix style):
 *   cc1 / cc1plus   GCC's compilers (x86-64 with 32-bit pointers: -mx32)
 *   krewrite        the rewriter: memory accesses through the program's
 *                   window, fuel checks, calls ending on bundles
 *   as, ld          GNU binutils (gas with .bundle_lock align_to_end)
 *   kxepack         ELF -> .kxe, the runtime imports in slot order
 *   kverify         the Verifier's verdict now, as the loader will give it
 *   sign            your signature (KST-46), so `allow key:ID ...` works
 * The libraries, headers and the linker script are in /system/sdk/kcc.
 *
 * cc --linux builds an ordinary static Linux program instead (Kestrel's
 * runtime: make kestrel in /system/src): GCC's code as it is, glibc's
 * headers and libraries from /system/sdk/linux, no rewriter, no verifier. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
#include <errno.h>
#include <time.h>
#include "kelf.h"

#ifndef K_IMPORT
#ifdef __kestrel_native__
#define K_IMPORT(mod, fn) __asm__("__kimp_" mod "__" fn)
#else
#define K_IMPORT(mod, fn) __attribute__((import_module(mod), import_name(fn)))
#endif
#endif
int k_spawn(const char *const *argv, int count, const int *stdio) K_IMPORT("kestrel.proc", "spawn");
int k_wait(int proc) K_IMPORT("kestrel.proc", "wait");

#ifndef KCC_SDK
#define KCC_SDK "/system/sdk/kcc"
#endif
#define SDK KCC_SDK
#define SDKL "/system/sdk/linux"

/* gcc's code generation for Kestrel (kcc.py GCC_FLAGS, without the driver's -pthread) */
static const char *const GCC_FLAGS[] = {
    "-mx32", "-maddress-mode=long", "-fPIE", "-mno-red-zone", "-ffixed-r11", "-ffixed-r14", "-ffixed-r15",
    "-fcf-protection=none", "-fno-stack-protector", "-fno-asynchronous-unwind-tables", "-fno-unwind-tables",
    "-fno-jump-tables", "-mstringop-strategy=libcall", "-fno-plt", "-mlong-double-64", "-ftls-model=local-exec", "-fno-stack-clash-protection",
    "-fno-isolate-erroneous-paths-dereference", "-mno-80387", "-fno-tree-loop-distribute-patterns",
    "-Wno-attributes", "-D__kestrel_native__=1", "-U__x86_64__", "-U__x86_64", "-U__amd64__", "-U__amd64",
    "-U__linux__", "-U__linux", "-Ulinux", "-U__gnu_linux__", "-U__unix__", "-U__unix", "-Uunix", "-D_REENTRANT",
    "-D__wasi__=1", "-D__wasm32__=1", "-include", SDK "/kcompat.h",
    "-D_WASI_EMULATED_SIGNAL", "-D_WASI_EMULATED_MMAN", "-D_WASI_EMULATED_GETPID", "-D_WASI_EMULATED_PROCESS_CLOCKS",
    NULL };

/* ---- argument lists ---- */
typedef struct { const char **v; int n, cap; } args;
static void add(args *a, const char *s) {
    if (a->n + 1 >= a->cap) {
        a->cap = a->cap ? a->cap * 2 : 64;
        a->v = realloc(a->v, sizeof *a->v * (size_t)a->cap);
        if (!a->v) { fputs("cc: out of memory\n", stderr); exit(1); }
    }
    a->v[a->n++] = s;
    a->v[a->n] = NULL;
}
static char *fmt2(const char *a, const char *b) {
    char *s = malloc(strlen(a) + strlen(b) + 1);
    strcpy(s, a), strcat(s, b);
    return s;
}
static int ends(const char *s, const char *t) {
    size_t a = strlen(s), b = strlen(t);
    return a >= b && !strcmp(s + a - b, t);
}
static const char *base_name(const char *p) {
    const char *b = strrchr(p, '/');
    return b ? b + 1 : p;
}
static int verbose, g_syntax_only, g_linux;

static int run(args *a) {
    static const int inherit[3] = { -1, -1, -1 };
    if (verbose) {
        for (int i = 0; i < a->n; i++) fprintf(stderr, "%s%s", i ? " " : "", a->v[i]);
        fputc('\n', stderr);
    }
    int p = k_spawn(a->v, a->n, inherit);
    if (p < 0 && g_syntax_only) return 1;
    if (p < 0) {
        fprintf(stderr, "cc: cannot start %s (%s)\n", a->v[0],
                p == -13 ? "permission denied: allow cc spawn" : p == -2 ? "not installed" : "error");
        return 1;
    }
    int rc = k_wait(p);
    if (rc && !g_syntax_only) fprintf(stderr, "cc: %s failed\n", a->v[0]);
    return rc;
}

static int is_cxx(const char *s) {
    return ends(s, ".cc") || ends(s, ".cpp") || ends(s, ".cxx") || ends(s, ".C") || ends(s, ".c++");
}
static int is_src(const char *s) { return s[0] != '-' && (ends(s, ".c") || ends(s, ".s") || ends(s, ".S") || is_cxx(s)); }

static args g_flags;   /* -I -D -U -O -g -W..., passed to cc1 */
static int g_cxx_link; /* C++ sources: link libc++ */

static void sys_includes(args *a, int cxx) {
    add(a, "-nostdinc");
    if (cxx) add(a, "-nostdinc++"), add(a, "-isystem"), add(a, SDK "/include/c++/v1");
    add(a, "-isystem"), add(a, SDK "/include/kcc");  /* kestrel-cc's fixes (fcntl.h, KST-204) */
    add(a, "-isystem"), add(a, SDK "/include/sdk");  /* the SDK's overlays of wasi-libc */
    add(a, "-isystem"), add(a, SDK "/include");      /* wasi-libc */
    add(a, "-isystem"), add(a, SDK "/include/gcc");  /* gcc's own (stddef.h, stdarg.h, ...) */
    add(a, "-idirafter"), add(a, SDK "/include/kestrel"); /* kestrel.h, ui.h, ... */
}

/* SRC -> OBJ through the work folder; asm_only: stop at gcc's assembly (OBJ is the .s) */
/* --linux: GCC's headers, then glibc's and the kernel's */
static void linux_includes(args *a) {
    add(a, "-nostdinc");
    add(a, "-isystem"), add(a, SDK "/include/gcc");
    add(a, "-isystem"), add(a, SDKL "/include/x86_64-linux-gnu");
    add(a, "-isystem"), add(a, SDKL "/include");
}

static int compile_linux(const char *src, const char *obj, const char *s_path, int asm_only) {
    const char *b = base_name(src);
    args a = { 0 };
    if (ends(src, ".S")) add(&a, "cc1"), add(&a, "-quiet"), add(&a, "-E"), add(&a, "-lang-asm");
    else if (!ends(src, ".s")) add(&a, is_cxx(src) ? "cc1plus" : "cc1"), add(&a, "-quiet");
    if (a.n) {
        linux_includes(&a);
        if (is_cxx(src)) add(&a, "-D_GNU_SOURCE");
        for (int i = 0; i < g_flags.n; i++) add(&a, g_flags.v[i]);
        if (!ends(src, ".S")) add(&a, "-dumpbase"), add(&a, b);
        if (g_syntax_only) add(&a, "-fsyntax-only"), add(&a, "-fno-diagnostics-show-caret");
        add(&a, src), add(&a, "-o"), add(&a, asm_only && !g_syntax_only ? obj : s_path);
        if (run(&a)) return 1;
        if (asm_only || g_syntax_only) return 0;
    }
    args as = { 0 };
    add(&as, "as"), add(&as, "--64"), add(&as, a.n ? s_path : src), add(&as, "-o"), add(&as, obj);
    return run(&as);
}

static int compile_one(const char *src, const char *obj, const char *work, int asm_only) {
    char s_path[1024], k_path[1024];
    const char *b = base_name(src);
    snprintf(s_path, sizeof s_path, "%s/%s.s", work, b);
    snprintf(k_path, sizeof k_path, "%s/%s.k.s", work, b);
    if (g_linux) return compile_linux(src, obj, s_path, asm_only);
    int cxx = is_cxx(src);
    args a = { 0 };
    if (ends(src, ".s") || ends(src, ".S")) { /* assembly written for kestrel-cc: rewritten like gcc's */
        add(&a, "cc1"), add(&a, "-quiet"), add(&a, "-E"), add(&a, "-P"), add(&a, "-lang-asm");
        for (int i = 0; GCC_FLAGS[i]; i++) add(&a, GCC_FLAGS[i]);
        for (int i = 0; i < g_flags.n; i++) add(&a, g_flags.v[i]);
        add(&a, src), add(&a, "-o"), add(&a, s_path);
    } else {
        add(&a, cxx ? "cc1plus" : "cc1"), add(&a, "-quiet");
        for (int i = 0; GCC_FLAGS[i]; i++) add(&a, GCC_FLAGS[i]);
        sys_includes(&a, cxx);
        /* g++'s driver defines _GNU_SOURCE for C++ (GCC's CPLUSPLUS_CPP_SPEC); cc is the driver here */
        if (cxx) add(&a, "-D_GNU_SOURCE"), add(&a, "-Wno-template-body"), add(&a, "-fno-exceptions"), g_cxx_link = 1;
        add(&a, "-Wno-error=incompatible-pointer-types"), add(&a, "-Wno-error=int-conversion");
        add(&a, "-Wno-error=implicit-function-declaration");
        /* C: gnu17 unless the build says (GCC 15's C23 breaks older C; as kcc.py) */
        int std = 0;
        for (int i = 0; i < g_flags.n; i++) std |= !strncmp(g_flags.v[i], "-std=", 5);
        if (!cxx && !std) add(&a, "-std=gnu17");
        for (int i = 0; i < g_flags.n; i++) add(&a, g_flags.v[i]);
        add(&a, "-dumpbase"), add(&a, b);
        if (g_syntax_only) add(&a, "-fsyntax-only"), add(&a, "-fno-diagnostics-show-caret");
        add(&a, src), add(&a, "-o"), add(&a, asm_only && !g_syntax_only ? obj : s_path);
    }
    if (run(&a)) return 1;
    if (asm_only || g_syntax_only) return 0;
    args r = { 0 };
    add(&r, "krewrite"), add(&r, "-g"), add(&r, s_path), add(&r, k_path);
    if (run(&r)) return 1;
    args as = { 0 };
    add(&as, "as"), add(&as, "--64"), add(&as, k_path), add(&as, "-o"), add(&as, obj);
    return run(&as);
}

/* ---- linking ---- */
static unsigned char *slurp(const char *p, size_t *n) {
    FILE *f = fopen(p, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    *n = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    unsigned char *b = malloc(*n + 1);
    if (!b || fread(b, 1, *n, f) != *n) { fclose(f); free(b); return NULL; }
    fclose(f);
    b[*n] = 0;
    return b;
}

static int cmp_str(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

/* the runtime imports a linked ELF still needs: its undefined __kslot_ symbols, sorted */
static int kslots(const char *elf, char ***out) {
    size_t n;
    unsigned char *b = slurp(elf, &n);
    if (!b || n < sizeof(Elf64_Ehdr)) return -1;
    Elf64_Ehdr *eh = (Elf64_Ehdr *)b;
    Elf64_Shdr *sh = (Elf64_Shdr *)(b + eh->e_shoff);
    char **v = NULL;
    int cnt = 0;
    for (unsigned i = 0; i < eh->e_shnum; i++) {
        if (sh[i].sh_type != SHT_SYMTAB) continue;
        Elf64_Sym *sym = (Elf64_Sym *)(b + sh[i].sh_offset);
        const char *str = (const char *)(b + sh[sh[i].sh_link].sh_offset);
        size_t ns = sh[i].sh_size / sizeof *sym;
        for (size_t k = 1; k < ns; k++) {
            const char *name = str + sym[k].st_name;
            if (sym[k].st_shndx != SHN_UNDEF || strncmp(name, "__kslot_", 8)) continue;
            int dupe = 0;
            for (int j = 0; j < cnt && !dupe; j++) dupe = !strcmp(v[j], name);
            if (dupe) continue;
            v = realloc(v, sizeof *v * (size_t)(cnt + 1));
            v[cnt++] = strdup(name);
        }
    }
    free(b);
    qsort(v, (size_t)cnt, sizeof *v, cmp_str);
    *out = v;
    return cnt;
}

/* "MODULE:NAME:SIG" of slot symbol __kslot_MODULE__NAME (imports.tsv), or NULL */
static char *import_of(const char *tsv, const char *slot) {
    const char *s = slot + 8, *sep = strstr(s, "__");
    if (!sep) return NULL;
    size_t ml = (size_t)(sep - s);
    const char *name = sep + 2;
    for (int pass = 0; pass < 2; pass++)
        for (const char *l = tsv; *l;) {
            const char *e = strchr(l, '\n');
            if (!e) e = l + strlen(l);
            const char *t1 = memchr(l, '\t', (size_t)(e - l)), *t2 = t1 ? memchr(t1 + 1, '\t', (size_t)(e - t1 - 1)) : NULL;
            if (t2 && (size_t)(t1 - l) == ml && !strncmp(l, s, ml)) {
                size_t nl = (size_t)(t2 - t1 - 1);
                int same = nl == strlen(name);
                for (size_t k = 0; same && k < nl; k++) {
                    char c = t1[1 + k];
                    if (pass && c == '-') c = '_'; /* names with '-' are written with '_' in symbols */
                    same = c == name[k];
                }
                if (same) {
                    char *r = malloc((size_t)(e - l) + 1);
                    size_t o = 0;
                    for (const char *p = l; p < e; p++) r[o++] = *p == '\t' ? ':' : *p;
                    r[o] = 0;
                    return r;
                }
            }
            l = *e ? e + 1 : e;
        }
    return NULL;
}

static int write_args(const char *path, args *a, int from) {
    FILE *f = fopen(path, "w");
    if (!f) return -1;
    for (int i = from; i < a->n; i++) fprintf(f, "%s\n", a->v[i]);
    return fclose(f);
}

static int link_prog(args *objs, args *libs, const char *out, const char *name, const char *heap, const char *work) {
    char elf[1024], rsp[1024];
    snprintf(elf, sizeof elf, "%s/prog.elf", work);
    snprintf(rsp, sizeof rsp, "%s/ld.args", work);
    args base = { 0 };
    add(&base, "ld"), add(&base, "-static"), add(&base, "-nostdlib"), add(&base, "-T"), add(&base, SDK "/kestrel.ld");
    add(&base, "--gc-sections"), add(&base, "-z"), add(&base, "norelro"), add(&base, "-z"), add(&base, "noexecstack");
    add(&base, "--wrap=fcntl"), add(&base, "--wrap=pthread_create");
    add(&base, "--wrap=chmod"), add(&base, "--wrap=fchmod"), add(&base, "--wrap=fchmodat"); /* tools/kcc/rt/posix.c */
    add(&base, SDK "/lib/crt0.o"), add(&base, SDK "/lib/start.o"), add(&base, SDK "/lib/posix.o"), add(&base, SDK "/lib/kestrel_crt.o");
    for (int i = 0; i < objs->n; i++) add(&base, objs->v[i]);
    add(&base, "-L" SDK "/lib");
    add(&base, "--start-group");
    for (int i = 0; i < libs->n; i++) add(&base, libs->v[i]);
    if (g_cxx_link) add(&base, "-lc++"), add(&base, "-lc++abi");
    static const char *const sdk_libs[] = { "-lkestrel-wasi", "-lwasi-emulated-signal", "-lwasi-emulated-getpid",
                                            "-lwasi-emulated-process-clocks", "-lc", "-lkrt", "-lkbuiltins", NULL };
    for (int i = 0; sdk_libs[i]; i++) add(&base, sdk_libs[i]);
    add(&base, "--end-group");
    /* pass 1: which runtime imports are used */
    args p1 = base;
    p1.v = NULL, p1.n = p1.cap = 0;
    for (int i = 0; i < base.n; i++) add(&p1, base.v[i]);
    add(&p1, "--unresolved-symbols=ignore-all"), add(&p1, "-o"), add(&p1, elf);
    args call = { 0 };
    add(&call, "ld"), add(&call, fmt2("@", rsp));
    if (write_args(rsp, &p1, 1) || run(&call)) return 1;
    char **slots;
    int ns = kslots(elf, &slots);
    if (ns < 0) { fprintf(stderr, "cc: cannot read %s\n", elf); return 1; }
    size_t tl;
    char *tsv = (char *)slurp(SDK "/imports.tsv", &tl);
    if (!tsv) { fprintf(stderr, "cc: no %s\n", SDK "/imports.tsv"); return 1; }
    args pack = { 0 };
    add(&pack, "kxepack"), add(&pack, elf), add(&pack, out), add(&pack, name), add(&pack, heap);
    for (int i = 0; i < ns; i++) {
        char *imp = import_of(tsv, slots[i]);
        if (!imp) { fprintf(stderr, "cc: %s is not a runtime import\n", slots[i] + 8); return 1; }
        add(&pack, imp);
        char def[300];
        snprintf(def, sizeof def, "--defsym=%s=%d", slots[i], 8 * (16 + i));
        add(&base, strdup(def));
    }
    add(&base, "-o"), add(&base, elf);
    if (write_args(rsp, &base, 1) || run(&call)) return 1;
    if (run(&pack)) return 1;
    args ver = { 0 };
    add(&ver, "kverify"), add(&ver, out);
    if (run(&ver)) {
        unlink(out);
        fprintf(stderr, "cc: the verifier rejects %s\n", out);
        return 1;
    }
    args sg = { 0 };
    add(&sg, "sign"), add(&sg, out);
    if (run(&sg)) fprintf(stderr, "cc: %s is not signed\n", out);
    return 0;
}

/* --linux: a static program with glibc's start files */
static int link_linux(args *objs, args *libs, const char *out) {
    args l = { 0 };
    add(&l, "ld"), add(&l, "-static"), add(&l, "-m"), add(&l, "elf_x86_64"), add(&l, "-z"), add(&l, "noexecstack");
    add(&l, "-o"), add(&l, out);
    add(&l, SDKL "/lib/crt1.o"), add(&l, SDKL "/lib/crti.o"), add(&l, SDKL "/lib/crtbeginT.o");
    for (int i = 0; i < objs->n; i++) add(&l, objs->v[i]);
    add(&l, "-L" SDKL "/lib"), add(&l, "--start-group");
    for (int i = 0; i < libs->n; i++) add(&l, libs->v[i]);
    add(&l, "-lc"), add(&l, "-lgcc"), add(&l, "-lgcc_eh"), add(&l, "--end-group");
    add(&l, SDKL "/lib/crtend.o"), add(&l, SDKL "/lib/crtn.o");
    return run(&l);
}

static void remove_tree(const char *dir) {
    /* the work folder holds only what cc wrote: its listing */
    char list[1100];
    snprintf(list, sizeof list, "%s/.files", dir);
    FILE *f = fopen(list, "r");
    char line[1100];
    while (f && fgets(line, sizeof line, f)) {
        line[strcspn(line, "\n")] = 0;
        unlink(line);
    }
    if (f) fclose(f);
    unlink(list);
    rmdir(dir);
}

int main(int argc, char **argv) {
    if (argc < 2 || !strcmp(argv[1], "-h") || !strcmp(argv[1], "--help")) {
        fprintf(argc < 2 ? stderr : stdout,
                "usage: cc [-o program.kxe] [-c|-S] [-O2] [-I dir] [-D name] [-lname] file.c|.cpp ...\n"
                "  compiles C and C++ into a verified Kestrel program (gcc, krewrite, as, ld)\n"
                "  headers and libraries: " SDK "\n");
        return argc < 2 ? 2 : 0;
    }
    args srcs = { 0 }, objs = { 0 }, libs = { 0 };
    const char *out = NULL, *name = NULL, *heap = "0";
    int compile_only = 0, asm_only = 0, keep = 0, opt = 0;
    for (int i = 1; i < argc; i++) if (!strcmp(argv[i], "--linux")) g_linux = 1; /* before -lm is read */
    for (int i = 1; i < argc; i++) {
        const char *a = argv[i];
        if (!strcmp(a, "-o") && i + 1 < argc) out = argv[++i];
        else if (!strcmp(a, "-c")) compile_only = 1;
        else if (!strcmp(a, "-S")) asm_only = 1;
        else if (!strcmp(a, "-fsyntax-only")) g_syntax_only = asm_only = 1;
        else if (!strcmp(a, "-v")) verbose = 1;
        else if (!strcmp(a, "--keep")) keep = 1;
        else if (!strncmp(a, "--name=", 7)) name = a + 7;
        else if (!strncmp(a, "--heap-mb=", 10)) heap = a + 10;
        else if (!strcmp(a, "--linux")) continue;
        else if (!strcmp(a, "-pthread") || (!g_linux && (!strcmp(a, "-lm") || !strcmp(a, "-lrt")))) continue;
        else if (!strncmp(a, "-l", 2) || ends(a, ".a")) add(&libs, a);
        else if (!strncmp(a, "-L", 2)) add(&libs, a);
        else if (!strncmp(a, "-Wl,", 4)) {
            char *c = strdup(a + 4);
            for (char *t = strtok(c, ","); t; t = strtok(NULL, ",")) add(&libs, t);
        } else if (is_src(a)) add(&srcs, a);
        else if (a[0] != '-' && (ends(a, ".o") || ends(a, ".obj"))) add(&objs, a);
        else if ((!strcmp(a, "-I") || !strcmp(a, "-D") || !strcmp(a, "-U") || !strcmp(a, "-include") ||
                  !strcmp(a, "-isystem")) && i + 1 < argc) add(&g_flags, a), add(&g_flags, argv[++i]);
        else if (!strncmp(a, "-MF", 3) || !strncmp(a, "-MT", 3) || !strncmp(a, "-MQ", 3)) { if (!a[3]) i++; }
        else if (!strcmp(a, "-MD") || !strcmp(a, "-MMD") || !strcmp(a, "-MP")) continue;
        else {
            if (!strncmp(a, "-O", 2)) opt = 1;
            add(&g_flags, a);
        }
    }
    if (!opt) add(&g_flags, "-O2"); /* kestrel-cc's code is meant to be fast: -O2 unless asked otherwise */
    if (!srcs.n && !objs.n) { fprintf(stderr, "cc: no input files\n"); return 2; }

    /* the work folder: ~/.cache/cc/N (the sources' folder may be read-only:
     * /system/src), the first free N -- mkdir claims it, so parallel cc
     * (make -j) never share one; removed afterwards */
    char work[1024], cache[900];
    const char *home = getenv("HOME");
    snprintf(cache, sizeof cache, "%s/.cache", home && *home ? home : ".");
    mkdir(cache, 0700);
    strncat(cache, "/cc", sizeof cache - strlen(cache) - 1);
    mkdir(cache, 0700);
    for (unsigned n = (unsigned)time(NULL) % 100000;; n++) {
        snprintf(work, sizeof work, "%s/%u", cache, n);
        if (!mkdir(work, 0700)) break;
        if (errno != EEXIST) { fprintf(stderr, "cc: cannot make %s\n", work); return 1; }
    }
    char files[1100];
    snprintf(files, sizeof files, "%s/.files", work);
    FILE *fl = fopen(files, "w");

    int rc = 0;
    if (compile_only || asm_only) {
        for (int i = 0; i < srcs.n && !rc; i++) {
            char o[1024];
            const char *b = base_name(srcs.v[i]);
            const char *dot = strrchr(b, '.');
            if (out && srcs.n == 1) snprintf(o, sizeof o, "%s", out);
            else snprintf(o, sizeof o, "%.*s%s", (int)(dot ? dot - b : (long)strlen(b)), b, asm_only ? ".s" : ".o");
            rc = compile_one(srcs.v[i], o, work, asm_only);
            if (fl) fprintf(fl, "%s/%s.s\n%s/%s.k.s\n", work, b, work, b);
        }
    } else {
        char outbuf[1024], namebuf[256];
        if (g_linux) { /* a Linux program: its name as given (a.out without -o) */
            if (!out) out = "a.out";
        } else if (!out) {
            const char *b = base_name(srcs.n ? srcs.v[0] : objs.v[0]);
            const char *dot = strrchr(b, '.');
            snprintf(outbuf, sizeof outbuf, "%.*s.kxe", (int)(dot ? dot - b : (long)strlen(b)), b);
            out = outbuf;
        } else if (!ends(out, ".kxe")) {
            snprintf(outbuf, sizeof outbuf, "%s.kxe", out);
            out = outbuf;
        }
        if (!name && !g_linux) {
            const char *b = base_name(out);
            snprintf(namebuf, sizeof namebuf, "%.*s", (int)(strlen(b) - 4), b);
            name = namebuf;
        }
        for (int i = 0; i < srcs.n && !rc; i++) {
            char *o = malloc(1100);
            snprintf(o, 1100, "%s/%s.o", work, base_name(srcs.v[i]));
            rc = compile_one(srcs.v[i], o, work, 0);
            add(&objs, o);
            if (fl) fprintf(fl, "%s/%s.s\n%s/%s.k.s\n%s\n", work, base_name(srcs.v[i]), work, base_name(srcs.v[i]), o);
        }
        if (fl) fprintf(fl, "%s/prog.elf\n%s/ld.args\n", work, work);
        if (!rc) rc = g_linux ? link_linux(&objs, &libs, out) : link_prog(&objs, &libs, out, name, heap, work);
    }
    if (fl) fclose(fl);
    if (!keep) remove_tree(work);
    return rc;
}
