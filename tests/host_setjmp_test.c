/* Exercise the AMD64 jump assembly with a hosted signal-mask shim. */
#include <setjmp.h>
#include <signal.h>
#include <assert.h>
#include <stdio.h>
static sigset_t mask;
static unsigned jumps;
int sigprocmask(int how,const sigset_t *set,sigset_t *old)
{
    assert(how==SIG_SETMASK);
    if(old)*old=mask;
    if(set)mask=*set;
    return 0;
}
long k_syscall3(long nr,long sp,long b,long c)
{
    assert(nr==515 && sp && !b && !c);
    jumps++;
    return 0;
}
static jmp_buf saved;
static sigjmp_buf sigsaved;
static void nested(void) {longjmp(saved,0);}
static void nested_signal(void) {mask=0;siglongjmp(sigsaved,7);}
int main(void)
{
    volatile int count=0;
    switch(setjmp(saved)) {
    case 0: count++;nested();assert(0);break;
    case 1: count++;break;
    default: assert(0);
    }
    assert(count==2 && jumps==1);
    mask=0x1234;
    int value=sigsetjmp(sigsaved,1);
    if(!value)nested_signal();
    assert(value==7 && mask==0x1234 && jumps==2);
    mask=0x5678;
    value=sigsetjmp(sigsaved,0);
    if(!value)nested_signal();
    assert(value==7 && mask==0 && jumps==3);
    puts("AMD64 setjmp/longjmp and signal-mask restoration PASS");
    return 0;
}
