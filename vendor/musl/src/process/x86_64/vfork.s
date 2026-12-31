.global vfork
.type vfork,@function
vfork:
	pop %rdx
	mov $58,%eax
	int $0x80
	push %rdx
	mov %rax,%rdi
	.hidden __syscall_ret
	jmp __syscall_ret
