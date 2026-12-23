/* KST-17: mutation fuzzer for the verifier (KST-16).
 *
 * Starts from the passing images of the corpus (tests/verifier/verify_cases.inc)
 * and applies random mutations: byte flips, byte substitution from a
 * dictionary of "interesting" opcodes/prefixes, immediate patching, copying
 * and swapping of 32-byte bundles, truncation. Every mutant is verified on an
 * exact-size heap copy (ASan catches overreads). Invariants:
 *   - the verifier never crashes, hangs or reads past the buffer;
 *   - a result is KV_OK or a known rule with offset < size;
 *   - the result is deterministic;
 *   - purely random code is never accepted (fail closed); a mutant that is
 *     still accepted is counted (mutations of immediates, padding or dead
 *     code may legitimately pass) and dumped when KV_FUZZ_VERBOSE is set.
 * Default run is short; KV_FUZZ_ITERS=<n> selects a long run. */
#include "ktest.h"
#include "verifier/verifier.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "verify_cases.inc"
#define K_ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))

static uint64_t rng_state = 0x5eed12345678ull;
static uint32_t rnd(void) {
    uint64_t x = rng_state; /* xorshift64* */
    x ^= x >> 12; x ^= x << 25; x ^= x >> 27;
    rng_state = x;
    return (uint32_t)(x * 0x2545f4914f6cdd1dull >> 32);
}

static const struct verify_case *valid_case(unsigned i) {
    unsigned k = 0;
    for (size_t j = 0; j < K_ARRAY_LEN(verify_cases); j++) {
        if (verify_cases[j].expect == KV_OK && k++ == i) return &verify_cases[j];
    }
    return NULL;
}

static unsigned n_valid(void) {
    unsigned n = 0;
    for (size_t j = 0; j < K_ARRAY_LEN(verify_cases); j++) n += verify_cases[j].expect == KV_OK;
    return n;
}

static size_t maxlen(size_t a, size_t b) { return a > b ? a : b; }
static long violations;
#define INV(c) do { if (!(c)) { violations++; fprintf(stderr, "  invariant failed: %s\n", #c); } } while (0)

static kv_result verify_copy(const uint8_t *b, size_t n) {
    uint8_t *copy = malloc(n ? n : 1);
    memcpy(copy, b, n);
    kv_result r = kv_verify_code(copy, n, NULL, 0);
    kv_result again = kv_verify_code(copy, n, NULL, 0);
    INV(r.rule == again.rule && r.offset == again.offset);
    free(copy);
    return r;
}

static void check_result(kv_result r, size_t n) {
    INV(r.rule >= KV_OK && r.rule <= KV_R_NOMEM);
    if (r.rule != KV_OK) INV(r.offset < n || r.rule == KV_R_CODE_SIZE || r.rule == KV_R_NOMEM);
    if (r.rule != KV_OK) INV(strlen(kv_rule_name(r.rule)) > 2 && strlen(kv_rule_text(r.rule)) > 2);
}

static const uint8_t dict[] = {
    0x0f, 0xff, 0x41, 0x45, 0x49, 0x4c, 0x4d, 0x66, 0x67, 0x64, 0x65, 0xf0, 0xf2, 0xf3,
    0x0b, 0x05, 0x07, 0xc3, 0xc2, 0x90, 0xcc, 0x48, 0x83, 0x81, 0x89, 0x8b, 0x2e, 0x56, 0x17,
    0x74, 0x78, 0x7a, 0x80, 0xe8, 0xe9, 0xeb, 0x01, 0x00, 0xff, 0x7f, 0x1f, 0x38, 0x3a, 0x0f,
};

