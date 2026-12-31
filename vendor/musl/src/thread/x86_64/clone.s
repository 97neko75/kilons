.text
.global __clone
.hidden __clone
.type __clone,@function
__clone:
 and $-16,%rsi
 sub $16,%rsi
 mov %rdi,0(%rsi)
 mov %rcx,8(%rsi)
 test $0x10000,%edx
 jz 2f
 mov %r8,%rdx
 mov %r9,%r10
 mov 8(%rsp),%r8
 lea 1f(%rip),%rdi
 mov $630,%eax
 int $0x80
 ret
2:
 mov $57,%eax
 test $0x4000,%edx
 jz 3f
 mov $58,%eax
3:
 int $0x80
 test %rax,%rax
 jnz 4f
 mov %rsi,%rsp
1:
 xor %ebp,%ebp
 pop %rax
 pop %rdi
 call *%rax
 mov %eax,%edi
 mov $601,%eax
 int $0x80
 ud2
4:
 ret
