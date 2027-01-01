#include <kilons/net.h>
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

struct port { unsigned sent,polled; uint8_t last[NET_FRAME_MAX];size_t len; };
static int tx(void *ctx,const uint8_t *frame,size_t n) {
    struct port *p=ctx;assert(n<=sizeof p->last);
    memcpy(p->last,frame,n);p->len=n;p->sent++;return 0;
}
static void poll_port(void *ctx) { ((struct port *)ctx)->polled++; }
static struct port ports[2];
static struct net_device device(unsigned i) {
    struct net_device d={.mac={2,0,0,0,0,(uint8_t)(i+1)},
        .transmit=tx,.poll=poll_port,.context=&ports[i]};
    return d;
}
int main(void) {
    struct net_device a=device(0),b=device(1);
    assert(!net_init(&a,0));assert(!net_register(&b,0));
    assert(net_interface_count()==2 && net_current_index()==0);
    assert(net_register(&b,0)==-EADDRINUSE);
    struct net_config ca={NET_IPV4(10,1,0,2),NET_IPV4(255,255,255,0),NET_IPV4(10,1,0,1),0};
    struct net_config cb={NET_IPV4(10,2,0,2),NET_IPV4(255,255,255,0),0,0};
    assert(!net_config_static(&ca));assert(!net_context_select(1));assert(!net_config_static(&cb));
    assert(net_interface_find4(ca.address)==0 && net_interface_find4(cb.address)==1);
    assert(net_route4(NET_IPV4(10,2,0,9))==1 && net_route4(NET_IPV4(10,1,0,9))==0);
    assert(net_route4(NET_IPV4(8,8,8,8))==0);
    assert(!net_context_select(0));memset(ports,0,sizeof ports);
    int udp=net_udp_bind(0,9001);assert(udp>=0);
    assert(net_udp_sendto(udp,"a",1,NET_IPV4(10,2,0,9),1234)==1);
    assert(net_current_index()==0 && ports[1].sent && !ports[0].sent);
    assert(ports[1].last[12]==8 && ports[1].last[13]==6);
    assert(!memcmp(ports[1].last+6,b.mac,6));
    assert(!net_context_select(1));assert(!net_link_set(false));
    assert(net_route4(NET_IPV4(10,2,0,9))==0);
    assert(!net_context_select(0));assert(net_config_get().address==ca.address);
    net_poll(5);assert(net_current_index()==0 && ports[0].polled && !ports[1].polled);
    net_udp_close(udp);
    puts("Multi-interface route selection, isolation and link lifecycle PASS");
}
