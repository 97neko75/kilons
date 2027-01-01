.text
.globl kilons_fpu_clear
.type kilons_fpu_clear,@function
kilons_fpu_clear:
    sub $8,%rsp
    movl $0x1f80,(%rsp)
    fninit
    fldz
    fldz
    fldz
    fldz
    fldz
    fldz
    fldz
    fldz
    fninit
    ldmxcsr (%rsp)
    pxor %xmm0,%xmm0
    pxor %xmm1,%xmm1
    pxor %xmm2,%xmm2
    pxor %xmm3,%xmm3
    pxor %xmm4,%xmm4
    pxor %xmm5,%xmm5
    pxor %xmm6,%xmm6
    pxor %xmm7,%xmm7
    pxor %xmm8,%xmm8
    pxor %xmm9,%xmm9
    pxor %xmm10,%xmm10
    pxor %xmm11,%xmm11
    pxor %xmm12,%xmm12
    pxor %xmm13,%xmm13
    pxor %xmm14,%xmm14
    pxor %xmm15,%xmm15
    add $8,%rsp
    ret
.size kilons_fpu_clear,.-kilons_fpu_clear
/* Load the new GDT, reload the 64-bit code segment and install the TSS. */
.globl kilons_load_gdt
.type kilons_load_gdt,@function
kilons_load_gdt:
    lgdt (%rdi)
    pushq $0x08
    leaq 1f(%rip),%rax
    pushq %rax
    lretq
1:  movw $0x10,%ax
    movw %ax,%ds
    movw %ax,%es
    movw %ax,%ss
    movw $0x18,%ax
    ltr %ax
    ret
.size kilons_load_gdt,.-kilons_load_gdt
.section .note.GNU-stack,"",@progbits
