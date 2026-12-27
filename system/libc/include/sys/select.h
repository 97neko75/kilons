#ifdef __cplusplus
extern "C" {
#endif
#ifndef KILONS_SYS_SELECT_H
#define KILONS_SYS_SELECT_H

#include <signal.h>
#include <sys/time.h>
#include <time.h>

#define FD_SETSIZE 1024
typedef struct { unsigned long bits[FD_SETSIZE / 64]; } fd_set;

static inline void FD_ZERO(fd_set *set)
{
    for (unsigned i = 0; i < FD_SETSIZE / 64; i++)
        set->bits[i] = 0;
}

static inline void FD_SET(int fd, fd_set *set)
{
    set->bits[fd / 64] |= 1UL << (fd % 64);
}

static inline void FD_CLR(int fd, fd_set *set)
{
    set->bits[fd / 64] &= ~(1UL << (fd % 64));
}

static inline int FD_ISSET(int fd, const fd_set *set)
{
    return !!(set->bits[fd / 64] & (1UL << (fd % 64)));
}

int select(int, fd_set *__restrict, fd_set *__restrict, fd_set *__restrict,
           struct timeval *__restrict);
int pselect(int, fd_set *__restrict, fd_set *__restrict, fd_set *__restrict,
            const struct timespec *__restrict, const sigset_t *__restrict);

#endif

#ifdef __cplusplus
}
#endif
