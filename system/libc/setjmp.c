#include <setjmp.h>
#include <unistd.h>
#include "syscall_internal.h"
#include <stddef.h>
_Static_assert(offsetof(__typeof__((*(jmp_buf *)0)[0]),mask)==80,"jmp mask offset");
_Static_assert(offsetof(__typeof__((*(jmp_buf *)0)[0]),mxcsr)==68,"jmp mxcsr offset");
void __kilons_save_mask(void *buffer)
{
    jmp_buf *env=buffer;
    if(sigprocmask(SIG_SETMASK,NULL,&(*env)[0].mask)<0)(*env)[0].mask_saved=0;
}
_Noreturn void __kilons_jump(void *,int);
_Noreturn void longjmp(jmp_buf env,int value)
{
    /* Drop kernel signal frames skipped by the jump before resuming. */
    (void)k_syscall3(515,(long)env[0].registers[6],0,0);
    __kilons_jump(env,value);
}
_Noreturn void _longjmp(jmp_buf env,int value){longjmp(env,value);}
_Noreturn void siglongjmp(sigjmp_buf env,int value)
{
    (void)k_syscall3(515,(long)env[0].registers[6],0,0);
    if(env[0].mask_saved)(void)sigprocmask(SIG_SETMASK,&env[0].mask,NULL);
    __kilons_jump(env,value);
}
