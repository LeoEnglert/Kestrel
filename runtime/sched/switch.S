/* Kestrel scheduler: x86-64 context switch and fuel yield stub (KST-5/7).
 *
 * ---- Context switch ABI -----------------------------------------------------
 *   void k_ctx_switch(void **save_sp, void *load_sp);
 *
 * A suspended context is just a stack pointer. The stack it points to holds
 * (low -> high address):
 *
 *     sp+0   u32 MXCSR            sp+4  u16 x87 control word, 2 bytes pad
 *     sp+8   r15
 *     sp+16  r14     (DCB pointer of isolated code survives a switch)
 *     sp+24  r13
 *     sp+32  r12
 *     sp+40  rbx
 *     sp+48  rbp
 *     sp+56  return address
 *
 * k_ctx_switch pushes the callee-saved state of the caller (System V: rbx,
 * rbp, r12-r15, MXCSR control bits, x87 control word), stores rsp to
 * *save_sp, loads load_sp and pops the same frame. Caller-saved registers are
 * clobbered as for any call; the direction flag is clear on both sides (ABI).
 * The xmm registers are all caller-saved, so nothing else needs saving.
 * Cost: 6 pushes/pops + stmxcsr/ldmxcsr + fnstcw/fldcw, no syscalls.
 *
 * A NEW context is built by sched (stack.c / sched.c, see task_init_stack)
 * with the same frame: return address = k_ctx_trampoline, r12 = argument,
 * r13 = C entry function (must not return), and sp+56 at stack_top - 8 so that
 * the trampoline starts with rsp 16-byte aligned.
 *
 * CET shadow stacks are incompatible with this switch; this object has no
 * GNU property note, so the linker does not mark the binary SHSTK-capable.
 */
#include "sched/dcb.h"

    .text

    .globl  k_ctx_switch
    .type   k_ctx_switch, @function
    .p2align 4
k_ctx_switch:
    .cfi_startproc
    pushq   %rbp
    .cfi_adjust_cfa_offset 8
    pushq   %rbx
    .cfi_adjust_cfa_offset 8
    pushq   %r12
    .cfi_adjust_cfa_offset 8
    pushq   %r13
    .cfi_adjust_cfa_offset 8
    pushq   %r14
    .cfi_adjust_cfa_offset 8
    pushq   %r15
    .cfi_adjust_cfa_offset 8
    subq    $8, %rsp
    .cfi_adjust_cfa_offset 8
    stmxcsr (%rsp)
    fnstcw  4(%rsp)
    movq    %rsp, (%rdi)
    /* ---- now on the other stack ---- */
    movq    %rsi, %rsp
    ldmxcsr (%rsp)
    fldcw   4(%rsp)
    addq    $8, %rsp
    popq    %r15
    popq    %r14
    popq    %r13
    popq    %r12
    popq    %rbx
    popq    %rbp
    ret
    .cfi_endproc
    .size   k_ctx_switch, .-k_ctx_switch

/* First code run by a new context: call r13(r12). The entry never returns.
 * Unwinding stops here (no caller). */
    .globl  k_ctx_trampoline
    .type   k_ctx_trampoline, @function
    .p2align 4
k_ctx_trampoline:
    .cfi_startproc
    .cfi_undefined rip
    xorl    %ebp, %ebp
    movq    %r12, %rdi
    call    *%r13
    ud2
    .cfi_endproc
    .size   k_ctx_trampoline, .-k_ctx_trampoline

