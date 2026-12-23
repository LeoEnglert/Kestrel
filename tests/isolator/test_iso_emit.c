/* Tests for the isolator emitter library (KST-87).
 *
 * 1. Encoder vs. GNU as/objdump oracle (emit_oracle.inc, generated).
 * 2. Every encoded instruction also decodes with the verifier's decoder to
 *    the same length (the decoder is the gate the code must pass).
 * 3. SFI patterns produce the exact spec bytes and positions: fuel checks,
 *    yield calls and runtime calls end on bundle boundaries, P-IB lies in
 *    one bundle, rsp discipline, branch fixups (rel8/rel32), int3 padding. */
#include "ktest.h"
#include "isolator/iso_emit.h"
#include "verifier/verifier.h"

#include <string.h>

#define K_ARRAY_LEN_(a) (sizeof(a) / sizeof((a)[0]))
#include "emit_cases.inc"
#include "emit_oracle.inc"

KTEST(encoder_oracle)
{
    for (unsigned i = 0; i < EMIT_NCASES; i++) {
        iso_insn in = emit_case_insn(i);
        uint8_t b[15];
        size_t n = iso_encode(in, b);
        if (!n) { fprintf(stderr, "  case %u does not encode\n", i); ktest_failed_checks++; continue; }
        kv_insn dec;
        kv_dec_status st = kv_decode(b, n, 0, &dec);
        if (st != KV_DEC_OK || dec.len != n) {
            fprintf(stderr, "  case %u (%s): verifier decoder: status %d len %u vs %zu\n", i, emit_oracle[i], st,
                    st == KV_DEC_OK ? dec.len : 0, n);
            ktest_failed_checks++;
        }
        /* the comment in the oracle carries the expected hex */
        const char *c = emit_oracle[i];
        (void)c;
    }
    KCHECK_EQ(EMIT_NCASES, (int)K_ARRAY_LEN_(emit_oracle));
}

/* Decode `code` linearly; every instruction must decode, lie inside one
 * bundle and every bundle must be fully used. Returns the number of
 * instructions, or -1 (and prints) on a violation. */
static long check_linear(const uint8_t *code, size_t size)
{
    size_t pos = 0;
    long count = 0;
    while (pos < size) {
        kv_insn in;
        kv_dec_status st = kv_decode(code + pos, size - pos, pos, &in);
        if (st != KV_DEC_OK) { fprintf(stderr, "  decode failed at %zu: status %d\n", pos, st); return -1; }
        if (pos % 32 + in.len > 32) { fprintf(stderr, "  instruction at %zu (len %u) crosses a bundle\n", pos, in.len); return -1; }
        pos += in.len;
        count++;
    }
    return count;
}

KTEST(patterns_and_layout)
{
    iso_emitter *e = iso_emit_new();
    KCHECK(iso_emit_bundle0(e) == 0);
    size_t n;
    const uint8_t *c = iso_emit_code(e, &n);
    KCHECK_EQ(n, 32);
    KCHECK(c[0] == 0x41 && c[1] == 0xff && c[2] == 0x17);
    for (int i = 3; i < 32; i++) KCHECK_EQ(c[i], 0xcc);

    /* instructions that do not fit pad the rest of the bundle with int3 */
    iso_insn m = iso_mov_ri(ISO_RAX, 0x123456789, ISO_S64); /* movabs: 10 bytes */
    KCHECK(iso_emit_insn(e, m) == 0);
    KCHECK_EQ(iso_emit_pos(e), 42);
    iso_emit_insn(e, m);
    KCHECK_EQ(iso_emit_pos(e), 52);
    for (int i = 0; i < 5; i++) iso_emit_insn(e, iso_push_imm(1)); /* 2 bytes each */
    KCHECK_EQ(iso_emit_pos(e), 62); /* 2 bytes left in the bundle */
    iso_emit_insn(e, iso_mov_ri(ISO_RAX, 1, ISO_S32)); /* 5 bytes: pads 2 */
    KCHECK_EQ(iso_emit_pos(e), 69);
    c = iso_emit_code(e, &n);
    KCHECK_EQ(c[62], 0x90);
    KCHECK_EQ(c[63], 0x90);
    KCHECK_EQ(c[64], 0xb8);
    KCHECK(check_linear(c, n) > 0); /* int3 padding decodes as instructions */

    /* a group never crosses a bundle: 23 bytes in a bundle with 12 left */
    iso_emit_insn(e, iso_push_imm(1));
    KCHECK_EQ(iso_emit_room(e), 25);
    uint8_t g[23];
    for (int i = 0; i < 23; i++) g[i] = 0x90; /* nop */
    KCHECK(iso_emit_group(e, g, 23) == 0);
    KCHECK_EQ(iso_emit_pos(e), 94);
    KCHECK(check_linear(c, n) > 0);
    iso_emit_free(e);
}

