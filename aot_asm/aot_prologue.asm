BITS 64
section .bss
    everything: resb 30008
section .text
    global main
    extern putchar, getchar

main:
    push rbp
    mov rbp, rsp
    mov rbx, everything
    mov r12, putchar
    mov r13, getchar
    db 