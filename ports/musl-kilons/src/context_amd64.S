/* AMD64 ucontext register layout follows musl's public mcontext_t.
 * Save the return PC and post-return SP so a restored context returns 0. */
.text
.macro SAVE_CONTEXT
    movq %r8,40(%rdi)
    movq %r9,48(%rdi)
    movq %r10,56(%rdi)
    movq %r11,64(%rdi)
    movq %r12,72(%rdi)
    movq %r13,80(%rdi)
    movq %r14,88(%rdi)
    movq %r15,96(%rdi)
    movq %rdi,104(%rdi)
    movq %rsi,112(%rdi)
    movq %rbp,120(%rdi)
    movq %rbx,128(%rdi)
    movq %rdx,136(%rdi)
    movq $0,144(%rdi)
    movq %rcx,152(%rdi)
    leaq 8(%rsp),%rax
    movq %rax,160(%rdi)
    movq (%rsp),%rax
    movq %rax,168(%rdi)
    pushfq
    popq %rax
    movq %rax,176(%rdi)
    leaq 424(%rdi),%rax
    movq %rax,224(%rdi)
    fnstenv 424(%rdi)
    fldenv 424(%rdi)
    stmxcsr 456(%rdi)
.endm
.global getcontext
.type getcontext,@function
getcontext:
    SAVE_CONTEXT
    subq $8,%rsp
    call __kilons_context_getmask
    addq $8,%rsp
    ret
.size getcontext,.-getcontext
.global swapcontext
.type swapcontext,@function
swapcontext:
    SAVE_CONTEXT
    subq $8,%rsp
    call __kilons_context_swap
    addq $8,%rsp
    ret
.size swapcontext,.-swapcontext
.global __kilons_context_restore
.type __kilons_context_restore,@function
__kilons_context_restore:
    movq %rdi,%r11
    fldenv 424(%r11)
    ldmxcsr 456(%r11)
    movq 160(%r11),%rsp
    pushq 168(%r11)
    movq 40(%r11),%r8
    movq 48(%r11),%r9
    movq 56(%r11),%r10
    movq 72(%r11),%r12
    movq 80(%r11),%r13
    movq 88(%r11),%r14
    movq 96(%r11),%r15
    movq 120(%r11),%rbp
    movq 128(%r11),%rbx
    movq 136(%r11),%rdx
    movq 152(%r11),%rcx
    movq 112(%r11),%rsi
    movq 104(%r11),%rdi
    movq 144(%r11),%rax
    movq 64(%r11),%r11
    cld
    ret
.size __kilons_context_restore,.-__kilons_context_restore
.global __kilons_context_finish_entry
.type __kilons_context_finish_entry,@function
__kilons_context_finish_entry:
    movq %r12,%rdi
    andq $-16,%rsp
    call __kilons_context_finish
    ud2
.size __kilons_context_finish_entry,.-__kilons_context_finish_entry
.section .note.GNU-stack,"",@progbits
