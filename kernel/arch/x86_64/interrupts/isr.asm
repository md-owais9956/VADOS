; Interrupt entry stubs for VADOS.
;
; Every vector gets a tiny stub that normalises the stack layout: CPU
; exceptions that do not push an error code get a dummy 0 so that the
; common path always sees [vector, error_code, rip, cs, rflags, rsp, ss].
; The common path saves all general-purpose registers into a
; struct interrupt_frame on the current kernel stack, calls the C dispatcher
; and restores the (possibly modified) frame with IRETQ.
;
; Interrupts arriving from ring 3 have already switched to TSS.rsp0, so the
; frame always lives on the current task's kernel stack. That is what makes
; preemptive context switching from inside a handler safe: each task resumes
; by unwinding its own frame.

bits 64
section .text

extern interrupt_dispatch

%macro ISR_NOERR 1
isr_stub_%1:
    push qword 0            ; dummy error code
    push qword %1           ; vector number
    jmp isr_common
%endmacro

%macro ISR_ERR 1
isr_stub_%1:
    push qword %1           ; CPU already pushed the error code
    jmp isr_common
%endmacro

isr_common:
    push rax
    push rbx
    push rcx
    push rdx
    push rsi
    push rdi
    push rbp
    push r8
    push r9
    push r10
    push r11
    push r12
    push r13
    push r14
    push r15

    cld                     ; the SysV ABI requires DF=0 on function entry
    mov rdi, rsp            ; arg0: struct interrupt_frame *
    call interrupt_dispatch

    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rbp
    pop rdi
    pop rsi
    pop rdx
    pop rcx
    pop rbx
    pop rax
    add rsp, 16             ; drop vector + error code
    iretq

; CPU exceptions 0-31. Vectors 8, 10-14, 17, 21, 29 and 30 push an error code.
ISR_NOERR 0
ISR_NOERR 1
ISR_NOERR 2
ISR_NOERR 3
ISR_NOERR 4
ISR_NOERR 5
ISR_NOERR 6
ISR_NOERR 7
ISR_ERR   8
ISR_NOERR 9
ISR_ERR   10
ISR_ERR   11
ISR_ERR   12
ISR_ERR   13
ISR_ERR   14
ISR_NOERR 15
ISR_NOERR 16
ISR_ERR   17
ISR_NOERR 18
ISR_NOERR 19
ISR_NOERR 20
ISR_ERR   21
ISR_NOERR 22
ISR_NOERR 23
ISR_NOERR 24
ISR_NOERR 25
ISR_NOERR 26
ISR_NOERR 27
ISR_NOERR 28
ISR_ERR   29
ISR_ERR   30
ISR_NOERR 31

; Hardware IRQs 0-15 after PIC remapping (vectors 32-47) and every other
; vector up to 255 (used for the system call gate at 0x80).
%assign i 32
%rep 224
ISR_NOERR i
%assign i i+1
%endrep

section .rodata
global isr_stub_table
isr_stub_table:
%assign i 0
%rep 256
    dq isr_stub_%+i
%assign i i+1
%endrep
