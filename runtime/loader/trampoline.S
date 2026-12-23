/* Kestrel loader: slot-table trampolines (KST-101, KST-24; isolation-abi.md
 * §8.2, §8.4).
 *
 * Every entry of a domain's slot table (window offset 0..0x10000) points into
 * the table kld_slot_entries: one 16-byte entry per slot, which loads the slot
 * number into r10d and jumps to kld_slot_common. The common code is the
 * trampoline contract of isolation-abi.md §8.2:
 *
 *   1. the return address is read from the domain stack exactly ONCE into
 *      the TCB (K_TC_RESUME = B + (ra & ~31), K_TC_DOM_RSP), together with the
 *      saved r10/r11 scratch;
 *   2. the stack switches to the TCB's private runtime stack BEFORE anything
 *      is pushed; the domain's six integer argument registers and the
 *      callee-saved registers are pushed there (domain memory is never read
 *      again);
 *   3. kld_slot_end(tcb, slot, value, fvalue) for slot 0 (RETURN: the
 *      program or a nested call ended, value = rax, fvalue = xmm0) and slot 1
 *      (TRAP: value = edi), or kld_slot_dispatch(tcb, slot, args, fargs) for
 *      an import run as ordinary C on the private stack (args: the six
 *      integer registers, fargs: xmm0..7, both saved there). The former
 *      never returns; the latter returns the result in rax (copied to xmm0
 *      for float results);
 *   4. the domain is resumed with the callee-saved registers restored from
 *      private memory, r14/r15 from the TCB, every other register that does
 *      not carry a result zeroed (no runtime pointer leaks), vzeroupper (on
 *      CPUs with AVX; kld_cpu_avx), and
 *      `jmp [r14+K_TC_RESUME]` at the saved domain rsp. No `ret`, no flag or
 *      register is ever restored from domain memory.
 *
 * The scheduler's context-switch frame of the task lies on the private stack
 * too (a yield inside the C call switches from there), never in the window.
 *
 * Trap signals (SIGILL/SIGFPE/SIGTRAP) of a domain task reach the scheduler's
 * fault path directly since KST-106; the former probe-page detour is gone. */
#include "sched/dcb.h"

    .text

    .globl  kld_slot_entries
    .p2align 12
kld_slot_entries:
    .macro  SLOT_ENTRY
    endbr64
    movl    $\@, %r10d
    .byte   0xe9                         /* jmp rel32, never shortened: 16 bytes per entry */
    .long   kld_slot_common - . - 4
    int3
    .endm
    .rept   8192
    SLOT_ENTRY
    .endr
    .globl  kld_slot_entries_end
kld_slot_entries_end:

    .globl  kld_slot_common
    .type   kld_slot_common, @function
    .p2align 4
kld_slot_common:
    .cfi_startproc
    endbr64
    lfence                              /* speculation barrier before argument use */
    /* 1: single read of domain memory ([rsp]). r10/r11 only: rax carries a
     * result for slot 0 and is never touched before the dispatch. */
    movq    %r11, K_TC_SAVE_R11(%r14)
    movq    %r10, K_TC_SAVE_R10(%r14)
    movq    (%rsp), %r11                /* ra */
    leaq    8(%rsp), %r10
    movq    %r10, K_TC_DOM_RSP(%r14)
    movq    K_TC_BASE(%r14), %r10       /* B, trusted */
    testq   %r10, %r10
    jz      1f
    andl    $-32, %r11d
    addq    %r10, %r11
1:
    movq    %r11, K_TC_RESUME(%r14)
    /* 2: private runtime stack. */
    movq    K_TC_PRIVATE_TOP(%r14), %rsp
    /* the runtime's C code runs with the default floating-point mode, not
     * one the program chose with k_fp_mode (KST-90) */
    cmpl    $0, K_TC_FP_MXCSR(%r14)
    je      5f
    ldmxcsr kld_default_mxcsr(%rip)
5:
    .cfi_def_cfa_offset 0
    pushq   %r9
    pushq   %r8
    pushq   %rcx
    pushq   %rdx
    pushq   %rsi
    pushq   %rdi
    pushq   %r15
    pushq   %r14
    pushq   %r13
    pushq   %r12
    pushq   %rbp
    pushq   %rbx
    .cfi_offset rbx, -96
    .cfi_offset rbp, -88
    .cfi_offset r12, -80
    .cfi_offset r13, -72
    .cfi_offset r14, -64
    .cfi_offset r15, -56
    /* the eight SSE argument registers (raw 64-bit), below the pushes;
     * 96 + 64 bytes keep the private stack 16-byte aligned */
    subq    $64, %rsp
    movq    %xmm0, 0(%rsp)
    movq    %xmm1, 8(%rsp)
    movq    %xmm2, 16(%rsp)
    movq    %xmm3, 24(%rsp)
    movq    %xmm4, 32(%rsp)
    movq    %xmm5, 40(%rsp)
    movq    %xmm6, 48(%rsp)
    movq    %xmm7, 56(%rsp)
    /* 3: dispatch. Stack now: xmm0..7, rbx rbp r12 r13 r14 r15 rdi rsi rdx rcx r8 r9. */
    movq    K_TC_SAVE_R10(%r14), %r10   /* the slot number (r10 was scratch) */
    cmpq    $1, %r10
    jbe     2f
    movq    %r14, %rdi
    movq    K_TC_SAVE_R10(%r14), %rsi   /* slot */
    leaq    112(%rsp), %rdx             /* args[0] = saved rdi */
    movq    %rsp, %rcx                  /* fargs[0] = saved xmm0 */
    call    kld_slot_dispatch@PLT
    jmp     3f
