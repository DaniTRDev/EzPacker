.code

EXTERN ezprot_win_on_instrumentation_return:PROC

ezprot_win_indirect_syscall PROC
    mov eax, ecx
    mov r11, rdx
    mov rcx, r8
    mov rdx, r9
    mov r8, QWORD PTR [rsp + 40]
    mov r9, QWORD PTR [rsp + 48]
    mov r10, rcx
    jmp r11
ezprot_win_indirect_syscall ENDP

ezprot_win_hard_abort PROC
    xor rax, rax
    xor rbx, rbx
    xor rcx, rcx
    xor rdx, rdx
    xor rsi, rsi
    xor rdi, rdi
    xor r8, r8
    xor r9, r9
    xor r10, r10
    xor r11, r11
    xor r12, r12
    xor r13, r13
    xor r14, r14
    xor r15, r15
    xorps xmm0, xmm0
    xorps xmm1, xmm1
    xorps xmm2, xmm2
    xorps xmm3, xmm3
    xorps xmm4, xmm4
    xorps xmm5, xmm5
    xor rbp, rbp
    xor rsp, rsp
    jmp rax
ezprot_win_hard_abort ENDP

ezprot_win_instrumentation_thunk PROC
    pushfq
    push rax
    push rcx
    push rdx
    push rbx
    push rbp
    push rsi
    push rdi
    push r8
    push r9
    push r10
    push r11
    push r12
    push r13
    push r14
    push r15
    mov rbp, rsp
    and rsp, -16
    sub rsp, 32
    mov rcx, r10
    mov rdx, rax
    call ezprot_win_on_instrumentation_return
    mov rsp, rbp
    pop r15
    pop r14
    pop r13
    pop r12
    pop r11
    pop r10
    pop r9
    pop r8
    pop rdi
    pop rsi
    pop rbp
    pop rbx
    pop rdx
    pop rcx
    pop rax
    popfq
    jmp r10
ezprot_win_instrumentation_thunk ENDP

END
