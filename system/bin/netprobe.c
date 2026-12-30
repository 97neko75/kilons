/* Small end-to-end TCP/UDP echo client for network diagnostics. */
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <errno.h>

static int fail(const char *operation) {
    fprintf(stderr,"netprobe: %s: %s\n",operation,strerror(errno));return 1;
}
int main(int argc,char **argv) {
    if(argc!=4 || (strcmp(argv[1],"tcp") && strcmp(argv[1],"udp"))) {
        fprintf(stderr,"usage: netprobe tcp|udp ADDRESS PORT\n");return 2;
    }
    unsigned port=0;
    for(const char *p=argv[3];*p;p++) {
        if(*p<'0' || *p>'9' || port>6553U)return 2;
        port=port*10+(unsigned)(*p-'0');
    }
    if(!port || port>65535U)return 2;
    int tcp=!strcmp(argv[1],"tcp"),family=strchr(argv[2],':')?AF_INET6:AF_INET;
    struct sockaddr_in v4={.sin_family=AF_INET,.sin_port=htons((uint16_t)port)};
    struct sockaddr_in6 v6={.sin6_family=AF_INET6,.sin6_port=htons((uint16_t)port)};
    const struct sockaddr *addr; socklen_t len;
    if(family==AF_INET6) {
        if(inet_pton(family,argv[2],&v6.sin6_addr)!=1)return 2;
        addr=(const struct sockaddr *)&v6;len=sizeof v6;
    } else {
        if(inet_pton(family,argv[2],&v4.sin_addr)!=1)return 2;
        addr=(const struct sockaddr *)&v4;len=sizeof v4;
    }
    int fd=socket(family,tcp?SOCK_STREAM:SOCK_DGRAM,0);
    if(fd<0)return fail("socket");
    if(connect(fd,addr,len)<0){int e=errno;close(fd);errno=e;return fail("connect");}
    static const char message[]="kilons-network-v622";
    size_t sent=0,got=0;char reply[sizeof message-1];
    while(sent<sizeof reply) {
        ssize_t n=send(fd,message+sent,sizeof reply-sent,0);
        if(n<=0){close(fd);return fail("send");}
        sent+=(size_t)n;
        if(!tcp)break;
    }
    while(got<sizeof reply) {
        ssize_t n=recv(fd,reply+got,sizeof reply-got,0);
        if(n<=0){close(fd);return fail("recv");}
        got+=(size_t)n;
        if(!tcp)break;
    }
    int ok=got==sizeof reply && !memcmp(reply,message,sizeof reply);
    close(fd);
    if(!ok){fprintf(stderr,"netprobe: echo mismatch\n");return 1;}
    printf("netprobe: %s IPv%d PASS\n",argv[1],family==AF_INET6?6:4);
    return 0;
}
