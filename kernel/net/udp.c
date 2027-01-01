#include "internal.h"

#define UDP_SOCKETS 24U
#define UDP_QUEUE 4U
#define UDP_MAX NET_UDP_MAX
struct udp_packet { struct net_peer source; uint16_t length; uint8_t bytes[UDP_MAX]; };
struct udp_socket {
    unsigned iface;
    bool used,connected,ipv6;
    struct net6_addr address6;
    int error;
    uint32_t address;
    uint16_t port;
    struct net_peer peer;
    unsigned head,count;
    struct udp_packet queue[UDP_QUEUE];
};
static struct udp_socket sockets[UDP_SOCKETS];
static uint16_t ephemeral;
void n_udp_reset(void) { n_zero(sockets,sizeof sockets);ephemeral=49152; }
static struct udp_socket *socket_at(int handle) {
    if(handle<0 || (unsigned)handle>=UDP_SOCKETS || !sockets[handle].used)return NULL;
    return &sockets[handle];
}
static bool port_used(uint32_t address,uint16_t port) {
    for(unsigned i=0;i<UDP_SOCKETS;i++)
        if(sockets[i].used && !sockets[i].ipv6 && sockets[i].port==port &&
           (port!=68 || sockets[i].iface==net_current_index()) &&
           (!address || !sockets[i].address || address==sockets[i].address))return true;
    return false;
}
int net_udp_bind(uint32_t address,uint16_t port) {
    if(!net_ready())return -N_ENETDOWN;
    int iface=address && !net_is_loopback(address)?net_interface_find4(address):(int)net_current_index();
    if(iface<0)return -N_EADDRNOTAVAIL;
    if(port && port_used(address,port))return -N_EADDRINUSE;
    if(!port) {
        for(unsigned i=0;i<16384;i++) {
            uint16_t candidate=ephemeral++;
            if(ephemeral<49152)ephemeral=49152;
            if(!port_used(address,candidate)) { port=candidate;break; }
        }
        if(!port)return -N_EADDRINUSE;
    }
    for(unsigned i=0;i<UDP_SOCKETS;i++)if(!sockets[i].used) {
        struct udp_socket *s=&sockets[i];
        n_zero(s,sizeof *s);s->used=true;s->iface=(unsigned)iface;s->connected=false;s->error=0;s->address=address;s->port=port;s->head=s->count=0;
        return (int)i;
    }
    return -N_ENOBUFS;
}
int net_udp_name(int handle,struct net_peer *local) {
    struct udp_socket *s=socket_at(handle);
    if(!s)return -N_EBADF;
    if(!local)return -N_EINVAL;
    n_zero(local,sizeof *local);local->address=s->address;local->port=s->port;local->ipv6=s->ipv6;local->v6=s->address6;return 0;
}
static int local_net_udp_connect(int handle,uint32_t address,uint16_t port) {
    struct udp_socket *s=socket_at(handle);
    if(!s)return -N_EBADF;
    if(s->ipv6 || !address || !port)return -N_EINVAL;
    s->peer.address=address;s->peer.port=port;s->connected=true;
    /* A newly connected socket must not receive previously queued peers. */
    s->head=s->count=0;s->error=0;return 0;
}
static int local_net_udp_sendto(int handle,const void *data,size_t length,uint32_t address,uint16_t port) {
    struct udp_socket *s=socket_at(handle);
    if(!s)return -N_EBADF;
    if(s->ipv6)return -N_EINVAL;
    if(s->error){int error=s->error;s->error=0;return error;}
    if(!address && !port && s->connected) { address=s->peer.address;port=s->peer.port; }
    if(!address || !port || (length && !data))return -N_EINVAL;
    if(length>UDP_MAX)return -N_EMSGSIZE;
    uint32_t source=s->address?s->address:n_source_address(address);
    if(source!=net_cfg.address && !net_is_loopback(source))return -N_EADDRNOTAVAIL;
    uint8_t packet[UDP_MAX+8];
    n_put16(packet,s->port);n_put16(packet+2,port);n_put16(packet+4,(uint16_t)(length+8));
    n_put16(packet+6,0);
    if(length)n_copy(packet+8,data,length);
    uint16_t sum=n_transport_sum(source,address,17,packet,length+8);
    n_put16(packet+6,sum?sum:0xffffU);
    int rc=n_ip_send_from(source,17,address,packet,length+8);
    return rc<0?rc:(int)length;
}
int net_udp_recvfrom(int handle,void *data,size_t capacity,struct net_peer *source,bool peek) {
    struct udp_socket *s=socket_at(handle);
    if(!s)return -N_EBADF;
    if(capacity && !data)return -N_EINVAL;
    if(!s->count) {
        if(s->error){int error=s->error;s->error=0;return error;}
        return -N_EAGAIN;
    }
    struct udp_packet *p=&s->queue[s->head];
    size_t copied=capacity<p->length?capacity:p->length;
    if(copied)n_copy(data,p->bytes,copied);
    if(source)*source=p->source;
    if(!peek) { s->head=(s->head+1)%UDP_QUEUE;s->count--; }
    return (int)copied;
}
int net_udp_events(int handle) {
    struct udp_socket *s=socket_at(handle);
    if(!s)return -N_EBADF;
    return NET_EVENT_WRITE|(s->count?NET_EVENT_READ:0)|(s->error?NET_EVENT_ERROR:0);
}
int net_udp_take_error(int handle) {
    struct udp_socket *s=socket_at(handle);
    if(!s)return -N_EBADF;
    int error=s->error;s->error=0;return error;
}
void net_udp_close(int handle) {
    struct udp_socket *s=socket_at(handle);
    if(s) { s->used=false;s->count=0; }
}
bool n_udp_input(uint32_t src,uint32_t dst,const uint8_t *p,size_t n) {
    if(n<8)return true;
    uint16_t length=n_get16(p+4),srcport=n_get16(p),dstport=n_get16(p+2);
    if(length<8 || length>n || length-8U>UDP_MAX || !dstport)return true;
    if(n_get16(p+6) && n_transport_sum(src,dst,17,p,length))return true;
    for(unsigned i=0;i<UDP_SOCKETS;i++) {
        struct udp_socket *s=&sockets[i];
        if(!s->used || s->ipv6 || (s->iface!=net_current_index() && (s->address || s->connected || s->port==68)) || s->port!=dstport || (s->address && s->address!=dst) ||
           (s->connected && (s->peer.address!=src || s->peer.port!=srcport)))continue;
        if(s->count==UDP_QUEUE)return true;
        struct udp_packet *q=&s->queue[(s->head+s->count)%UDP_QUEUE];
        n_zero(&q->source,sizeof q->source);q->source.address=src;q->source.port=srcport;q->length=(uint16_t)(length-8);
        n_copy(q->bytes,p+8,length-8);s->count++;return true;
    }
    return false;
}

