.text
.global setjmp, _setjmp, sigsetjmp
.type setjmp,@function
.type _setjmp,@function
.type sigsetjmp,@function
setjmp:
_setjmp:
    movl $0,72(%rdi)
    jmp .Lsave
.size setjmp,.-setjmp
.size _setjmp,.-_setjmp
sigsetjmp:
    movl $0,72(%rdi)
    movl %esi,72(%rdi)
.Lsave:
    movq %rbx,0(%rdi)
    movq %rbp,8(%rdi)
    movq %r12,16(%rdi)
    movq %r13,24(%rdi)
    movq %r14,32(%rdi)
    movq %r15,40(%rdi)
    leaq 8(%rsp),%rax
    movq %rax,48(%rdi)
    movq (%rsp),%rax
    movq %rax,56(%rdi)
    fnstcw 64(%rdi)
    stmxcsr 68(%rdi)
    cmpl $0,72(%rdi)
    je 2f
    pushq %rdi
    call __kilons_save_mask
    popq %rdi
2:
    xorl %eax,%eax
    ret
.size sigsetjmp,.-sigsetjmp
.global __kilons_jump
.type __kilons_jump,@function
__kilons_jump:
    movl %esi,%eax
    testl %eax,%eax
    jnz 1f
    incl %eax
1:
    fldcw 64(%rdi)
    ldmxcsr 68(%rdi)
    movq 0(%rdi),%rbx
    movq 8(%rdi),%rbp
    movq 16(%rdi),%r12
    movq 24(%rdi),%r13
    movq 32(%rdi),%r14
    movq 40(%rdi),%r15
    movq 48(%rdi),%rsp
    cld
    jmp *56(%rdi)
.size __kilons_jump,.-__kilons_jump
.section .note.GNU-stack,"",@progbits
