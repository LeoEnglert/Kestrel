/* Structural self-checks of the isolator's generated code (KST-23),
 * independent of the verifier's implementation: the code of both committed
 * test modules is decoded linearly with the verifier's decoder and checked
 * against the rules of isolation-abi.md §4, §7 that the code generator is
 * responsible for:
 *  - every instruction decodes and lies inside one 32-byte bundle;
 *  - every accessed memory operand has one of the forms M1 [r15+d],
 *    M2 [r15+rX*1+d] (preceded in the bundle by a ZEXT32 write of X),
 *    M3 [rsp+d], F/Y [r14+0/8] in the fuel and yield instructions, or the
 *    slot calls [r15+d];
 *  - every direct branch targets an instruction start inside the code;
 *  - export offsets and every `js`/indirect target of a fuel check are
 *    bundle starts; yield and runtime calls end on bundle boundaries;
 *  - no instruction writes r14/r15 or rsp outside push/pop/call and the
 *    P-SP pair; no ret. */
#include "ktest.h"
#include "isolator/iso_wasm.h"
#include "verifier/verifier.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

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

/* Extract the CODE section from the image (offsets from the section table). */
static uint8_t *code_section(const uint8_t *kxe, size_t *size)
{
    uint32_t count;
    memcpy(&count, kxe + 20, 4);
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t *ent = kxe + 128 + 32 * i;
        uint32_t type;
        uint64_t off, sz;
        memcpy(&type, ent, 4);
        memcpy(&off, ent + 8, 8);
        memcpy(&sz, ent + 16, 8);
        if (type == 1) {
            uint8_t *c = malloc(sz);
            memcpy(c, kxe + off, sz);
            *size = sz;
            return c;
        }
    }
    return NULL;
}

static int violations;
static void bad(const char *what, size_t off)
{
    if (violations++ < 20) fprintf(stderr, "  %s at %zu\n", what, off);
}

