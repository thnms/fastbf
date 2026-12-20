BITS 64
section .data
    ; nothing
section .text
    sub r14d, 0x7f            ; imm8 (1..127)
    lea edx, [r14 + 30000]
    cmovc r14d, edx