/* Report asynchronous ICMP errors only to connected sockets matching the
 * quoted original datagram. Unconnected sockets may be shared across peers. */
void n_udp_error(uint32_t source,uint32_t destination,const uint8_t *udp,int error) {
    uint16_t sport=n_get16(udp),dport=n_get16(udp+2);
    for(unsigned i=0;i<UDP_SOCKETS;i++) {
        struct udp_socket *s=&sockets[i];
        if(s->used && !s->ipv6 && s->connected && s->port==sport &&
           (!s->address || s->address==source) && s->peer.address==destination &&
           s->peer.port==dport) { s->error=error;return; }
    }
}

static bool port6_used(const struct net6_addr *a,uint16_t port) {
    for(unsigned i=0;i<UDP_SOCKETS;i++) {
        struct udp_socket *s=&sockets[i];
        if(s->used && s->ipv6 && s->port==port &&
           (n6_zero(a) || n6_zero(&s->address6) || n6_equal(a,&s->address6)))return true;
    }
    return false;
}
int net_udp6_bind(const struct net6_addr *a,uint16_t port) {
    if(!net_ready())return -N_ENETDOWN;
    int iface=!a?-1:n6_zero(a)?(int)net_current_index():net_interface_find6(a);
    if(iface<0)return -N_EADDRNOTAVAIL;
    if(port && port6_used(a,port))return -N_EADDRINUSE;
    if(!port) {
        for(unsigned i=0;i<16384;i++) {
            uint16_t candidate=ephemeral++;if(ephemeral<49152)ephemeral=49152;
            if(!port6_used(a,candidate)){port=candidate;break;}
        }
        if(!port)return -N_EADDRINUSE;
    }
    for(unsigned i=0;i<UDP_SOCKETS;i++)if(!sockets[i].used) {
        struct udp_socket *s=&sockets[i];n_zero(s,sizeof *s);
        s->used=true;s->iface=(unsigned)iface;s->ipv6=true;s->address6=*a;s->port=port;return (int)i;
    }
    return -N_ENOBUFS;
}
static int local_net_udp6_connect(int h,const struct net6_addr *a,uint16_t port) {
    struct udp_socket *s=socket_at(h);if(!s)return -N_EBADF;
    if(!s->ipv6 || !a || n6_zero(a) || !port)return -N_EINVAL;
    s->peer=(struct net_peer){.ipv6=true,.v6=*a,.port=port};
    s->connected=true;s->head=s->count=0;s->error=0;return 0;
}
static int local_net_udp6_sendto(int h,const void *data,size_t len,const struct net6_addr *dst,uint16_t port) {
    struct udp_socket *s=socket_at(h);if(!s)return -N_EBADF;
    if(!s->ipv6)return -N_EINVAL;
    if(s->error){int error=s->error;s->error=0;return error;}
    if(!dst && s->connected){dst=&s->peer.v6;port=s->peer.port;}
    if(!dst || n6_zero(dst) || !port || (len && !data))return -N_EINVAL;
    if(len>NET_MTU-48U)return -N_EMSGSIZE;
    struct net6_addr src=s->address6;
    if(n6_zero(&src)){int rc=net6_source(dst,&src);if(rc<0)return rc;}
    uint8_t p[NET_MTU-40];n_put16(p,s->port);n_put16(p+2,port);
    n_put16(p+4,(uint16_t)(len+8));p[6]=p[7]=0;if(len)n_copy(p+8,data,len);
    uint16_t sum=n_transport6_sum(&src,dst,17,p,len+8);n_put16(p+6,sum?sum:0xffffU);
    int rc=n_ip6_send(&src,17,dst,p,len+8);return rc<0?rc:(int)len;
}
bool n_udp6_input(const struct net6_addr *src,const struct net6_addr *dst,const uint8_t *p,size_t n) {
    if(n<8)return true;
    unsigned len=n_get16(p+4),sport=n_get16(p),dport=n_get16(p+2);
    if(len<8 || len>n || !dport || !n_get16(p+6) || n_transport6_sum(src,dst,17,p,len))return true;
    for(unsigned i=0;i<UDP_SOCKETS;i++) {
        struct udp_socket *s=&sockets[i];
        if(!s->used || !s->ipv6 ||
           (s->iface!=net_current_index() && (!n6_zero(&s->address6) || s->connected)) || s->port!=dport ||
           (!n6_zero(&s->address6) && !n6_equal(&s->address6,dst)) ||
           (s->connected && (s->peer.port!=sport || !n6_equal(&s->peer.v6,src))))continue;
        if(s->count==UDP_QUEUE)return true;
        struct udp_packet *q=&s->queue[(s->head+s->count)%UDP_QUEUE];
        q->source=(struct net_peer){.ipv6=true,.v6=*src,.port=(uint16_t)sport};
        q->length=(uint16_t)(len-8);n_copy(q->bytes,p+8,len-8);s->count++;return true;
    }
    return false;
}

