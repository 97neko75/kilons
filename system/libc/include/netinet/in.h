#ifdef __cplusplus
extern "C" {
#endif
#ifndef KILONS_NETINET_IN_H
#define KILONS_NETINET_IN_H
#include <sys/socket.h>
#include <stdint.h>
#include <string.h>
#include "bits/internet_socket.h"
typedef unsigned short in_port_t;
typedef unsigned int in_addr_t;
struct in_addr {in_addr_t s_addr;};
struct sockaddr_in {
    sa_family_t sin_family;
    in_port_t sin_port;
    struct in_addr sin_addr;
    unsigned char sin_zero[8];
};
struct in6_addr { uint8_t s6_addr[16]; };
struct sockaddr_in6 {
    sa_family_t sin6_family;
    in_port_t sin6_port;
    uint32_t sin6_flowinfo;
    struct in6_addr sin6_addr;
    uint32_t sin6_scope_id;
};
#define IN6ADDR_ANY_INIT {{0}}
#define IN6ADDR_LOOPBACK_INIT {{0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1}}
extern const struct in6_addr in6addr_any,in6addr_loopback;
#define IN6_IS_ADDR_UNSPECIFIED(a) (memcmp((a)->s6_addr,in6addr_any.s6_addr,16)==0)
#define IN6_IS_ADDR_LOOPBACK(a) (memcmp((a)->s6_addr,in6addr_loopback.s6_addr,16)==0)
#define IN6_IS_ADDR_MULTICAST(a) ((a)->s6_addr[0]==0xff)
#define IN6_IS_ADDR_LINKLOCAL(a) ((a)->s6_addr[0]==0xfe && ((a)->s6_addr[1]&0xc0)==0x80)
uint16_t htons(uint16_t);
uint16_t ntohs(uint16_t);
uint32_t htonl(uint32_t);
uint32_t ntohl(uint32_t);
#endif

#ifdef __cplusplus
}
#endif
