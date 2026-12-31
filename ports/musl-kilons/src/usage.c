#include <time.h>
#include <errno.h>
#include <limits.h>
#include <stdint.h>
#include <sys/resource.h>
#include <sys/times.h>
#include "bits/usage_abi.h"
#include "syscall_internal.h"

static int read_usage(struct kilons_cpu_times *usage,uint64_t *elapsed)
{
    return (int)k_posix_result(k_syscall3(KILONS_SYS_CPU_TIMES,(long)usage,(long)elapsed,0));
}
static clock_t as_clock(uint64_t ticks)
{
    if(ticks>LONG_MAX){errno=EOVERFLOW;return (clock_t)-1;}
    return (clock_t)ticks;
}
static struct timeval as_timeval(uint64_t ticks)
{
    uint64_t sec=ticks/KILONS_CPU_HZ;
    if(sec>(uint64_t)LONG_MAX)sec=LONG_MAX;
    return (struct timeval){(time_t)sec,(suseconds_t)((ticks%KILONS_CPU_HZ)*(1000000U/KILONS_CPU_HZ))};
}
clock_t times(struct tms *out)
{
    struct kilons_cpu_times u;
    uint64_t elapsed;
    if(!out){errno=EFAULT;return (clock_t)-1;}
    if(read_usage(&u,&elapsed)<0)return (clock_t)-1;
    if(u.user>LONG_MAX || u.system>LONG_MAX || u.children_user>LONG_MAX ||
       u.children_system>LONG_MAX || elapsed>LONG_MAX) {
        errno=EOVERFLOW;return (clock_t)-1;
    }
    *out=(struct tms){as_clock(u.user),as_clock(u.system),
                      as_clock(u.children_user),as_clock(u.children_system)};
    return (clock_t)elapsed;
}
clock_t clock(void)
{
    struct kilons_cpu_times u;
    if(read_usage(&u,0)<0)return (clock_t)-1;
    const uint64_t scale=CLOCKS_PER_SEC/KILONS_CPU_HZ;
    if(u.user>UINT64_MAX-u.system || u.user+u.system>(uint64_t)LONG_MAX/scale) {
        errno=EOVERFLOW;return (clock_t)-1;
    }
    return (clock_t)((u.user+u.system)*scale);
}
int getrusage(int who,struct rusage *out)
{
    struct kilons_cpu_times u;
    if(who!=RUSAGE_SELF && who!=RUSAGE_CHILDREN){errno=EINVAL;return -1;}
    if(!out){errno=EFAULT;return -1;}
    if(read_usage(&u,0)<0)return -1;
    *out=(struct rusage){0};
    out->ru_utime=as_timeval(who==RUSAGE_SELF?u.user:u.children_user);
    out->ru_stime=as_timeval(who==RUSAGE_SELF?u.system:u.children_system);
    return 0;
}