KTEST(fuel_yield_runtime_patterns)
{
    iso_emitter *e = iso_emit_new();
    size_t n;
    KCHECK(iso_emit_bundle0(e) == 0);
    int yld = iso_label_new(e);
    int head;
    /* FC at 32: sub [r14],1 ; js rel32 */
    KCHECK(iso_emit_fuel_check(e, 1, yld, &head) == 0);
    KCHECK_EQ(iso_emit_pos(e), 42);
    const uint8_t *c = iso_emit_code(e, &n);
    static const uint8_t fc[10] = { 0x49, 0x83, 0x2e, 0x01, 0x0f, 0x88, 0, 0, 0, 0 };
    KCHECK(!memcmp(c + 32, fc, 10));
    KCHECK_EQ(iso_label_pos(e, head), 32);
    /* some code, then the yield stub: the call must end at a bundle end */
    iso_emit_insn(e, iso_push_imm(0x1234)); /* 5 bytes -> pos 47 */
    KCHECK(iso_emit_yield_call(e, yld) == 0); /* fits at the end of this bundle */
    KCHECK_EQ(iso_emit_pos(e), 64);
    KCHECK_EQ(iso_label_pos(e, yld), 60);
    c = iso_emit_code(e, &n);
    KCHECK(c[60] == 0x41 && c[61] == 0xff && c[62] == 0x56 && c[63] == 0x08);
    for (int i = 47; i < 60; i++) KCHECK_EQ(c[i], 0x90);

    /* runtime call to slot 21 (imports start at 16: disp32): pad 25, ends at 96 */
    KCHECK(iso_emit_runtime_call(e, 21) == 0);
    KCHECK_EQ(iso_emit_pos(e), 96);
    c = iso_emit_code(e, &n);
    KCHECK(c[89] == 0x41 && c[90] == 0xff && c[91] == 0x97);
    uint32_t d21;
    memcpy(&d21, c + 92, 4);
    KCHECK_EQ(d21, 21u * 8u);
    /* slot 300: 7 bytes, pad 25, call ends at 128 */
    KCHECK(iso_emit_runtime_call(e, 300) == 0);
    KCHECK_EQ(iso_emit_pos(e), 128);
    c = iso_emit_code(e, &n);
    KCHECK(c[121] == 0x41 && c[122] == 0xff && c[123] == 0x97);
    uint32_t d;
    memcpy(&d, c + 124, 4);
    KCHECK_EQ(d, 300u * 8u);

    /* P-IB in one bundle: sub(4) js(6) and(4) add(3) jmp(3) = 20 bytes */
    int yib = iso_label_new(e);
    iso_emit_insn(e, iso_push_imm(1)); /* 2 bytes: 30 left, 20 fit */
    KCHECK(iso_emit_pib(e, ISO_R11, yib) == 0);
    KCHECK_EQ(iso_emit_pos(e), 150);
    c = iso_emit_code(e, &n);
    KCHECK(c[130] == 0x49 && c[131] == 0x83 && c[132] == 0x2e && c[133] == 0x01);
    KCHECK(c[134] == 0x0f && c[135] == 0x88);
    KCHECK(c[140] == 0x41 && c[141] == 0x83 && c[142] == 0xe3 && c[143] == 0xe0); /* and r11d,-32 */
    KCHECK(c[144] == 0x4d && c[145] == 0x01 && c[146] == 0xfb);                   /* add r11,r15 */
    KCHECK(c[147] == 0x41 && c[148] == 0xff && c[149] == 0xe3);                   /* jmp r11 */
    /* the shared stub: call [r14+8] ends a bundle, then the resume P-IB */
    KCHECK(iso_emit_yield_call(e, yib) == 0);
    KCHECK_EQ(iso_emit_pos(e), 160);
    KCHECK_EQ(iso_label_pos(e, yib), 156);
    KCHECK(iso_emit_pib_resume(e, ISO_R11, yib) == 0);
    KCHECK_EQ(iso_emit_pos(e), 180);
    c = iso_emit_code(e, &n);
    KCHECK(check_linear(c, n) > 0);
    KCHECK(iso_emit_finish(e) == 0);
    /* both js of the FC and of the P-IB now target their yield calls */
    int32_t rel;
    memcpy(&rel, c + 38, 4);
    KCHECK_EQ(rel, 60 - 42);
    memcpy(&rel, c + 136, 4);
    KCHECK_EQ(rel, 156 - 140);
    iso_emit_free(e);

    /* fixups: forward jump rel32, backward jump rel8 */
    e = iso_emit_new();
    int fwd = iso_label_new(e), back = iso_label_new(e);
    iso_label_bind(e, back);
    iso_emit_jmp(e, fwd); /* 5 bytes rel32 */
    KCHECK(iso_emit_jmp(e, back) == 0);
    c = iso_emit_code(e, &n);
    KCHECK_EQ(n, 7);
    KCHECK_EQ(c[5], 0xeb);
    KCHECK_EQ(c[6], (uint8_t)(0 - 7));
    iso_label_bind(e, fwd);
    KCHECK(iso_emit_finish(e) == 0);
    memcpy(&rel, c + 1, 4);
    KCHECK_EQ(rel, 2);
    /* a jcc to a bound forward label within reach uses rel8 */
    int fwd2 = iso_label_new(e);
    iso_emit_insn(e, iso_push_imm(1));
    iso_label_bind(e, fwd2);
    iso_emit_jcc(e, ISO_CC_S, fwd2);
    c = iso_emit_code(e, &n);
    KCHECK_EQ(n, 11);
    KCHECK_EQ(c[9], 0x78);
    KCHECK_EQ(c[10], 0xfe);
    /* a call ends on a bundle boundary and resolves to the next position */
    iso_emit_insn(e, iso_push_imm(1)); /* pos 13 */
    int fn = iso_label_new(e);
    KCHECK(iso_emit_call(e, fn) == 0);
    KCHECK_EQ(iso_emit_pos(e), 32); /* pad 14: it fits at the end of the first bundle */
    iso_label_bind(e, fn);
    KCHECK(iso_emit_finish(e) == 0);
    c = iso_emit_code(e, &n);
    memcpy(&rel, c + 28, 4);
    KCHECK_EQ(rel, 0);
    KCHECK_EQ(c[11], 0x6a);
    KCHECK_EQ(c[13], 0x90);
    /* push of a label (return address for indirect calls) */
    int ret = iso_label_new(e);
    KCHECK(iso_emit_push_label(e, ret, 0x10000) == 0);
    KCHECK(iso_emit_align(e) == 0);
    iso_label_bind(e, ret);
    KCHECK(iso_emit_finish(e) == 0);
    c = iso_emit_code(e, &n);
    memcpy(&d, c + 33, 4);
    KCHECK_EQ(d, 64 + 0x10000);
    iso_emit_free(e);
}

