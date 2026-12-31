#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <locale.h>
#include <pthread.h>
#include <semaphore.h>
#include <signal.h>
#include <spawn.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <wchar.h>
#include "locale_impl.h"
#include "pthread_impl.h"

size_t wcslcpy(wchar_t *restrict d,const wchar_t *restrict s,size_t n)
{
    size_t len=wcslen(s),copy=n?(len<n-1?len:n-1):0;
    if(n){wmemcpy(d,s,copy);d[copy]=0;}
    return len;
}
size_t wcslcat(wchar_t *restrict d,const wchar_t *restrict s,size_t n)
{
    size_t used=wcsnlen(d,n);
    return used+wcslcpy(used<n?d+used:d,s,n-used);
}
const char *getlocalename_l(int cat,locale_t loc)
{
    if(cat<0 || cat>=LC_ALL || !loc){errno=EINVAL;return 0;}
    if(loc==LC_GLOBAL_LOCALE)loc=&libc.global_locale;
    const struct __locale_map *map=loc->cat[cat];
    return map?map->name:"C";
}
int timespec_getres(struct timespec *ts,int base)
{
    if(base!=TIME_UTC)return 0;
    if(ts && clock_getres(CLOCK_REALTIME,ts))return 0;
    return base;
}
int posix_close(int fd,int flag)
{
    if(flag){errno=EINVAL;return -1;}
    return close(fd);
}
int posix_spawn_file_actions_addchdir(posix_spawn_file_actions_t *a,const char *p)
{return posix_spawn_file_actions_addchdir_np(a,p);}
int posix_spawn_file_actions_addfchdir(posix_spawn_file_actions_t *a,int fd)
{return posix_spawn_file_actions_addfchdir_np(a,fd);}

static const char *const names[32]={
    [SIGHUP]="HUP",[SIGINT]="INT",[SIGQUIT]="QUIT",[SIGILL]="ILL",
    [SIGTRAP]="TRAP",[SIGABRT]="ABRT",[SIGBUS]="BUS",[SIGFPE]="FPE",
    [SIGKILL]="KILL",[SIGUSR1]="USR1",[SIGSEGV]="SEGV",[SIGUSR2]="USR2",
    [SIGPIPE]="PIPE",[SIGALRM]="ALRM",[SIGTERM]="TERM",[SIGCHLD]="CHLD",
    [SIGCONT]="CONT",[SIGSTOP]="STOP",[SIGTSTP]="TSTP",[SIGTTIN]="TTIN",
    [SIGTTOU]="TTOU",[SIGURG]="URG",[SIGXCPU]="XCPU",[SIGXFSZ]="XFSZ",
    [SIGVTALRM]="VTALRM",[SIGPROF]="PROF",[SIGWINCH]="WINCH",
    [SIGPOLL]="POLL",[SIGSYS]="SYS"
};
int sig2str(int sig,char *out)
{
    if(!out || sig<=0 || sig>=32 || !names[sig])return -1;
    strcpy(out,names[sig]);return 0;
}
int str2sig(const char *s,int *out)
{
    if(!s || !out || !*s)return -1;
    for(int i=1;i<32;i++)if(names[i] && !strcmp(names[i],s)){*out=i;return 0;}
    unsigned n=0;
    for(;*s;s++){if(*s<'0'||*s>'9'||n>31)return -1;n=n*10+*s-'0';}
    if(n>0 && n<32 && names[n]){*out=n;return 0;}
    return -1;
}
static int valid_clock(clockid_t c){return c==CLOCK_REALTIME || c==CLOCK_MONOTONIC;}
int pthread_cond_clockwait(pthread_cond_t *restrict c,pthread_mutex_t *restrict m,
    clockid_t clk,const struct timespec *restrict ts)
{
    extern int __kilons_cond_clockwait(pthread_cond_t *,pthread_mutex_t *,clockid_t,const struct timespec *);
    if(!valid_clock(clk))return EINVAL;
    return __kilons_cond_clockwait(c,m,clk,ts);
}
int pthread_mutex_clocklock(pthread_mutex_t *restrict m,clockid_t clk,const struct timespec *restrict ts)
{
    extern int __kilons_mutex_clocklock(pthread_mutex_t *,clockid_t,const struct timespec *);
    if(!valid_clock(clk))return EINVAL;
    return __kilons_mutex_clocklock(m,clk,ts);
}
int pthread_rwlock_clockrdlock(pthread_rwlock_t *restrict rw,clockid_t clk,const struct timespec *restrict ts)
{
    extern int __kilons_rw_clockrdlock(pthread_rwlock_t *,clockid_t,const struct timespec *);
    if(!valid_clock(clk))return EINVAL;
    return __kilons_rw_clockrdlock(rw,clk,ts);
}
int pthread_rwlock_clockwrlock(pthread_rwlock_t *restrict rw,clockid_t clk,const struct timespec *restrict ts)
{
    extern int __kilons_rw_clockwrlock(pthread_rwlock_t *,clockid_t,const struct timespec *);
    if(!valid_clock(clk))return EINVAL;
    return __kilons_rw_clockwrlock(rw,clk,ts);
}
int sem_clockwait(sem_t *restrict sem,clockid_t clk,const struct timespec *restrict ts)
{
    extern int __kilons_sem_clockwait(sem_t *,clockid_t,const struct timespec *);
    if(!valid_clock(clk)){errno=EINVAL;return -1;}
    return __kilons_sem_clockwait(sem,clk,ts);
}
