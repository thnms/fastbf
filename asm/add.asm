BITS 64
section .data
    ; nothing
section .text
    mov rax, 0xfffffffefffffffe
    mov rcx, rbx
    add rcx, r14
    
    add byte [rcx], al
