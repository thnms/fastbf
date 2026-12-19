BITS 64
section .data
    ; nothing
section .text
    sub rsp, 32 ; 스택은 보통 아래로 쌓임
    call r13 ; getchar 호출
    add rsp, 32 ; 복구

    mov rcx, r14 ; rcx에 rbx의 cursor 값을 저장
    add rcx, rbx ; rcx에 rbx(구조체 주소) 더함
    mov [rcx], al ; rcx의 주소에 반환값을 저장함 (al < rax)
