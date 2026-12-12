; VADOS kernel entry point.
;
; Limine enters here in 64-bit long mode with paging enabled, the kernel
; mapped at its link address, interrupts disabled and a bootloader-provided
; stack. We immediately move to a stack inside the kernel image so nothing
; depends on bootloader-reclaimable memory, then call kmain().

bits 64

section .bss
align 16
global boot_stack_top
boot_stack:
    resb 32768
boot_stack_top:

section .text.entry
global kernel_entry
extern kmain
kernel_entry:
    cli
    cld
    mov rsp, boot_stack_top
    xor ebp, ebp            ; marks the outermost frame for backtraces
    call kmain
.hang:
    cli
    hlt
    jmp .hang
