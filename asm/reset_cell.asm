BITS 64
section .data
    ; nothing
section .text
    mov rcx, rbx
    add rcx, r14
    
    add byte [rcx], 0
