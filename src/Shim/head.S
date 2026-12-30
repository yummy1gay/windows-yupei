// SPDX-License-Identifier: BSD-2-Clause
// Linux arm64 Image. No dependency on an EFI entry stub in the Android loader.
.section .head,"ax",@progbits
.global _start
_start:
    b       enter
    nop
    .quad   0
    .quad   __size
    .quad   0xa
    .quad   0,0,0
    .ascii  "ARM\x64"
    .long   0
enter:
    msr     daifset,#0xf
    adrp    x9,__stack_top
    add     x9,x9,:lo12:__stack_top
    mov     sp,x9
    bl      shim_main
    b       reset

.global reset
reset:
    dsb sy
    ldr x0,=0x84000009
    mov x1,xzr
    mov x2,xzr
    mov x3,xzr
    smc #0
dead:
    wfi
    b dead

.global enter_mu
enter_mu:
    mov x4,x0
    mov x0,xzr
    mov x1,xzr
    mov x2,xzr
    mov x3,xzr
    dsb sy
    ic iallu
    dsb sy
    isb
    br x4
.ltorg
