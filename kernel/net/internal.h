#ifndef KILONS_NET_INTERNAL_H
#define KILONS_NET_INTERNAL_H
#include <kilons/net.h>
#include <kilons/kerrno.h>
#define N_EAGAIN K_EAGAIN
#define N_EINVAL K_EINVAL
#define N_ENOSPC K_ENOSPC
#define N_EIO K_EIO
#define N_ENETDOWN 100
#define N_ENETUNREACH 101
#define N_EHOSTUNREACH 113
#define N_EADDRINUSE 98
#define N_EADDRNOTAVAIL 99
#define N_EMSGSIZE 90
#define N_ENOTCONN 107
#define N_EISCONN 106
#define N_EINPROGRESS 115
#define N_ECONNREFUSED 111
#define N_ECONNRESET 104
#define N_ETIMEDOUT 110
#define N_EPIPE 32
#define N_EBADF K_EBADF
#define N_ENOBUFS 105
#define N_ENOENT K_ENOENT
extern uint64_t net_ticks;
extern struct net_config net_cfg;
extern struct net_device net_dev;
static inline uint16_t n_get16(const uint8_t *p) { return (uint16_t)(((uint16_t)p[0]<<8)|p[1]); }
static inline uint32_t n_get32(const uint8_t *p) { return ((uint32_t)p[0]<<24)|((uint32_t)p[1]<<16)|((uint32_t)p[2]<<8)|p[3]; }
static inline void n_put16(uint8_t *p,uint16_t x) { p[0]=(uint8_t)(x>>8);p[1]=(uint8_t)x; }
static inline void n_put32(uint8_t *p,uint32_t x) { p[0]=(uint8_t)(x>>24);p[1]=(uint8_t)(x>>16);p[2]=(uint8_t)(x>>8);p[3]=(uint8_t)x; }
static inline void n_copy(void *dst,const void *src,size_t n) {
    uint8_t *d=dst;const uint8_t *s=src;while(n--)*d++=*s++;
}
static inline void n_zero(void *dst,size_t n) { uint8_t *d=dst;while(n--)*d++=0; }
static inline bool n_equal(const void *a,const void *b,size_t n) {
    const uint8_t *x=a,*y=b;while(n--)if(*x++!=*y++)return false;return true;
}
/* Internet checksum and IPv4 pseudo-header checksum. A valid packet including
 * its checksum yields zero. */
uint16_t n_checksum(const void *data,size_t length);
uint16_t n_transport_sum(uint32_t src,uint32_t dst,uint8_t proto,const void *data,size_t length);
int n_ip_send(uint8_t proto,uint32_t dst,const void *payload,size_t length);
int n_ip_send_from(uint32_t src,uint8_t proto,uint32_t dst,const void *payload,size_t length);
bool n_udp_input(uint32_t src,uint32_t dst,const uint8_t *p,size_t n);
void n_tcp_input(uint32_t src,uint32_t dst,const uint8_t *p,size_t n);
void n_udp_reset(void);
void n_udp_error(uint32_t source,uint32_t destination,const uint8_t *udp,int error);
void n_tcp_reset(void);
void n_tcp_tick(void);
void n_tcp_mtu(uint32_t local,uint32_t remote,const uint8_t *quote,unsigned mtu,unsigned quoted_size);
void n_dhcp_reset(void);
void n_dhcp_tick(void);
void n_dns_reset(void);
void n_dns_tick(void);
uint32_t n_source_address(uint32_t destination);
void n_echo_reset(void);
void n_icmp_port_unreachable(uint32_t src,const uint8_t *ip,size_t header,const uint8_t *payload,size_t length);
void n_echo_input(uint32_t src,uint32_t dst,uint8_t ttl,const uint8_t *p,size_t n);
#endif