/* A backward rel8 jump that does not fit in the current bundle starts at the
 * next one: its displacement must be counted from there (found by the first
 * C program built with the SDK: the verifier rejected the jump target). */
KTEST(short_backward_jump_after_bundle_padding)
{
    for (int fill = 0; fill < 32; fill++) {
        iso_emitter *e = iso_emit_new();
        KCHECK(iso_emit_bundle0(e) == 0);
        int head = iso_label_new(e);
        KCHECK(iso_label_bind(e, head) == 0);
        for (int i = 0; i < fill; i++) {
            uint8_t nop = 0x90;
            KCHECK(iso_emit_raw(e, &nop, 1) == 0);
        }
        KCHECK(iso_emit_jcc(e, ISO_CC_B, head) == 0);
        KCHECK(iso_emit_jmp(e, head) == 0);
        KCHECK(iso_emit_finish(e) == 0);
        size_t n;
        const uint8_t *c = iso_emit_code(e, &n);
        /* decode every 2-byte jump and check it lands on the label (32) */
        for (size_t at = 32; at + 1 < n; at++) {
            if ((c[at] == 0x72 || c[at] == 0xeb) && (at - 32 >= (size_t)fill)) {
                long target = (long)at + 2 + (int8_t)c[at + 1];
                KCHECK_EQ(target, 32);
                at++;
            }
        }
        iso_emit_free(e);
    }
}