static void mutate(uint8_t *code, size_t n) {
    unsigned kind = rnd() % 10;
    size_t i = rnd() % n;
    switch (kind) {
    case 0: code[i] ^= (uint8_t)(1u << (rnd() % 8)); break;
    case 1: code[i] = dict[rnd() % sizeof dict]; break;
    case 2: code[i] = (uint8_t)rnd(); break;
    case 3: { /* patch an immediate-looking byte: any byte, biased to small values */
        uint8_t v = (uint8_t)(rnd() % 8 ? rnd() % 16 : rnd());
        code[i] = v;
        break;
    }
    case 4: { /* copy one bundle over another */
        size_t a = (rnd() % (n / 32)) * 32, b = (rnd() % (n / 32)) * 32;
        memmove(code + a, code + b, 32);
        break;
    }
    case 5: { /* swap two bundles */
        uint8_t tmp[32];
        size_t a = (rnd() % (n / 32)) * 32, b = (rnd() % (n / 32)) * 32;
        memcpy(tmp, code + a, 32); memcpy(code + a, code + b, 32); memcpy(code + b, tmp, 32);
        break;
    }
    case 6: { /* replace an instruction with a dictionary-run (prefix storm) */
        size_t len = rnd() % 8 + 1;
        for (size_t k = 0; k < len && i + k < n; k++) code[i + k] = dict[rnd() % sizeof dict];
        break;
    }
    case 7: { /* zero / 0xcc fill a range inside one bundle */
        size_t len = rnd() % 32 + 1;
        for (size_t k = 0; k < len && i + k < n; k++) code[i + k] = (rnd() & 1) ? 0 : 0xcc;
        break;
    }
    case 8: code[i] = code[rnd() % n]; break; /* duplicate a byte */
    default: { /* shift a bundle's bytes by one (breaks instruction boundaries) */
        size_t a = (rnd() % (n / 32)) * 32;
        uint8_t tmp[32];
        memcpy(tmp, code + a, 32);
        unsigned s = rnd() % 31 + 1;
        memcpy(code + a, tmp + s, 32 - s);
        memcpy(code + a + 32 - s, tmp, s);
        break;
    }
    }
}

KTEST(mutants) {
    unsigned nv = n_valid();
    KCHECK(nv >= 5);
    long iters = 20000;
    const char *e = getenv("KV_FUZZ_ITERS");
    if (e) iters = atol(e);
    bool verbose = getenv("KV_FUZZ_VERBOSE") != NULL;
    long accepted = 0, rejected = 0;
    uint32_t per_rule[64] = {0};
    size_t max_len = 0;
    for (unsigned j = 0; j < nv; j++) max_len = maxlen(max_len, valid_case(j)->len);
    uint8_t *code = malloc(max_len);
    for (long it = 0; it < iters; it++) {
        const struct verify_case *c = valid_case(rnd() % nv);
        size_t n = c->len;
        /* occasionally truncate to a smaller bundle multiple (never below 32) */
        if (rnd() % 8 == 0) n = 32 + (rnd() % (n / 32)) * 32;
        memcpy(code, c->bytes, n);
        unsigned nmut = 1 + rnd() % 3;
        for (unsigned m = 0; m < nmut; m++) mutate(code, n);
        kv_result r = verify_copy(code, n);
        check_result(r, n);
        if (r.rule == KV_OK) {
            accepted++;
            if (verbose && accepted <= 20) {
                fprintf(stderr, "  accepted mutant of %s (%u bytes):", c->name, (unsigned)n);
                for (size_t k = 0; k < n && k < 96; k++) fprintf(stderr, " %02x", code[k]);
                fprintf(stderr, "\n");
            }
        } else {
            rejected++;
            per_rule[r.rule % 64]++;
        }
    }
    fprintf(stderr, "  mutants: %ld rejected, %ld still accepted, %ld invariant violations\n",
            rejected, accepted, violations);
    for (int r = KV_R_DECODE; r <= KV_R_JS_TARGET; r++)
        if (per_rule[r]) fprintf(stderr, "    %-22s %u\n", kv_rule_name((kv_rule)r), per_rule[r]);
    KCHECK_EQ(violations, 0);
    KCHECK(rejected > accepted); /* the overwhelming majority must be caught */
    free(code);
}

KTEST(random_code_is_never_accepted) {
    /* bundle 0 + random bytes: fail closed */
    long iters = 50000, accepted = 0;
    const char *e = getenv("KV_FUZZ_ITERS");
    if (e) iters = atol(e) / 4 + 1000;
    uint8_t code[128];
    for (long it = 0; it < iters; it++) {
        size_t n = 32 * (2 + rnd() % 3); /* bundle 0 + 2..4 random bundles */
        for (size_t k = 0; k < n; k++) code[k] = (uint8_t)(rnd() >> 13);
        /* bias some bytes to the pattern bytes so near-valid images occur */
        if (rnd() % 3 == 0) for (size_t k = 0; k < 6; k++) code[rnd() % n] = dict[rnd() % sizeof dict];
        memcpy(code, "\x41\xff\x17", 3);
        memset(code + 3, 0xcc, 29);
        kv_result r = verify_copy(code, n);
        check_result(r, n);
        if (r.rule == KV_OK) {
            accepted++;
            fprintf(stderr, "  ACCEPTED random image (%zu bytes):", n);
            for (size_t k = 0; k < n; k++) fprintf(stderr, " %02x", code[k]);
            fprintf(stderr, "\n");
        }
    }
    fprintf(stderr, "  random images: %ld checked, %ld accepted\n", iters, accepted);
    KCHECK_EQ(violations, 0);
    KCHECK_EQ(accepted, 0);
}

KTEST_MAIN()
