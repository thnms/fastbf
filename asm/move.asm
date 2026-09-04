BITS 64
section .data
    ; nothing
section .text
    mov rax, 0xfffffffefffffffe ; (placeholder)
    mov rcx, [rbx+30000] ; rcx = cursor
    add rcx, rax ; rcx += (placeholder)

    mov rdx, rcx ; rdx = rcx
    sub rdx, 30000 ; rdx -= 30000

    cmp rcx, 30000 ; rcx가 30000 미만이면 signed flag = 1
    cmovae rcx, rdx ; if (!sf) rcx = rdx

    mov [rbx+30000], rcx ; cursor = rcx
