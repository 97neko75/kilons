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
    /* The explicit FPU initialization is assembled separately so the kernel
     * C compiler never needs to allocate SIMD registers. */
    extern void kilons_fpu_clear(void);
    kilons_fpu_clear();
    fpu_save(initial);
}
