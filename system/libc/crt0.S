.text
.weak __ctors_start
.weak __ctors_end
.global _start
.type _start,@function
_start:
    mov %rsp,%r12
    mov (%r12), %rdi
    lea 8(%r12), %rsi
    lea 8(%rsi,%rdi,8), %rax
    mov %rax,environ(%rip)
    and $-16,%rsp
    /* Locate the auxiliary vector after envp. */
    mov %rax,%rcx
1:  cmpq $0,(%rcx)
    lea 8(%rcx),%rcx
    jne 1b
    xor %r13d,%r13d
2:  mov (%rcx),%rax
    test %rax,%rax
    jz 4f
    cmp $0x6b01,%rax
    jne 3f
    mov 8(%rcx),%r13
3:  cmp $0x6b02,%rax
    jne 5f
    mov 8(%rcx),%rax
    mov %rax,__kilons_fini_list(%rip)
5:  add $16,%rcx
    jmp 2b
4:  test %r13,%r13
    jnz 6f
    /* Bare-metal GNU targets may emit legacy constructors in reverse order. */
    lea __ctors_start(%rip),%r14
    lea __ctors_end(%rip),%r15
10: cmp %r14,%r15
    jbe 11f
    sub $8,%r15
    mov (%r15),%rax
    test %rax,%rax
    jz 10b
    cmp $-1,%rax
    je 10b
    call *%rax
    jmp 10b
11:
    /* Static executables have no loader-provided init list. */
    lea __init_array_start(%rip),%r14
    lea __init_array_end(%rip),%r15
8:  cmp %r15,%r14
    jae 7f
    mov (%r14),%rax
    add $8,%r14
    call *%rax
    jmp 8b
6:  mov (%r13),%rax
    add $8,%r13
    test %rax,%rax
    jz 7f
    mov (%r12),%rdi
    lea 8(%r12),%rsi
    lea 8(%rsi,%rdi,8),%rdx
    call *%rax
    jmp 6b
7:  mov (%r12),%rdi
    lea 8(%r12),%rsi
    call main
    mov %eax,%edi
    call exit
.size _start,.-_start
.bss
.align 8
.global __kilons_fini_list
.type __kilons_fini_list,@object
__kilons_fini_list:
    .zero 8
.size __kilons_fini_list,8
.section .note.GNU-stack,"",@progbits
