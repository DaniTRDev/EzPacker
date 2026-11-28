#include <setjmp.h>
#include <signal.h>
#include <stddef.h>
#include <stdint.h>
#include "syscall.h"

/* Verify struct __jmp_buf_tag layout on Win64 LLP64 so assembly offsets match. */
_Static_assert(sizeof(__jmp_buf) == 256, "__jmp_buf must be 256 bytes");
_Static_assert(offsetof(struct __jmp_buf_tag, __fl) == 256, "__fl offset mismatch");
_Static_assert(offsetof(struct __jmp_buf_tag, __ss) == 260, "__ss offset mismatch");

void __ez_win32_sigmask_save(void *ss)
{
    __syscall4(SYS_rt_sigprocmask, SIG_SETMASK, 0, (long long)(uintptr_t)ss, _NSIG / 8);
}

void __ez_win32_sigmask_restore(const void *ss)
{
    __syscall4(SYS_rt_sigprocmask, SIG_SETMASK, (long long)(uintptr_t)ss, 0, _NSIG / 8);
}

/*
 * Win64 ABI callee-saved state layout in __jmp_buf (32 x uint64_t = 256 bytes):
 *   [0]   (+0)   : rbx
 *   [1]   (+8)   : rbp
 *   [2]   (+16)  : rdi
 *   [3]   (+24)  : rsi
 *   [4]   (+32)  : r12
 *   [5]   (+40)  : r13
 *   [6]   (+48)  : r14
 *   [7]   (+56)  : r15
 *   [8]   (+64)  : rsp (caller's rsp before call)
 *   [9]   (+72)  : rip (caller's return address [rsp])
 *   [10..29] (+80..+224) : xmm6..xmm15 (16 bytes each, via movdqu)
 *
 * __fl (+256) : 0 for setjmp / sigsetjmp(env, 0), 1 for sigsetjmp(env, !=0)
 * __ss (+260) : saved signal mask
 */
#if defined(__GNUC__) || defined(__clang__)
__asm__(
    ".text\n"

    ".globl setjmp\n"
    ".globl _setjmp\n"
    "setjmp:\n"
    "_setjmp:\n"
    "    movl $0, 256(%rcx)\n"
    ".L_win32_save_regs:\n"
    "    movq %rbx, 0(%rcx)\n"
    "    movq %rbp, 8(%rcx)\n"
    "    movq %rdi, 16(%rcx)\n"
    "    movq %rsi, 24(%rcx)\n"
    "    movq %r12, 32(%rcx)\n"
    "    movq %r13, 40(%rcx)\n"
    "    movq %r14, 48(%rcx)\n"
    "    movq %r15, 56(%rcx)\n"
    "    leaq 8(%rsp), %rax\n"
    "    movq %rax, 64(%rcx)\n"
    "    movq (%rsp), %rax\n"
    "    movq %rax, 72(%rcx)\n"
    "    movdqu %xmm6, 80(%rcx)\n"
    "    movdqu %xmm7, 96(%rcx)\n"
    "    movdqu %xmm8, 112(%rcx)\n"
    "    movdqu %xmm9, 128(%rcx)\n"
    "    movdqu %xmm10, 144(%rcx)\n"
    "    movdqu %xmm11, 160(%rcx)\n"
    "    movdqu %xmm12, 176(%rcx)\n"
    "    movdqu %xmm13, 192(%rcx)\n"
    "    movdqu %xmm14, 208(%rcx)\n"
    "    movdqu %xmm15, 224(%rcx)\n"
    "    xorl %eax, %eax\n"
    "    ret\n"

    ".globl sigsetjmp\n"
    ".globl __sigsetjmp\n"
    "sigsetjmp:\n"
    "__sigsetjmp:\n"
    "    testl %edx, %edx\n"
    "    jz setjmp\n"
    "    movl $1, 256(%rcx)\n"
    "    movq %rbx, 0(%rcx)\n"
    "    movq %rbp, 8(%rcx)\n"
    "    movq %rdi, 16(%rcx)\n"
    "    movq %rsi, 24(%rcx)\n"
    "    movq %r12, 32(%rcx)\n"
    "    movq %r13, 40(%rcx)\n"
    "    movq %r14, 48(%rcx)\n"
    "    movq %r15, 56(%rcx)\n"
    "    leaq 8(%rsp), %rax\n"
    "    movq %rax, 64(%rcx)\n"
    "    movq (%rsp), %rax\n"
    "    movq %rax, 72(%rcx)\n"
    "    movdqu %xmm6, 80(%rcx)\n"
    "    movdqu %xmm7, 96(%rcx)\n"
    "    movdqu %xmm8, 112(%rcx)\n"
    "    movdqu %xmm9, 128(%rcx)\n"
    "    movdqu %xmm10, 144(%rcx)\n"
    "    movdqu %xmm11, 160(%rcx)\n"
    "    movdqu %xmm12, 176(%rcx)\n"
    "    movdqu %xmm13, 192(%rcx)\n"
    "    movdqu %xmm14, 208(%rcx)\n"
    "    movdqu %xmm15, 224(%rcx)\n"
    "    subq $40, %rsp\n"
    "    leaq 260(%rcx), %rcx\n"
    "    call __ez_win32_sigmask_save\n"
    "    addq $40, %rsp\n"
    "    xorl %eax, %eax\n"
    "    ret\n"

    ".globl longjmp\n"
    ".globl _longjmp\n"
    ".globl siglongjmp\n"
    "longjmp:\n"
    "_longjmp:\n"
    "siglongjmp:\n"
    "    movl 256(%rcx), %eax\n"
    "    testl %eax, %eax\n"
    "    jz .L_win32_restore_regs\n"
    "    subq $56, %rsp\n"
    "    movq %rcx, 32(%rsp)\n"
    "    movl %edx, 40(%rsp)\n"
    "    leaq 260(%rcx), %rcx\n"
    "    call __ez_win32_sigmask_restore\n"
    "    movq 32(%rsp), %rcx\n"
    "    movl 40(%rsp), %edx\n"
    "    addq $56, %rsp\n"
    ".L_win32_restore_regs:\n"
    "    movl %edx, %eax\n"
    "    testl %eax, %eax\n"
    "    jnz 1f\n"
    "    movl $1, %eax\n"
    "1:\n"
    "    movq 0(%rcx), %rbx\n"
    "    movq 8(%rcx), %rbp\n"
    "    movq 16(%rcx), %rdi\n"
    "    movq 24(%rcx), %rsi\n"
    "    movq 32(%rcx), %r12\n"
    "    movq 40(%rcx), %r13\n"
    "    movq 48(%rcx), %r14\n"
    "    movq 56(%rcx), %r15\n"
    "    movdqu 80(%rcx), %xmm6\n"
    "    movdqu 96(%rcx), %xmm7\n"
    "    movdqu 112(%rcx), %xmm8\n"
    "    movdqu 128(%rcx), %xmm9\n"
    "    movdqu 144(%rcx), %xmm10\n"
    "    movdqu 160(%rcx), %xmm11\n"
    "    movdqu 176(%rcx), %xmm12\n"
    "    movdqu 192(%rcx), %xmm13\n"
    "    movdqu 208(%rcx), %xmm14\n"
    "    movdqu 224(%rcx), %xmm15\n"
    "    movq 64(%rcx), %rsp\n"
    "    movq 72(%rcx), %r10\n"
    "    jmp *%r10\n"
);
#endif
