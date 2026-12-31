.text
.global _start
.type _start,@function
_start:
 xor %ebp,%ebp
 mov (%rsp),%rsi
 lea 8(%rsp),%rdx
 lea main(%rip),%rdi
 xor %ecx,%ecx
 xor %r8d,%r8d
 xor %r9d,%r9d
 and $-16,%rsp
 call __libc_start_main
 ud2
.size _start,.-_start
.section .note.GNU-stack,"",@progbits
