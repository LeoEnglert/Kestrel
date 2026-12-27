/* mkstore RUNTIME DIR PROGRAM.kxe...: the verify-once store (ADR-0011) for
 * the web disk. Kestrel verifies every program before its first start and
 * remembers the result; in the emulated PC of the web version that is slow
 * and nothing is remembered between visits. So the same verifier runs here,
 * when the disk is built, and DIR/HASH.cache (HASH of the runtime file, as in
 * runtime/loader/loader.c kld_use_verify_store) goes onto the disk. A program
 * that does not pass stops the build. */
#include "verifier/cache.h"
#include <stdio.h>
#include <stdlib.h>

static uint8_t *slurp(const char *path, size_t *n)
{
    FILE *f = fopen(path, "rb");
    if (!f) { perror(path); exit(1); }
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    rewind(f);
    uint8_t *d = malloc((size_t)len + 1);
    if (!d || fread(d, 1, (size_t)len, f) != (size_t)len) { perror(path); exit(1); }
    fclose(f);
    *n = (size_t)len;
    return d;
}

int main(int argc, char **argv)
{
    if (argc < 4) { fprintf(stderr, "usage: mkstore RUNTIME DIR PROGRAM.kxe...\n"); return 2; }
    size_t n;
    uint8_t *d = slurp(argv[1], &n), dg[32];
    char path[4096];
    kv_sha256_digest(d, n, dg);
    free(d);
    int p = snprintf(path, sizeof path - 40, "%s/", argv[2]);
    for (int i = 0; i < 16; i++) p += snprintf(path + p, 3, "%02x", dg[i]);
    snprintf(path + p, 8, ".cache");
    kv_cache *c = kv_cache_open(path);
    if (!c) { perror(path); return 1; }
    for (int i = 3; i < argc; i++) {
        d = slurp(argv[i], &n);
        kv_vrecord rec;
        kv_result r = kv_verify_image(d, n, &rec);
        if (r.rule != KV_OK) { fprintf(stderr, "mkstore: %s does not pass the verifier (rule %d)\n", argv[i], (int)r.rule); return 1; }
        if (kv_cache_put(c, &rec)) { fprintf(stderr, "mkstore: cannot write %s\n", path); return 1; }
        free(d);
    }
    printf("mkstore: %zu programs verified\n", kv_cache_count(c));
    kv_cache_close(c);
    return 0;
}
