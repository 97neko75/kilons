#ifdef __cplusplus
extern "C" {
#endif
#ifndef KILONS_USER_TIME_H
#define KILONS_USER_TIME_H
#include <sys/types.h>
#include <stddef.h>
#include <locale.h>
typedef long clock_t;
#define CLOCKS_PER_SEC 1000000L
clock_t clock(void);
#define CLOCK_REALTIME 0
#define CLOCK_MONOTONIC 1
#define TIMER_ABSTIME 1
#define TIME_UTC 1
#ifndef _STRUCT_TIMESPEC
#define _STRUCT_TIMESPEC
struct timespec {long tv_sec;long tv_nsec;};
#endif
int clock_gettime(int clock_id,struct timespec *result);
typedef int clockid_t;
int clock_nanosleep(clockid_t,int,const struct timespec *,struct timespec *);
int clock_getres(clockid_t,struct timespec *);
int timespec_get(struct timespec *,int);
int timespec_getres(struct timespec *,int);
int nanosleep(const struct timespec *requested,struct timespec *remaining);
time_t time(time_t *);
double difftime(time_t,time_t);
struct tm {
    int tm_sec,tm_min,tm_hour,tm_mday,tm_mon,tm_year;
    int tm_wday,tm_yday,tm_isdst;
};
struct tm *gmtime_r(const time_t *__restrict,struct tm *__restrict);
struct tm *localtime_r(const time_t *__restrict,struct tm *__restrict);
struct tm *gmtime(const time_t *);
struct tm *localtime(const time_t *);
time_t mktime(struct tm *);
time_t timegm(struct tm *);
size_t strftime(char *__restrict,size_t,const char *__restrict,const struct tm *__restrict);
size_t strftime_l(char *__restrict,size_t,const char *__restrict,const struct tm *__restrict,locale_t);
char *asctime(const struct tm *);
char *asctime_r(const struct tm *__restrict,char *__restrict);
char *ctime(const time_t *);
char *ctime_r(const time_t *__restrict,char *__restrict);
#endif

#ifdef __cplusplus
}
#endif
