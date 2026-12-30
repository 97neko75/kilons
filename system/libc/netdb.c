#include <netdb.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

/* DNS is provided by the kernel's asynchronous resolver transport. */
extern int kilons_resolve_ipv4(const char *,uint32_t *);
extern int kilons_resolve_ipv6(const char *,struct in6_addr *);
struct service { const char *name; unsigned port; int type; };
static const struct service services[]={
    {"http",80,SOCK_STREAM},{"https",443,SOCK_STREAM},
    {"ssh",22,SOCK_STREAM},{"domain",53,SOCK_STREAM},{"domain",53,SOCK_DGRAM}
};
static int service_port(const char *name,int type,int numeric,unsigned *port)
{
    if(!name){*port=0;return 0;}
    unsigned n=0;const char *p=name;
    while(*p>='0' && *p<='9') {
        n=n*10+(unsigned)(*p++-'0');
        if(n>65535)return EAI_SERVICE;
    }
    if(p!=name && !*p){*port=n;return 0;}
    if(numeric)return EAI_NONAME;
    for(size_t i=0;i<sizeof services/sizeof *services;i++)
        if(services[i].type==type && !strcmp(name,services[i].name)) {
            *port=services[i].port;return 0;
        }
    return EAI_SERVICE;
}
void freeaddrinfo(struct addrinfo *p)
{
    while(p){struct addrinfo *next=p->ai_next;free(p->ai_addr);free(p->ai_canonname);free(p);p=next;}
}
int getaddrinfo(const char *restrict node,const char *restrict service,
                const struct addrinfo *restrict hints,struct addrinfo **restrict result)
{
    if(!result)return EAI_FAIL;
    *result=NULL;
    if(!node && !service)return EAI_NONAME;
    int flags=hints?hints->ai_flags:0;
    int family=hints?hints->ai_family:AF_UNSPEC;
    int type=hints?hints->ai_socktype:0;
    int proto=hints?hints->ai_protocol:0;
    if(flags&~(AI_PASSIVE|AI_CANONNAME|AI_NUMERICHOST|AI_NUMERICSERV))return EAI_BADFLAGS;
    if((flags&AI_CANONNAME) && !node)return EAI_BADFLAGS;
    if(family!=AF_UNSPEC && family!=AF_INET && family!=AF_INET6)return EAI_FAMILY;
    if(type && type!=SOCK_STREAM && type!=SOCK_DGRAM)return EAI_SOCKTYPE;
    if(proto && proto!=IPPROTO_TCP && proto!=IPPROTO_UDP)return EAI_SERVICE;
    if((type==SOCK_STREAM && proto==IPPROTO_UDP) || (type==SOCK_DGRAM && proto==IPPROTO_TCP))
        return EAI_SERVICE;
    if(!type && proto)type=proto==IPPROTO_TCP?SOCK_STREAM:SOCK_DGRAM;
    uint32_t address=0;
    struct in6_addr address6={{0}};
    int have4=0,have6=0,last_error=0;
    const char *canonical=node;
    if(!node) {
        if(family!=AF_INET6){address=htonl(flags&AI_PASSIVE?INADDR_ANY:INADDR_LOOPBACK);have4=1;}
        if(family!=AF_INET){if(!(flags&AI_PASSIVE))address6=in6addr_loopback;have6=1;}
    } else if(!(flags&AI_NUMERICHOST) && !strcmp(node,"localhost")) {
        if(family!=AF_INET6){address=htonl(INADDR_LOOPBACK);have4=1;}
        if(family!=AF_INET){address6=in6addr_loopback;have6=1;}
    } else {
        if(family!=AF_INET && inet_pton(AF_INET6,node,&address6)==1)have6=1;
        if(family!=AF_INET6 && inet_pton(AF_INET,node,&address)==1)have4=1;
        if(!have4 && !have6) {
            /* A numeric address of the other family must not be sent to DNS. */
            struct in6_addr tmp6;uint32_t tmp4;
            if((family==AF_INET && inet_pton(AF_INET6,node,&tmp6)==1) ||
               (family==AF_INET6 && inet_pton(AF_INET,node,&tmp4)==1) ||
               (flags&AI_NUMERICHOST))return EAI_NONAME;
            if(family!=AF_INET) {
                last_error=kilons_resolve_ipv6(node,&address6);
                if(!last_error)have6=1;
            }
            if(family!=AF_INET6) {
                int rc=kilons_resolve_ipv4(node,&address);
                if(!rc)have4=1;
                else if(!have6)last_error=rc;
            }
            if(!have4 && !have6)return last_error==-2?EAI_NONAME:
                last_error==-101 || last_error==-110 || last_error==-4?EAI_AGAIN:EAI_FAIL;
        }
    }
    struct addrinfo *head=NULL,**tail=&head;
    for(int af=0;af<2;af++) {
        int fam=af?AF_INET:AF_INET6;
        if((af && !have4) || (!af && !have6))continue;
        for(int i=0;i<2;i++) {
            int st=i?SOCK_DGRAM:SOCK_STREAM;
            if(type && type!=st)continue;
            unsigned port;
            int rc=service_port(service,st,flags&AI_NUMERICSERV,&port);
            if(rc)continue;
            struct addrinfo *a=calloc(1,sizeof *a);
            size_t len=fam==AF_INET?sizeof(struct sockaddr_in):sizeof(struct sockaddr_in6);
            struct sockaddr *sa=calloc(1,len);
            if(!a || !sa){free(a);free(sa);freeaddrinfo(head);return EAI_MEMORY;}
            if(fam==AF_INET) {
                struct sockaddr_in *v=(struct sockaddr_in *)sa;
                v->sin_family=AF_INET;v->sin_port=htons((uint16_t)port);v->sin_addr.s_addr=address;
            } else {
                struct sockaddr_in6 *v=(struct sockaddr_in6 *)sa;
                v->sin6_family=AF_INET6;v->sin6_port=htons((uint16_t)port);v->sin6_addr=address6;
            }
            a->ai_flags=flags;a->ai_family=fam;a->ai_socktype=st;
            a->ai_protocol=i?IPPROTO_UDP:IPPROTO_TCP;
            a->ai_addrlen=(socklen_t)len;a->ai_addr=sa;
            if(!head && (flags&AI_CANONNAME)) {
                size_t n=strlen(canonical)+1;
                a->ai_canonname=malloc(n);
                if(!a->ai_canonname){freeaddrinfo(a);freeaddrinfo(head);return EAI_MEMORY;}
                memcpy(a->ai_canonname,canonical,n);
            }
            *tail=a;tail=&a->ai_next;
        }
    }
    if(!head)return (flags&AI_NUMERICSERV)?EAI_NONAME:EAI_SERVICE;
    *result=head;return 0;
}
int getnameinfo(const struct sockaddr *restrict addr,socklen_t len,char *restrict host,
                socklen_t hostlen,char *restrict service,socklen_t servlen,int flags)
{
    if(flags&~(NI_NUMERICHOST|NI_NUMERICSERV|NI_NOFQDN|NI_NAMEREQD|NI_DGRAM))return EAI_BADFLAGS;
    if(!addr || len<sizeof(sa_family_t))return EAI_FAMILY;
    const struct sockaddr_in *sa=(const struct sockaddr_in *)addr;
    const struct sockaddr_in6 *sa6=(const struct sockaddr_in6 *)addr;
    if((addr->sa_family==AF_INET && len<sizeof *sa) ||
       (addr->sa_family==AF_INET6 && len<sizeof *sa6) ||
       (addr->sa_family!=AF_INET && addr->sa_family!=AF_INET6))return EAI_FAMILY;
    char h[INET6_ADDRSTRLEN],s[6];
    const char *hn=NULL,*sn=NULL;
    if(host && hostlen) {
        int loop=addr->sa_family==AF_INET?sa->sin_addr.s_addr==htonl(INADDR_LOOPBACK):
                 IN6_IS_ADDR_LOOPBACK(&sa6->sin6_addr);
        if(!(flags&NI_NUMERICHOST) && loop)hn="localhost";
        else if(flags&NI_NAMEREQD)return EAI_NONAME;
        else hn=addr->sa_family==AF_INET?inet_ntop(AF_INET,&sa->sin_addr,h,sizeof h):
                                            inet_ntop(AF_INET6,&sa6->sin6_addr,h,sizeof h);
    }
    if(service && servlen) {
        unsigned port=ntohs(addr->sa_family==AF_INET?sa->sin_port:sa6->sin6_port);
        int type=flags&NI_DGRAM?SOCK_DGRAM:SOCK_STREAM;
        if(!(flags&NI_NUMERICSERV))for(size_t i=0;i<sizeof services/sizeof *services;i++)
            if(services[i].port==port && services[i].type==type){sn=services[i].name;break;}
        if(!sn) {
            unsigned pos=5;s[pos]=0;
            do{s[--pos]=(char)('0'+port%10);port/=10;}while(port);
            sn=s+pos;
        }
    }
    if((hn && strlen(hn)>=hostlen) || (sn && strlen(sn)>=servlen))return EAI_OVERFLOW;
    if(hn)memcpy(host,hn,strlen(hn)+1);
    if(sn)memcpy(service,sn,strlen(sn)+1);
    return 0;
}
const char *gai_strerror(int code)
{
    switch(code) {
    case 0:return "Success";
    case EAI_BADFLAGS:return "Invalid flags";
    case EAI_NONAME:return "Name or service not known";
    case EAI_AGAIN:return "Temporary name resolution failure";
    case EAI_FAIL:return "Name resolution failure";
    case EAI_FAMILY:return "Unsupported address family";
    case EAI_SOCKTYPE:return "Unsupported socket type";
    case EAI_SERVICE:return "Unsupported service";
    case EAI_MEMORY:return "Out of memory";
    case EAI_SYSTEM:return "System error";
    case EAI_OVERFLOW:return "Buffer too small";
    default:return "Unknown error";
    }
}
