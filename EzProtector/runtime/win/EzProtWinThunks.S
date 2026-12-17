.intel_syntax noprefix
.text

.globl ezprot_win_indirect_syscall
.def ezprot_win_indirect_syscall; .scl 2; .type 32; .endef
/* uint64_t ezprot_win_indirect_syscall(uint32_t ssn, const void *gadget, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t a4) */
/* Windows x64: rcx=ssn, rdx=gadget, r8=a1, r9=a2, [rsp+40]=a3, [rsp+48]=a4 */
ezprot_win_indirect_syscall:
    mov eax, ecx
    mov r11, rdx
    mov rcx, r8
    mov rdx, r9
    mov r8, [rsp + 40]
    mov r9, [rsp + 48]
    mov r10, rcx
    jmp r11

.globl ezprot_win_hard_abort
.def ezprot_win_hard_abort; .scl 2; .type 32; .endef
ezprot_win_hard_abort:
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

.globl ezprot_win_instrumentation_thunk
.def ezprot_win_instrumentation_thunk; .scl 2; .type 32; .endef
.extern ezprot_win_on_instrumentation_return
ezprot_win_instrumentation_thunk:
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
