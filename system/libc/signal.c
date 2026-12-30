#include "include/signal.h"
#include "include/errno.h"
#include "unistd.h"
#include "syscall_internal.h"
#include "cancel_internal.h"
#include <stdio.h>
#include <string.h>
extern void kilons_signal_restore(void);

static int result(long value) {
    if(value>=0)return (int)value;
    errno=(int)-value;
    return -1;
}
int sigaction(int sig,const struct sigaction *action,struct sigaction *old) {
    return result(k_syscall6(13,sig,(long)action,(long)old,
                             (long)kilons_signal_restore,0,0));
}
void (*signal(int sig,void (*handler)(int)))(int) {
    struct sigaction action={.sa_handler=handler,.sa_flags=SA_RESTART},old;
    if(sigaction(sig,&action,&old)<0)return SIG_ERR;
    return old.sa_handler;
}
static unsigned long bit(int sig) {
    if(sig<=0 || sig>=32 || !(KILONS_SIGNAL_SET & (1UL<<sig))) {
        errno=EINVAL;
        return 0;
    }
    return 1UL<<sig;
}
int sigemptyset(sigset_t *set) { *set=0; return 0; }
int sigfillset(sigset_t *set) { *set=KILONS_SIGNAL_SET; return 0; }
int sigaddset(sigset_t *set,int sig) {
    unsigned long flag=bit(sig);
    if(!flag)return -1;
    *set|=flag;
    return 0;
}
int sigdelset(sigset_t *set,int sig) {
    unsigned long flag=bit(sig);
    if(!flag)return -1;
    *set&=~flag;
    return 0;
}
int sigismember(const sigset_t *set,int sig) {
    unsigned long flag=bit(sig);
    return flag?!!(*set&flag):-1;
}
int sigprocmask(int how,const sigset_t *set,sigset_t *old) {
    return result(k_syscall3(14,how,(long)set,(long)old));
}
int sigpending(sigset_t *set) { return result(k_syscall3(127,(long)set,0,0)); }
int sigsuspend(const sigset_t *set) { return result(k_syscall3(130,(long)set,0,0)); }
int pause(void) { return result(k_syscall3(34,0,0,0)); }
int raise(int sig) {
    int rc=pthread_kill(pthread_self(),sig);
    if(rc){errno=rc;return -1;}return 0;
}
int pthread_sigmask(int how,const sigset_t *restrict set,sigset_t *restrict old) {
    long rc=k_syscall3(14,how,(long)set,(long)old);
    return rc<0?(int)-rc:0;
}
int sigqueue(pid_t pid,int sig,const union sigval value) {
    unsigned long bits=0;
    _Static_assert(sizeof value==sizeof bits,"signal value ABI");
    memcpy(&bits,&value,sizeof value);
    return result(k_syscall3(KILONS_SYS_SIGQUEUE,pid,sig,(long)bits));
}
static int wait_info(const sigset_t *set,siginfo_t *info,const struct timespec *timeout) {
    k_cancel_enter();
    long rc=k_syscall3(KILONS_SYS_SIGWAITINFO,(long)set,(long)info,(long)timeout);
    k_cancel_leave();return result(rc);
}
int sigwaitinfo(const sigset_t *restrict set,siginfo_t *restrict info) {
    return wait_info(set,info,NULL);
}
int sigtimedwait(const sigset_t *restrict set,siginfo_t *restrict info,const struct timespec *restrict timeout) {
    return wait_info(set,info,timeout);
}


int sigwait(const sigset_t *restrict set,int *restrict sig)
{
    if(!sig)return EINVAL;
    int saved=errno;
    int rc=wait_info(set,NULL,NULL);
    if(rc<0){int error=errno;errno=saved;return error;}
    errno=saved;
    *sig=(int)rc;
    return 0;
}

/* POSIX names omit the SIG prefix. Keep the table in signal-number order. */
static const char *const signal_names[32]={
    [SIGHUP]="HUP",[SIGINT]="INT",[SIGQUIT]="QUIT",[SIGILL]="ILL",
    [SIGTRAP]="TRAP",[SIGABRT]="ABRT",[SIGBUS]="BUS",[SIGFPE]="FPE",
    [SIGKILL]="KILL",[SIGUSR1]="USR1",[SIGSEGV]="SEGV",[SIGUSR2]="USR2",
    [SIGPIPE]="PIPE",[SIGALRM]="ALRM",[SIGTERM]="TERM",[SIGCHLD]="CHLD",
    [SIGCONT]="CONT",[SIGSTOP]="STOP",[SIGTSTP]="TSTP",[SIGTTIN]="TTIN",
    [SIGTTOU]="TTOU",[SIGURG]="URG",[SIGXCPU]="XCPU",[SIGXFSZ]="XFSZ",
    [SIGVTALRM]="VTALRM",[SIGPROF]="PROF",[SIGWINCH]="WINCH",
    [SIGPOLL]="POLL",[SIGSYS]="SYS"
};

char *strsignal(int sig)
{
    static const char *const descriptions[32]={
        [SIGHUP]="Hangup",[SIGINT]="Interrupt",[SIGQUIT]="Quit",
        [SIGILL]="Illegal instruction",[SIGTRAP]="Trace trap",
        [SIGABRT]="Aborted",[SIGBUS]="Bus error",
        [SIGFPE]="Floating point exception",[SIGKILL]="Killed",
        [SIGUSR1]="User defined signal 1",[SIGSEGV]="Segmentation fault",
        [SIGUSR2]="User defined signal 2",[SIGPIPE]="Broken pipe",
        [SIGALRM]="Alarm clock",[SIGTERM]="Terminated",
        [SIGCHLD]="Child status changed",[SIGCONT]="Continued",
        [SIGSTOP]="Stopped",[SIGTSTP]="Stopped from terminal",
        [SIGTTIN]="Stopped (tty input)",[SIGTTOU]="Stopped (tty output)",
        [SIGURG]="Urgent I/O condition",[SIGXCPU]="CPU time limit exceeded",
        [SIGXFSZ]="File size limit exceeded",[SIGVTALRM]="Virtual timer expired",
        [SIGPROF]="Profiling timer expired",[SIGWINCH]="Window size changed",
        [SIGPOLL]="Pollable event",[SIGSYS]="Bad system call"
    };
    return (char *)(sig>0 && sig<32 && descriptions[sig]?
                    descriptions[sig]:"Unknown signal");
}
int sig2str(int sig,char *buffer)
{
    if(!buffer || sig<=0 || sig>=32 || !signal_names[sig])return -1;
    strcpy(buffer,signal_names[sig]);return 0;
}
int str2sig(const char *name,int *result)
{
    if(!name || !result || !*name)return -1;
    for(int i=1;i<32;i++)
        if(signal_names[i] && !strcmp(name,signal_names[i])){*result=i;return 0;}
    unsigned n=0;
    for(const char *p=name;*p;p++) {
        if(*p<'0' || *p>'9' || n>31)return -1;
        n=n*10+(unsigned)(*p-'0');
    }
    if(n>0 && n<32 && signal_names[n]){*result=(int)n;return 0;}
    return -1;
}

void psignal(int sig,const char *prefix) {
    char name[SIG2STR_MAX];
    if(sig2str(sig,name)<0)strcpy(name,"Unknown signal");
    if(prefix && *prefix)fprintf(stderr,"%s: ",prefix);
    fprintf(stderr,"%s\n",name);
}
void psiginfo(const siginfo_t *info,const char *prefix) {
    if(!info){psignal(0,prefix);return;}
    psignal(info->si_signo,prefix);
}
