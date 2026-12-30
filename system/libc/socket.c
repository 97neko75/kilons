#include <sys/socket.h>
#include "syscall_internal.h"
#include "../../include/socket_message.h"

ssize_t sendmsg(int fd,const struct msghdr *msg,int flags)
{
    return k_posix_result(k_syscall3(KILONS_SYS_SENDMSG,fd,(long)msg,flags));
}
ssize_t recvmsg(int fd,struct msghdr *msg,int flags)
{
    return k_posix_result(k_syscall3(KILONS_SYS_RECVMSG,fd,(long)msg,flags));
}

int socket(int family,int type,int protocol)
{
    return (int)k_posix_result(k_syscall3(KILONS_SYS_SOCKET,family,type,protocol));
}
int bind(int fd,const struct sockaddr *address,socklen_t size)
{
    return (int)k_posix_result(k_syscall3(KILONS_SYS_BIND,fd,(long)address,size));
}
int listen(int fd,int backlog)
{
    return (int)k_posix_result(k_syscall3(KILONS_SYS_LISTEN,fd,backlog,0));
}
int connect(int fd,const struct sockaddr *address,socklen_t size)
{
    return (int)k_posix_result(k_syscall3(KILONS_SYS_CONNECT,fd,(long)address,size));
}
int accept4(int fd,struct sockaddr *restrict address,socklen_t *restrict size,int flags)
{
    return (int)k_posix_result(k_syscall6(KILONS_SYS_ACCEPT4,fd,(long)address,(long)size,flags,0,0));
}
int accept(int fd,struct sockaddr *restrict address,socklen_t *restrict size)
{
    return (int)k_posix_result(k_syscall3(KILONS_SYS_ACCEPT,fd,(long)address,(long)size));
}
int getsockname(int fd,struct sockaddr *restrict address,socklen_t *restrict size)
{
    return (int)k_posix_result(k_syscall3(KILONS_SYS_GETSOCKNAME,fd,(long)address,(long)size));
}
int getpeername(int fd,struct sockaddr *restrict address,socklen_t *restrict size)
{
    return (int)k_posix_result(k_syscall3(KILONS_SYS_GETPEERNAME,fd,(long)address,(long)size));
}

int socketpair(int family,int type,int protocol,int pair[2])
{
    return (int)k_posix_result(k_syscall6(KILONS_SYS_SOCKETPAIR,family,type,protocol,(long)pair,0,0));
}

int shutdown(int fd,int how)
{
    return (int)k_posix_result(k_syscall3(KILONS_SYS_SHUTDOWN,fd,how,0));
}

ssize_t send(int fd,const void *data,size_t count,int flags)
{
    return k_posix_result(k_syscall6(KILONS_SYS_SEND,fd,(long)data,count,flags,0,0));
}

ssize_t recv(int fd,void *data,size_t count,int flags)
{
    return k_posix_result(k_syscall6(KILONS_SYS_RECV,fd,(long)data,count,flags,0,0));
}

int getsockopt(int fd,int level,int option,void *restrict out,socklen_t *restrict size)
{
    return (int)k_posix_result(k_syscall6(KILONS_SYS_GETSOCKOPT,fd,level,option,(long)out,(long)size,0));
}

ssize_t sendto(int fd,const void *data,size_t count,int flags,const struct sockaddr *addr,socklen_t size)
{
    return k_posix_result(k_syscall6(KILONS_SYS_SEND,fd,(long)data,count,flags,(long)addr,size));
}
ssize_t recvfrom(int fd,void *restrict data,size_t count,int flags,struct sockaddr *restrict addr,socklen_t *restrict size)
{
    return k_posix_result(k_syscall6(KILONS_SYS_RECV,fd,(long)data,count,flags,(long)addr,(long)size));
}
