; gdt_load(const struct gdt_ptr *ptr, u16 code_sel, u16 data_sel, u16 tss_sel)
;
; Loads the new GDT, reloads every segment register and the task register.
; CS cannot be written with MOV, so we perform a far return: push the new
; selector and the return address, then RETFQ pops both into CS:RIP.

bits 64
section .text

global gdt_load
gdt_load:
    lgdt [rdi]

    mov ax, dx              ; data selector -> all data segment registers
    mov ds, ax
    mov es, ax
    mov ss, ax
    xor eax, eax            ; FS/GS unused by the kernel: null selector
    mov fs, ax
    mov gs, ax

    ltr cx                  ; load the TSS selector into the task register

    pop rax                 ; our return address
    push rsi                ; new CS
    push rax                ; RIP to continue at
    retfq
