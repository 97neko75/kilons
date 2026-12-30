#ifdef __cplusplus
extern "C" {
#endif
#ifndef KILONS_ARPA_INET_H
#define KILONS_ARPA_INET_H
#include <netinet/in.h>
#define INET_ADDRSTRLEN 16
#define INET6_ADDRSTRLEN 46
int inet_pton(int,const char *__restrict,void *__restrict);
const char *inet_ntop(int,const void *__restrict,char *__restrict,socklen_t);
in_addr_t inet_addr(const char *);
#endif

#ifdef __cplusplus
}
#endif
