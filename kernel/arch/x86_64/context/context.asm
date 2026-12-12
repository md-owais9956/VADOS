; Task context switching and the first entry into ring 3.

bits 64
section .text

extern process_thread_start

; void context_switch(uint64_t *save_rsp, uint64_t new_rsp)
;
; Saves the callee-saved registers and RFLAGS of the current task on its own
; kernel stack, stores the resulting stack pointer in *save_rsp, then loads
; new_rsp and unwinds the same layout for the next task. Caller-saved
; registers need no saving: the C caller already assumes they are clobbered.
; Saving RFLAGS keeps each task's IF and AC (SMAP override) bits private.
global context_switch
context_switch:
    push rbp
    push rbx
    push r12
    push r13
    push r14
    push r15
    pushfq
    mov [rdi], rsp
    mov rsp, rsi
    popfq
    pop r15
    pop r14
    pop r13
    pop r12
    pop rbx
    pop rbp
    ret

; First code run by every new task. process_create_kernel() builds an initial
; stack whose saved r12/r13 hold the entry function and its argument, and
; whose return address points here.
global thread_trampoline
thread_trampoline:
    mov rdi, r12
    mov rsi, r13
    xor ebp, ebp            ; terminate backtraces at the thread root
    call process_thread_start
    ud2                     ; process_thread_start never returns

; void enter_usermode(uint64_t rip, uint64_t rsp, uint64_t arg0, uint64_t arg1)
;
; Builds an interrupt-return frame and IRETQs into ring 3:
;   SS = user data | RPL3, RSP = user stack, RFLAGS = IF set,
;   CS = user code | RPL3, RIP = program entry.
; General-purpose registers are cleared so no kernel data leaks to user mode.
global enter_usermode
enter_usermode:
    cli
    push qword 0x1B         ; SS  (GDT_USER_DATA)
    push rsi                ; RSP
    push qword 0x202        ; RFLAGS: IF=1, reserved bit 1
    push qword 0x23         ; CS  (GDT_USER_CODE)
    push rdi                ; RIP
    mov rdi, rdx            ; user arg0 (argc)
    mov rsi, rcx            ; user arg1 (argv)
    xor eax, eax
    xor ebx, ebx
    xor ecx, ecx
    xor edx, edx
    xor ebp, ebp
    xor r8d, r8d
    xor r9d, r9d
    xor r10d, r10d
    xor r11d, r11d
    xor r12d, r12d
    xor r13d, r13d
    xor r14d, r14d
    xor r15d, r15d
    iretq