/* ---- Fuel yield stub (KST-85) -----------------------------------------------
 * Called by isolated code when `sub qword [r14+K_DCB_FUEL],1` went negative
 * (see sched/dcb.h for the call-site contract and isolation-abi.md §8.2).
 *
 * The domain stack is domain-writable memory: another task of the same domain
 * may rewrite every byte on it at any time. Therefore the stub
 *   1. reads the return address from [rsp] exactly ONCE into the TCB
 *      (r14, runtime-private memory) and records the domain rsp;
 *   2. computes the resume target B + (ra & ~31) (B = trusted copy in the TCB;
 *      unmasked ra only for a TCB without a window, i.e. trusted code);
 *   3. switches to the TCB's private runtime stack BEFORE saving anything,
 *      then saves rflags, all GPRs, xmm0-15, MXCSR and the x87 CW there,
 *      establishes the C ABI and calls k_fuel_exhausted(r14), which yields;
 *   4. restores everything from private memory, reloads r15 from the TCB's
 *      trusted copy of B, puts the domain rsp back and resumes with
 *      `jmp qword ptr [r14+K_TC_RESUME]`: no register is clobbered and the
 *      target is confined to the window, whatever a racing task wrote.
 * Nothing below the stack switch reads domain memory.
 *
 * Private frame (rbp = rsp after the switch, CFA of the CALL into the stub):
 *   rbp-8 rflags, -16 rax, -24 rcx, -32 rdx, -40 rbx, -48 rbp(dom), -56 rsi,
 *   -64 rdi, -72 r8 ... -168 r11 (r10/r11 taken from the TCB copies), then
 *   (16-aligned) xmm0-15 (256 bytes), saved MXCSR, saved x87 CW, scratch.
 */
    .globl  k_fuel_yield_stub
    .type   k_fuel_yield_stub, @function
    .p2align 4
k_fuel_yield_stub:
    .cfi_startproc
    endbr64                 /* reached by an indirect call (IBT) */
    /* 1-2: everything below reads domain memory exactly once ([rsp]). */
    movq    %r11, K_TC_SAVE_R11(%r14)
    movq    %r10, K_TC_SAVE_R10(%r14)
    movq    (%rsp), %r11                    /* ra, read once */
    leaq    8(%rsp), %r10
    movq    %r10, K_TC_DOM_RSP(%r14)        /* domain rsp of the resume */
    movq    %r11, K_TC_RESUME(%r14)         /* unmasked target (no window) */
    movq    K_TC_BASE(%r14), %r10           /* B, trusted */
    testq   %r10, %r10
    jz      1f
    andl    $-32, %r11d                     /* r11 = ra & 0xffffffe0 */
    addq    %r10, %r11
    movq    %r11, K_TC_RESUME(%r14)         /* B + (ra & ~31): a bundle start */
1:
    /* 3: private runtime stack; from here on rsp is trusted memory. */
    movq    K_TC_PRIVATE_TOP(%r14), %rsp
    .cfi_def_cfa_offset 0
    pushfq                                   /* rbp-8 */
    pushq   %rax
    pushq   %rcx
    pushq   %rdx
    pushq   %rbx
    .cfi_offset rbx, -40
    pushq   %rbp
    .cfi_offset rbp, -48
    pushq   %rsi
    pushq   %rdi
    pushq   %r8
    pushq   %r9
    pushq   K_TC_SAVE_R10(%r14)              /* original r10 */
    pushq   K_TC_SAVE_R11(%r14)              /* original r11 */
    pushq   %r12
    .cfi_offset r12, -136
    pushq   %r13
    .cfi_offset r13, -144
    pushq   %r14
    .cfi_offset r14, -152
    pushq   %r15
    .cfi_offset r15, -160
    movq    %rsp, %rbp
    .cfi_def_cfa_register rbp
    andq    $-16, %rsp
    subq    $272, %rsp
    movdqa  %xmm0, 0(%rsp)
    movdqa  %xmm1, 16(%rsp)
    movdqa  %xmm2, 32(%rsp)
    movdqa  %xmm3, 48(%rsp)
    movdqa  %xmm4, 64(%rsp)
    movdqa  %xmm5, 80(%rsp)
    movdqa  %xmm6, 96(%rsp)
    movdqa  %xmm7, 112(%rsp)
    movdqa  %xmm8, 128(%rsp)
    movdqa  %xmm9, 144(%rsp)
    movdqa  %xmm10, 160(%rsp)
    movdqa  %xmm11, 176(%rsp)
    movdqa  %xmm12, 192(%rsp)
    movdqa  %xmm13, 208(%rsp)
    movdqa  %xmm14, 224(%rsp)
    movdqa  %xmm15, 240(%rsp)
    stmxcsr 256(%rsp)
    fnstcw  260(%rsp)
    movl    $0x1f80, 264(%rsp)      /* default MXCSR for C code */
    ldmxcsr 264(%rsp)
    movw    $0x037f, 268(%rsp)      /* default x87 control word */
    fldcw   268(%rsp)
    cld
    movq    %r14, %rdi
    call    k_fuel_exhausted@PLT
    /* 4: restore from private memory only. */
    fldcw   260(%rsp)
    ldmxcsr 256(%rsp)
    movdqa  0(%rsp), %xmm0
    movdqa  16(%rsp), %xmm1
    movdqa  32(%rsp), %xmm2
    movdqa  48(%rsp), %xmm3
    movdqa  64(%rsp), %xmm4
    movdqa  80(%rsp), %xmm5
    movdqa  96(%rsp), %xmm6
    movdqa  112(%rsp), %xmm7
    movdqa  128(%rsp), %xmm8
    movdqa  144(%rsp), %xmm9
    movdqa  160(%rsp), %xmm10
    movdqa  176(%rsp), %xmm11
    movdqa  192(%rsp), %xmm12
    movdqa  208(%rsp), %xmm13
    movdqa  224(%rsp), %xmm14
    movdqa  240(%rsp), %xmm15
    movq    %rbp, %rsp
    .cfi_def_cfa_register rsp
    popq    %r15
    popq    %r14
    popq    %r13
    popq    %r12
    popq    %r11
    popq    %r10
    popq    %r9
    popq    %r8
    popq    %rdi
    popq    %rsi
    popq    %rbp
    popq    %rbx
    popq    %rdx
    popq    %rcx
    popq    %rax
    /* r15 from the TCB's trusted copy when the task has a window. */
    cmpq    $0, K_TC_BASE(%r14)
    je      2f
    movq    K_TC_BASE(%r14), %r15
