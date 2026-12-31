#include <stdint.h>
#include <arpa/inet.h>
#include "../../../include/tls_abi.h"
#include "syscall_internal.h"
#include "../../../include/net_control.h"

/* Synchronous public resolver backed by the kernel's asynchronous DNS
 * transport. Return a negative errno or a network-byte-order address. */
int kilons_resolve_ipv4(const char *name,uint32_t *address)
{
    long result=k_syscall3(KILONS_SYS_RESOLVE,(long)name,0,0);
    if(result<0)return (int)result;
    *address=htonl((uint32_t)result);
    return 0;
}

int kilons_resolve_ipv6(const char *name,struct in6_addr *address)
{
    return (int)k_syscall3(KILONS_SYS_RESOLVE6,(long)name,(long)address,0);
}
