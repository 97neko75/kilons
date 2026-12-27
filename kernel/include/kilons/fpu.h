#ifndef KILONS_FPU_H
#define KILONS_FPU_H
/* AMD64 guarantees x87, FXSR, SSE and SSE2. FXSAVE covers the complete
 * x87/MMX/SSE state used by the supported user ABI. AVX is not enabled. */
struct fpu_state { unsigned char bytes[512]; } __attribute__((aligned(16)));
static inline void fpu_save(struct fpu_state *s) {
    __asm__ volatile("fxsave64 %0" : "=m"(*s) :: "memory");
}
static inline void fpu_restore(const struct fpu_state *s) {
    __asm__ volatile("fxrstor64 %0" :: "m"(*s) : "memory");
}
void fpu_init(struct fpu_state *);
#endif
