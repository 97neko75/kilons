/* Test libc's POSIX conversions with a deterministic kernel ABI. */
#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/resource.h>
#include <sys/times.h>
#include "bits/usage_abi.h"

_Thread_local int errno;
static struct kilons_cpu_times sample;
static uint64_t elapsed;
static int failure;
long k_syscall3(long nr,long a,long b,long c)
{
    assert(nr==KILONS_SYS_CPU_TIMES && c==0);
    if(failure)return -failure;
    *(struct kilons_cpu_times *)(uintptr_t)a=sample;
    if(b)*(uint64_t *)(uintptr_t)b=elapsed;
    return 0;
}
long k_posix_result(long value)
{
    if(value<0){errno=(int)-value;return -1;}
    return value;
}
int main(void)
{
    sample=(struct kilons_cpu_times){123,4,201,2};elapsed=890;
    struct tms t;
    assert(times(&t)==890 && t.tms_utime==123 && t.tms_stime==4);
    assert(t.tms_cutime==201 && t.tms_cstime==2);
    assert(clock()==1270000);
    struct rusage r;
    assert(!getrusage(RUSAGE_SELF,&r) && r.ru_utime.tv_sec==1 && r.ru_utime.tv_usec==230000);
    assert(r.ru_stime.tv_sec==0 && r.ru_stime.tv_usec==40000 && r.ru_maxrss==0);
    assert(!getrusage(RUSAGE_CHILDREN,&r) && r.ru_utime.tv_sec==2 && r.ru_utime.tv_usec==10000);
    assert(getrusage(9,&r)<0 && errno==EINVAL);
    assert(getrusage(RUSAGE_SELF,0)<0 && errno==EFAULT);
    assert(times(0)==-1 && errno==EFAULT);
    sample.user=UINT64_MAX;
    assert(clock()==-1 && errno==EOVERFLOW);
    assert(times(&t)==-1 && errno==EOVERFLOW);
    failure=EIO;
    assert(getrusage(RUSAGE_SELF,&r)<0 && errno==EIO);
    puts("CPU usage conversion and error handling PASS");
}
