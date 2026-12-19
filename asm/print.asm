BITS 64
section .data
    ; nothing
section .text
    mov rax, r14 ; rax에 state->cursor 더함
    movzx rcx, byte [rax+rbx] ; rcx에 state->cursor(rax) + state 저장

    sub rsp, 32
    call r12 ; putchar 호출
    add rsp, 32
