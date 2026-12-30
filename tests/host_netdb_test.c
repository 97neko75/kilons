#include <assert.h>
#include <errno.h>
#include <netdb.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
_Thread_local int errno;
static int resolve_calls;
static int resolve6_calls;
int kilons_resolve_ipv6(const char *name,struct in6_addr *address)
{
    resolve6_calls++;
    if(strcmp(name,"example.test"))return -2;
    return inet_pton(AF_INET6,"2001:db8::1234",address)==1?0:-2;
}
int kilons_resolve_ipv4(const char *name,uint32_t *address)
{
    resolve_calls++;
    if(strcmp(name,"example.test"))return -2;
    *address=htonl(0x0a020304U);
    return 0;
}
int main(void)
{
    struct in_addr ip;
    char text[32],host[64],service[16];
    assert(inet_pton(AF_INET,"127.0.0.1",&ip)==1);
    assert(ip.s_addr==htonl(INADDR_LOOPBACK));
    assert(inet_ntop(AF_INET,&ip,text,sizeof text) && !strcmp(text,"127.0.0.1"));
    assert(!inet_ntop(AF_INET,&ip,text,4) && errno==ENOSPC);
    assert(inet_pton(AF_INET,"256.1.2.3",&ip)==0);
    assert(inet_pton(AF_INET,"01.2.3.4",&ip)==0);
    struct addrinfo hints={0},*result=NULL;
    hints.ai_family=AF_INET;hints.ai_socktype=SOCK_STREAM;hints.ai_flags=AI_CANONNAME;
    assert(!getaddrinfo("localhost","http",&hints,&result));
    assert(result && !result->ai_next && result->ai_protocol==IPPROTO_TCP);
    assert(!strcmp(result->ai_canonname,"localhost"));
    assert(!getnameinfo(result->ai_addr,result->ai_addrlen,host,sizeof host,service,sizeof service,0));
    assert(!strcmp(host,"localhost") && !strcmp(service,"http"));
    assert(getnameinfo(result->ai_addr,result->ai_addrlen,host,2,service,sizeof service,NI_NUMERICHOST)==EAI_OVERFLOW);
    assert(!getnameinfo(result->ai_addr,result->ai_addrlen,host,sizeof host,service,sizeof service,NI_NUMERICHOST|NI_NUMERICSERV));
    assert(!strcmp(host,"127.0.0.1") && !strcmp(service,"80"));
    freeaddrinfo(result);
    hints.ai_flags=0;
    assert(!getaddrinfo("example.test","80",&hints,&result));
    assert(resolve_calls==1 && ((struct sockaddr_in *)result->ai_addr)->sin_addr.s_addr==htonl(0x0a020304U));
    freeaddrinfo(result);
    assert(getaddrinfo("missing.test","80",&hints,&result)==EAI_NONAME && !result);
    hints.ai_flags=AI_NUMERICHOST;
    assert(getaddrinfo("localhost","80",&hints,&result)==EAI_NONAME && !result);
    hints.ai_flags=AI_PASSIVE|AI_NUMERICSERV;hints.ai_socktype=0;
    assert(!getaddrinfo(NULL,"1234",&hints,&result));
    assert(result && result->ai_next && !((struct sockaddr_in *)result->ai_addr)->sin_addr.s_addr);
    freeaddrinfo(result);
    assert(getaddrinfo(NULL,NULL,NULL,&result)==EAI_NONAME);
    struct in6_addr ip6,expected6;
    char text6[INET6_ADDRSTRLEN];
    assert(inet_pton(AF_INET6,"2001:db8::1234",&ip6)==1);
    assert(inet_ntop(AF_INET6,&ip6,text6,sizeof text6) && !strcmp(text6,"2001:db8::1234"));
    assert(inet_pton(AF_INET6,"2001::db8::1",&expected6)==0);
    assert(inet_pton(AF_INET6,"::ffff:192.0.2.1",&expected6)==1);
    hints=(struct addrinfo){.ai_family=AF_INET6,.ai_socktype=SOCK_STREAM};
    assert(!getaddrinfo("example.test","443",&hints,&result));
    assert(resolve6_calls==1 && result->ai_family==AF_INET6);
    assert(!memcmp(&((struct sockaddr_in6 *)result->ai_addr)->sin6_addr,&ip6,sizeof ip6));
    assert(!getnameinfo(result->ai_addr,result->ai_addrlen,host,sizeof host,service,sizeof service,
                        NI_NUMERICHOST|NI_NUMERICSERV));
    assert(!strcmp(host,"2001:db8::1234") && !strcmp(service,"443"));
    freeaddrinfo(result);
    assert(getaddrinfo("127.0.0.1","80",&hints,&result)==EAI_NONAME && resolve6_calls==1);
    puts("IPv4/IPv6 conversion and address resolution PASS");
    return 0;
}
