/* SysV AMD64. All supported scalar widths are naturally aligned.
 * Locked operations provide a single conservative ordering for every request.
 */
.text
.globl kilons_tcc_atomic_load
.type kilons_tcc_atomic_load,@function
kilons_tcc_atomic_load:
    mfence
    cmp $1,%rsi
    je .Ll1
    cmp $2,%rsi
    je .Ll2
    cmp $4,%rsi
    je .Ll4
    cmp $8,%rsi
    jne .Lbad
    mov (%rdi),%rax
    jmp .Lldone
.Ll1: movzbq (%rdi),%rax
    jmp .Lldone
.Ll2: movzwq (%rdi),%rax
    jmp .Lldone
.Ll4: mov (%rdi),%eax
.Lldone: mfence
    ret
.size kilons_tcc_atomic_load,.-kilons_tcc_atomic_load
.globl kilons_tcc_atomic_store
.type kilons_tcc_atomic_store,@function
kilons_tcc_atomic_store:
    jmp kilons_tcc_atomic_exchange
.size kilons_tcc_atomic_store,.-kilons_tcc_atomic_store
.globl kilons_tcc_atomic_exchange
.type kilons_tcc_atomic_exchange,@function
kilons_tcc_atomic_exchange:
    mov %rsi,%rax
    cmp $1,%rdx
    je .Lx1
    cmp $2,%rdx
    je .Lx2
    cmp $4,%rdx
    je .Lx4
    cmp $8,%rdx
    jne .Lbad
    xchg %rax,(%rdi)
    ret
.Lx1: xchg %al,(%rdi)
    movzbq %al,%rax
    ret
.Lx2: xchg %ax,(%rdi)
    movzwq %ax,%rax
    ret
.Lx4: xchg %eax,(%rdi)
    mov %eax,%eax
    ret
.size kilons_tcc_atomic_exchange,.-kilons_tcc_atomic_exchange
.globl kilons_tcc_atomic_add
.type kilons_tcc_atomic_add,@function
kilons_tcc_atomic_add:
    mov %rsi,%rax
    cmp $1,%rdx
    je .La1
    cmp $2,%rdx
    je .La2
    cmp $4,%rdx
    je .La4
    cmp $8,%rdx
    jne .Lbad
    lock xadd %rax,(%rdi)
    ret
.La1: lock xadd %al,(%rdi)
    movzbq %al,%rax
    ret
.La2: lock xadd %ax,(%rdi)
    movzwq %ax,%rax
    ret
.La4: lock xadd %eax,(%rdi)
    mov %eax,%eax
    ret
.size kilons_tcc_atomic_add,.-kilons_tcc_atomic_add
.globl kilons_tcc_atomic_cas
.type kilons_tcc_atomic_cas,@function
kilons_tcc_atomic_cas:
    /* rdi=object, rsi=expected pointer, rdx=desired, rcx=width */
    cmp $1,%rcx
    je .Lc1
    cmp $2,%rcx
    je .Lc2
    cmp $4,%rcx
    je .Lc4
    cmp $8,%rcx
    jne .Lbad
    mov (%rsi),%rax
    lock cmpxchg %rdx,(%rdi)
    je .Lyes
    mov %rax,(%rsi)
    xor %eax,%eax
    ret
.Lc1: movzbq (%rsi),%rax
    lock cmpxchg %dl,(%rdi)
    je .Lyes
    mov %al,(%rsi)
    xor %eax,%eax
    ret
.Lc2: movzwq (%rsi),%rax
    lock cmpxchg %dx,(%rdi)
    je .Lyes
    mov %ax,(%rsi)
    xor %eax,%eax
    ret
.Lc4: mov (%rsi),%eax
    lock cmpxchg %edx,(%rdi)
    je .Lyes
    mov %eax,(%rsi)
    xor %eax,%eax
    ret
.Lyes: mov $1,%eax
    ret
.size kilons_tcc_atomic_cas,.-kilons_tcc_atomic_cas
.globl kilons_tcc_atomic_fence
.type kilons_tcc_atomic_fence,@function
kilons_tcc_atomic_fence:
    mfence
    ret
.size kilons_tcc_atomic_fence,.-kilons_tcc_atomic_fence
.Lbad: ud2
/* RDRAND is called only after CPUID reports support. */
.globl kilons_rdrand64
.type kilons_rdrand64,@function
kilons_rdrand64:
    rdrand %rax
    setc %dl
    mov %rax,(%rdi)
    movzbl %dl,%eax
    ret
.size kilons_rdrand64,.-kilons_rdrand64
.section .note.GNU-stack,"",@progbits
