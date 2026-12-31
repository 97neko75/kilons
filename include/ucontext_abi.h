#ifndef KILONS_UCONTEXT_ABI_H
#define KILONS_UCONTEXT_ABI_H
#include <stdint.h>
/* User-visible musl x86-64 context layout. Register conversion is performed
 * at signal delivery and return. This is independent of the kernel frame. */
struct kilons_mcontext {
    uint64_t gregs[23],fpregs,reserved[8];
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
    unsigned long uc_sigmask[16];
    unsigned long fpregs_mem[64];
} kilons_ucontext_t;
#endif