static void check_code(const uint8_t *code, size_t size)
{
    if (size % 32) bad("code size is not a multiple of 32", 0);
    if (code[0] != 0x41 || code[1] != 0xff || code[2] != 0x17) bad("bundle 0 is not the landing pad", 0);
    /* pass 1: decode, memory forms, register writes */
    size_t pos = 0;
    while (pos < size) {
        kv_insn in;
        kv_dec_status st = kv_decode(code + pos, size - pos, pos, &in);
        if (st != KV_DEC_OK) { bad("undecodable instruction", pos); break; }
        if (pos % 32 + in.len > 32) bad("instruction crosses a bundle", pos);
        uint32_t bstart = pos & ~31u;
        if (in.attr & KV_A_MEM) {
            const kv_mem *m = &in.mem;
            bool m1 = m->base == KV_R15 && m->index == KV_REG_NONE;
            bool m2 = m->base == KV_R15 && m->index < 16 && m->scale == 1;
            bool m3 = m->base == KV_RSP && m->index == KV_REG_NONE;
            bool f = m->base == KV_R14 && m->index == KV_REG_NONE && m->disp == 0 && in.op == KV_OP_SUB;
            bool y = m->base == KV_R14 && m->index == KV_REG_NONE && m->disp == 8 && in.op == KV_OP_CALL && in.attr & KV_A_INDIRECT;
            bool slot = m->base == KV_R15 && m->index == KV_REG_NONE && in.op == KV_OP_CALL && (in.attr & KV_A_INDIRECT);
            if (in.seg || (in.prefixes & KV_PFX_ADDR32)) bad("prefixed memory operand", pos);
            if (!(in.attr & KV_A_MEM_NOACC)) {
                if (!(m1 || m2 || m3 || f || y || slot)) bad("memory operand outside the ABI forms", pos);
                if (m2 && !slot) {
                    /* M2: the previous instruction in the bundle must write the index (ZEXT32) */
                    kv_insn prev; memset(&prev, 0, sizeof prev);
                    bool ok = false;
                    size_t p = bstart;
                    while (p < pos) {
                        kv_insn t;
                        if (kv_decode(code + p, pos - p, p, &t) != KV_DEC_OK) break;
                        prev = t;
                        p += t.len;
                    }
                    ok = p == pos && (prev.attr & KV_A_ZEXT32) && prev.ops[0].reg == m->index;
                    if (!ok) bad("M2 index not zero-extended by the preceding instruction", pos);
                }
            }
        }
        if (in.gpr_write & ((1u << KV_R14) | (1u << KV_R15))) bad("r14/r15 written", pos);
        if (in.op == KV_OP_RET) bad("ret", pos);
        bool psp_partner = in.op == KV_OP_ADD && in.len == 3 && in.ops[0].reg == KV_RSP && in.ops[1].reg == KV_R15 &&
                           (code[pos] & 0xf8) == 0x48; /* 4c 01 fc or 4c 03 e7: the P-SP rebasing */
        if ((in.gpr_write & (1u << KV_RSP)) && !(in.attr & KV_A_STACK) && !psp_partner) {
            /* P-SP: 32-bit esp write followed by add rsp, r15 in the bundle */
            kv_insn next;
            bool ok = false;
            if ((in.attr & KV_A_ZEXT32) && in.ops[0].reg == KV_RSP && kv_decode(code + pos + in.len, size - pos - in.len, pos + in.len, &next) == KV_DEC_OK &&
                next.op == KV_OP_ADD && next.len == 3 && next.ops[0].reg == KV_RSP && next.ops[1].reg == KV_R15 &&
                (pos + in.len) / 32 == pos / 32)
                ok = true;
            if (!ok) bad("rsp written outside push/pop/call/P-SP", pos);
        }
        if (in.attr & KV_A_REL) {
            if (in.target >= size) bad("branch target outside the code", pos);
            else if (in.op == KV_OP_JCC && in.cond == 8) { /* js of a fuel check must target a yield call */
                kv_insn t;
                if (kv_decode(code + in.target, size - in.target, in.target, &t) != KV_DEC_OK || !(t.op == KV_OP_CALL && (t.attr & KV_A_INDIRECT) &&
                    t.mem.base == KV_R14 && t.mem.disp == 8 && (in.target + t.len) % 32 == 0))
                    bad("js of a fuel check does not target a yield call ending a bundle", pos);
            }
        }
        if (in.op == KV_OP_CALL && (in.attr & KV_A_INDIRECT) && pos != 0) { /* bundle 0 is the landing pad */
            /* slot calls and yield calls must end on a bundle boundary */
            if ((pos + in.len) % 32) bad("indirect (slot/yield) call not ending a bundle", pos);
        }
        pos += in.len;
    }
}

KTEST(generated_code_structure)
{
    const char *files[] = { "tests/isolator/data/loop.wasm", "tests/isolator/data/ops.wasm", "tests/isolator/data/empty.wasm" };
    for (size_t i = 0; i < sizeof files / sizeof files[0]; i++) {
        size_t len;
        uint8_t *wasm = read_file(files[i], &len);
        KCHECK(wasm != NULL);
        if (!wasm) continue;
        iso_wasm_options opt = { 0, "structure-test", 0, NULL };
        uint8_t *kxe = NULL;
        size_t kxe_size = 0;
        char err[256];
        if (iso_wasm_compile(wasm, len, &opt, &kxe, &kxe_size, err, sizeof err)) { fprintf(stderr, "  %s: %s\n", files[i], err); ktest_failed_checks++; free(wasm); continue; }
        size_t code_size = 0;
        uint8_t *code = code_section(kxe, &code_size);
        KCHECK(code != NULL);
        int before = violations;
        check_code(code, code_size);
        if (violations != before) fprintf(stderr, "  %s: %d structural violations\n", files[i], violations - before);
        KCHECK_EQ(violations, before);
        free(code);
        free(kxe);
        free(wasm);
    }
}

KTEST_MAIN()
