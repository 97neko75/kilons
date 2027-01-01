#ifndef KILONS_AUDIO_SERVICE_H
#define KILONS_AUDIO_SERVICE_H
#include <stdint.h>
#include <string.h>
#include <errno.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/un.h>
#include "mix.h"
#define KA_SOCKET "/tmp/kilons-audio.sock"
#define KA_WIRE_SIZE 16
enum { KA_PLAY=1, KA_STATUS=2, KA_MASTER=3, KA_REPLY=128 };
/* Wire format is four little-endian 32-bit words: magic, operation,
 * argument and value. A PLAY request is followed by raw PCM after its reply. */
static inline void ka_put(unsigned char *p,uint32_t v) {
    for(unsigned i=0;i<4;i++)p[i]=(unsigned char)(v>>(i*8));
}
static inline uint32_t ka_get(const unsigned char *p) {
    return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;
}
static inline void ka_message(unsigned char *p,unsigned op,unsigned arg,unsigned value) {
    memcpy(p,"KAS1",4);ka_put(p+4,op);ka_put(p+8,arg);ka_put(p+12,value);
}
static inline int ka_transfer(int fd,void *buf,size_t n,int writing) {
    unsigned char *p=buf;
    while(n) {
        ssize_t r=writing?write(fd,p,n):read(fd,p,n);
        if(r<0 && errno==EINTR)continue;
        if(r<=0){if(!r)errno=EPIPE;return -1;}
        p+=r;n-=(size_t)r;
    }
    return 0;
}
/* The caller owns the connected socket. The response carries status (errno
 * or zero), then master volume and active stream count in two 16-bit halves. */
static inline int ka_connect(const char *path,unsigned op,unsigned arg,uint32_t *status) {
    struct sockaddr_un a={0};a.sun_family=AF_UNIX;
    if(strlen(path)>=sizeof a.sun_path){errno=ENAMETOOLONG;return -1;}
    strcpy(a.sun_path,path);
    int fd=socket(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0);
    if(fd<0)return -1;
    unsigned char msg[KA_WIRE_SIZE];ka_message(msg,op,arg,0);
    if(connect(fd,(struct sockaddr *)&a,sizeof a)<0 || ka_transfer(fd,msg,sizeof msg,1)<0 ||
       ka_transfer(fd,msg,sizeof msg,0)<0 || memcmp(msg,"KAS1",4) || ka_get(msg+4)!=KA_REPLY) {
        int e=errno?errno:EPROTO;close(fd);errno=e;return -1;
    }
    if(ka_get(msg+8)){int e=(int)ka_get(msg+8);close(fd);errno=e;return -1;}
    if(status)*status=ka_get(msg+12);
    return fd;
}
#endif
