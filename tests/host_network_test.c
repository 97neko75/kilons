#include <kilons/net.h>
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

static const uint8_t local_mac[6]={0x52,0x54,0,0x12,0x34,0x56};
static const uint8_t peer_mac[6]={0x52,0x54,0,0xab,0xcd,0xef};
static const uint8_t bcast[6]={255,255,255,255,255,255};
#define LOCAL NET_IPV4(10,0,2,15)
#define ROUTER NET_IPV4(10,0,2,2)
#define DNS NET_IPV4(10,0,2,3)
struct frame { size_t len; uint8_t b[NET_FRAME_MAX]; };
static struct frame sent[128];
static unsigned head,count;
static uint64_t now;
static uint16_t get16(const uint8_t *p) { return (uint16_t)(p[0]*256U+p[1]); }
static uint32_t get32(const uint8_t *p) { return (uint32_t)get16(p)<<16|get16(p+2); }
static void put16(uint8_t *p,uint16_t n) { p[0]=n>>8;p[1]=n; }
static void put32(uint8_t *p,uint32_t n) { put16(p,n>>16);put16(p+2,n); }
static uint16_t checksum(const uint8_t *p,size_t n) {
    uint32_t s=0;
    while(n>=2) { s+=get16(p);p+=2;n-=2; }
    if(n)s+=(uint32_t)*p<<8;
    while(s>>16)s=(s&65535)+(s>>16);
    return (uint16_t)~s;
}
static uint16_t transport(uint32_t src,uint32_t dst,uint8_t proto,const uint8_t *p,size_t n) {
    uint8_t buf[1512];
    assert(n+12<=sizeof buf);
    put32(buf,src);put32(buf+4,dst);buf[8]=0;buf[9]=proto;put16(buf+10,(uint16_t)n);
    memcpy(buf+12,p,n);return checksum(buf,n+12);
}
static int tx(void *ctx,const uint8_t *p,size_t n) {
    (void)ctx;
    /* IPv4 fixture does not model an IPv6 router or multicast listener. */
    if(n>=14 && get16(p+12)==0x86dd)return 0;
    assert(count<128 && n<=NET_FRAME_MAX);
    unsigned i=(head+count)%128;sent[i].len=n;memcpy(sent[i].b,p,n);count++;return 0;
}
static struct frame pop(void) {
    assert(count);struct frame f=sent[head];head=(head+1)%128;count--;return f;
}
static void clear_sent(void) { head=count=0; }
static void poll_at(uint64_t t) { now=t;net_poll(now); }
static void setup(bool configured) {
    struct net_device d={.transmit=tx};memcpy(d.mac,local_mac,6);
    clear_sent();now=0;assert(!net_init(&d,now));
    if(configured) {
        struct net_config c={LOCAL,NET_IPV4(255,255,255,0),ROUTER,DNS};net_config_set(&c);
    }
}
static void arp_reply(uint32_t ip) {
    uint8_t p[60]={0};memcpy(p,local_mac,6);memcpy(p+6,peer_mac,6);put16(p+12,0x806);
    put16(p+14,1);put16(p+16,0x800);p[18]=6;p[19]=4;put16(p+20,2);
    memcpy(p+22,peer_mac,6);put32(p+28,ip);memcpy(p+32,local_mac,6);put32(p+38,LOCAL);
    net_receive(p,sizeof p);
}
static void ip_in(uint32_t src,uint32_t dst,uint8_t proto,const uint8_t *body,size_t len,unsigned frag) {
    uint8_t f[NET_FRAME_MAX]={0};assert(len+34<=sizeof f);
    memcpy(f,dst==NET_BROADCAST?bcast:local_mac,6);memcpy(f+6,peer_mac,6);put16(f+12,0x800);
    uint8_t *p=f+14;p[0]=0x45;put16(p+2,(uint16_t)(20+len));put16(p+6,frag);
    p[8]=64;p[9]=proto;put32(p+12,src);put32(p+16,dst);put16(p+10,checksum(p,20));
    memcpy(p+20,body,len);net_receive(f,34+len);
}
static void udp_in(uint32_t src,uint32_t dst,uint16_t sport,uint16_t dport,
                   const uint8_t *data,size_t len,bool bad) {
    uint8_t p[1480]={0};assert(len+8<=sizeof p);
    put16(p,sport);put16(p+2,dport);put16(p+4,(uint16_t)(len+8));memcpy(p+8,data,len);
    uint16_t sum=transport(src,dst,17,p,len+8);put16(p+6,sum?sum:65535);
    if(bad)p[6]^=0x80;
    ip_in(src,dst,17,p,len+8,0);
}
static void tcp_in_window(uint32_t src,uint16_t sport,uint16_t dport,uint32_t seq,uint32_t ack,
                          uint8_t flags,const char *data,size_t len,uint16_t window) {
    uint8_t p[1480]={0};assert(len+20<=sizeof p);
    put16(p,sport);put16(p+2,dport);put32(p+4,seq);put32(p+8,ack);
    p[12]=0x50;p[13]=flags;put16(p+14,window);
    if(len)memcpy(p+20,data,len);
    put16(p+16,transport(src,LOCAL,6,p,len+20));
    ip_in(src,LOCAL,6,p,len+20,0);
}
static void tcp_in(uint32_t src,uint16_t sport,uint16_t dport,uint32_t seq,uint32_t ack,
                   uint8_t flags,const char *data,size_t len) {
    tcp_in_window(src,sport,dport,seq,ack,flags,data,len,8192);
}
static const uint8_t *verify_ip(struct frame *f,uint8_t proto) {
    assert(f->len>=34 && get16(f->b+12)==0x800);
    const uint8_t *p=f->b+14;assert(p[0]==0x45 && p[9]==proto && !checksum(p,20));
    unsigned total=get16(p+2);assert(total>=20 && total+14<=f->len);
    if(proto==6 || proto==17)
        assert(!transport(get32(p+12),get32(p+16),proto,p+20,total-20));
    return p+20;
}
static void test_udp_arp(void) {
    setup(true);
    int h=net_udp_bind(0,7000);assert(h>=0 && net_udp_bind(LOCAL,7000)==-EADDRINUSE);
    assert(net_udp_sendto(h,"hello",5,DNS,53)==5);
    struct frame f=pop();assert(get16(f.b+12)==0x806 && get32(f.b+38)==DNS);
    arp_reply(DNS);poll_at(0);
    f=pop();const uint8_t *p=verify_ip(&f,17);
    assert(get16(p)==7000 && get16(p+2)==53 && !memcmp(p+8,"hello",5));
    udp_in(DNS,LOCAL,53,7000,(const uint8_t *)"bad",3,true);
    char buf[16];struct net_peer peer;
    assert(net_udp_recvfrom(h,buf,sizeof buf,&peer,false)==-EAGAIN);
    udp_in(DNS,LOCAL,53,7000,(const uint8_t *)"abcdef",6,false);
    assert(net_udp_recvfrom(h,buf,3,&peer,true)==3 && !memcmp(buf,"abc",3));
    assert(peer.address==DNS && peer.port==53);
    assert(net_udp_recvfrom(h,buf,sizeof buf,&peer,false)==6 && !memcmp(buf,"abcdef",6));
    assert(!net_udp_connect(h,DNS,53));
    udp_in(DNS,LOCAL,54,7000,(const uint8_t *)"x",1,false);
    f=pop();p=verify_ip(&f,1);assert(p[0]==3 && p[1]==3);
    assert(net_udp_recvfrom(h,buf,sizeof buf,NULL,false)==-EAGAIN);
    udp_in(DNS,LOCAL,53,7000,(const uint8_t *)"",0,false);
    assert(net_udp_recvfrom(h,buf,sizeof buf,NULL,false)==0);
    /* An off-subnet destination resolves the gateway. */
    assert(net_udp_sendto(h,"x",1,NET_IPV4(8,8,8,8),53)==1);
    f=pop();assert(get16(f.b+12)==0x806 && get32(f.b+38)==ROUTER);
    arp_reply(ROUTER);poll_at(0);
    f=pop();p=verify_ip(&f,17);assert(get32(f.b+30)==NET_IPV4(8,8,8,8));
    net_udp_close(h);assert(net_udp_name(h,&(struct net_peer){0})==-EBADF);
    /* Fragments, invalid IPv4 checksums and truncated headers are rejected. */
    int u=net_udp_bind(0,7001);assert(u>=0);
    uint8_t raw[8]={0};put16(raw,1);put16(raw+2,7001);put16(raw+4,8);
    ip_in(DNS,LOCAL,17,raw,sizeof raw,0x2000);
    assert(net_udp_recvfrom(u,buf,sizeof buf,NULL,false)==-EAGAIN);
    net_receive(raw,sizeof raw);net_udp_close(u);
}
static void test_tcp(void) {
    setup(true);arp_reply(DNS);
    int h=net_tcp_open();assert(h>=0);
    assert(net_tcp_connect(h,DNS,80)==-EINPROGRESS);
    struct frame f=pop();const uint8_t *p=verify_ip(&f,6);
    assert(p[13]==2);uint16_t port=get16(p);uint32_t isn=get32(p+4);
    tcp_in(DNS,80,port,1000,isn+1,0x12,NULL,0);
    enum net_tcp_state state;assert(!net_tcp_status(h,&state) && state==NET_TCP_ESTABLISHED);
    f=pop();p=verify_ip(&f,6);assert(p[13]==0x10 && get32(p+8)==1001);
    assert(net_tcp_send(h,"hello",5)==5);
    f=pop();p=verify_ip(&f,6);assert(p[13]==0x18 && get32(p+4)==isn+1);
    poll_at(100);f=pop();p=verify_ip(&f,6);assert(get32(p+4)==isn+1);
    /* A partial ACK leaves the unacknowledged suffix on the retransmit timer. */
    tcp_in(DNS,80,port,1001,isn+3,0x10,NULL,0);
    poll_at(101);assert(!count);poll_at(300);f=pop();p=verify_ip(&f,6);
    assert(get32(p+4)==isn+3 && !memcmp(p+20,"llo",3));
    tcp_in(DNS,80,port,1009,isn+6,0x18,"bad",3);
    f=pop();p=verify_ip(&f,6);assert(get32(p+8)==1001);
    tcp_in(DNS,80,port,1001,isn+6,0x18,"world",5);
    f=pop();p=verify_ip(&f,6);assert(get32(p+8)==1006);
    char buf[16];assert(net_tcp_recv(h,buf,3,true)==3 && !memcmp(buf,"wor",3));
    assert(net_tcp_recv(h,buf,sizeof buf,false)==5 && !memcmp(buf,"world",5));
    (void)pop(); /* window update */
    tcp_in(DNS,80,port,1006,isn+6,0x11,NULL,0);
    f=pop();p=verify_ip(&f,6);assert(get32(p+8)==1007);
    assert(net_tcp_recv(h,buf,sizeof buf,false)==0);
    assert(!net_tcp_shutdown(h));f=pop();p=verify_ip(&f,6);
    assert(p[13]==0x11);
    tcp_in(DNS,80,port,1007,get32(p+4)+1,0x10,NULL,0);
    assert(!net_tcp_status(h,&state) && state==NET_TCP_CLOSED);net_tcp_close(h);
    /* Passive handshake and accept. */
    int l=net_tcp_open();assert(l>=0 && !net_tcp_bind(l,0,8080) && !net_tcp_listen(l,2));
    tcp_in(DNS,40000,8080,77,0,2,NULL,0);
    f=pop();p=verify_ip(&f,6);assert(p[13]==0x12 && get32(p+8)==78);
    uint32_t server_isn=get32(p+4);
    assert(net_tcp_accept(l,NULL)==-EAGAIN);
    tcp_in(DNS,40000,8080,78,server_isn+1,0x10,NULL,0);
    struct net_peer remote;
    int child=net_tcp_accept(l,&remote);assert(child>=0 && remote.address==DNS && remote.port==40000);
    tcp_in(DNS,40000,8080,78,server_isn+1,0x18,"abc",3);
    (void)pop();assert(net_tcp_recv(child,buf,sizeof buf,false)==3 && !memcmp(buf,"abc",3));
    (void)pop();net_tcp_close(child);net_tcp_close(l);
}
static void test_zero_window(void) {
    setup(true);arp_reply(DNS);
    int h=net_tcp_open();assert(h>=0 && net_tcp_connect(h,DNS,80)==-EINPROGRESS);
    struct frame f=pop();const uint8_t *p=verify_ip(&f,6);
    uint16_t port=get16(p);uint32_t isn=get32(p+4);
    tcp_in(DNS,80,port,1000,isn+1,0x12,NULL,0);
    (void)pop();
    tcp_in_window(DNS,80,port,1001,isn+1,0x10,NULL,0,0);
    assert(net_tcp_send(h,"abc",3)==3 && !count);
    poll_at(100);f=pop();p=verify_ip(&f,6);
    assert(p[13]==0x10 && get32(p+4)==isn && get16(f.b+16)==41);
    /* A delayed ACK must not reopen the window. */
    tcp_in_window(DNS,80,port,1001,isn,0x10,NULL,0,8192);
    assert(!count);
    tcp_in_window(DNS,80,port,1001,isn+1,0x10,NULL,0,8192);
    f=pop();p=verify_ip(&f,6);
    assert(p[13]==0x18 && get32(p+4)==isn+1 && !memcmp(p+20,"abc",3));
    net_tcp_close(h);
}
/* Exercise the wire format, including wraparound, reordered FIN, fast
 * retransmission and a real ICMP fragmentation-needed quote. */
