BITS 64
section .data
    ; nothing
section .text
    mov rcx, rbx
    add rcx, r14
    
    mov byte [rcx], 0
