#include <netdb.h>
#include <arpa/inet.h>
#include <string.h>
#include <errno.h>
#include "lookup.h"
extern int kilons_resolve_ipv4(const char *,uint32_t *);
extern int kilons_resolve_ipv6(const char *,struct in6_addr *);
extern int __musl_lookup_name(struct address *,char *,const char *,int,int);
int __lookup_name(struct address buf[static MAXADDRS],char canon[static 256],const char *name,int family,int flags)
{
    if (name && strlen(name)>=256) return EAI_NONAME;
    int r=__musl_lookup_name(buf,canon,name,family,flags);
    if(r>0 || !name || (flags&AI_NUMERICHOST))return r;
    int count=0,rc=-2;
    if(family!=AF_INET) {
        struct in6_addr a;
        rc=kilons_resolve_ipv6(name,&a);
        if(!rc) {memset(buf+count,0,sizeof *buf);buf[count].family=AF_INET6;memcpy(buf[count++].addr,&a,16);}
    }
    if(family!=AF_INET6) {
        uint32_t a;
        int v=kilons_resolve_ipv4(name,&a);
        if(!v) {memset(buf+count,0,sizeof *buf);buf[count].family=AF_INET;memcpy(buf[count++].addr,&a,4);}
        else if(!count)rc=v;
    }
    if(count){strcpy(canon,name);return count;}
    return rc==-2?EAI_NONAME:EAI_AGAIN;
}
