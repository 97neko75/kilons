#ifdef __cplusplus
extern "C" {
#endif
#ifndef KILONS_SYS_TIMES_H
#define KILONS_SYS_TIMES_H
#include <time.h>
struct tms {
    clock_t tms_utime,tms_stime,tms_cutime,tms_cstime;
};
clock_t times(struct tms *);
#endif

#ifdef __cplusplus
}
#endif
