#ifndef KILONS_USER_NETCONTROL_H
#define KILONS_USER_NETCONTROL_H
#include "common.h"
#include "../../include/net_control.h"
#include <syscall_internal.h>
#include <arpa/inet.h>
#include <netdb.h>
#include <time.h>

static inline int net_control(unsigned op,void *data,size_t size) {
    return (int)k_posix_result(k_syscall3(KILONS_SYS_NET_CONTROL,op,(long)data,(long)size));
}
static inline int net_control_iface(unsigned iface,unsigned op,void *data,size_t size) {
    if(iface>=4){errno=EINVAL;return -1;}
    return net_control(op|(iface<<KILONS_NET_IFACE_SHIFT),data,size);
}
static inline int net_ping(uint32_t addr,unsigned ticks,struct kilons_net_ping_reply *reply) {
    return (int)k_posix_result(k_syscall3(KILONS_SYS_NET_PING,addr,ticks,(long)reply));
}
static inline int net_ping6(const struct net6_addr *addr,unsigned ticks,struct kilons_net_ping6_reply *reply) {
    struct kilons_net_ping6_request req={.address=*addr,.timeout=ticks};
    return (int)k_posix_result(k_syscall3(KILONS_SYS_NET_PING6,(long)&req,(long)reply,0));
}
static inline const char *net_address6(const struct net6_addr *addr,char text[INET6_ADDRSTRLEN]) {
    const char *p=inet_ntop(AF_INET6,addr->bytes,text,INET6_ADDRSTRLEN);
    return p?p:"?";
}
static inline int parse_ipv6(const char *text,struct net6_addr *addr) {
    return inet_pton(AF_INET6,text,addr->bytes)==1?0:-1;
}
static inline const char *net_address(uint32_t addr,char text[INET_ADDRSTRLEN]) {
    uint32_t network=htonl(addr);
    const char *p=inet_ntop(AF_INET,&network,text,INET_ADDRSTRLEN);
    return p?p:"?";
}
static inline int parse_ipv4(const char *text,uint32_t *addr) {
    uint32_t value;
    if(inet_pton(AF_INET,text,&value)!=1)return -1;
    *addr=ntohl(value);return 0;
}
static inline int resolve_ipv4(const char *name,uint32_t *addr) {
    struct addrinfo hints={.ai_family=AF_INET,.ai_socktype=SOCK_DGRAM},*result=NULL;
    int rc=getaddrinfo(name,NULL,&hints,&result);
    if(rc || !result) {
        dprintf(2,"%s: %s\n",name,gai_strerror(rc?rc:EAI_FAIL));
        if(result)freeaddrinfo(result);
        return -1;
    }
    *addr=ntohl(((struct sockaddr_in *)result->ai_addr)->sin_addr.s_addr);
    freeaddrinfo(result);return 0;
}
#endif
