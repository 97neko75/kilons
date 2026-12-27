#ifdef __cplusplus
extern "C" {
#endif
#ifndef KILONS_POLL_H
#define KILONS_POLL_H

#include <signal.h>
#include <time.h>
#include "bits/posix_io.h"

typedef unsigned long nfds_t;

int poll(struct pollfd [], nfds_t, int);
int ppoll(struct pollfd [], nfds_t, const struct timespec *, const sigset_t *);

#endif

#ifdef __cplusplus
}
#endif
