BITS 64
section .data
    ; nothing
section .text
    mov rax, 0xfffffffefffffffe ; (placeholder)
    mov rcx, r14 ; rcx = cursor

    mov rdx, rcx ; rdx = rcx
    add rdx, 30000 ; rdx -= 30000
    sub rdx, rax

    sub rcx, rax ; rcx가 0 미만이면 signed flag = 1

    cmovc rcx, rdx ; rcx가 0 미만이면(signed flag가 1이면) rcx = rdx

    mov r14, rcx ; cursor = rcx
