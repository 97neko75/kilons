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

/* The C++ ABI uses a unique address per executable for atexit handlers. */
.data
.balign 8
.global __dso_handle
.hidden __dso_handle
.type __dso_handle,@object
.size __dso_handle,8
__dso_handle: .quad __dso_handle
