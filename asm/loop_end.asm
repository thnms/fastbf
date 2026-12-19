BITS 64
section .data
    ; nothing
section .text
    mov rcx, rbx
    add rcx, r14
    movzx rax, byte [rcx]
    test rax, rax
    db 0x0F, 0x85
    dd 0x00000000
