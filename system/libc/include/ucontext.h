#ifndef KILONS_UCONTEXT_H
#define KILONS_UCONTEXT_H
#include "bits/ucontext_abi.h"
typedef kilons_stack_t stack_t;
typedef kilons_ucontext_t ucontext_t;
#ifdef __cplusplus
extern "C" {
#endif
int getcontext(ucontext_t *);
int setcontext(const ucontext_t *);
int swapcontext(ucontext_t *,ucontext_t *);
void makecontext(ucontext_t *,void (*)(void),int,...);
#ifdef __cplusplus
}
#endif
#define SS_ONSTACK 1
#define SS_DISABLE 2
#endif
