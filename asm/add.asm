BITS 64
section .data
    ; nothing
section .text
    mov rax, 0xfffffffefffffffe
    add byte [rbx+r14], al