static void test_tcp_windows(void) {
    setup(true);arp_reply(DNS);
    int h=net_tcp_open();assert(h>=0 && net_tcp_connect(h,DNS,80)==-EINPROGRESS);
    struct frame f=pop();const uint8_t *p=verify_ip(&f,6);
    uint16_t port=get16(p);uint32_t isn=get32(p+4),peer=0xfffffff8U;
    tcp_in(DNS,80,port,peer,isn+1,0x12,NULL,0);(void)pop();
    char data[2500];memset(data,'x',sizeof data);
    assert(net_tcp_send(h,data,sizeof data)==(int)sizeof data);
    assert(count==2);
    f=pop();p=verify_ip(&f,6);assert(get32(p+4)==isn+1 && get16(f.b+16)==576);
    f=pop();p=verify_ip(&f,6);assert(get32(p+4)==isn+537);
    tcp_in(DNS,80,port,peer+1,isn+537,0x10,NULL,0);
    assert(count==2);(void)pop();(void)pop();
    for(unsigned i=0;i<3;i++)tcp_in(DNS,80,port,peer+1,isn+537,0x10,NULL,0);
    assert(count>=1);f=pop();p=verify_ip(&f,6);assert(get32(p+4)==isn+537);
    /* Fast recovery may send new data while the window is inflated. */
    while(count){f=pop();(void)verify_ip(&f,6);}
    /* FIN arrives before the missing prefix, including across sequence wrap. */
    tcp_in(DNS,80,port,peer+6,isn+537,0x19,"world",5);
    f=pop();p=verify_ip(&f,6);assert(get32(p+8)==peer+1);
    char out[16];assert(net_tcp_recv(h,out,sizeof out,false)==-EAGAIN);
    tcp_in(DNS,80,port,peer+1,isn+537,0x18,"hello",5);
    f=pop();p=verify_ip(&f,6);assert(get32(p+8)==peer+12);
    enum net_tcp_state state;assert(!net_tcp_status(h,&state) && state==NET_TCP_CLOSE_WAIT);
    assert(net_tcp_recv(h,out,sizeof out,false)==10 && !memcmp(out,"helloworld",10));
    assert(net_tcp_recv(h,out,sizeof out,false)==0);
    net_tcp_close(h);
}
static void test_tcp_pmtu(void) {
    setup(true);arp_reply(DNS);
    int h=net_tcp_open();assert(h>=0 && net_tcp_connect(h,DNS,80)==-EINPROGRESS);
    struct frame f=pop();const uint8_t *p=verify_ip(&f,6);
    uint16_t port=get16(p);uint32_t isn=get32(p+4);
    uint8_t syn[24]={0};put16(syn,80);put16(syn+2,port);
    put32(syn+4,1000);put32(syn+8,isn+1);syn[12]=0x60;syn[13]=0x12;
    put16(syn+14,8192);syn[20]=2;syn[21]=4;put16(syn+22,1460);
    put16(syn+16,transport(DNS,LOCAL,6,syn,sizeof syn));
    ip_in(DNS,LOCAL,6,syn,sizeof syn,0);(void)pop();
    char data[2920];memset(data,'a',sizeof data);
    assert(net_tcp_send(h,data,sizeof data)==(int)sizeof data && count==2);
    (void)pop();struct frame second=pop();
    p=verify_ip(&second,6);uint32_t seq=get32(p+4);assert(seq==isn+1461);
    uint8_t icmp[36]={3,4};put16(icmp+6,1200);
    memcpy(icmp+8,second.b+14,28);
    /* Reject a quote for an unsent sequence. */
    put32(icmp+8+20+4,seq+10000);put16(icmp+2,checksum(icmp,sizeof icmp));
    ip_in(DNS,LOCAL,1,icmp,sizeof icmp,0);assert(!count);
    put32(icmp+8+20+4,seq);put16(icmp+2,0);put16(icmp+2,checksum(icmp,sizeof icmp));
    ip_in(DNS,LOCAL,1,icmp,sizeof icmp,0);assert(count==2);
    f=pop();p=verify_ip(&f,6);assert(get32(p+4)==seq && get16(f.b+16)==1200);
    f=pop();p=verify_ip(&f,6);assert(get32(p+4)==seq+1160 && get16(f.b+16)==340);
    net_tcp_close(h);
}
static void opt32(uint8_t *p,unsigned *i,uint8_t type,uint32_t value) {
    p[(*i)++]=type;p[(*i)++]=4;put32(p+*i,value);*i+=4;
}
static void dhcp_reply(const uint8_t *request,uint8_t type,uint32_t xid) {
    uint8_t p[300]={0};p[0]=2;p[1]=1;p[2]=6;put32(p+4,xid);
    put32(p+16,LOCAL);memcpy(p+28,local_mac,6);put32(p+236,0x63825363);
    unsigned i=240;p[i++]=53;p[i++]=1;p[i++]=type;
    opt32(p,&i,54,ROUTER);opt32(p,&i,1,NET_IPV4(255,255,255,0));
    opt32(p,&i,3,ROUTER);opt32(p,&i,6,DNS);opt32(p,&i,51,120);p[i]=255;
    (void)request;udp_in(ROUTER,NET_BROADCAST,67,68,p,sizeof p,false);
}
static void test_dhcp(void) {
    setup(false);net_dhcp_start();poll_at(0);
    struct frame f=pop();const uint8_t *p=verify_ip(&f,17)+8;
    assert(p[0]==1 && p[242]==1 && get32(p+236)==0x63825363);
    uint32_t xid=get32(p+4);
    dhcp_reply(p,2,xid+1);poll_at(1);assert(!count);
    dhcp_reply(p,2,xid);poll_at(2);
    f=pop();p=verify_ip(&f,17)+8;assert(p[242]==3 && get32(p+4)==xid);
    dhcp_reply(p,5,xid);poll_at(3);
    struct net_config c=net_config_get();assert(c.address==LOCAL && c.gateway==ROUTER && c.dns==DNS);
    poll_at(6003);f=pop();assert(get16(f.b+12)==0x806 && get32(f.b+38)==ROUTER);
    arp_reply(ROUTER);poll_at(6004);
    f=pop();p=verify_ip(&f,17)+8;assert(p[242]==3 && get32(p+12)==LOCAL);
    xid=get32(p+4);dhcp_reply(p,5,xid);poll_at(6005);
    assert(net_config_get().address==LOCAL);
    poll_at(18006);assert(net_config_get().address==0);net_dhcp_stop();
}
static void test_dns(void) {
    setup(true);arp_reply(DNS);
    int h=net_dns_start("Example.COM.");assert(h>=0);
    assert(net_dns_start("bad..name")==-EINVAL);
    poll_at(0);struct frame f=pop();const uint8_t *udp=verify_ip(&f,17);
    uint16_t port=get16(udp);size_t qlen=get16(udp+4)-8;
    uint8_t answer[512];assert(qlen<sizeof answer-16);memcpy(answer,udp+8,qlen);
    answer[2]=0x81;answer[3]=0x80;put16(answer+6,1);
    size_t n=qlen;answer[n++]=0xc0;answer[n++]=0x0c;
    put16(answer+n,1);put16(answer+n+2,1);put32(answer+n+4,60);
    put16(answer+n+8,4);put32(answer+n+10,NET_IPV4(1,2,3,4));n+=14;
    uint32_t addr=0;
    /* A cyclic compressed name is discarded. */
    answer[qlen]=0xc0|(uint8_t)(qlen>>8);answer[qlen+1]=(uint8_t)qlen;
    udp_in(DNS,LOCAL,53,port,answer,n,false);poll_at(1);
    assert(net_dns_result(h,&addr)==-EAGAIN);
    answer[qlen]=0xc0;answer[qlen+1]=0x0c;
    udp_in(DNS,LOCAL,53,port,answer,n,false);poll_at(2);
    assert(!net_dns_result(h,&addr) && addr==NET_IPV4(1,2,3,4));
    net_dns_cancel(h);assert(net_dns_result(h,&addr)==-EBADF);
    /* Case and trailing-dot normalization share a cache entry. A hit must
     * not allocate a socket or transmit another query. */
    h=net_dns_start("example.com");assert(h>=0);
    assert(!net_dns_result(h,&addr) && addr==NET_IPV4(1,2,3,4));
    poll_at(3);assert(!count);net_dns_cancel(h);
    /* TTL is measured from receipt, not from the last cache hit. */
    poll_at(2+60*NET_HZ);
    h=net_dns_start("EXAMPLE.com.");assert(h>=0 && net_dns_result(h,&addr)==-EAGAIN);
    poll_at(2+60*NET_HZ);assert(count);net_dns_cancel(h);clear_sent();
    struct net_config config=net_config_get();config.dns=NET_IPV4(10,0,2,4);
    net_config_set(&config);
    h=net_dns_start("example.com");assert(h>=0 && net_dns_result(h,&addr)==-EAGAIN);
    net_dns_cancel(h);
}
static void test_dns_ptr(void) {
    setup(true);arp_reply(DNS);
    int h=net_dnsptr_start("4.3.2.1.in-addr.arpa");assert(h>=0);
    poll_at(0);
    struct frame f=pop();const uint8_t *udp=verify_ip(&f,17);
    uint16_t port=get16(udp);size_t qlen=get16(udp+4)-8;
    assert(get16(udp+8+qlen-4)==12);
    uint8_t answer[512];assert(qlen<sizeof answer-64);memcpy(answer,udp+8,qlen);
    answer[2]=0x81;answer[3]=0x80;put16(answer+6,1);
    size_t n=qlen;answer[n++]=0xc0;answer[n++]=0x0c;
    put16(answer+n,12);put16(answer+n+2,1);put32(answer+n+4,30);
    static const uint8_t target[]={4,'h','o','s','t',7,'e','x','a','m','p','l','e',0};
    put16(answer+n+8,sizeof target);memcpy(answer+n+10,target,sizeof target);
    n+=10+sizeof target;
    udp_in(DNS,LOCAL,53,port,answer,n,false);poll_at(1);
    char name[254];
    assert(!net_dnsptr_result(h,name,sizeof name) && !strcmp(name,"host.example"));
    assert(net_dnsptr_result(h,name,4)==-EMSGSIZE);
    assert(net_dns_result(h,NULL)==-EINVAL);
    net_dns_cancel(h);
    h=net_dnsptr_start("4.3.2.1.IN-ADDR.ARPA.");
    assert(h>=0 && !net_dnsptr_result(h,name,sizeof name) && !strcmp(name,"host.example"));
    net_dns_cancel(h);
    h=net_dns_start("4.3.2.1.in-addr.arpa");
    assert(h>=0 && net_dns_result(h,NULL)==-EAGAIN);net_dns_cancel(h);
    struct net_config c=net_config_get();c.gateway=NET_IPV4(10,0,2,99);
    net_config_set(&c);
    h=net_dnsptr_start("4.3.2.1.in-addr.arpa");
    assert(h>=0 && net_dnsptr_result(h,name,sizeof name)==-EAGAIN);net_dns_cancel(h);
}
static void test_dns_negative(void) {
    setup(true);arp_reply(DNS);
    int h=net_dns_start("missing.example");assert(h>=0);
    poll_at(0);
    struct frame f=pop();const uint8_t *udp=verify_ip(&f,17);
    uint16_t port=get16(udp);size_t qlen=get16(udp+4)-8;
    uint8_t answer[512]={0};memcpy(answer,udp+8,qlen);
    answer[2]=0x81;answer[3]=0x83;put16(answer+8,1);
    size_t n=qlen;
    /* SOA owner example, followed by two root names and five integers. */
    answer[n++]=7;memcpy(answer+n,"example",7);n+=7;answer[n++]=0;
    put16(answer+n,6);put16(answer+n+2,1);put32(answer+n+4,60);
    put16(answer+n+8,22);n+=10;
    answer[n++]=0;answer[n++]=0;
    put32(answer+n+16,5);n+=20;
    udp_in(DNS,LOCAL,53,port,answer,n,false);poll_at(1);
    assert(net_dns_result(h,NULL)==-ENOENT);net_dns_cancel(h);clear_sent();
    h=net_dns_start("MISSING.example.");
    assert(h>=0 && net_dns_result(h,NULL)==-ENOENT);net_dns_cancel(h);
    poll_at(1+5*NET_HZ);
    h=net_dns_start("missing.example");
    assert(h>=0 && net_dns_result(h,NULL)==-EAGAIN);net_dns_cancel(h);
}
static void test_dns_tcp(void) {
    setup(true);arp_reply(DNS);
    int h=net_dns_start("example.com");assert(h>=0);poll_at(0);
    struct frame f=pop();const uint8_t *udp=verify_ip(&f,17);
    uint16_t port=get16(udp);size_t qlen=get16(udp+4)-8;
    uint8_t answer[512];assert(qlen+16<sizeof answer);
    memcpy(answer,udp+8,qlen);answer[2]=0x83;answer[3]=0x80;
    udp_in(DNS,LOCAL,53,port,answer,qlen,false);poll_at(1);
    f=pop();const uint8_t *tcp=verify_ip(&f,6);
    assert(tcp[13]==2 && get16(tcp+2)==53);
    uint16_t tcp_port=get16(tcp);uint32_t isn=get32(tcp+4);
    tcp_in(DNS,53,tcp_port,5000,isn+1,0x12,NULL,0);
    (void)pop();poll_at(2);f=pop();tcp=verify_ip(&f,6);
    assert(tcp[13]==0x18 && get16(tcp+20)==qlen);
    assert(!memcmp(tcp+22+12,answer+12,qlen-12));
    uint32_t ack=get32(tcp+4)+(uint32_t)qlen+2;
    answer[2]=0x81;answer[3]=0x80;put16(answer+6,1);
    size_t n=qlen;answer[n++]=0xc0;answer[n++]=0x0c;
    put16(answer+n,1);put16(answer+n+2,1);put32(answer+n+4,30);
    put16(answer+n+8,4);put32(answer+n+10,NET_IPV4(4,3,2,1));n+=14;
    uint8_t stream[514];put16(stream,(uint16_t)n);memcpy(stream+2,answer,n);
    tcp_in(DNS,53,tcp_port,5001,ack,0x18,(const char *)stream,n+2);
    clear_sent();poll_at(3);poll_at(4);
    uint32_t addr=0;assert(!net_dns_result(h,&addr) && addr==NET_IPV4(4,3,2,1));
    net_dns_cancel(h);
}
static void test_local_tcp(void) {
    setup(true);
    int listener=net_tcp_open();assert(listener>=0);
    assert(!net_tcp_bind(listener,LOCAL,8081) && !net_tcp_listen(listener,1));
    int client=net_tcp_open();assert(client>=0);
    assert(net_tcp_connect(client,LOCAL,8081)==-EINPROGRESS);
    poll_at(0);
    enum net_tcp_state state;assert(!net_tcp_status(client,&state) && state==NET_TCP_ESTABLISHED);
    int server=net_tcp_accept(listener,NULL);assert(server>=0);
    assert(net_tcp_send(client,"local",5)==5);poll_at(1);
    char data[8];assert(net_tcp_recv(server,data,sizeof data,false)==5 && !memcmp(data,"local",5));
    net_tcp_close(server);net_tcp_close(client);net_tcp_close(listener);poll_at(2);
}
static void test_echo_and_config(void) {
    net_init_loopback(100);
    assert(net_ready() && !net_has_device());
    struct net_config c={LOCAL,NET_IPV4(255,255,255,0),ROUTER,DNS};
    assert(net_config_static(&c)==-ENETDOWN);
    int h=net_echo_start(NET_LOOPBACK,100);
    assert(h>=0);
    struct net_echo_reply reply;
    assert(net_echo_result(h,&reply)==-EAGAIN);
    poll_at(103);poll_at(104);
    assert(!net_echo_result(h,&reply) && reply.address==NET_LOOPBACK &&
           reply.ttl==64 && reply.elapsed_ticks==3);
    net_echo_cancel(h);assert(net_echo_result(h,&reply)==-EBADF);
    h=net_echo_start(NET_IPV4(127,9,8,7),10);assert(h>=0);
    poll_at(105);poll_at(106);
    assert(!net_echo_result(h,&reply) && reply.address==NET_IPV4(127,9,8,7));
    net_echo_cancel(h);
    int u=net_udp_bind(NET_IPV4(127,1,2,3),9000),v=net_udp_bind(0,9001);
    assert(u>=0 && v>=0);
    assert(net_udp_sendto(v,"abc",3,NET_IPV4(127,1,2,3),9000)==3);
    poll_at(107);char data[8];struct net_peer source;
    assert(net_udp_recvfrom(u,data,sizeof data,&source,false)==3 && !memcmp(data,"abc",3));
    assert(source.address==NET_LOOPBACK && source.port==9001);
    net_udp_close(u);net_udp_close(v);
    int listener=net_tcp_open();assert(listener>=0);
    assert(!net_tcp_bind(listener,NET_LOOPBACK,8080) && !net_tcp_listen(listener,1));
    int client=net_tcp_open();assert(client>=0 && net_tcp_connect(client,NET_LOOPBACK,8080)==-EINPROGRESS);
    for(unsigned i=108;i<114;i++)poll_at(i);
    enum net_tcp_state state;
    assert(!net_tcp_status(client,&state) && state==NET_TCP_ESTABLISHED);
    int server=net_tcp_accept(listener,NULL);assert(server>=0);
    assert(net_tcp_send(client,"abc",3)==3);poll_at(114);poll_at(115);
    assert(net_tcp_recv(server,data,sizeof data,false)==3 && !memcmp(data,"abc",3));
    net_tcp_close(client);net_tcp_close(server);net_tcp_close(listener);
    setup(false);
    assert(net_has_device());
    c.mask=NET_IPV4(255,0,255,0);assert(net_config_static(&c)==-EINVAL);
    c.mask=NET_IPV4(255,255,255,0);c.gateway=NET_IPV4(10,2,0,1);
    assert(net_config_static(&c)==-EINVAL);
    c.gateway=ROUTER;assert(!net_config_static(&c));
    assert(net_config_get().address==LOCAL && net_dhcp_phase()==NET_DHCP_OFF);
    arp_reply(DNS);
    h=net_echo_start(DNS,20);assert(h>=0);
    struct frame f=pop();const uint8_t *request=verify_ip(&f,1);
    uint8_t echo[24];memcpy(echo,request,sizeof echo);echo[0]=0;
    echo[2]=echo[3]=0;put16(echo+2,checksum(echo,sizeof echo));
    echo[12]^=1;echo[2]=echo[3]=0;put16(echo+2,checksum(echo,sizeof echo));
    ip_in(DNS,LOCAL,1,echo,sizeof echo,0);
    assert(net_echo_result(h,&reply)==-EAGAIN);
    echo[12]^=1;echo[2]=echo[3]=0;put16(echo+2,checksum(echo,sizeof echo));
    poll_at(4);ip_in(DNS,LOCAL,1,echo,sizeof echo,0);
    assert(!net_echo_result(h,&reply) && reply.elapsed_ticks==4);
    net_echo_cancel(h);
    h=net_echo_start(DNS,10);assert(h>=0);(void)pop();
    poll_at(14);assert(net_echo_result(h,&reply)==-ETIMEDOUT);net_echo_cancel(h);
    struct net_counters n=net_counters_get();
    assert(n.tx_frames && n.rx_frames && n.tx_bytes && n.rx_bytes);
}
static void test_udp_error(void) {
    setup(true);arp_reply(DNS);
    int h=net_udp_bind(0,9000);assert(h>=0 && !net_udp_connect(h,DNS,1234));
    assert(net_udp_sendto(h,"a",1,0,0)==1);
    struct frame f=pop();const uint8_t *ip=f.b+14;
    uint8_t error[36]={3,3};memcpy(error+8,ip,28);
    put16(error+2,checksum(error,sizeof error));
    ip_in(ROUTER,LOCAL,1,error,sizeof error,0);
    assert(net_udp_events(h)&NET_EVENT_ERROR);
    assert(net_udp_take_error(h)==-ECONNREFUSED && net_udp_take_error(h)==0);
    char data[4];assert(net_udp_recvfrom(h,data,sizeof data,NULL,false)==-EAGAIN);
    assert(!(net_udp_events(h)&NET_EVENT_ERROR));net_udp_close(h);
}
static void incoming_fragment(struct frame f) {
    uint8_t *ip=f.b+14;
    memcpy(f.b,local_mac,6);memcpy(f.b+6,peer_mac,6);
    put32(ip+12,DNS);put32(ip+16,LOCAL);
    ip[10]=ip[11]=0;put16(ip+10,checksum(ip,20));
    net_receive(f.b,f.len);
}
static void test_fragments(void) {
    setup(true);arp_reply(DNS);
    int txs=net_udp_bind(0,9100),rx=net_udp_bind(0,9200);
    assert(txs>=0 && rx>=0);
    uint8_t data[4001],out[sizeof data];
    for(size_t i=0;i<sizeof data;i++)data[i]=(uint8_t)(i*37U);
    assert(net_udp_sendto(txs,data,sizeof data,DNS,9200)==(int)sizeof data);
    poll_at(0);
    struct frame f[3]={pop(),pop(),pop()};
    assert(!count);
    uint16_t id=get16(f[0].b+18);
    for(unsigned i=0;i<3;i++) {
        assert(get16(f[i].b+18)==id);
        unsigned flags=get16(f[i].b+20);
        assert((flags&0x1fffU)==i*185U);
        assert(!!(flags&0x2000U)==(i<2));
    }
    /* Reordering and a non-eight-byte final tail are accepted. */
    incoming_fragment(f[2]);incoming_fragment(f[0]);
    assert(net_udp_recvfrom(rx,out,sizeof out,NULL,false)==-EAGAIN);
    incoming_fragment(f[1]);
    assert(net_udp_recvfrom(rx,out,sizeof out,NULL,false)==(int)sizeof data);
    assert(!memcmp(data,out,sizeof data));
    /* An overlap invalidates the assembly. A later complete retransmission
     * can start a new assembly using the same ID. */
    incoming_fragment(f[0]);incoming_fragment(f[0]);
    incoming_fragment(f[1]);incoming_fragment(f[2]);
    assert(net_udp_recvfrom(rx,out,sizeof out,NULL,false)==-EAGAIN);
    poll_at(3001);
    incoming_fragment(f[0]);incoming_fragment(f[1]);incoming_fragment(f[2]);
    assert(net_udp_recvfrom(rx,out,sizeof out,NULL,false)==(int)sizeof data);
    assert(net_udp_sendto(txs,data,NET_UDP_MAX+1U,DNS,9200)==-EMSGSIZE);
    net_udp_close(txs);net_udp_close(rx);
}
int main(void) {
    test_udp_arp();test_tcp();test_tcp_windows();test_tcp_pmtu();test_zero_window();test_dhcp();test_dns();test_dns_ptr();test_dns_negative();test_dns_tcp();test_local_tcp();
    test_echo_and_config();test_udp_error();test_fragments();
    puts("Ethernet/ARP/IPv4/UDP/TCP/DHCP/DNS/ICMP/loopback PASS");return 0;
}
