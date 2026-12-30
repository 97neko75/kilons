#include "internal.h"

#define UDP_SOCKETS 24U
#define UDP_QUEUE 4U
#define UDP_MAX NET_UDP_MAX
struct udp_packet { struct net_peer source; uint16_t length; uint8_t bytes[UDP_MAX]; };
struct udp_socket {
    bool used,connected;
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
        if(sockets[i].used && sockets[i].port==port &&
           (!address || !sockets[i].address || address==sockets[i].address))return true;
    return false;
}
int net_udp_bind(uint32_t address,uint16_t port) {
    if(!net_ready())return -N_ENETDOWN;
    if(address && address!=net_cfg.address && !net_is_loopback(address))return -N_EADDRNOTAVAIL;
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
        s->used=true;s->connected=false;s->error=0;s->address=address;s->port=port;s->head=s->count=0;
        return (int)i;
    }
    return -N_ENOBUFS;
}
int net_udp_name(int handle,struct net_peer *local) {
    struct udp_socket *s=socket_at(handle);
    if(!s)return -N_EBADF;
    if(!local)return -N_EINVAL;
    local->address=s->address;local->port=s->port;return 0;
}
int net_udp_connect(int handle,uint32_t address,uint16_t port) {
    struct udp_socket *s=socket_at(handle);
    if(!s)return -N_EBADF;
    if(!address || !port)return -N_EINVAL;
    s->peer.address=address;s->peer.port=port;s->connected=true;
    /* A newly connected socket must not receive previously queued peers. */
    s->head=s->count=0;s->error=0;return 0;
}
int net_udp_sendto(int handle,const void *data,size_t length,uint32_t address,uint16_t port) {
    struct udp_socket *s=socket_at(handle);
    if(!s)return -N_EBADF;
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
        if(!s->used || s->port!=dstport || (s->address && s->address!=dst) ||
           (s->connected && (s->peer.address!=src || s->peer.port!=srcport)))continue;
        if(s->count==UDP_QUEUE)return true;
        struct udp_packet *q=&s->queue[(s->head+s->count)%UDP_QUEUE];
        q->source.address=src;q->source.port=srcport;q->length=(uint16_t)(length-8);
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
        if(s->used && s->connected && s->port==sport &&
           (!s->address || s->address==source) && s->peer.address==destination &&
           s->peer.port==dport) { s->error=error;return; }
    }
}
