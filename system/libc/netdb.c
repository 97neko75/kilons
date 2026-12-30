#include <netdb.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>

/* DNS is provided by the kernel's asynchronous resolver transport. */
extern int kilons_resolve_ipv4(const char *,uint32_t *);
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
    if(family!=AF_UNSPEC && family!=AF_INET)return EAI_FAMILY;
    if(type && type!=SOCK_STREAM && type!=SOCK_DGRAM)return EAI_SOCKTYPE;
    if(proto && proto!=IPPROTO_TCP && proto!=IPPROTO_UDP)return EAI_SERVICE;
    if((type==SOCK_STREAM && proto==IPPROTO_UDP) || (type==SOCK_DGRAM && proto==IPPROTO_TCP))
        return EAI_SERVICE;
    if(!type && proto)type=proto==IPPROTO_TCP?SOCK_STREAM:SOCK_DGRAM;
    uint32_t address;
    const char *canonical=node;
    if(!node)address=htonl(flags&AI_PASSIVE?INADDR_ANY:INADDR_LOOPBACK);
    else if(!(flags&AI_NUMERICHOST) && !strcmp(node,"localhost"))address=htonl(INADDR_LOOPBACK);
    else if(inet_pton(AF_INET,node,&address)!=1) {
        if(flags&AI_NUMERICHOST)return EAI_NONAME;
        int rc=kilons_resolve_ipv4(node,&address);
        if(rc<0)return rc==-2?EAI_NONAME:rc==-101 || rc==-110 || rc==-4?EAI_AGAIN:EAI_FAIL;
    }
    struct addrinfo *head=NULL,**tail=&head;
    for(int i=0;i<2;i++) {
        int st=i?SOCK_DGRAM:SOCK_STREAM;
        if(type && type!=st)continue;
        unsigned port;
        int rc=service_port(service,st,flags&AI_NUMERICSERV,&port);
        if(rc)continue;
        struct addrinfo *a=calloc(1,sizeof *a);
        struct sockaddr_in *sa=calloc(1,sizeof *sa);
        if(!a || !sa){free(a);free(sa);freeaddrinfo(head);return EAI_MEMORY;}
        sa->sin_family=AF_INET;sa->sin_port=htons((uint16_t)port);sa->sin_addr.s_addr=address;
        a->ai_flags=flags;a->ai_family=AF_INET;a->ai_socktype=st;
        a->ai_protocol=i?IPPROTO_UDP:IPPROTO_TCP;
        a->ai_addrlen=sizeof *sa;a->ai_addr=(struct sockaddr *)sa;
        if(!head && (flags&AI_CANONNAME)) {
            size_t n=strlen(canonical)+1;
            a->ai_canonname=malloc(n);
            if(!a->ai_canonname){freeaddrinfo(a);freeaddrinfo(head);return EAI_MEMORY;}
            memcpy(a->ai_canonname,canonical,n);
        }
        *tail=a;tail=&a->ai_next;
    }
    if(!head)return (flags&AI_NUMERICSERV)?EAI_NONAME:EAI_SERVICE;
    *result=head;return 0;
}
int getnameinfo(const struct sockaddr *restrict addr,socklen_t len,char *restrict host,
                socklen_t hostlen,char *restrict service,socklen_t servlen,int flags)
{
    if(flags&~(NI_NUMERICHOST|NI_NUMERICSERV|NI_NOFQDN|NI_NAMEREQD|NI_DGRAM))return EAI_BADFLAGS;
    if(!addr || len<sizeof(struct sockaddr_in))return EAI_FAMILY;
    if(addr->sa_family!=AF_INET)return EAI_FAMILY;
    const struct sockaddr_in *sa=(const struct sockaddr_in *)addr;
    char h[INET_ADDRSTRLEN],s[6];
    const char *hn=NULL,*sn=NULL;
    if(host && hostlen) {
        if(!(flags&NI_NUMERICHOST) && sa->sin_addr.s_addr==htonl(INADDR_LOOPBACK))hn="localhost";
        else if(flags&NI_NAMEREQD)return EAI_NONAME;
        else hn=inet_ntop(AF_INET,&sa->sin_addr,h,sizeof h);
    }
    if(service && servlen) {
        unsigned port=ntohs(sa->sin_port);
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
