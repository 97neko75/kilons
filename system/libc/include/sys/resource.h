#ifdef __cplusplus
extern "C" {
#endif
#ifndef KILONS_SYS_RESOURCE_H
#define KILONS_SYS_RESOURCE_H
#include <sys/time.h>
typedef unsigned long rlim_t;
#define RLIM_INFINITY ((rlim_t)-1)
#define RLIMIT_NOFILE 0
#define RLIMIT_FSIZE 1
struct rlimit { rlim_t rlim_cur,rlim_max; };
#define RUSAGE_SELF 0
#define RUSAGE_CHILDREN (-1)
/* Additional counters are reserved and currently reported as zero. */
struct rusage {
    struct timeval ru_utime,ru_stime;
    long ru_maxrss,ru_ixrss,ru_idrss,ru_isrss,ru_minflt,ru_majflt;
    long ru_nswap,ru_inblock,ru_oublock,ru_msgsnd,ru_msgrcv;
    long ru_nsignals,ru_nvcsw,ru_nivcsw;
};
int getrusage(int,struct rusage *);
int getrlimit(int,struct rlimit *);
int setrlimit(int,const struct rlimit *);
#endif

#ifdef __cplusplus
}
#endif
