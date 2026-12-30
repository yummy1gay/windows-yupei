/* SPDX-License-Identifier: BSD-2-Clause */
OUTPUT_ARCH(aarch64)
ENTRY(_start)
SECTIONS {
  . = 0;
  .head : { KEEP(*(.head)) }
  /* Pack the aligned exception-vector blocks first, keeping the fixed helper
     envelope available for code rather than inter-section alignment holes. */
  .text : { *(SORT_BY_ALIGNMENT(.text*)) }
  .rodata : { *(.rodata*) }
  .reloc_pointers : { *(.data.rel*) *(.init_array*) *(.fini_array*) }
  .data : { *(.data*) }
  .got : { *(.got*) }
  .bss : { *(.bss*) *(COMMON) }
  .stack : {
    KEEP(*(.stack_anchor))
    . = ALIGN(4096);
    . += 0x10000;
    __stack_top = .;
    __payload = .;
    KEEP(*(.payload))
    . = ALIGN(4096);
    __disk = .;
    KEEP(*(.media))
    . = ALIGN(4096);
    __end = .;
  }
  __size = __end - _start;
  /DISCARD/ : { *(.note*) *(.comment*) *(.eh_frame*) *(.llvm_addrsig) }
}
ASSERT(SIZEOF(.bss) == 0, "Shim must not assume a cleared BSS")
ASSERT(SIZEOF(.got) == 0, "Absolute references in position-independent image")
ASSERT(SIZEOF(.reloc_pointers) == 0, "Static pointers require a loader; use runtime callbacks")
ASSERT(__size <= 0xd000000, "Kernel exceeds the Yupei RAM window")
