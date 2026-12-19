BITS 64
section .data
    ; nothing
section .text
    add r14d, 0x12345678     ; r14 = (cursor + shift)
    lea rdx, [r14 - 30000]    ; rdx = r14 - 30000
    cmp r14d, 30000
    cmovae r14d, edx          ; if (r14 >= 30000) r14 = rdx

; cursor += (placeholder)
; if (cursor > 30000) cursor -= 30000 // while (cursor > 30000) cursor -= 30000
