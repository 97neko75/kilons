/* The kernel maps and eagerly relocates the dependency graph. Enter the
 * executable using AT_ENTRY from the untouched initial stack. */
.text
.global kilons_interpreter_start
.hidden kilons_interpreter_start
.type kilons_interpreter_start,@function
kilons_interpreter_start:
    xor %ebp,%ebp
    mov (%rsp),%rax
    lea 16(%rsp,%rax,8),%rsi
1:  cmpq $0,(%rsi)
    lea 8(%rsi),%rsi
    jne 1b
2:  mov (%rsi),%rax
    test %rax,%rax
    jz 3f
    cmp $9,%rax
    je 4f
    add $16,%rsi
    jmp 2b
4:  mov 8(%rsi),%rax
    test %rax,%rax
    jz 3f
    xor %edx,%edx
    jmp *%rax
3:  ud2
.size kilons_interpreter_start,.-kilons_interpreter_start
.section .note.GNU-stack,"",@progbits
