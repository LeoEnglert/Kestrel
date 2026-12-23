/* Window layout of a native Kestrel program (KST-88): the Isolator's. Data
 * lives in the heap (window offset 0x40000000), like a Wasm program's linear
 * memory, so every pointer the program passes to the runtime is in the heap
 * or a stack; its initial bytes are loaded at 0x2c000000 and copied by _start. */
ENTRY(_start)
SECTIONS {
  . = 0x10000;
  /* gcc's cold parts (.text.unlikely) after all other code: the rewriter
   * takes a jump from a function to its cold part as a forward jump (the
   * part follows the function in the assembly), so it must be one here too */
  .text : { KEEP(*(.text.k0)) KEEP(*(.text.kentry)) *(.text .text.[!u]* .text.u[!n]* .text.un[!l]*)
    *(.text.unl*)
    __start___lcxx_override = .; *(__lcxx_override) __stop___lcxx_override = .; /* libc++ */
    . = ALIGN(32); }
  . = 0x40000000;
  __data_start = .;
  .rodata : AT(0x2c000000) { *(.rodata .rodata.*) }
  .init_array : { __init_array_start = .; KEEP(*(SORT(.init_array.*))) KEEP(*(.init_array .ctors)) __init_array_end = .; }
  .fini_array : { __fini_array_start = .; KEEP(*(SORT(.fini_array.*))) KEEP(*(.fini_array .dtors)) __fini_array_end = .; }
  .data : { *(.data .data.*) }
  .tdata : { __tdata_start = .; *(.tdata .tdata.*) __tdata_end = .; }
  .tbss : { *(.tbss .tbss.*) }
  __tls_size = SIZEOF(.tdata) + SIZEOF(.tbss);
  __tls_align = MAX(ALIGNOF(.tdata), ALIGNOF(.tbss));
  __data_end = .;
  .bss : { *(.bss .bss.* COMMON) }
  . = ALIGN(16);
  __end = .;
  __heap_base = .; /* dlmalloc: no free region at the start, all memory through sbrk */
  __heap_end = .;
  __stack_low = 0x30010000; /* the main task's stack: the first in the stack area (after its guard) */
  __stack_high = 0x30110000;
  __global_base = 0x40000000;
  __data_lma = LOADADDR(.rodata);
  /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}