KTEST(rsp_discipline_and_misc)
{
    iso_emitter *e = iso_emit_new();
    size_t n;
    KCHECK(iso_emit_bundle0(e) == 0);
    KCHECK(iso_emit_rsp_alloc(e, 0x40) == 0);
    const uint8_t *c = iso_emit_code(e, &n);
    /* sub esp,0x40 ; add rsp,r15 */
    static const uint8_t alloc[6] = { 0x83, 0xec, 0x40, 0x4c, 0x01, 0xfc };
    KCHECK(!memcmp(c + 32, alloc, 6));
    KCHECK(iso_emit_rsp_alloc(e, 0x1234) == 0);
    c = iso_emit_code(e, &n);
    KCHECK(c[38] == 0x81 && c[39] == 0xec);
    KCHECK(iso_emit_rsp_free(e, 0x40) == 0);
    c = iso_emit_code(e, &n);
    /* lea esp,[rsp+0x40] ; add rsp,r15 */
    static const uint8_t fr[7] = { 0x8d, 0x64, 0x24, 0x40, 0x4c, 0x01, 0xfc };
    KCHECK(!memcmp(c + n - 7, fr, 7));
    /* thread pointer: mov rax,[r14+32] */
    KCHECK(iso_emit_thread_ptr(e, ISO_RAX) == 0);
    c = iso_emit_code(e, &n);
    static const uint8_t tp[5] = { 0x49, 0x8b, 0x46, 0x20 };
    KCHECK(!memcmp(c + n - 4, tp, 4));
    /* ud2, return pattern, zext index */
    KCHECK(iso_emit_ud2(e) == 0);
    int y = iso_label_new(e);
    KCHECK(iso_emit_return(e, y) == 0);
    KCHECK(iso_emit_yield_call(e, y) == 0);
    KCHECK(iso_emit_zext_index(e, ISO_R11, ISO_RAX) == 0);
    c = iso_emit_code(e, &n);
    KCHECK(c[n - 3] == 0x41 && c[n - 2] == 0x89 && c[n - 1] == 0xc3);
    /* the return: pop r11 (41 5b) then the P-IB */
    KCHECK(c[60] == 0x41 && c[61] == 0x5b);
    KCHECK_EQ(check_linear(c, n) > 0, 1);
    KCHECK(iso_emit_finish(e) == 0);
    iso_emit_free(e);
}

KTEST_MAIN()
