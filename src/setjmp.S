# SPDX-License-Identifier: MIT
// The installed x86_64-elf assembly uses SysV argument registers.
// Match the EDOS x64 ABI and save every nonvolatile register.
.text
.globl setjmp
setjmp:
    movq %rbx, 0(%rcx)
    movq %rbp, 8(%rcx)
    movq %rsi, 16(%rcx)
    movq %rdi, 24(%rcx)
    movq %r12, 32(%rcx)
    movq %r13, 40(%rcx)
    movq %r14, 48(%rcx)
    movq %r15, 56(%rcx)
    leaq 8(%rsp), %rax
    movq %rax, 64(%rcx)
    movq (%rsp), %rax
    movq %rax, 72(%rcx)
    stmxcsr 80(%rcx)
    fnstcw 84(%rcx)
    .irp reg,6,7,8,9,10,11,12,13,14,15
    movdqu %xmm\reg, (16*\reg)(%rcx)
    .endr
    xorl %eax, %eax
    ret

.globl longjmp
longjmp:
    movq 0(%rcx), %rbx
    movq 8(%rcx), %rbp
    movq 16(%rcx), %rsi
    movq 24(%rcx), %rdi
    movq 32(%rcx), %r12
    movq 40(%rcx), %r13
    movq 48(%rcx), %r14
    movq 56(%rcx), %r15
    movq 64(%rcx), %rsp
    ldmxcsr 80(%rcx)
    fldcw 84(%rcx)
    .irp reg,6,7,8,9,10,11,12,13,14,15
    movdqu (16*\reg)(%rcx), %xmm\reg
    .endr
    movl %edx, %eax
    testl %eax, %eax
    jne 1f
    incl %eax
1:  jmp *72(%rcx)
