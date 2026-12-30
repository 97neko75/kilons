#ifndef KILONS_UCONTEXT_ABI_H
#define KILONS_UCONTEXT_ABI_H
#include <stdint.h>
/* AMD64 signal context. The register order follows the kernel's saved frame. */
struct kilons_mcontext {
    uint64_t r15,r14,r13,r12,r11,r10,r9,r8,rdi,rsi,rbp,rbx,rdx,rcx,rax;
    uint64_t rip,cs,flags,rsp,ss;
};
typedef struct kilons_stack {
    void *ss_sp;
    int ss_flags;
    __SIZE_TYPE__ ss_size;
} kilons_stack_t;
typedef struct kilons_ucontext {
    unsigned long uc_flags;
    struct kilons_ucontext *uc_link;
    kilons_stack_t uc_stack;
    struct kilons_mcontext uc_mcontext;
    unsigned long uc_sigmask;
} kilons_ucontext_t;
#endif
