/* KST-220: kv_verify_chunk, the check of dynamic (JIT) code before it is
 * installed (isolation-abi.md §12). The chunk is two bundles: an entry with
 * a fuel check, `mov eax, 7` and a masked return, then a bundle that ends
 * with the yield call both fuel checks jump to. */
#include "ktest.h"
#include "verifier/verifier.h"

#include <string.h>

#define AT 0x2000u

static uint8_t g_chunk[64];

static void build(void)
{
    static const uint8_t b0[] = {
        0x49, 0x83, 0x2e, 0x01,       /* 0:  sub qword [r14], 1 */
        0x78, 54,                     /* 4:  js +54 -> 60 (yield) */
        0xb8, 0x07, 0x00, 0x00, 0x00, /* 6:  mov eax, 7 */
        0x41, 0x5b,                   /* 11: pop r11 */
        0x49, 0x83, 0x2e, 0x01,       /* 13: sub qword [r14], 1 */
        0x78, 41,                     /* 17: js +41 -> 60 */
        0x41, 0x83, 0xe3, 0xe0,       /* 19: and r11d, -32 */
        0x4d, 0x01, 0xfb,             /* 23: add r11, r15 */
        0x41, 0xff, 0xe3,             /* 26: jmp r11 */
        0x90, 0x90, 0x90,             /* 29 */
    };
    memset(g_chunk, 0x90, sizeof g_chunk);
    memcpy(g_chunk, b0, sizeof b0);
    static const uint8_t y[] = {0x41, 0xff, 0x56, 0x08}; /* 60: call [r14+8] */
    memcpy(g_chunk + 60, y, sizeof y);
}

/* verified code outside the chunk: bundle 0x1000 starts with a fuel check,
 * bundle 0x1020 with a nop, 0x3000 (forward) with a nop */
static uint8_t g_fc[32] = {0x49, 0x83, 0x2e, 0x01, 0x78, 0x00};
static uint8_t g_nop[32];

static const uint8_t *outside(void *ctx, uint32_t off)
{
    (void)ctx;
    if (off == 0x1000) return g_fc;
    if (off == 0x1020 || off == 0x3000) return g_nop;
    return NULL;
}

/* a jmp rel32 at chunk offset 32 to code offset t */
static kv_rule jump_to(uint32_t t)
{
    build();
    int32_t rel = (int32_t)(t - (AT + 32 + 5));
    g_chunk[32] = 0xe9;
    memcpy(g_chunk + 33, &rel, 4);
    return kv_verify_chunk(g_chunk, sizeof g_chunk, AT, outside, NULL).rule;
}

KTEST(chunk_accepts_valid_code)
{
    memset(g_nop, 0x90, sizeof g_nop);
    build();
    KCHECK_EQ(kv_verify_chunk(g_chunk, sizeof g_chunk, AT, outside, NULL).rule, KV_OK);
}

KTEST(chunk_rejects_ret_and_bad_placement)
{
    build();
    g_chunk[6] = 0xc3; /* ret instead of mov eax, 7 */
    memset(g_chunk + 7, 0x90, 4);
    kv_result r = kv_verify_chunk(g_chunk, sizeof g_chunk, AT, outside, NULL);
    KCHECK_EQ(r.rule, KV_R_RET);
    KCHECK_EQ(r.offset, AT + 6);
    build();
    KCHECK_EQ(kv_verify_chunk(g_chunk, sizeof g_chunk, AT + 1, outside, NULL).rule, KV_R_CODE_SIZE);
    KCHECK_EQ(kv_verify_chunk(g_chunk, 48, AT, outside, NULL).rule, KV_R_CODE_SIZE);
    KCHECK_EQ(kv_verify_chunk(g_chunk, sizeof g_chunk, 0, outside, NULL).rule, KV_R_CODE_SIZE);
}

KTEST(chunk_branches_out)
{
    memset(g_nop, 0x90, sizeof g_nop);
    KCHECK_EQ(jump_to(0x1000), KV_OK);                 /* backward to a fuel check */
    KCHECK_EQ(jump_to(0x1020), KV_R_BACKWARD);         /* backward, no fuel check */
    KCHECK_EQ(jump_to(0x3000), KV_OK);                 /* forward to a bundle start */
    KCHECK_EQ(jump_to(0x3004), KV_R_BRANCH_TARGET);    /* not a bundle start */
    KCHECK_EQ(jump_to(0x4000), KV_R_BRANCH_TARGET);    /* not verified code */
}

KTEST(chunk_internal_rules)
{
    build();
    g_chunk[5] = 50; /* the js no longer targets the yield call */
    KCHECK_EQ(kv_verify_chunk(g_chunk, sizeof g_chunk, AT, outside, NULL).rule, KV_R_JS_TARGET);
    build();
    g_chunk[0x18] = 0xf3; /* add r11, r14 instead of r15 */
    KCHECK(kv_verify_chunk(g_chunk, sizeof g_chunk, AT, outside, NULL).rule != KV_OK);
}

KTEST_MAIN()
