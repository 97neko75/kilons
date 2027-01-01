/* Check POSIX interface enumeration against the native network stack. */
#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include <net/if.h>
#include <ifaddrs.h>
#include <arpa/inet.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(x) do { if(!(x)) { \
    printf("netifcheck: FAIL line %d errno %d\n",__LINE__,errno); return 1; \
} } while(0)
int main(int argc,char **argv)
{
    unsigned expected=argc>1?(unsigned)atoi(argv[1]):~0U;
    struct if_nameindex *names=if_nameindex();
    CHECK(names);
    unsigned count=0;
    for(struct if_nameindex *p=names;p->if_index;p++) {
        char name[IF_NAMESIZE];
        CHECK(p->if_name && if_nametoindex(p->if_name)==p->if_index);
        CHECK(if_indextoname(p->if_index,name) && !strcmp(name,p->if_name));
        count++;
    }
    CHECK(count>=1 && (expected==~0U || count==expected+1));
    if_freenameindex(names);
    struct ifaddrs *list;
    CHECK(!getifaddrs(&list) && list);
    unsigned loop4=0,loop6=0,eth4=0;
    for(struct ifaddrs *p=list;p;p=p->ifa_next) {
        CHECK(p->ifa_name && if_nametoindex(p->ifa_name));
        if(!p->ifa_addr)continue;
        if(!strcmp(p->ifa_name,"lo")) {
            if(p->ifa_addr->sa_family==AF_INET)loop4++;
            if(p->ifa_addr->sa_family==AF_INET6)loop6++;
            CHECK(p->ifa_flags&IFF_LOOPBACK);
        } else if(p->ifa_addr->sa_family==AF_INET) {
            CHECK(p->ifa_netmask && p->ifa_broadaddr);
            eth4++;
        }
    }
    freeifaddrs(list);
    CHECK(loop4 && loop6 && (expected==~0U || eth4==expected));
    puts("netifcheck: interface names, addresses and masks PASS");
    return 0;
}
