BITS 64
section .bss
    everything: resb 30000
section .text
    global main
    extern putchar, getchar

main:
    push rbp
    mov rbp, rsp
    mov rbx, everything
    mov r12, putchar
    mov r13, getchar
    xor r14d, r14d ; r14 (cursor) 초기화
    db 