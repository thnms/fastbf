BITS 64
section .data
    ; nothing
section .text
    mov cl, byte [rbx+r14]                  ; cl = src
    mov byte [rbx+r14], 0                   ; src = 0
    lea edx, [r14 + 0x12345678]
    lea eax, [rdx - 30000]
    cmp edx, 30000
    cmovae edx, eax
    add byte [rbx+rdx], cl                  ; dst += cl
