/* Host sandboxes may prohibit AF_UNIX. Only the hosted test binary maps
 * its local endpoint onto TCP loopback. The guest uses AF_UNIX unchanged. */
#include <sys/socket.h>
#include <netinet/in.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
int __real_socket(int,int,int);
int __real_bind(int,const struct sockaddr *,socklen_t);
int __wrap_socket(int domain,int type,int protocol) {
    return __real_socket(domain==AF_UNIX?AF_INET:domain,type,protocol);
}
int __wrap_bind(int fd,const struct sockaddr *addr,socklen_t size) {
    if(addr && addr->sa_family==AF_UNIX) {
        const char *port=getenv("KILONS_AUDIO_TEST_PORT");
        if(!port){errno=EINVAL;return -1;}
        struct sockaddr_in in={.sin_family=AF_INET,.sin_port=htons((unsigned short)atoi(port)),
                               .sin_addr={.s_addr=htonl(INADDR_LOOPBACK)}};
        return __real_bind(fd,(const struct sockaddr *)&in,sizeof in);
    }
    return __real_bind(fd,addr,size);
}
