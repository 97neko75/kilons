#ifndef KILONS_NET_INTERFACES_H
#define KILONS_NET_INTERFACES_H
#include <errno.h>
#include <net/if.h>
#include <stdint.h>
#include <string.h>
#include "syscall_internal.h"
#include "../../../include/net_control.h"

/* Native interface 0 is eth0 when a device exists. Public index 1 is
 * reserved for loopback. With no devices, native slot 0 represents lo. */
static inline int k_if_count(unsigned *count)
{
    uint32_t n=0;
    long r=k_syscall3(KILONS_SYS_NET_CONTROL,KILONS_NET_IFACE_COUNT,(long)&n,sizeof n);
    if(r<0){errno=(int)-r;return -1;}
    if(n>4){errno=EOVERFLOW;return -1;}
    *count=n;
    return 0;
}
static inline int k_if_info(unsigned slot, unsigned op, void *p, size_t n)
{
    long r=k_syscall3(KILONS_SYS_NET_CONTROL,op|(slot<<KILONS_NET_IFACE_SHIFT),(long)p,n);
    if(r<0){errno=(int)-r;return -1;}
    return 0;
}
static inline void k_if_name(unsigned index,char name[IF_NAMESIZE])
{
    if(index==1){strcpy(name,"lo");return;}
    name[0]='e';name[1]='t';name[2]='h';name[3]=(char)('0'+index-2);name[4]=0;
}
#endif
