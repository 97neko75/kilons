#ifndef KILONS_SIGNAL_INFO_H
#define KILONS_SIGNAL_INFO_H
#include <stdint.h>
union sigval { int sival_int; void *sival_ptr; };
struct kilons_siginfo {
    int32_t si_signo,si_code,si_errno,si_pid;
    uint32_t si_uid;
    int32_t si_status;
    union sigval si_value;
    int32_t si_timerid,si_overrun;
};
#define KILONS_SI_USER 0
#define KILONS_SI_QUEUE (-1)
#define KILONS_SI_TIMER (-2)
#define KILONS_SA_SIGINFO 32
#define KILONS_SYS_SIGQUEUE 617
#define KILONS_SYS_SIGWAITINFO 618
#endif
