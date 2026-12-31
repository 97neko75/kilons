#include "pthread_impl.h"
#include "syscall.h"

_Noreturn void __kilons_cancel_entry(void)
{
    pthread_exit(PTHREAD_CANCELED);
}
long __cancel(void)
{
    pthread_t self=__pthread_self();
    if(self->canceldisable==PTHREAD_CANCEL_ENABLE || self->cancelasync)
        __kilons_cancel_entry();
    self->canceldisable=PTHREAD_CANCEL_DISABLE;
    __syscall(616,1,1);
    return -ECANCELED;
}
long __syscall_cp_c(syscall_arg_t nr,syscall_arg_t a,syscall_arg_t b,
    syscall_arg_t c,syscall_arg_t d,syscall_arg_t e,syscall_arg_t f)
{
    pthread_t self=__pthread_self();
    if(self->canceldisable==PTHREAD_CANCEL_DISABLE)
        return __syscall(nr,a,b,c,d,e,f);
    if(__syscall(616,3))return __cancel();
    long r=__syscall(nr,a,b,c,d,e,f);
    int pending=__syscall(616,4);
    if(pending && (r==-EINTR || r==-ECANCELED || nr==SYS_close))
        return __cancel();
    return r;
}
void __testcancel(void)
{
    if(__pthread_self()->cancel && !__pthread_self()->canceldisable)
        __cancel();
}
int pthread_cancel(pthread_t t)
{
    if(!t)return ESRCH;
    if(!t->tid)return 0;
    a_store(&t->cancel,1);
    if(t==__pthread_self() && t->cancelasync && !t->canceldisable)
        __kilons_cancel_entry();
    return -__syscall(615,t->tid);
}
