BITS 64
section .data
    ; nothing
section .text
    sub r14d, 0x12345678      ; r14 = cursor - shift
    lea edx, [r14 + 30000]    ; edx = (cursor - shift) + 30000
    cmovc r14d, edx           ; if (CF) r14 = edx
