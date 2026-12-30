/* Hosted integration only. Some build sandboxes forbid AF_UNIX sockets.
 * When requested, translate the desktop's stream endpoint to loopback TCP.
 * This file is never linked into the operating system or its applications. */
#include <sys/socket.h>
#include <sys/un.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

int __real_socket(int,int,int);
int __real_bind(int,const struct sockaddr *,socklen_t);
int __real_connect(int,const struct sockaddr *,socklen_t);

static int address(struct sockaddr_in *out,const struct sockaddr *source) {
    const char *value=getenv("KILONS_TEST_PORT");
    if(source && source->sa_family==AF_UNIX) {
        const struct sockaddr_un *un=(const struct sockaddr_un *)source;
        if(strstr(un->sun_path,"/wayland-0"))value=getenv("KILONS_TEST_WAYLAND_PORT");
    }
    if(!value)return 0;
    char *end=NULL;
    unsigned long port=strtoul(value,&end,10);
    if(!*value || *end || !port || port>65535){errno=EINVAL;return -1;}
    memset(out,0,sizeof *out);
    out->sin_family=AF_INET;out->sin_port=htons((unsigned short)port);
    out->sin_addr.s_addr=htonl(INADDR_LOOPBACK);
    return 1;
}
int __wrap_socket(int family,int type,int protocol) {
    struct sockaddr_in addr;
    int use=address(&addr,NULL);
    if(use<0)return -1;
    if(family!=AF_UNIX || !use)return __real_socket(family,type,protocol);
    int fd=__real_socket(AF_INET,type,protocol);
    if(fd>=0) {
        int yes=1;
        (void)setsockopt(fd,SOL_SOCKET,SO_REUSEADDR,&yes,sizeof yes);
        (void)setsockopt(fd,IPPROTO_TCP,TCP_NODELAY,&yes,sizeof yes);
    }
    return fd;
}
int __wrap_bind(int fd,const struct sockaddr *src,socklen_t length) {
    struct sockaddr_in addr;
    int use=address(&addr,src);
    if(use<0)return -1;
    if(use && src && src->sa_family==AF_UNIX)
        return __real_bind(fd,(const struct sockaddr *)&addr,sizeof addr);
    return __real_bind(fd,src,length);
}
int __wrap_connect(int fd,const struct sockaddr *src,socklen_t length) {
    struct sockaddr_in addr;
    int use=address(&addr,src);
    if(use<0)return -1;
    if(use && src && src->sa_family==AF_UNIX)
        return __real_connect(fd,(const struct sockaddr *)&addr,sizeof addr);
    return __real_connect(fd,src,length);
}
