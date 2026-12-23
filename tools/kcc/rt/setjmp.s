# setjmp/longjmp for native Kestrel programs (KST-88). Written as ordinary
# x86-64 assembly: krewrite.py turns the memory accesses into M2, the rsp
# load into P-SP and the jumps into masked P-IB, like compiler output.
# jmp_buf: rbx, rbp, r12, r13, rsp after return, return address (r14/r15 are
# the runtime's and never change).
	.text
	.globl setjmp, longjmp, _setjmp, _longjmp, sigsetjmp, siglongjmp, __setjmp
	.type setjmp, @function
setjmp:
	movq	%rbx, (%rdi)
	movq	%rbp, 8(%rdi)
	movq	%r12, 16(%rdi)
	movq	%r13, 24(%rdi)
	leaq	8(%rsp), %rdx
	movq	%rdx, 32(%rdi)
	movq	(%rsp), %rdx
	movq	%rdx, 40(%rdi)
	xorl	%eax, %eax
	ret
	.size setjmp, .-setjmp

	.type longjmp, @function
longjmp:
	movl	%esi, %eax
	testl	%eax, %eax
	jne	.Lnz
	movl	$1, %eax
.Lnz:
	movq	(%rdi), %rbx
	movq	8(%rdi), %rbp
	movq	16(%rdi), %r12
	movq	24(%rdi), %r13
	movq	40(%rdi), %rdx
	movq	32(%rdi), %rsp
	jmp	*%rdx
	.size longjmp, .-longjmp

	.type sigsetjmp, @function
sigsetjmp:
	jmp	setjmp
	.size sigsetjmp, .-sigsetjmp
	.type siglongjmp, @function
siglongjmp:
	jmp	longjmp
	.size siglongjmp, .-siglongjmp
	.set _setjmp, setjmp
	.set __setjmp, setjmp
	.set _longjmp, longjmp
