.text
.global __syscall_cp_asm
.hidden __syscall_cp_asm
.global __cp_begin
.hidden __cp_begin
.global __cp_end
.hidden __cp_end
.global __cp_cancel
.hidden __cp_cancel
__syscall_cp_asm:
__cp_begin:
 cmp $0,(%rdi)
 jne __cp_cancel
 mov %rsi,%r11
 mov %rdx,%rdi
 mov %rcx,%rsi
 mov %r8,%rdx
 mov %r9,%r10
 mov 8(%rsp),%r8
 mov 16(%rsp),%r9
 mov %r11,%rax
 int $0x80
__cp_end:
 ret
__cp_cancel:
 jmp __cancel
