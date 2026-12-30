#include "syscall_internal.h"
#include "cancel_internal.h"
#include "time.h"
#include "unistd.h"
int clock_gettime(int clock_id,struct timespec *out){
    long rc=k_syscall3(228,clock_id,(long)out,0);
    if(rc<0 && rc>=-4095){errno=(int)-rc;return -1;}
    return (int)rc;
}
int nanosleep(const struct timespec *req,struct timespec *rem){
    k_cancel_enter();
    long rc=k_syscall3(35,(long)req,(long)rem,0);
    k_cancel_leave();
    if(rc<0){errno=(int)-rc;return -1;}
    return 0;
}

#include "include/sys/time.h"

int clock_getres(clockid_t id,struct timespec *result)
{
    return (int)k_posix_result(k_syscall3(229,id,(long)result,0));
}

int timespec_get(struct timespec *result,int base)
{
    if(base!=TIME_UTC || !result)return 0;
    return clock_gettime(CLOCK_REALTIME,result)==0?base:0;
}

int timespec_getres(struct timespec *result,int base)
{
    if(base!=TIME_UTC)return 0;
    return clock_getres(CLOCK_REALTIME,result)==0?base:0;
}

time_t time(time_t *result)
{
    struct timespec value;
    if(clock_gettime(CLOCK_REALTIME,&value)<0)return (time_t)-1;
    if(result)*result=value.tv_sec;
    return value.tv_sec;
}

int gettimeofday(struct timeval *restrict result,void *restrict zone)
{
    (void)zone;
    struct timespec value;
    if(clock_gettime(CLOCK_REALTIME,&value)<0)return -1;
    if(result)*result=(struct timeval){value.tv_sec,value.tv_nsec/1000};
    return 0;
}

unsigned sleep(unsigned seconds)
{
    struct timespec request={seconds,0},remaining;
    if(!nanosleep(&request,&remaining))return 0;
    if(errno==EINTR)return (unsigned)remaining.tv_sec+(remaining.tv_nsec!=0);
    return seconds;
}

int getitimer(int which,struct itimerval *current)
{
    return (int)k_posix_result(k_syscall3(36,which,(long)current,0));
}

int setitimer(int which,const struct itimerval *restrict next,struct itimerval *restrict old)
{
    return (int)k_posix_result(k_syscall3(38,which,(long)next,(long)old));
}

unsigned alarm(unsigned seconds)
{
    struct itimerval next={{0,0},{seconds,0}},old;
    if(setitimer(ITIMER_REAL,&next,&old)<0)return 0;
    unsigned long left=old.it_value.tv_sec+(old.it_value.tv_usec!=0);
    return left>__UINT32_MAX__?__UINT32_MAX__:(unsigned)left;
}

int clock_nanosleep(clockid_t clock,int flags,const struct timespec *request,struct timespec *remain)
{
    if((clock!=CLOCK_REALTIME && clock!=CLOCK_MONOTONIC) || (flags&~TIMER_ABSTIME))return EINVAL;
    if(!request)return EFAULT;
    if(request->tv_nsec<0 || request->tv_nsec>=1000000000L)return EINVAL;
    int saved=errno,error=0;
    struct timespec delay=*request;
    if(flags&TIMER_ABSTIME) {
        struct timespec now;
        if(clock_gettime(clock,&now)<0){error=errno;errno=saved;return error;}
        if(delay.tv_sec<now.tv_sec ||
           (delay.tv_sec==now.tv_sec && delay.tv_nsec<=now.tv_nsec))return 0;
        delay.tv_sec-=now.tv_sec;
        delay.tv_nsec-=now.tv_nsec;
        if(delay.tv_nsec<0){delay.tv_nsec+=1000000000L;delay.tv_sec--;}
        remain=NULL;
    }
    if(nanosleep(&delay,remain)<0)error=errno;
    errno=saved;
    return error;
}
