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
int main(int argc,char **argv) {
    unsigned count=4,timeout=KILONS_NET_HZ;
    int c;
    while((c=getopt(argc,argv,"c:W:"))!=-1) {
        if(c=='c') { if(positive(optarg,1000,&count)<0)return usage("ping [-c count] [-W seconds] host"); }
        else if(c=='W') {
            unsigned seconds;
            if(positive(optarg,10,&seconds)<0)return usage("ping [-c count] [-W seconds] host");
            timeout=seconds*KILONS_NET_HZ;
        } else return usage("ping [-c count] [-W seconds] host");
    }
    if(argc-optind!=1)return usage("ping [-c count] [-W seconds] host");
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
