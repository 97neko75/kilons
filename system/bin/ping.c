#include "netcontrol.h"

static int positive(const char *s,unsigned max,unsigned *value) {
    unsigned n=0;
    if(!s || !*s)return -1;
    while(*s) {
        if(*s<'0' || *s>'9' || n>max/10)return -1;
        n=n*10U+(unsigned)(*s++-'0');
        if(n>max)return -1;
    }
    if(!n)return -1;
    *value=n;return 0;
}
static int ping6(const char *name,unsigned count,unsigned timeout) {
    struct addrinfo hints={.ai_family=AF_INET6,.ai_socktype=SOCK_DGRAM},*result=NULL;
    int rc=getaddrinfo(name,NULL,&hints,&result);
    if(rc || !result){dprintf(2,"%s: %s\n",name,gai_strerror(rc?rc:EAI_FAIL));return 2;}
    struct net6_addr dst;
    memcpy(dst.bytes,((struct sockaddr_in6 *)result->ai_addr)->sin6_addr.s6_addr,16);
    freeaddrinfo(result);
    char text[INET6_ADDRSTRLEN];
    printf("PING6 %s (%s)\n",name,net_address6(&dst,text));fflush(stdout);
    unsigned received=0,sent=0;uint64_t min=UINT64_MAX,max=0,sum=0;
    for(unsigned i=0;i<count;i++) {
        struct kilons_net_ping6_reply reply;
        rc=net_ping6(&dst,timeout,&reply);int error=errno;sent++;
        if(!rc) {
            uint64_t ms=reply.elapsed_ticks*1000/KILONS_NET_HZ;
            printf("reply from %s: seq=%u hlim=%u time=%llu ms\n",net_address6(&dst,text),
                i+1,reply.hop_limit,(unsigned long long)ms);
            received++;sum+=ms;if(ms<min)min=ms;if(ms>max)max=ms;
        } else if(error==ETIMEDOUT)printf("timeout: seq=%u\n",i+1);
        else {errno=error;complain("ping -6");break;}
        fflush(stdout);
        if(i+1<count){struct timespec pause={1,0};if(nanosleep(&pause,NULL)<0 && errno==EINTR)break;}
    }
    printf("%u transmitted, %u received, %u%% loss\n",sent,received,sent?(sent-received)*100U/sent:0);
    if(received)printf("rtt min/avg/max = %llu/%llu/%llu ms\n",
        (unsigned long long)min,(unsigned long long)(sum/received),(unsigned long long)max);
    return finish_output()?2:received?0:1;
}
int main(int argc,char **argv) {
    unsigned count=4,timeout=KILONS_NET_HZ;int ipv6=0;
    int c;
    while((c=getopt(argc,argv,"46c:W:"))!=-1) {
        if(c=='6')ipv6=1;
        else if(c=='4')ipv6=0;
        else if(c=='c') { if(positive(optarg,1000,&count)<0)return usage("ping [-4|-6] [-c count] [-W seconds] host"); }
        else if(c=='W') {
            unsigned seconds;
            if(positive(optarg,10,&seconds)<0)return usage("ping [-4|-6] [-c count] [-W seconds] host");
            timeout=seconds*KILONS_NET_HZ;
        } else return usage("ping [-4|-6] [-c count] [-W seconds] host");
    }
    if(argc-optind!=1)return usage("ping [-4|-6] [-c count] [-W seconds] host");
    if(ipv6 || strchr(argv[optind],':'))return ping6(argv[optind],count,timeout);
    uint32_t address;
    if(resolve_ipv4(argv[optind],&address)<0)return 2;
    char text[INET_ADDRSTRLEN];
    printf("PING %s (%s)\n",argv[optind],net_address(address,text));fflush(stdout);
    unsigned received=0, sent=0;
    uint64_t min=UINT64_MAX,max=0,sum=0;
    for(unsigned i=0;i<count;i++) {
        struct kilons_net_ping_reply reply;
        int rc=net_ping(address,timeout,&reply);
        int error=errno;
        sent++;
        if(rc==0) {
            uint64_t ms=reply.elapsed_ticks*1000/KILONS_NET_HZ;
            printf("reply from %s: seq=%u ttl=%u time=%llu ms\n",net_address(reply.address,text),
                   i+1,reply.ttl,(unsigned long long)ms);
            received++;sum+=ms;if(ms<min)min=ms;if(ms>max)max=ms;
        } else if(error==ETIMEDOUT)printf("timeout: seq=%u\n",i+1);
        else { errno=error;complain("ping");break; }
        fflush(stdout);
        if(i+1<count) {
            struct timespec pause={1,0};
            if(nanosleep(&pause,NULL)<0 && errno==EINTR)break;
        }
    }
    printf("%u transmitted, %u received, %u%% loss\n",sent,received,
           sent?(sent-received)*100U/sent:0);
    if(received)printf("rtt min/avg/max = %llu/%llu/%llu ms\n",
        (unsigned long long)min,(unsigned long long)(sum/received),(unsigned long long)max);
    if(finish_output())return 2;
    return received?0:1;
}
