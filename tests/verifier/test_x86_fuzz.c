/* Robustness test for the verifier's x86-64 decoder (KST-15).
 *
 * Feeds random and systematically enumerated byte strings to kv_decode and
 * checks structural invariants. Every input lives in a malloc'ed buffer of
 * exactly `avail` bytes, so under `make test-asan` any read past the end is
 * caught. Deterministic (fixed seeds); KV_FUZZ_ITERS overrides the count. */
#include "ktest.h"
#include "verifier/verifier.h"

#include <stdint.h>

static uint64_t rng_state = 0x9e3779b97f4a7c15ull;
static uint64_t rnd(void)
{
    uint64_t x = rng_state; /* xorshift64* */
    x ^= x >> 12; x ^= x << 25; x ^= x >> 27;
    rng_state = x;
    return x * 0x2545f4914f6cdd1dull;
}

static int violations;
#define INV(c) do { if (!(c)) { if (violations++ < 10) fprintf(stderr, "  invariant failed: %s\n", #c); } } while (0)

static int check_one(const uint8_t *src, size_t avail, uint64_t addr)
{
    uint8_t *buf = malloc(avail ? avail : 1);
    memcpy(buf, src, avail);
    kv_insn in, again;
    kv_dec_status st = kv_decode(buf, avail, addr, &in);
    INV(st == KV_DEC_OK || st == KV_DEC_TRUNCATED || st == KV_DEC_UNSUPPORTED);
    if (st != KV_DEC_OK) {
        INV(in.len == 0 && in.mn == NULL && in.attr == 0);
        free(buf);
        return 0;
    }
    INV(in.len >= 1 && in.len <= 15 && in.len <= avail);
    INV(in.mn != NULL && in.op != KV_OP_INVALID);
    INV(in.nops <= 4);
    for (int i = 0; i < in.nops; i++) {
        const kv_operand *o = &in.ops[i];
        INV(o->kind >= KV_OPK_REG && o->kind <= KV_OPK_REL);
        if (o->kind == KV_OPK_REG) {
            INV(o->reg < (o->rclass == KV_RC_GPR8H ? 4 : 16));
            INV(o->rclass <= KV_RC_XMM);
        }
        if (o->kind == KV_OPK_MEM) INV(in.attr & KV_A_MEM);
    }
    if (in.attr & KV_A_MEM) {
        INV(in.mem.base < 16 || in.mem.base == KV_REG_RIP || in.mem.base == KV_REG_NONE);
        INV(in.mem.index < 16 || in.mem.index == KV_REG_NONE);
        INV(in.mem.index != KV_RSP);
        INV(in.mem.scale == 1 || in.mem.scale == 2 || in.mem.scale == 4 || in.mem.scale == 8);
        INV(in.mem.size <= KV_MAX_ACCESS);
        INV(!(in.attr & KV_A_MEM_NOACC) || in.mem.size == 0);
        if (in.mem.base < 16) INV(in.gpr_read & (1u << in.mem.base));
    } else {
        INV(in.seg == KV_SEG_NONE && !(in.prefixes & (KV_PFX_ADDR32 | KV_PFX_LOCK)));
    }
    if (in.attr & KV_A_ZEXT32) {
        INV(in.ops[0].kind == KV_OPK_REG && in.ops[0].rclass == KV_RC_GPR && in.ops[0].size == 4);
        INV(in.gpr_write & (1u << in.ops[0].reg));
    }
    if (in.attr & KV_A_REL) INV(in.target == addr + in.len + (uint64_t)in.rel);
    if (in.attr & KV_A_STACK) INV((in.gpr_write & (1u << KV_RSP)) && (in.gpr_read & (1u << KV_RSP)));
    if (in.op == KV_OP_JMP || in.op == KV_OP_CALL) INV(!!(in.attr & KV_A_REL) != !!(in.attr & KV_A_INDIRECT));
    char mn[32];
    INV(kv_mnemonic(&in, mn, sizeof mn)[0] != 0);

    /* The result depends only on the first len bytes ... */
    INV(kv_decode(buf, in.len, addr, &again) == KV_DEC_OK);
    INV(memcmp(&in, &again, sizeof in) == 0);
    /* ... and every shorter prefix is reported as truncated. */
    for (size_t k = 0; k < in.len; k++) INV(kv_decode(buf, k, addr, &again) == KV_DEC_TRUNCATED);
    free(buf);
    return 1;
}

static long iters(long dflt)
{
    const char *e = getenv("KV_FUZZ_ITERS");
    return e ? atol(e) : dflt;
}

KTEST(random_buffers)
{
    long n = iters(200000), ok = 0;
    uint8_t b[24];
    for (long i = 0; i < n; i++) {
        for (size_t j = 0; j < sizeof b; j++) b[j] = (uint8_t)rnd();
        /* bias towards prefixes / escape bytes, which steer the decoder */
        static const uint8_t steer[] = { 0x66, 0xf2, 0xf3, 0xf0, 0x67, 0x2e, 0x64, 0x48, 0x41, 0x0f, 0x0f, 0x38, 0x3a };
        size_t k = rnd() % 4;
        for (size_t j = 0; j < k; j++) b[rnd() % 4] = steer[rnd() % sizeof steer];
        ok += check_one(b, rnd() % 18, rnd());
    }
    fprintf(stderr, "  random: %ld of %ld decoded OK\n", ok, n);
    KCHECK_EQ(violations, 0);
}

KTEST(exhaustive_two_byte_heads)
{
    /* every 2-byte head, plus 0F/0F38/0F3A followed by every 2-byte tail,
     * each completed with a few fill patterns */
    static const uint8_t fills[3] = { 0x00, 0xff, 0x25 };
    uint8_t b[16];
    long ok = 0;
    for (int f = 0; f < 3; f++) {
        for (unsigned h = 0; h < 65536; h++) {
            memset(b, fills[f], sizeof b);
            b[0] = (uint8_t)(h >> 8);
            b[1] = (uint8_t)h;
            ok += check_one(b, 15, 0x1000);
        }
    }
    static const uint8_t esc[3][2] = { { 0x0f, 0 }, { 0x0f, 0x38 }, { 0x0f, 0x3a } };
    for (int e = 0; e < 3; e++) {
        size_t n = e ? 2 : 1;
        for (unsigned h = 0; h < 65536; h++) {
            memset(b, 0x11, sizeof b);
            memcpy(b, esc[e], n);
            b[n] = (uint8_t)(h >> 8);
            b[n + 1] = (uint8_t)h;
            ok += check_one(b, 15, 0);
            b[0] = 0x66; /* same with a 66 prefix in front */
            memcpy(b + 1, esc[e], n);
            b[n + 1] = (uint8_t)(h >> 8);
            b[n + 2] = (uint8_t)h;
            ok += check_one(b, 15, 0);
        }
    }
    fprintf(stderr, "  exhaustive heads: %ld decoded OK\n", ok);
    KCHECK_EQ(violations, 0);
}

KTEST_MAIN()
