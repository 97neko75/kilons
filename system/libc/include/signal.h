#ifdef __cplusplus
extern "C" {
#endif
#ifndef KILONS_SIGNAL_H
#define KILONS_SIGNAL_H
#include "sys/types.h"
#include <time.h>
#include <pthread.h>
#include "bits/signal_numbers.h"
#include "bits/signal_info.h"
#include "ucontext.h"
typedef int sig_atomic_t;
typedef unsigned long sigset_t;
#define SIG_DFL ((void (*)(int))0)
#define SIG_IGN ((void (*)(int))1)
#define SIG_ERR ((void (*)(int))-1)
typedef struct kilons_siginfo siginfo_t;
typedef union sigval sigval_t;
struct __kilons_pthread_attr;
struct sigevent {
    int sigev_notify;
    int sigev_signo;
    sigval_t sigev_value;
    void (*sigev_notify_function)(sigval_t);
    struct __kilons_pthread_attr *sigev_notify_attributes;
};
#define SIGEV_NONE 0
#define SIGEV_SIGNAL 1
#define SIGEV_THREAD 2
struct sigaction {
    union {void (*sa_handler)(int);void (*sa_sigaction)(int,siginfo_t *,void *);};
    sigset_t sa_mask;
    int sa_flags;
    unsigned reserved;
};
int sigaction(int, const struct sigaction *, struct sigaction *);
void (*signal(int, void (*)(int)))(int);
int sigemptyset(sigset_t *);
int sigfillset(sigset_t *);
int sigaddset(sigset_t *,int);
int sigdelset(sigset_t *,int);
int sigismember(const sigset_t *,int);
int sigpending(sigset_t *);
int sigprocmask(int,const sigset_t *,sigset_t *);
int sigsuspend(const sigset_t *);
int raise(int);
int sigwait(const sigset_t *__restrict,int *__restrict);
#define SIG2STR_MAX 32
int sig2str(int,char *);
int str2sig(const char *,int *);
#define CLD_STOPPED 5
#define CLD_CONTINUED 6
int kill(pid_t,int);
#define CLD_EXITED 1
#define CLD_KILLED 2
#define CLD_DUMPED 3
#define SA_SIGINFO KILONS_SA_SIGINFO
#define SI_USER KILONS_SI_USER
#define SI_QUEUE KILONS_SI_QUEUE
#define SI_TIMER KILONS_SI_TIMER
int sigqueue(pid_t,int,sigval_t);
int sigwaitinfo(const sigset_t *__restrict,siginfo_t *__restrict);
int sigtimedwait(const sigset_t *__restrict,siginfo_t *__restrict,const struct timespec *__restrict);
int pthread_sigmask(int,const sigset_t *__restrict,sigset_t *__restrict);
char *strsignal(int);
void psignal(int,const char *);
void psiginfo(const siginfo_t *,const char *);

#endif

#ifdef __cplusplus
}
#endif
