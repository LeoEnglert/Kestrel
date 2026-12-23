# Bundle 0 of the code: the landing pad for returns into the runtime (spec 7.2).
	.section .text.k0,"ax",@progbits
	.byte 0x41, 0xff, 0x17
	.fill 29, 1, 0xcc
	.section .note.GNU-stack,"",@progbits
