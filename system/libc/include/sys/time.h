#ifdef __cplusplus
extern "C" {
#endif
#ifndef KILONS_SYS_TIME_H
#define KILONS_SYS_TIME_H

#include <sys/types.h>

struct timeval {
    time_t tv_sec;
    suseconds_t tv_usec;
};

#define ITIMER_REAL 0
struct itimerval {
    struct timeval it_interval;
    struct timeval it_value;
};
int getitimer(int,struct itimerval *);
int setitimer(int,const struct itimerval *__restrict,struct itimerval *__restrict);
int gettimeofday(struct timeval *__restrict, void *__restrict);

#endif

#ifdef __cplusplus
}
#endif
