; User-space program entry. The kernel enters ring 3 at _start with
;   RDI = argc, RSI = argv (array of pointers on the user stack)
; and RSP 16-byte aligned minus 8 (as if `call` had pushed a return address).

bits 64
section .text
global _start
extern main
extern exit

_start:
    xor ebp, ebp            ; outermost frame
    and rsp, -16            ; enforce ABI alignment before the call
    call main
    mov edi, eax            ; exit(main's return value)
    call exit
.hang:
    jmp .hang