void n_udp6_error(const struct net6_addr *src,const struct net6_addr *dst,
                  const uint8_t *udp,int error) {
    for(unsigned i=0;i<UDP_SOCKETS;i++) {
        struct udp_socket *s=&sockets[i];
        if(s->used && s->ipv6 && s->connected && s->port==n_get16(udp) &&
           (n6_zero(&s->address6) || n6_equal(&s->address6,src)) &&
           s->peer.port==n_get16(udp+2) && n6_equal(&s->peer.v6,dst)) {
            s->error=error;return;
        }
    }
}

int net_udp_connect(int h,uint32_t dst,uint16_t port) {
    struct udp_socket *s=socket_at(h);if(!s)return -N_EBADF;
    int iface=s->address && !net_is_loopback(s->address)?net_interface_find4(s->address):net_route4(dst);
    if(iface<0)return -N_ENETUNREACH;
    int rc=local_net_udp_connect(h,dst,port);if(!rc)s->iface=(unsigned)iface;return rc;
}
int net_udp6_connect(int h,const struct net6_addr *dst,uint16_t port) {
    struct udp_socket *s=socket_at(h);if(!s)return -N_EBADF;
    int iface=!n6_zero(&s->address6)?net_interface_find6(&s->address6):net_route6(dst);
    if(iface<0)return -N_ENETUNREACH;
    int rc=local_net_udp6_connect(h,dst,port);if(!rc)s->iface=(unsigned)iface;return rc;
}
int net_udp_sendto(int h,const void *p,size_t n,uint32_t dst,uint16_t port) {
    struct udp_socket *s=socket_at(h);if(!s)return -N_EBADF;
    unsigned saved=net_current_index();int iface=(int)s->iface;
    if(!dst && s->connected)dst=s->peer.address;
    if(s->port!=68 && !s->address && !s->connected)iface=net_route4(dst);
    if(iface<0)return -N_ENETUNREACH;
    (void)net_context_select((unsigned)iface);
    int rc=local_net_udp_sendto(h,p,n,dst,port?port:(s->connected?s->peer.port:0));
    (void)net_context_select(saved);return rc;
}
int net_udp6_sendto(int h,const void *p,size_t n,const struct net6_addr *dst,uint16_t port) {
    struct udp_socket *s=socket_at(h);if(!s)return -N_EBADF;
    unsigned saved=net_current_index();int iface=(int)s->iface;
    if(dst && n6_zero(&s->address6) && !s->connected)iface=net_route6(dst);
    if(iface<0)return -N_ENETUNREACH;
    (void)net_context_select((unsigned)iface);
    int rc=local_net_udp6_sendto(h,p,n,dst,port);
    (void)net_context_select(saved);return rc;
}
