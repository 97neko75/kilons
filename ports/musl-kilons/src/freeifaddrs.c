#include <ifaddrs.h>
#include <stdlib.h>
void freeifaddrs(struct ifaddrs *p)
{
    while(p) {
        struct ifaddrs *next=p->ifa_next;
        free(p);p=next;
    }
}
