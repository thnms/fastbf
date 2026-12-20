BITS 64
section .data
    ; nothing
section .text
    add r14d, 0x7f            ; imm8 (1..127)
    lea rdx, [r14 - 30000]
    cmp r14d, 30000
    cmovae r14d, edx
