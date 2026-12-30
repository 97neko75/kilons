#include <ucontext.h>
#include <signal.h>
#include <stdlib.h>
#include <stdarg.h>
#include <stdint.h>
#include <stddef.h>
#include <errno.h>

_Static_assert(offsetof(ucontext_t,uc_mcontext)==40,"AMD64 context offset");
_Static_assert(offsetof(ucontext_t,uc_sigmask)==200,"AMD64 mask offset");
extern _Noreturn void __kilons_context_restore(const ucontext_t *);
extern void __kilons_context_finish_entry(void);
int __kilons_context_getmask(ucontext_t *u)
{
    return sigprocmask(SIG_SETMASK,NULL,&u->uc_sigmask);
}
int setcontext(const ucontext_t *u)
{
    if(!u || !u->uc_mcontext.rip || !u->uc_mcontext.rsp){errno=EINVAL;return -1;}
    if(sigprocmask(SIG_SETMASK,&u->uc_sigmask,NULL)<0)return -1;
    __kilons_context_restore(u);
}
int __kilons_context_swap(ucontext_t *old,const ucontext_t *next)
{
    if(__kilons_context_getmask(old)<0)return -1;
    return setcontext(next);
}
_Noreturn void __kilons_context_finish(ucontext_t *link)
{
    if(link && setcontext(link)<0)_Exit(1);
    _Exit(0);
}
/* AMD64 passes six integer arguments in registers. Further arguments
 * occupy consecutive stack slots. The supplied stack remains caller-owned. */
void makecontext(ucontext_t *u,void (*fn)(void),int argc,...)
{
    if(!u || !fn || argc<0 || argc>64 || !u->uc_stack.ss_sp ||
       u->uc_stack.ss_size<256 ||
       (uintptr_t)u->uc_stack.ss_sp>UINTPTR_MAX-u->uc_stack.ss_size)return;
    uintptr_t top=(uintptr_t)u->uc_stack.ss_sp+u->uc_stack.ss_size;
    size_t extra=argc>6?(size_t)(argc-6):0;
    if(u->uc_stack.ss_size<128+extra*sizeof(uint64_t))return;
    uintptr_t sp=((top-extra*sizeof(uint64_t))&~(uintptr_t)15)-8;
    uint64_t *stack=(uint64_t *)sp;
    stack[0]=(uintptr_t)__kilons_context_finish_entry;
    struct kilons_mcontext *m=&u->uc_mcontext;
    m->rip=(uintptr_t)fn;m->rsp=sp;m->cs=0x2b;m->ss=0x33;m->flags=0x202;
    m->r12=(uintptr_t)u->uc_link;
    uint64_t *regs[]={&m->rdi,&m->rsi,&m->rdx,&m->rcx,&m->r8,&m->r9};
    va_list ap;va_start(ap,argc);
    for(int i=0;i<argc;i++) {
        uint64_t v=va_arg(ap,uint64_t);
        if(i<6)*regs[i]=v;else stack[1+i-6]=v;
    }
    va_end(ap);
}
