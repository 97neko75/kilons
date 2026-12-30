#include <errno.h>
#include <poll.h>
#include <sys/select.h>
#include <sys/mman.h>
#include <sys/uio.h>
#include "syscall_internal.h"
#include "cancel_internal.h"

ssize_t readv(int fd,const struct iovec *vec,int count)
{
    k_cancel_enter();long rc=k_syscall3(KILONS_SYS_READV,fd,(long)vec,count);k_cancel_leave();
    return k_posix_result(rc);
}

ssize_t writev(int fd,const struct iovec *vec,int count)
{
    k_cancel_enter();long rc=k_syscall3(KILONS_SYS_WRITEV,fd,(long)vec,count);k_cancel_leave();
    return k_posix_result(rc);
}

ssize_t preadv(int fd,const struct iovec *vec,int count,off_t offset)
{
    return k_posix_result(k_syscall6(KILONS_SYS_PREADV,fd,(long)vec,count,offset,0,0));
}

ssize_t pwritev(int fd,const struct iovec *vec,int count,off_t offset)
{
    return k_posix_result(k_syscall6(KILONS_SYS_PWRITEV,fd,(long)vec,count,offset,0,0));
}

int msync(void *addr,size_t length,int flags)
{
    return (int)k_posix_result(k_syscall3(26,(long)addr,(long)length,flags));
}

static int poll_wait(struct pollfd *fds,nfds_t count,const struct timespec *timeout,
                     const sigset_t *mask,int selecting)
{
    return (int)k_posix_result(k_syscall6(KILONS_SYS_PPOLL,(long)fds,count,
                                          (long)timeout,(long)mask,selecting,0));
}

int ppoll(struct pollfd fds[],nfds_t count,const struct timespec *timeout,const sigset_t *mask)
{
    return poll_wait(fds,count,timeout,mask,0);
}

int poll(struct pollfd fds[],nfds_t count,int timeout)
{
    if(timeout<0)return ppoll(fds,count,NULL,NULL);
    struct timespec duration={timeout/1000,(timeout%1000)*1000000L};
    return ppoll(fds,count,&duration,NULL);
}

int pselect(int limit,fd_set *restrict reads,fd_set *restrict writes,fd_set *restrict errors,
            const struct timespec *restrict timeout,const sigset_t *restrict mask)
{
    if(limit<0 || limit>FD_SETSIZE){errno=EINVAL;return -1;}
    struct pollfd fds[KILONS_OPEN_MAX];
    unsigned count=0;
    for(int fd=0;fd<limit;fd++) {
        short events=0;
        if(reads && FD_ISSET(fd,reads))events|=POLLIN;
        if(writes && FD_ISSET(fd,writes))events|=POLLOUT;
        if(errors && FD_ISSET(fd,errors))events|=POLLPRI;
        if(!events)continue;
        if(fd>=KILONS_OPEN_MAX){errno=EBADF;return -1;}
        fds[count++]=(struct pollfd){fd,events,0};
    }
    int rc=poll_wait(fds,count,timeout,mask,1);
    if(rc<0)return -1;
    for(unsigned i=0;i<count;i++) {
        if(fds[i].revents&POLLNVAL){errno=EBADF;return -1;}
    }
    if(reads)FD_ZERO(reads);
    if(writes)FD_ZERO(writes);
    if(errors)FD_ZERO(errors);
    for(unsigned i=0;i<count;i++) {
        short request=fds[i].events,ready=fds[i].revents;
        int fd=fds[i].fd;
        if((request&POLLIN) && (ready&(POLLIN|POLLHUP|POLLERR)))FD_SET(fd,reads);
        if((request&POLLOUT) && (ready&(POLLOUT|POLLERR)))FD_SET(fd,writes);
        if((request&POLLPRI) && (ready&POLLPRI))FD_SET(fd,errors);
    }
    int bits=0;
    for(unsigned i=0;i<count;i++) {
        int fd=fds[i].fd;
        if(reads && FD_ISSET(fd,reads))bits++;
        if(writes && FD_ISSET(fd,writes))bits++;
        if(errors && FD_ISSET(fd,errors))bits++;
    }
    return bits;
}

int select(int limit,fd_set *restrict reads,fd_set *restrict writes,fd_set *restrict errors,
           struct timeval *restrict timeout)
{
    if(!timeout)return pselect(limit,reads,writes,errors,NULL,NULL);
    if(timeout->tv_sec<0 || timeout->tv_usec<0 || timeout->tv_usec>=1000000) {
        errno=EINVAL;
        return -1;
    }
    struct timespec duration={timeout->tv_sec,timeout->tv_usec*1000};
    return pselect(limit,reads,writes,errors,&duration,NULL);
}
