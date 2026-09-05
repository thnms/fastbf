BITS 64
section .data
    ; nothing
section .text
    mov rcx, rbx
    add rcx, [rbx+30000]
    
    add byte [rcx], 0
