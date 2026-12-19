BITS 64
section .data
    ; nothing
section .text
    cmp byte [rbx+r14], 0
    db 0x0F, 0x85
    dd 0x00000000
