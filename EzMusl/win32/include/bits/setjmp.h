/* Win64 LLP64 jmp_buf: 32 x 8-byte slots (256 bytes) to hold all Win64
 * callee-saved GPRs (rbx, rbp, rdi, rsi, r12-r15), rsp, rip, and xmm6-xmm15. */
typedef unsigned long long __jmp_buf[32];
