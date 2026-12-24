// installer/launcher/trampoline.s - into the .nro and back out (launcher.c).
.section .text.launcher_jump, "ax", %progbits
.global launcher_jump
.type   launcher_jump, %function
.align 2
launcher_jump:                      // x0 environment, x1 -1: the .nro's entry point takes both as they are
    adrp x9, launcher_stack_top
    ldr  x9, [x9, #:lo12:launcher_stack_top]
    mov  sp, x9
    mov  x29, xzr
    blr  x2                         // the address after this is what the .nro returns to, with its result in w0
    adrp x9, launcher_stack_top
    ldr  x9, [x9, #:lo12:launcher_stack_top]
    mov  sp, x9
    b    launcher_returned

// The system enters the process here on a crash. The .nro has the handler that writes the log: its first instruction is
// the same kind of entry point, which tells both cases apart.
.section .text.__libnx_exception_entry, "ax", %progbits
.global __libnx_exception_entry
.type   __libnx_exception_entry, %function
.align 2
__libnx_exception_entry:
    adrp x7, launcher_nro
    ldr  x7, [x7, #:lo12:launcher_nro]
    cbz  x7, 1f
    br   x7
1:  mov  w0, #0xf801
    svc  0x28

.section .bss.launcher, "aw", %nobits
.global launcher_stack_top, launcher_nro
.align 3
launcher_stack_top: .space 8
launcher_nro:       .space 8
