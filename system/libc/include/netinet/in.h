#ifdef __cplusplus
extern "C" {
#endif
#ifndef KILONS_NETINET_IN_H
#define KILONS_NETINET_IN_H
#include <sys/socket.h>
#include <stdint.h>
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
uint16_t htons(uint16_t);
uint16_t ntohs(uint16_t);
uint32_t htonl(uint32_t);
uint32_t ntohl(uint32_t);
#endif

#ifdef __cplusplus
}
#endif