2:
    popfq                                   /* domain flags; nothing below changes them */
    movq    K_TC_DOM_RSP(%r14), %rsp        /* back to the (untrusted) domain stack */
    jmp     *K_TC_RESUME(%r14)              /* B + (ra & ~31); no register clobbered */
    .cfi_endproc
    .size   k_fuel_yield_stub, .-k_fuel_yield_stub

/* ---- Domain entry (KST-86) ---------------------------------------------------
 * First code a task runs in a domain window. Called (never returns) from C
 * with rdi = k_tcb* whose entry/arg/dom_rsp/base fields the loader filled.
 * Per isolation-abi.md §8.4: zeroes every GPR, sets r15 = B, r14 = TCB, rdi =
 * arg, default MXCSR / x87 CW, switches to the domain stack in the window and
 * jumps to the entry (a bundle start). The return address B + CODE_OFF that
 * the loader pushed at the domain rsp is read by the RETURN trampoline, not
 * here. */
    .globl  k_domain_enter
    .type   k_domain_enter, @function
    .p2align 4
k_domain_enter:
    .cfi_startproc
    movq    %rdi, %r14
    subq    $16, %rsp
    movl    $0x1f80, (%rsp)
    movw    $0x037f, 4(%rsp)
    ldmxcsr (%rsp)
    fldcw   4(%rsp)
    addq    $16, %rsp
    xorl    %eax, %eax
    xorl    %ecx, %ecx
    xorl    %edx, %edx
    movq    K_TC_INIT_RBX(%r14), %rbx      /* 0, or a fork's parent's (KST-203) */
    movq    K_TC_INIT_RBX+8(%r14), %rbp
    xorl    %esi, %esi
    xorl    %edi, %edi
    xorl    %r8d, %r8d
    xorl    %r9d, %r9d
    xorl    %r10d, %r10d
    xorl    %r11d, %r11d
    movq    K_TC_INIT_RBX+16(%r14), %r12
    movq    K_TC_INIT_RBX+24(%r14), %r13
    pxor    %xmm0, %xmm0
    pxor    %xmm1, %xmm1
    movq    K_TC_BASE(%r14), %r15
    movq    K_TC_ARG(%r14), %rdi
    movq    K_TC_DOM_RSP(%r14), %rsp
    jmp     *K_TC_ENTRY(%r14)
    .cfi_endproc
    .size   k_domain_enter, .-k_domain_enter