2:  /* RETURN (rdx = rax result, rcx = xmm0 bits) or TRAP (rdx = args[0]
     * code): returns only into a nested call's frame (kld_domain_call) */
    movq    %r14, %rdi
    movq    %r10, %rsi
    movq    0(%rsp), %rcx
    testq   %r10, %r10
    jnz     21f
    movq    %rax, %rdx
    jmp     22f
21: movq   112(%rsp), %rdx
22: call   kld_slot_end@PLT
    ud2
3:  /* 4: resume from private memory only. */
    addq    $64, %rsp
    popq    %rbx
    popq    %rbp
    popq    %r12
    popq    %r13
    popq    %r14
    popq    %r15
    addq    $48, %rsp
    xorl    %ecx, %ecx
    xorl    %esi, %esi
    xorl    %edi, %edi
    xorl    %r8d, %r8d
    xorl    %r9d, %r9d
    xorl    %r10d, %r10d
    xorl    %r11d, %r11d
    xorl    %edx, %edx                  /* results travel in rax ... */
    movq    %rax, %xmm0                 /* ... and, for float results, xmm0 */
    pxor    %xmm1, %xmm1
    cmpb    $0, kld_cpu_avx(%rip)   /* only CPUs with AVX have upper halves */
    je      1f
    vzeroupper
1:
    cmpl    $0, K_TC_FP_MXCSR(%r14)    /* the program's floating-point mode (KST-90) */
    je      6f
    ldmxcsr K_TC_FP_MXCSR(%r14)
6:
    movq    K_TC_BASE(%r14), %r15
    movq    K_TC_DOM_RSP(%r14), %rsp
    jmp     *K_TC_RESUME(%r14)
    .cfi_endproc
    .size   kld_slot_common, .-kld_slot_common
    .globl  kld_slot_common_end   /* end of the trampoline code (fault.c) */
kld_slot_common_end:

/* void kld_domain_jump(k_tcb *tcb, uintptr_t entry, uint64_t *rsp,
 *                      const uint64_t regs[6], const uint64_t fregs[8])
 * Runtime->domain call (isolation-abi.md 8.4, loader.c kld_call_domain):
 * System V arguments from regs/fregs, every other register zeroed, MXCSR and
 * x87 CW at their defaults, r14 = TCB, r15 = B (from the TCB), rsp = the
 * prepared domain stack whose [rsp] is the RETURN landing pad. Never returns:
 * the callee's return enters slot 0, kld_slot_end longjmps back. */
    .globl  kld_domain_jump
    .type   kld_domain_jump, @function
    .p2align 4
kld_domain_jump:
    .cfi_startproc
    endbr64
    movq    %rdi, %r14
    movq    %rsi, K_TC_RESUME(%r14)
    movq    %rdx, K_TC_DOM_RSP(%r14)
    cmpb    $0, kld_cpu_avx(%rip)   /* only CPUs with AVX have upper halves */
    je      1f
    vzeroupper
1:
    subq    $8, %rsp
    movl    $0x1f80, (%rsp)
    movw    $0x037f, 4(%rsp)
    ldmxcsr (%rsp)
    fldcw   4(%rsp)
    addq    $8, %rsp
    movq    0(%r8), %xmm0
    movq    8(%r8), %xmm1
    movq    16(%r8), %xmm2
    movq    24(%r8), %xmm3
    movq    32(%r8), %xmm4
    movq    40(%r8), %xmm5
    movq    48(%r8), %xmm6
    movq    56(%r8), %xmm7
    pxor    %xmm8, %xmm8
    pxor    %xmm9, %xmm9
    pxor    %xmm10, %xmm10
    pxor    %xmm11, %xmm11
    pxor    %xmm12, %xmm12
    pxor    %xmm13, %xmm13
    pxor    %xmm14, %xmm14
    pxor    %xmm15, %xmm15
    movq    %rcx, %r11
    movq    0(%r11), %rdi
    movq    8(%r11), %rsi
    movq    16(%r11), %rdx
    movq    24(%r11), %rcx
    movq    32(%r11), %r8
    movq    40(%r11), %r9
    xorl    %eax, %eax
    xorl    %ebx, %ebx
    xorl    %ebp, %ebp
    xorl    %r10d, %r10d
    xorl    %r11d, %r11d
    xorl    %r12d, %r12d
    xorl    %r13d, %r13d
    cmpl    $0, K_TC_FP_MXCSR(%r14)    /* the program's floating-point mode (KST-90) */
    je      6f
    ldmxcsr K_TC_FP_MXCSR(%r14)
6:
    movq    K_TC_BASE(%r14), %r15
    movq    K_TC_DOM_RSP(%r14), %rsp
    jmp     *K_TC_RESUME(%r14)
    .cfi_endproc
    .size   kld_domain_jump, .-kld_domain_jump

/* 1 when the CPU has AVX (kld_runtime_init): vzeroupper is an illegal
 * instruction on processors without it (older laptops) */
    .data
    .globl  kld_cpu_avx
kld_cpu_avx:
    .byte   0

    .section .rodata
    .p2align 2
kld_default_mxcsr:
    .long   0x1f80
