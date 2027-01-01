#include "../kernel/net/internal.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>

static const uint8_t mac[6]={0x52,0x54,0,0x12,0x34,0x56};
static const uint8_t peer_mac[6]={0x52,0x54,0,0xaa,0xbb,0xcc};
static const struct net6_addr loop={{0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1}};
static const struct net6_addr router={{0xfe,0x80,0,0,0,0,0,0,0,0,0,0,0,0,0,1}};
static const struct net6_addr nodes={{0xff,2,0,0,0,0,0,0,0,0,0,0,0,0,0,1}};
static uint8_t frames[128][NET_FRAME_MAX];
static size_t sizes[128],count;
static int send_frame(void *ctx,const uint8_t *p,size_t n) {
    (void)ctx;assert(count<128 && n<=NET_FRAME_MAX);
    memcpy(frames[count],p,n);sizes[count++]=n;return 0;
}
static struct net_device device={.mac={0x52,0x54,0,0x12,0x34,0x56},.transmit=send_frame};
/* Independent checksum implementation, including the IPv6 pseudo header. */
static uint32_t add(uint32_t s,const uint8_t *p,size_t n) {
    for(size_t i=0;i<n;i++)s+=(uint32_t)p[i]<<(i%2?0:8);
    return s;
}
static uint16_t sum6(const struct net6_addr *s,const struct net6_addr *d,unsigned proto,
                     const uint8_t *p,size_t n) {
    uint32_t sum=add(add(0,s->bytes,16),d->bytes,16)+(uint32_t)n+proto;
    sum=add(sum,p,n);
    while(sum>>16)sum=(sum&65535)+(sum>>16);
    return (uint16_t)~sum;
}
static void inject(const struct net6_addr *s,const struct net6_addr *d,unsigned hop,
                   uint8_t *icmp,size_t n) {
    uint8_t frame[1500]={0};
    memcpy(frame,mac,6);memcpy(frame+6,peer_mac,6);n_put16(frame+12,0x86dd);
    frame[14]=0x60;n_put16(frame+18,(uint16_t)n);frame[20]=58;frame[21]=(uint8_t)hop;
    memcpy(frame+22,s->bytes,16);memcpy(frame+38,d->bytes,16);
    icmp[2]=icmp[3]=0;n_put16(icmp+2,sum6(s,d,58,icmp,n));
    memcpy(frame+54,icmp,n);net_receive(frame,54+n);
}
static void inject_tcp(const struct net6_addr *s,const struct net6_addr *d,
                       uint8_t *tcp,size_t n) {
    uint8_t frame[1500]={0};
    assert(n<=sizeof frame-54);
    memcpy(frame,mac,6);memcpy(frame+6,peer_mac,6);n_put16(frame+12,0x86dd);
    frame[14]=0x60;n_put16(frame+18,(uint16_t)n);frame[20]=6;frame[21]=64;
    memcpy(frame+22,s->bytes,16);memcpy(frame+38,d->bytes,16);
    tcp[16]=tcp[17]=0;n_put16(tcp+16,sum6(s,d,6,tcp,n));
    memcpy(frame+54,tcp,n);net_receive(frame,54+n);
}
static void tcp_loss_test(const struct net6_addr *local,const struct net6_addr *remote) {
    int h=net_tcp6_open();assert(h>=0);
    assert(net_tcp6_connect(h,remote,7777)==-EINPROGRESS && count);
    size_t syn=count-1;
    assert(frames[syn][20]==6 && frames[syn][67]==2);
    const uint8_t *out=frames[syn]+54;
    uint16_t port=n_get16(out);uint32_t isn=n_get32(out+4);
    uint8_t reply[24]={0};n_put16(reply,7777);n_put16(reply+2,port);
    n_put32(reply+4,12345);n_put32(reply+8,isn+1);
    reply[12]=0x60;reply[13]=0x12;n_put16(reply+14,8192);
    reply[20]=2;reply[21]=4;n_put16(reply+22,1440);
    inject_tcp(remote,local,reply,sizeof reply);
    enum net_tcp_state state;assert(!net_tcp_status(h,&state) && state==NET_TCP_ESTABLISHED);
    size_t before=count;
    assert(net_tcp_send(h,"lost-data",9)==9 && count==before+1);
    size_t lost=count-1;
    assert(n_get32(frames[lost]+58)==isn+1 && !memcmp(frames[lost]+74,"lost-data",9));
    /* Drop the first data segment, then verify the timeout and retransmission. */
    net_poll(301);assert(count==before+1);
    net_poll(402);assert(count==before+2);
    size_t retry=count-1;
    assert(n_get32(frames[retry]+58)==isn+1 && !memcmp(frames[retry]+74,"lost-data",9));
    assert(sum6(local,remote,6,frames[retry]+54,29)==0);
    memset(reply,0,sizeof reply);n_put16(reply,7777);n_put16(reply+2,port);
    n_put32(reply+4,12346);n_put32(reply+8,isn+10);
    reply[12]=0x50;reply[13]=0x10;n_put16(reply+14,8192);
    inject_tcp(remote,local,reply,20);
    before=count;net_poll(1000);
    for(size_t i=before;i<count;i++)assert(frames[i][20]!=6);
    net_tcp_close(h);
}
static void tick(unsigned n) {net_poll(n);}
static struct net6_info get(void) {struct net6_info i;assert(!net6_info_get(&i));return i;}
static void loopback_test(void) {
    net_init_loopback(0);
    int a=net_udp6_bind(&loop,9001),b=net_udp6_bind(&loop,9002);
    assert(a>=0 && b>=0 && net_udp6_bind(&loop,9001)==-EADDRINUSE);
    assert(!net_udp6_connect(a,&loop,9002));
    assert(net_udp6_sendto(a,"hello",5,NULL,0)==5);tick(1);
    char buf[64];struct net_peer from;
    assert(net_udp_recvfrom(b,buf,sizeof buf,&from,true)==5 && from.ipv6 && from.port==9001);
    assert(net_udp_recvfrom(b,buf,sizeof buf,&from,false)==5 && !memcmp(buf,"hello",5));
    assert(net_udp_recvfrom(b,buf,sizeof buf,&from,false)==-EAGAIN);
    assert(net_udp6_sendto(a,"",0,NULL,0)==0);tick(2);
    assert(net_udp_recvfrom(b,buf,sizeof buf,&from,false)==0);
    assert(!net_udp6_connect(a,&loop,9003));
    assert(net_udp6_sendto(a,"x",1,&loop,9003)==1);tick(3);
    assert(net_udp_take_error(a)==-ECONNREFUSED);
    net_udp_close(a);net_udp_close(b);
    int l=net_tcp6_open(),c=net_tcp6_open();assert(l>=0 && c>=0);
    assert(!net_tcp6_bind(l,&loop,8080) && !net_tcp_listen(l,2));
    assert(net_tcp6_connect(c,&loop,8080)==-EINPROGRESS);
    tick(4);enum net_tcp_state state;
    assert(!net_tcp_status(c,&state) && state==NET_TCP_ESTABLISHED);
    int server=net_tcp_accept(l,&from);assert(server>=0 && from.ipv6);
    assert(net_tcp_send(c,"stream",6)==6);tick(5);
    assert(net_tcp_recv(server,buf,sizeof buf,false)==6 && !memcmp(buf,"stream",6));
    assert(!net_tcp_shutdown(c));tick(6);
    assert(net_tcp_recv(server,buf,sizeof buf,false)==0);
    net_tcp_close(c);net_tcp_close(server);net_tcp_close(l);tick(7);
    int echo=net6_echo_start(&loop,100);assert(echo>=0);tick(8);
    uint32_t hop;uint64_t elapsed;assert(!net6_echo_result(echo,&hop,&elapsed) && hop==64);
    net6_echo_cancel(echo);
}
static void discovery_test(void) {
    count=0;assert(!net_init(&device,0));struct net6_info i=get();
    assert((i.flags&NET_LINK_UP) && i.addresses[0].state==NET6_TENTATIVE);
    struct net6_addr ll=i.addresses[0].address;
    assert(ll.bytes[0]==0xfe && ll.bytes[1]==0x80 && ll.bytes[8]==(mac[0]^2));
    tick(0);assert(count && frames[0][12]==0x86 && frames[0][13]==0xdd);
    assert(frames[0][54]==135 && frames[0][21]==255);
    tick(100);i=get();assert(i.addresses[0].state==NET6_PREFERRED);
    /* RA with one autonomous/on-link /64 and a source link-layer address. */
    uint8_t ra[56]={134,0,0,0,64,0,0x07,0x08};
    ra[16]=1;ra[17]=1;memcpy(ra+18,peer_mac,6);
    ra[24]=3;ra[25]=4;ra[26]=64;ra[27]=0xc0;
    n_put32(ra+28,3600);n_put32(ra+32,1800);
    ra[40]=0x20;ra[41]=1;ra[42]=0x0d;ra[43]=0xb8;ra[45]=1;
    inject(&router,&nodes,64,ra,sizeof ra);i=get();assert(!i.prefix_length);
    inject(&router,&nodes,255,ra,sizeof ra);i=get();
    assert(i.prefix_length==64 && n6_equal(&i.router,&router));
    assert(i.addresses[1].state==NET6_TENTATIVE);
    tick(101);tick(201);i=get();assert(i.addresses[1].state==NET6_PREFERRED);
    struct net6_addr global=i.addresses[1].address,dst=global;dst.bytes[15]^=0x55;
    int u=net_udp6_bind(&global,8000);assert(u>=0);
    size_t before=count;
    assert(net_udp6_sendto(u,"abc",3,&dst,9000)==3);
    assert(count>before && frames[count-1][54]==135);
    /* A valid solicited advertisement resolves the queued datagram. */
    uint8_t na[32]={136,0,0,0,0x60};
    memcpy(na+8,dst.bytes,16);na[24]=2;na[25]=1;memcpy(na+26,peer_mac,6);
    inject(&dst,&global,255,na,sizeof na);before=count;tick(202);
    assert(count>before && frames[count-1][20]==17 && !memcmp(frames[count-1],peer_mac,6));
    i=get();bool reachable=false;
    for(unsigned j=0;j<NET6_NEIGH_SLOTS;j++)if(n6_equal(&i.neighbors[j].address,&dst) &&
       i.neighbors[j].state==NET6_REACHABLE)reachable=true;
    assert(reachable);
    tcp_loss_test(&global,&dst);
    /* A duplicate cannot be selected as a source address. */
    struct net6_addr manual={{0x20,1,0x0d,0xb8,0,2,0,0,0,0,0,0,0,0,0,9}};
    assert(!net6_address_add(&manual,64));tick(1001);
    struct net6_addr unspecified={{0}},group={{0xff,2,0,0,0,0,0,0,0,0,0,1,0xff,0,0,9}};
    uint8_t ns[24]={135,0};memcpy(ns+8,manual.bytes,16);
    inject(&unspecified,&group,254,ns,sizeof ns);i=get();assert(i.addresses[2].state==NET6_TENTATIVE);
    inject(&unspecified,&group,255,ns,sizeof ns);i=get();assert(i.addresses[2].state==NET6_DUPLICATE);
    assert(!net6_is_local(&manual));assert(!net6_address_del(&manual));
    assert(!net_link_set(false) && !net_link_up());i=get();assert(!(i.flags&NET_LINK_UP));
    assert(net_udp6_sendto(u,"x",1,&dst,9000)<0);
    assert(!net_link_set(true));i=get();assert(i.addresses[0].state==NET6_TENTATIVE);
    net_udp_close(u);
}
static void route_lifetime_test(void) {
    count=0;assert(!net_init(&device,0));tick(0);tick(100);
    struct net6_addr router2=router;router2.bytes[15]=2;
    uint8_t ra[56]={134,0,0,0,64,0x08,0,2};
    ra[16]=1;ra[17]=1;memcpy(ra+18,peer_mac,6);
    ra[24]=3;ra[25]=4;ra[26]=64;ra[27]=0x80; /* On-link, no SLAAC. */
    n_put32(ra+28,3);n_put32(ra+32,2);
    ra[40]=0x20;ra[41]=1;ra[42]=0x0d;ra[43]=0xb8;ra[45]=1;
    inject(&router,&nodes,255,ra,sizeof ra);
    ra[5]=0;ra[7]=10;ra[45]=2;
    n_put32(ra+28,8);n_put32(ra+32,4);
    inject(&router2,&nodes,255,ra,sizeof ra);
    struct net6_routes r;assert(!net6_routes_get(&r));
    unsigned routers=0,prefixes=0;
    for(unsigned j=0;j<NET6_ROUTER_SLOTS;j++)if(r.routers[j].expires)routers++;
    for(unsigned j=0;j<NET6_PREFIX_SLOTS;j++)if(r.prefixes[j].expires)prefixes++;
    assert(routers==2 && prefixes==2);
    struct net6_info i=get();assert(n6_equal(&i.router,&router));
    tick(301);i=get();assert(n6_equal(&i.router,&router2));
    tick(401);assert(!net6_routes_get(&r));prefixes=0;
    for(unsigned j=0;j<NET6_PREFIX_SLOTS;j++)if(r.prefixes[j].expires)prefixes++;
    assert(prefixes==1);
    /* Lifetime zero withdraws only the matching router and prefix. */
    ra[7]=0;n_put32(ra+28,0);n_put32(ra+32,0);
    inject(&router2,&nodes,255,ra,sizeof ra);
    i=get();assert(n6_zero(&i.router));
    assert(!net6_routes_get(&r));
    for(unsigned j=0;j<NET6_PREFIX_SLOTS;j++)assert(!r.prefixes[j].expires);
}
int main(void) {
    loopback_test();discovery_test();route_lifetime_test();
    puts("IPv6 UDP/TCP/ICMP, RA/SLAAC/DAD/ND, TCP loss/retry and link lifecycle PASS");return 0;
}
