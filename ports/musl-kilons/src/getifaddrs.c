#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "net_interfaces.h"
#include <ifaddrs.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdlib.h>

struct k_if_entry {
    struct ifaddrs a; /* Must be first, for freeifaddrs. */
    char name[IF_NAMESIZE];
    struct sockaddr_storage addr,mask,broadcast;
};
static void v4(struct sockaddr_storage *p,uint32_t address)
{
    struct sockaddr_in *a=(void *)p;
    a->sin_family=AF_INET;a->sin_addr.s_addr=htonl(address);
}
static void v6(struct sockaddr_storage *p,const void *address,unsigned scope)
{
    struct sockaddr_in6 *a=(void *)p;
    a->sin6_family=AF_INET6;a->sin6_scope_id=scope;
    memcpy(&a->sin6_addr,address,16);
}
static struct k_if_entry *append(struct ifaddrs ***tail,unsigned index,unsigned flags)
{
    struct k_if_entry *e=calloc(1,sizeof *e);
    if(!e)return NULL;
    k_if_name(index,e->name);e->a.ifa_name=e->name;e->a.ifa_flags=flags;
    e->a.ifa_addr=(struct sockaddr *)&e->addr;
    e->a.ifa_netmask=(struct sockaddr *)&e->mask;
    **tail=&e->a;*tail=&e->a.ifa_next;
    return e;
}
static void mask6(struct sockaddr_storage *p,unsigned bits)
{
    struct sockaddr_in6 *a=(void *)p;a->sin6_family=AF_INET6;
    for(unsigned i=0;i<16;i++) {
        unsigned take=bits>=8?8:bits;
        a->sin6_addr.s6_addr[i]=(unsigned char)(take?0xffU<<(8-take):0);
        bits-=take;
    }
}
int getifaddrs(struct ifaddrs **out)
{
    if(!out){errno=EINVAL;return -1;}
    *out=NULL;
    struct ifaddrs **tail=out;
    struct k_if_entry *e=append(&tail,1,IFF_UP|IFF_RUNNING|IFF_LOOPBACK);
    if(!e)goto fail;
    v4(&e->addr,0x7f000001U);v4(&e->mask,0xff000000U);
    static const unsigned char loop6[16]={0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1};
    e=append(&tail,1,IFF_UP|IFF_RUNNING|IFF_LOOPBACK);
    if(!e)goto fail;
    v6(&e->addr,loop6,0);mask6(&e->mask,128);
    unsigned n;
    if(k_if_count(&n)<0)goto fail;
    for(unsigned i=0;i<n;i++) {
        struct kilons_net_info info;
        struct net6_info info6;
        if(k_if_info(i,KILONS_NET_INFO,&info,sizeof info)<0)goto fail;
        if(!(info.flags&KILONS_NET_DEVICE))continue;
        unsigned flags=IFF_BROADCAST|((info.flags&KILONS_NET_UP)?IFF_UP|IFF_RUNNING:0);
        unsigned addresses=0;
        if(info.address) {
            e=append(&tail,i+2,flags);
            if(!e)goto fail;
            v4(&e->addr,info.address);v4(&e->mask,info.mask);
            v4(&e->broadcast,info.address|~info.mask);
            e->a.ifa_broadaddr=(struct sockaddr *)&e->broadcast;
            addresses++;
        }
        if(k_if_info(i,KILONS_NET_INFO6,&info6,sizeof info6)<0)goto fail;
        for(unsigned j=0;j<NET6_ADDR_SLOTS;j++) {
            const struct net6_address_info *a=&info6.addresses[j];
            if(a->state!=NET6_PREFERRED && a->state!=NET6_DEPRECATED)continue;
            e=append(&tail,i+2,flags);
            if(!e)goto fail;
            unsigned scope=(a->address.bytes[0]==0xfe && (a->address.bytes[1]&0xc0)==0x80)?i+2:0;
            v6(&e->addr,a->address.bytes,scope);mask6(&e->mask,a->prefix);
            addresses++;
        }
        if(!addresses) {
            e=append(&tail,i+2,flags);
            if(!e)goto fail;
            e->a.ifa_addr=NULL;e->a.ifa_netmask=NULL;
        }
    }
    return 0;
fail: {
    int err=errno;
    freeifaddrs(*out);*out=NULL;errno=err;return -1;
}}
