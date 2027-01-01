#ifndef KILONS_POSIX_IO_H
#define KILONS_POSIX_IO_H

/* The kernel and libc agree on these values. User programs use the
 * standard declarations in <poll.h> and <sys/uio.h>. */
#include "io_limits.h"
#define KILONS_SYS_EVENTFD 640
#define KILONS_SYS_READV 19
#define KILONS_SYS_WRITEV 20
#define KILONS_SYS_PREADV 295
#define KILONS_SYS_PWRITEV 296
#define KILONS_SYS_PPOLL 271
#define KILONS_SYS_MKFIFOAT 259

#define POLLIN     0x001
#define POLLPRI    0x002
#define POLLOUT    0x004
#define POLLERR    0x008
#define POLLHUP    0x010
#define POLLNVAL   0x020
#define POLLRDNORM 0x040
#define POLLRDBAND 0x080
#define POLLWRNORM 0x100
#define POLLWRBAND 0x200

struct pollfd {
    int fd;
    short events;
    short revents;
};

#endif
