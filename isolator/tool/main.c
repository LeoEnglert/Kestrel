/* kestrel-iso: the Isolator command line tool (KST-23).
 *
 *     kestrel-iso [-v] [-n name] [-o out.kxe] module.wasm
 *
 * Translates a WebAssembly module ahead of time into a .kxe image of
 * isolated native code (see isolator/iso_wasm.h). The tool is untrusted
 * tooling: the loader still verifies every image it loads. */
#include "isolator/iso_wasm.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef KESTREL_ISO_TOOL_NAME
#define KESTREL_ISO_TOOL_NAME "kestrel-iso"
#endif

static void usage(FILE *out)
{
    fprintf(out, "usage: " KESTREL_ISO_TOOL_NAME " [-v] [--native-casts] [--map file] [-n name] [-o output.kxe] module.wasm\n"
                 "  -v            print the image layout to stderr\n"
                 "  --map file    write each function's code offset, size, index and name\n"
                 "  -n name       manifest name (default: the module's name section or file name)\n"
                 "  --native-casts  indirect calls through cast function pointers work as\n"
                 "                natively (no signature check; C such as GLib needs it)\n"
                 "  -o output     write the image here (default: input name with .kxe)\n");
}

static uint8_t *read_file(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    if (fseek(f, 0, SEEK_END)) { fclose(f); return NULL; }
    long n = ftell(f);
    if (n < 0 || fseek(f, 0, SEEK_SET)) { fclose(f); return NULL; }
    uint8_t *d = malloc((size_t)n + 1);
    if (d && fread(d, 1, (size_t)n, f) != (size_t)n) { free(d); d = NULL; }
    fclose(f);
    *len = d ? (size_t)n : 0;
    return d;
}

int main(int argc, char **argv)
{
    const char *out_path = NULL, *name = NULL;
    iso_wasm_options opt = { 0, NULL, 0, NULL };
    const char *in = NULL;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "-v")) opt.verbose = 1;
        else if (!strcmp(argv[i], "-n") && i + 1 < argc) name = argv[++i];
        else if (!strcmp(argv[i], "--native-casts")) opt.native_casts = 1;
        else if (!strcmp(argv[i], "--map") && i + 1 < argc) opt.map = argv[++i];
        else if (!strcmp(argv[i], "-o") && i + 1 < argc) out_path = argv[++i];
        else if (!strcmp(argv[i], "-h") || !strcmp(argv[i], "--help")) { usage(stdout); return 0; }
        else if (!in) in = argv[i];
        else { fprintf(stderr, KESTREL_ISO_TOOL_NAME ": unexpected argument %s\n", argv[i]); usage(stderr); return 2; }
    }
    if (!in) { usage(stderr); return 2; }
    size_t len;
    uint8_t *wasm = read_file(in, &len);
    if (!wasm) { fprintf(stderr, KESTREL_ISO_TOOL_NAME ": cannot read %s\n", in); return 1; }
    opt.name = name;
    char err[512];
    uint8_t *kxe;
    size_t kxe_size;
    if (iso_wasm_compile(wasm, len, &opt, &kxe, &kxe_size, err, sizeof err)) {
        fprintf(stderr, KESTREL_ISO_TOOL_NAME ": %s: %s\n", in, err);
        free(wasm);
        return 1;
    }
    free(wasm);
    char default_out[4096];
    if (!out_path) {
        snprintf(default_out, sizeof default_out, "%s", in);
        char *dot = strrchr(default_out, '.');
        if (dot && !strcmp(dot, ".wasm")) *dot = 0;
        strncat(default_out, ".kxe", sizeof default_out - strlen(default_out) - 1);
        out_path = default_out;
    }
    FILE *f = fopen(out_path, "wb");
    if (!f || fwrite(kxe, 1, kxe_size, f) != kxe_size) {
        fprintf(stderr, KESTREL_ISO_TOOL_NAME ": cannot write %s\n", out_path);
        if (f) fclose(f);
        free(kxe);
        return 1;
    }
    fclose(f);
    free(kxe);
    return 0;
}
