BITS 64
section .data
    ; nothing
section .text
    mov rbx, rcx ; BrainfuckState 주소
    mov r12, rdx ; putchar 주소
    mov r13, r8 ; getchar 주소
