/* Robustness test for the isolator's Wasm parser and validator (KST-22).
 *
 * The parser runs on attacker-controlled bytes: random strings, random bytes
 * behind a valid header and mutations of the committed modules must never
 * crash it (the validator only runs on modules that parse). Deterministic;
 * KV_FUZZ_ITERS overrides the iteration count. */
#include "ktest.h"
#include "isolator/wasm.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint64_t rng_state = 0x9e3779b97f4a7c15ull;
static uint64_t rnd(void)
{
    uint64_t x = rng_state;
    x ^= x >> 12; x ^= x << 25; x ^= x >> 27;
    rng_state = x;
    return x * 0x2545f4914f6cdd1dull;
}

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

KTEST(mutations_never_crash)
{
    size_t len;
    uint8_t *base = read_file("tests/isolator/data/loop.wasm", &len);
    KCHECK(base != NULL);
    if (!base) return;
    long iters = getenv("KV_FUZZ_ITERS") ? atol(getenv("KV_FUZZ_ITERS")) : 20000;
    unsigned accepted = 0;
    for (long it = 0; it < iters; it++) {
        uint8_t buf[512];
        size_t n = len;
        memcpy(buf, base, len);
        int kind = (int)(rnd() % 4);
        if (kind == 0) { for (size_t i = 0; i < n; i++) buf[i] = (uint8_t)rnd(); }
        else if (kind == 1) { n = 8 + rnd() % 60; for (size_t i = 8; i < n; i++) buf[i] = (uint8_t)rnd(); }
        else if (kind == 2) { n = 8 + rnd() % 200; }
        for (int k = (int)(rnd() % 5); k > 0; k--) buf[rnd() % n] = (uint8_t)rnd();
        wasm_module m;
        char err[128];
        size_t off;
        if (wasm_parse(buf, n, &m, err, sizeof err, &off) == 0) {
            if (wasm_validate(&m, err, sizeof err, &off) == 0) accepted++;
        }
        wasm_module_free(&m);
    }
    /* the unmutated module is accepted; most mutants are rejected */
    KCHECK(accepted > 0 && accepted < (unsigned)iters);
    free(base);
}

KTEST_MAIN()
