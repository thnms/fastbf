BITS 64
section .data
    ; nothing
section .text
    ; mov r12, rdx
    mov rcx, 0x7FFFFFFF
    sub rsp, 40
    call r12 ; r12는 putchar의 주소여야 함
    add rsp, 40
    ; mov rdx, r12
