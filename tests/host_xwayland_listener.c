/* Test-only adapter for sandboxes that disallow filesystem AF_UNIX binds.
 * Xwayland still receives a real listening socket through -listenfd. */
#include <sys/socket.h>
#include <sys/un.h>
#include <netinet/in.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <stdio.h>
#include <unistd.h>
int __real_socket(int,int,int);
int __real_bind(int,const struct sockaddr *,socklen_t);
int __real_unlink(const char *);
int __wrap_socket(int family,int type,int protocol) {
    return __real_socket(family==AF_UNIX?AF_INET:family,type,protocol);
}
int __wrap_bind(int fd,const struct sockaddr *addr,socklen_t len) {
    if(addr && addr->sa_family==AF_UNIX) {
        const char *path=((const struct sockaddr_un *)addr)->sun_path;
        unsigned n;char extra;
        if(sscanf(path,"/tmp/.X11-unix/X%u%c",&n,&extra)!=1 || n>99){errno=EINVAL;return -1;}
        struct sockaddr_in tcp={.sin_family=AF_INET,.sin_port=htons((unsigned short)(6000+n)),
                                .sin_addr={htonl(INADDR_LOOPBACK)}};
        return __real_bind(fd,(const struct sockaddr *)&tcp,sizeof tcp);
    }
    return __real_bind(fd,addr,len);
}
int __wrap_unlink(const char *path) {
    if(!strncmp(path,"/tmp/.X11-unix/X",15))return 0;
    return __real_unlink(path);
}
