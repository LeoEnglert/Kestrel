/* KST-16: the verifier's rules (isolation-abi.md sections 4-8) on the
 * generated corpus of tests/verifier/gen_verify_cases.py: passing images that
 * cover every allowed pattern, and attack variants that must be rejected
 * with exactly the expected rule at the expected offset. */
#include "ktest.h"
#include "verifier/verifier.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "verify_cases.inc"
#define K_ARRAY_LEN(a) (sizeof(a) / sizeof((a)[0]))

/* Run the verifier on an exact-size heap copy (ASan catches overreads). */
static kv_result run(const unsigned char *bytes, unsigned len) {
    unsigned char *copy = malloc(len ? len : 1);
    memcpy(copy, bytes, len);
    kv_result r = kv_verify_code(copy, len, NULL, 0);
    free(copy);
    return r;
}

KTEST(corpus) {
    int bad = 0;
    unsigned per_rule[64] = {0};
    for (size_t i = 0; i < K_ARRAY_LEN(verify_cases); i++) {
        const struct verify_case *c = &verify_cases[i];
        kv_result r = run(c->bytes, c->len);
        if (c->expect == KV_OK) {
            if (r.rule != KV_OK) {
                bad++;
                fprintf(stderr, "  %s: expected accept, got %s at +%u\n", c->name, kv_rule_name(r.rule), r.offset);
            }
            continue;
        }
        per_rule[c->expect % 64]++;
        if (r.rule != (kv_rule)c->expect || r.offset != c->off) {
            if (bad++ < 40)
                fprintf(stderr, "  %s: expected %s at +%u, got %s at +%u\n", c->name,
                        kv_rule_name((kv_rule)c->expect), c->off, kv_rule_name(r.rule), r.offset);
        }
    }
    /* every rule has at least two attack variants (size rules are tested below) */
    unsigned missing = 0;
    for (int r = KV_R_DECODE; r <= KV_R_JS_TARGET; r++) {
        if (per_rule[r] < 2) { missing++; fprintf(stderr, "  rule %s: only %u attack variants\n", kv_rule_name((kv_rule)r), per_rule[r]); }
    }
    fprintf(stderr, "  corpus: %d passing, %d attack variants\n", VERIFY_CASES_OK, VERIFY_CASES_BAD);
    KCHECK_EQ(bad, 0);
    KCHECK_EQ(missing, 0);
}

/* ---- size and export rules ---------------------------------------------- */
KTEST(code_size_and_exports) {
    static uint8_t code[64];
    memset(code, 0xcc, sizeof code);
    memcpy(code, "\x41\xff\x17", 3);
    code[32] = 0x0f; code[33] = 0x0b; /* ud2 */
    KCHECK_EQ(run(code, 64).rule, KV_OK);
    KCHECK_EQ(run(code, 0).rule, KV_R_CODE_SIZE);
    KCHECK_EQ(run(code, 33).rule, KV_R_CODE_SIZE);
    const uint32_t ok[] = {0, 32};
    KCHECK_EQ(kv_verify_code(code, 64, ok, 2).rule, KV_OK);
    const uint32_t unaligned[] = {0, 33};
    kv_result r = kv_verify_code(code, 64, unaligned, 2);
    KCHECK_EQ(r.rule, KV_R_EXPORT);
    KCHECK_EQ(r.offset, 33);
    KCHECK_EQ(r.index, 1);
    const uint32_t outside[] = {64};
    KCHECK_EQ(kv_verify_code(code, 64, outside, 1).rule, KV_R_EXPORT);
    KCHECK_EQ(kv_verify_code(code, 64, outside, 0).rule, KV_OK); /* count 0: nothing to check */
}

/* ---- fail closed on the exact buffer boundary ---------------------------- */
KTEST(truncated_instruction_at_end) {
    /* bundle 0 + a bundle whose last bytes are a cut instruction */
    static const uint8_t tail[] = {0x48, 0xb8}; /* mov rax, imm64 without immediate */
    uint8_t code[64];
    memset(code, 0x90, sizeof code);
    memcpy(code, "\x41\xff\x17", 3);
    memset(code + 3, 0xcc, 29);
    memcpy(code + 62, tail, 2);
    KCHECK_EQ(run(code, sizeof code).rule, KV_R_BUNDLE_CROSS);
}

KTEST_MAIN()
