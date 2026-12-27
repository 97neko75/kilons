#include <stdint.h>
#include <kilons/fpu.h>
void fpu_init(struct fpu_state *initial)
{
    uint64_t cr0,cr4;
    __asm__ volatile("mov %%cr0,%0" : "=r"(cr0));
    cr0=(cr0 & ~((1ULL<<2)|(1ULL<<3))) | (1ULL<<1) | (1ULL<<5);
    __asm__ volatile("mov %0,%%cr0" :: "r"(cr0) : "memory");
    __asm__ volatile("mov %%cr4,%0" : "=r"(cr4));
    cr4|=(1ULL<<9)|(1ULL<<10);
    /* XSAVE is intentionally disabled until extended-state switching exists. */
    cr4&=~(1ULL<<18);
    __asm__ volatile("mov %0,%%cr4" :: "r"(cr4) : "memory");
    static const uint32_t mxcsr=0x1f80;
    __asm__ volatile(
        "fninit; fldz; fldz; fldz; fldz; fldz; fldz; fldz; fldz; fninit;"
        "ldmxcsr %0;"
        "pxor %%xmm0,%%xmm0; pxor %%xmm1,%%xmm1; pxor %%xmm2,%%xmm2;"
        "pxor %%xmm3,%%xmm3; pxor %%xmm4,%%xmm4; pxor %%xmm5,%%xmm5;"
        "pxor %%xmm6,%%xmm6; pxor %%xmm7,%%xmm7; pxor %%xmm8,%%xmm8;"
        "pxor %%xmm9,%%xmm9; pxor %%xmm10,%%xmm10; pxor %%xmm11,%%xmm11;"
        "pxor %%xmm12,%%xmm12; pxor %%xmm13,%%xmm13; pxor %%xmm14,%%xmm14;"
        "pxor %%xmm15,%%xmm15" :: "m"(mxcsr) : "memory");
    fpu_save(initial);
}
