#include "internal.h"

/* Bounded TCP send and receive windows. Sequence comparisons use serial
 * arithmetic, with all windows smaller than 2^31 bytes. */
#define TCP_SOCKETS 16U
#define TCP_BUFFER 8192U
#define TCP_MSS 1460U
#define TCP_FIN 0x01U
#define TCP_SYN 0x02U
#define TCP_RST 0x04U
#define TCP_PSH 0x08U
#define TCP_ACK 0x10U
#define TCP_RTO NET_HZ
#define TCP_RTO_MIN (NET_HZ/5U)
#define TCP_RTO_MAX (60U*NET_HZ)
#define TCP_FLIGHT 8U
#define TCP_MAX_RETRIES 5U
#define TCP_WAIT (60U*NET_HZ)
struct tcp_segment {
    uint32_t seq;
    uint16_t length;
    unsigned retries;
    uint64_t sent_at;
};
struct tcp_socket {
    unsigned iface;
    bool used,detached,write_closed,peer_fin,ack_pending,tx_active,tx_sent,ipv6,fast_recovery;
    enum net_tcp_state state;
    int error,parent;
    struct net_peer local,remote;
    unsigned backlog;
    uint32_t snd_una,snd_nxt,rcv_nxt,tx_seq;
    uint16_t peer_window,mss,tx_length;
    uint8_t tx_flags;
    unsigned retries;
    uint64_t tx_time,tx_start,activity,probe_time;
    unsigned rx_head,rx_count,send_head,send_count;
    uint8_t rx[TCP_BUFFER],send[TCP_BUFFER];
    uint8_t rx_present[TCP_BUFFER/8];
    bool fin_pending;
    uint32_t fin_seq,window_seq,window_ack;
    struct tcp_segment flight[TCP_FLIGHT];
    unsigned flight_head,flight_count,cwnd,ssthresh,dup_acks,path_mtu,ca_credit;
    uint32_t recovery_end;
    uint64_t rto,srtt8,rttvar4,retransmit_at;
};
static struct tcp_socket tcp[TCP_SOCKETS];
static uint16_t ephemeral;
static uint32_t isn_seed;
void n_tcp_reset(void) {
    n_zero(tcp,sizeof tcp);ephemeral=49152;isn_seed=0x6b696c6fU;
}
static struct tcp_socket *at(int h) {
    return h>=0 && (unsigned)h<TCP_SOCKETS && tcp[h].used?&tcp[h]:NULL;
}
static int allocate(void) {
    for(unsigned i=0;i<TCP_SOCKETS;i++)if(!tcp[i].used) {
        struct tcp_socket *s=&tcp[i];
        n_zero(s,sizeof *s);s->used=true;s->iface=net_current_index();s->parent=-1;s->state=NET_TCP_CLOSED;
        s->mss=536;s->peer_window=65535;s->activity=net_ticks;
        s->path_mtu=NET_MTU;s->cwnd=2U*s->mss;s->ssthresh=TCP_BUFFER;
        s->rto=TCP_RTO;return (int)i;
    }
    return -N_ENOBUFS;
}
static void release(struct tcp_socket *s) { s->used=false; }
static bool port_used(uint32_t addr,uint16_t port,const struct tcp_socket *self) {
    for(unsigned i=0;i<TCP_SOCKETS;i++) {
        struct tcp_socket *s=&tcp[i];
        if(!s->used || s==self || s->parent>=0 || s->state==NET_TCP_ERROR ||
           s->state==NET_TCP_CLOSED || s->local.port!=port || s->ipv6)continue;
        if(!addr || !s->local.address || addr==s->local.address)return true;
    }
    return false;
}
static int bind_socket(struct tcp_socket *s,uint32_t addr,uint16_t port) {
    if(addr && !net_is_loopback(addr)) {
        int i=net_interface_find4(addr);if(i<0)return -N_EADDRNOTAVAIL;
        s->iface=(unsigned)i;
    }
    if(port && port_used(addr,port,s))return -N_EADDRINUSE;
    if(!port) {
        for(unsigned i=0;i<16384;i++) {
            uint16_t candidate=ephemeral++;
            if(ephemeral<49152)ephemeral=49152;
            if(!port_used(addr,candidate,s)) { port=candidate;break; }
        }
        if(!port)return -N_EADDRINUSE;
    }
    s->local.address=addr;s->local.port=port;s->state=NET_TCP_BOUND;return 0;
}
static bool port6_used(const struct net6_addr *addr,uint16_t port,const struct tcp_socket *self) {
    for(unsigned i=0;i<TCP_SOCKETS;i++) {
        struct tcp_socket *s=&tcp[i];
        if(!s->used || !s->ipv6 || s==self || s->parent>=0 || s->state==NET_TCP_ERROR ||
           s->state==NET_TCP_CLOSED || s->local.port!=port)continue;
        if(n6_zero(addr) || n6_zero(&s->local.v6) || n6_equal(addr,&s->local.v6))return true;
    }
    return false;
}
int net_tcp6_bind(int h,const struct net6_addr *addr,uint16_t port) {
    struct tcp_socket *s=at(h);if(!s)return -N_EBADF;
    if(!s->ipv6 || !addr || s->state!=NET_TCP_CLOSED || s->error)return -N_EINVAL;
    if(!n6_zero(addr)) {
        int i=net_interface_find6(addr);if(i<0)return -N_EADDRNOTAVAIL;
        s->iface=(unsigned)i;
    }
    if(port && port6_used(addr,port,s))return -N_EADDRINUSE;
    if(!port) {
        for(unsigned i=0;i<16384;i++) {
            uint16_t candidate=ephemeral++;if(ephemeral<49152)ephemeral=49152;
            if(!port6_used(addr,candidate,s)){port=candidate;break;}
        }
        if(!port)return -N_EADDRINUSE;
    }
    s->local.ipv6=true;s->local.v6=*addr;s->local.port=port;s->state=NET_TCP_BOUND;return 0;
}
int net_tcp6_open(void) {
    int h=net_tcp_open();if(h>=0){tcp[h].ipv6=true;tcp[h].local.ipv6=true;tcp[h].remote.ipv6=true;
        tcp[h].mss=1220;tcp[h].cwnd=2440;}
    return h;
}
static bool seq_before(uint32_t a,uint32_t b) { return (int32_t)(a-b)<0; }
static uint32_t new_isn(struct net_peer local,struct net_peer remote) {
    /* Per-connection variation for this non-cryptographic kernel RNG. */
    isn_seed^=(uint32_t)net_ticks+local.address+remote.address+
              ((uint32_t)local.port<<16)+remote.port;
    isn_seed^=isn_seed<<13;isn_seed^=isn_seed>>17;isn_seed^=isn_seed<<5;
    return isn_seed;
}
static int emit(struct net_peer local,struct net_peer remote,uint32_t seq,uint32_t ack,
                uint8_t flags,uint16_t window,const uint8_t *data,size_t length,
                const struct tcp_socket *ring) {
    uint8_t p[24+TCP_MSS];
    if(length>TCP_MSS)return -N_EMSGSIZE;
    unsigned h=(flags&TCP_SYN)?24:20;
    n_zero(p,h);n_put16(p,local.port);n_put16(p+2,remote.port);
    n_put32(p+4,seq);n_put32(p+8,ack);p[12]=(uint8_t)((h/4)<<4);p[13]=flags;
    n_put16(p+14,window);
    if(h==24) { p[20]=2;p[21]=4;n_put16(p+22,local.ipv6?1440:TCP_MSS); }
    if(ring) {
        for(size_t i=0;i<length;i++)p[h+i]=ring->send[(ring->send_head+i)%TCP_BUFFER];
    } else if(length)n_copy(p+h,data,length);
    if(local.ipv6) {
        n_put16(p+16,n_transport6_sum(&local.v6,&remote.v6,6,p,h+length));
        return n_ip6_send(&local.v6,6,&remote.v6,p,h+length);
    }
    n_put16(p+16,n_transport_sum(local.address,remote.address,6,p,h+length));
    return n_ip_send_from(local.address,6,remote.address,p,h+length);
}
static uint16_t window_of(const struct tcp_socket *s) { return (uint16_t)(TCP_BUFFER-s->rx_count); }
static void fail(struct tcp_socket *s,int error) {
    s->error=-error;s->state=NET_TCP_ERROR;s->tx_active=false;
    if(s->detached || s->parent>=0)release(s);
}
static void ack_send(struct tcp_socket *s) {
    int rc=emit(s->local,s->remote,s->snd_nxt,s->rcv_nxt,TCP_ACK,window_of(s),NULL,0,NULL);
    s->ack_pending=rc<0;
}
static void schedule(struct tcp_socket *s,uint8_t flags,unsigned length) {
    s->tx_active=true;s->tx_sent=false;s->tx_flags=flags;s->tx_length=(uint16_t)length;
    s->tx_seq=s->snd_nxt;s->retries=0;s->tx_start=net_ticks;
    s->snd_nxt+=length+((flags&TCP_SYN)?1U:0U)+((flags&TCP_FIN)?1U:0U);
}
static void transmit_pending(struct tcp_socket *s) {
    if(!s->tx_active)return;
    if(!s->tx_sent && net_ticks-s->tx_start>=10U*NET_HZ) {
        fail(s,N_EHOSTUNREACH);return;
    }
    uint64_t rto=(uint64_t)TCP_RTO << (s->retries>4?4:s->retries);
    if(s->tx_sent && net_ticks-s->tx_time<rto)return;
    if(s->tx_sent && s->retries>=TCP_MAX_RETRIES) { fail(s,N_ETIMEDOUT);return; }
    int rc=emit(s->local,s->remote,s->tx_seq,s->rcv_nxt,s->tx_flags,
                window_of(s),NULL,s->tx_length,s->tx_length?s:NULL);
    if(rc==0) {
        if(s->tx_sent)s->retries++;
        s->tx_sent=true;s->tx_time=net_ticks;
    } else if(rc!=-N_EAGAIN && rc!=-N_ENOBUFS)fail(s,-rc);
}
static unsigned segment_size(const struct tcp_socket *s) {
    unsigned limit=s->path_mtu-(s->ipv6?60U:40U);
    return s->mss<limit?s->mss:limit;
}
static struct tcp_segment *flight_at(struct tcp_socket *s,unsigned i) {
    return &s->flight[(s->flight_head+i)%TCP_FLIGHT];
}
static int send_segment(struct tcp_socket *s,uint32_t seq,unsigned length) {
    uint8_t data[TCP_MSS];
    unsigned offset=(unsigned)(seq-s->snd_una);
    for(unsigned i=0;i<length;i++)data[i]=s->send[(s->send_head+offset+i)%TCP_BUFFER];
    return emit(s->local,s->remote,seq,s->rcv_nxt,TCP_ACK|TCP_PSH,
                window_of(s),data,length,NULL);
}
static int retransmit_segment(struct tcp_socket *s,struct tcp_segment *seg) {
    if(seg->retries>=TCP_MAX_RETRIES){fail(s,N_ETIMEDOUT);return -1;}
    /* A path MTU reduction can make an earlier segment too large. */
    unsigned done=0,mss=segment_size(s);
    while(done<seg->length) {
        unsigned n=seg->length-done;if(n>mss)n=mss;
        int rc=send_segment(s,seg->seq+done,n);
        if(rc<0) {
            if(rc!=-N_EAGAIN && rc!=-N_ENOBUFS)fail(s,-rc);
            return -1;
        }
        done+=n;
    }
    seg->retries++;seg->sent_at=net_ticks;return 0;
}
static int retransmit(struct tcp_socket *s) {
    return s->flight_count?retransmit_segment(s,flight_at(s,0)):0;
}
static void kick(struct tcp_socket *s) {
    if(!s->used)return;
    if(s->tx_active) { transmit_pending(s);return; } /* SYN or FIN */
    if(s->state!=NET_TCP_ESTABLISHED && s->state!=NET_TCP_CLOSE_WAIT)return;
    if(s->flight_count) {
        if(net_ticks>=s->retransmit_at) {
            unsigned mss=segment_size(s),inflight=s->snd_nxt-s->snd_una;
            s->ssthresh=inflight/2U;
            if(s->ssthresh<2U*mss)s->ssthresh=2U*mss;
            s->cwnd=mss;s->dup_acks=0;s->fast_recovery=false;s->ca_credit=0;
            if(retransmit(s)<0)return;
            if(s->rto<TCP_RTO_MAX/2U)s->rto*=2U;
            else s->rto=TCP_RTO_MAX;
            s->retransmit_at=net_ticks+s->rto;
        }
    }
    unsigned inflight=s->snd_nxt-s->snd_una;
    while(s->flight_count<TCP_FLIGHT && inflight<s->send_count &&
          inflight<s->peer_window && inflight<s->cwnd) {
        unsigned n=s->send_count-inflight,mss=segment_size(s);
        if(n>mss)n=mss;
        if(n>s->peer_window-inflight)n=s->peer_window-inflight;
        if(n>s->cwnd-inflight)n=s->cwnd-inflight;
        if(!n)break;
        int rc=send_segment(s,s->snd_nxt,n);
        if(rc<0) {
            if(rc!=-N_EAGAIN && rc!=-N_ENOBUFS)fail(s,-rc);
            return;
        }
        if(!s->flight_count)s->retransmit_at=net_ticks+s->rto;
        struct tcp_segment *seg=flight_at(s,s->flight_count++);
        *seg=(struct tcp_segment){.seq=s->snd_nxt,.length=(uint16_t)n,.sent_at=net_ticks};
        s->snd_nxt+=n;inflight+=n;
    }
    if(!s->send_count && !s->flight_count && s->write_closed && s->peer_window) {
        schedule(s,TCP_FIN|TCP_ACK,0);
        s->state=s->state==NET_TCP_CLOSE_WAIT?NET_TCP_LAST_ACK:NET_TCP_FIN_WAIT_1;
        s->activity=net_ticks;transmit_pending(s);
    } else if((s->send_count || s->write_closed) && !s->peer_window &&
              !s->flight_count && net_ticks-s->probe_time>=TCP_RTO) {
        uint8_t probe=0;
        (void)emit(s->local,s->remote,s->snd_nxt-1,s->rcv_nxt,TCP_ACK,
                   window_of(s),&probe,1,NULL);
        s->probe_time=net_ticks;
    }
}
int net_tcp_open(void) {
    if(!net_ready())return -N_ENETDOWN;
    return allocate();
}
int net_tcp_bind(int h,uint32_t addr,uint16_t port) {
    struct tcp_socket *s=at(h);if(!s)return -N_EBADF;
    if(s->ipv6 || s->state!=NET_TCP_CLOSED || s->error)return -N_EINVAL;
    return bind_socket(s,addr,port);
}
int net_tcp_listen(int h,unsigned backlog) {
    struct tcp_socket *s=at(h);if(!s)return -N_EBADF;
    if(s->state==NET_TCP_CLOSED) {
        int rc=s->ipv6?net_tcp6_bind(h,&(struct net6_addr){{0}},0):bind_socket(s,0,0);
        if(rc<0)return rc;
    }
    if(s->state!=NET_TCP_BOUND && s->state!=NET_TCP_LISTEN)return -N_EINVAL;
    s->state=NET_TCP_LISTEN;
    s->backlog=backlog?backlog:1;
    if(s->backlog>=TCP_SOCKETS)s->backlog=TCP_SOCKETS-1;
    return 0;
}
static int local_net_tcp_connect(int h,uint32_t addr,uint16_t port) {
    struct tcp_socket *s=at(h);if(!s)return -N_EBADF;
    if(s->ipv6)return -N_EINVAL;
    if(s->state==NET_TCP_SYN_SENT)return -N_EINPROGRESS;
    if(s->state==NET_TCP_ESTABLISHED)return -N_EISCONN;
    if(s->state!=NET_TCP_CLOSED && s->state!=NET_TCP_BOUND)return -N_EINVAL;
    if(!addr || !port)return -N_EINVAL;
    uint32_t source=s->local.address?s->local.address:n_source_address(addr);
    if(!source || (net_is_loopback(addr)!=net_is_loopback(source)))return -N_ENETUNREACH;
    if(s->state==NET_TCP_CLOSED) {
        int rc=bind_socket(s,0,0);if(rc<0)return rc;
    }
    s->local.address=source;s->remote.address=addr;s->remote.port=port;
    s->snd_una=s->snd_nxt=new_isn(s->local,s->remote);
    s->state=NET_TCP_SYN_SENT;s->activity=net_ticks;
    schedule(s,TCP_SYN,0);transmit_pending(s);
    return s->state==NET_TCP_ERROR?s->error:-N_EINPROGRESS;
}
static int local_net_tcp6_connect(int h,const struct net6_addr *dst,uint16_t port) {
    struct tcp_socket *s=at(h);if(!s)return -N_EBADF;
    if(!s->ipv6 || !dst || !port || n6_zero(dst) || n6_multicast(dst))return -N_EINVAL;
    if(s->state==NET_TCP_SYN_SENT)return -N_EINPROGRESS;
    if(s->state==NET_TCP_ESTABLISHED)return -N_EISCONN;
    if(s->state!=NET_TCP_CLOSED && s->state!=NET_TCP_BOUND)return -N_EINVAL;
    struct net6_addr src=s->local.v6;
    if(n6_zero(&src)){int rc=net6_source(dst,&src);if(rc<0)return rc;}
    if(s->state==NET_TCP_CLOSED){int rc=net_tcp6_bind(h,&(struct net6_addr){{0}},0);if(rc<0)return rc;}
    s->local.v6=src;s->remote.v6=*dst;s->remote.port=port;
    s->mss=1440;s->cwnd=2880;
    s->snd_una=s->snd_nxt=new_isn(s->local,s->remote);
    s->state=NET_TCP_SYN_SENT;s->activity=net_ticks;
    schedule(s,TCP_SYN,0);transmit_pending(s);
    return s->state==NET_TCP_ERROR?s->error:-N_EINPROGRESS;
}
int net_tcp_accept(int h,struct net_peer *remote) {
    struct tcp_socket *s=at(h);if(!s)return -N_EBADF;
    if(s->state!=NET_TCP_LISTEN)return -N_EINVAL;
    for(unsigned i=0;i<TCP_SOCKETS;i++) {
        struct tcp_socket *child=&tcp[i];
        if(child->used && child->parent==h &&
           (child->state==NET_TCP_ESTABLISHED || child->state==NET_TCP_CLOSE_WAIT)) {
            child->parent=-1;
            if(remote)*remote=child->remote;
            return (int)i;
        }
    }
    return -N_EAGAIN;
}
int net_tcp_status(int h,enum net_tcp_state *state) {
    struct tcp_socket *s=at(h);if(!s)return -N_EBADF;
    if(state)*state=s->state;
    return s->error;
}
int net_tcp_events(int h) {
    struct tcp_socket *s=at(h);if(!s)return -N_EBADF;
    if(s->state==NET_TCP_ERROR)return NET_EVENT_ERROR|NET_EVENT_HUP;
    if(s->state==NET_TCP_LISTEN) {
        for(unsigned i=0;i<TCP_SOCKETS;i++)
            if(tcp[i].used && tcp[i].parent==h &&
               (tcp[i].state==NET_TCP_ESTABLISHED || tcp[i].state==NET_TCP_CLOSE_WAIT))
                return NET_EVENT_READ;
        return 0;
    }
    int events=0;
    if(s->rx_count || s->peer_fin)events|=NET_EVENT_READ;
    if((s->state==NET_TCP_ESTABLISHED || s->state==NET_TCP_CLOSE_WAIT) &&
       !s->write_closed && s->send_count<TCP_BUFFER)events|=NET_EVENT_WRITE;
    if(s->state==NET_TCP_CLOSED && s->peer_fin)events|=NET_EVENT_HUP;
    return events;
}
int net_tcp_name(int h,struct net_peer *local,struct net_peer *remote) {
    struct tcp_socket *s=at(h);if(!s)return -N_EBADF;
    if(local)*local=s->local;
    if(remote)*remote=s->remote;
    return 0;
}
static int local_net_tcp_send(int h,const void *data,size_t length) {
    struct tcp_socket *s=at(h);if(!s)return -N_EBADF;
    if(s->error)return s->error;
    if(s->write_closed)return -N_EPIPE;
    if(s->state!=NET_TCP_ESTABLISHED && s->state!=NET_TCP_CLOSE_WAIT)return -N_ENOTCONN;
    if(length && !data)return -N_EINVAL;
    if(!length)return 0;
    unsigned n=TCP_BUFFER-s->send_count;
    if(!n)return -N_EAGAIN;
    if(length<n)n=(unsigned)length;
    const uint8_t *p=data;
    for(unsigned i=0;i<n;i++)s->send[(s->send_head+s->send_count+i)%TCP_BUFFER]=p[i];
    s->send_count+=n;kick(s);return (int)n;
}
static int local_net_tcp_recv(int h,void *data,size_t capacity,bool peek) {
    struct tcp_socket *s=at(h);if(!s)return -N_EBADF;
    if(capacity && !data)return -N_EINVAL;
    if(!capacity)return 0;
    if(!s->rx_count) {
        if(s->error)return s->error;
        if(s->peer_fin)return 0;
        if(s->state!=NET_TCP_ESTABLISHED && s->state!=NET_TCP_FIN_WAIT_1 &&
           s->state!=NET_TCP_FIN_WAIT_2 && s->state!=NET_TCP_CLOSING &&
           s->state!=NET_TCP_LAST_ACK)return -N_ENOTCONN;
        return -N_EAGAIN;
    }
    unsigned n=s->rx_count;if(capacity<n)n=(unsigned)capacity;
    uint8_t *p=data;
    for(unsigned i=0;i<n;i++)p[i]=s->rx[(s->rx_head+i)%TCP_BUFFER];
    if(!peek) {
        s->rx_head=(s->rx_head+n)%TCP_BUFFER;s->rx_count-=n;
        if(s->state!=NET_TCP_ERROR && s->state!=NET_TCP_CLOSED)ack_send(s);
    }
    return (int)n;
}
static int local_net_tcp_shutdown(int h) {
    struct tcp_socket *s=at(h);if(!s)return -N_EBADF;
    if(s->error)return s->error;
    if(s->write_closed)return 0;
    if(s->state!=NET_TCP_ESTABLISHED && s->state!=NET_TCP_CLOSE_WAIT)return -N_ENOTCONN;
    s->write_closed=true;kick(s);return 0;
}
static void local_net_tcp_close(int h) {
    struct tcp_socket *s=at(h);if(!s)return;
    if(s->state==NET_TCP_LISTEN) {
        for(unsigned i=0;i<TCP_SOCKETS;i++)if(tcp[i].used && tcp[i].parent==h)release(&tcp[i]);
        release(s);return;
    }
    if(s->state==NET_TCP_ESTABLISHED || s->state==NET_TCP_CLOSE_WAIT) {
        s->detached=true;s->rx_count=0;s->rx_head=0;s->fin_pending=false;
        n_zero(s->rx_present,sizeof s->rx_present);s->write_closed=true;kick(s);return;
    }
    if(s->state==NET_TCP_FIN_WAIT_1 || s->state==NET_TCP_FIN_WAIT_2 ||
       s->state==NET_TCP_CLOSING || s->state==NET_TCP_LAST_ACK || s->state==NET_TCP_TIME_WAIT) {
        s->detached=true;s->rx_count=0;s->rx_head=0;s->fin_pending=false;
        n_zero(s->rx_present,sizeof s->rx_present);return;
    }
    release(s);
}
static uint16_t parse_mss(const uint8_t *p,size_t h) {
    uint16_t mss=536;
    for(size_t i=20;i<h;) {
        uint8_t kind=p[i++];
        if(!kind)break;
        if(kind==1)continue;
        if(i>=h)return 0;
        unsigned len=p[i++];
        if(len<2 || len-2>h-i)return 0;
        if(kind==2 && len==4) {
            mss=n_get16(p+i);
            if(!mss)return 0;
            if(mss>TCP_MSS)mss=TCP_MSS;
        }
        i+=len-2;
    }
    return mss;
}
static void time_wait(struct tcp_socket *s) { s->state=NET_TCP_TIME_WAIT;s->activity=net_ticks; }
static void rtt_sample(struct tcp_socket *s,uint64_t sample) {
    if(!sample)sample=1;
    if(sample>TCP_RTO_MAX)sample=TCP_RTO_MAX;
    if(!s->srtt8) {s->srtt8=sample*8U;s->rttvar4=sample*2U;}
    else {
        uint64_t mean=s->srtt8/8U;
        uint64_t diff=mean>sample?mean-sample:sample-mean;
        s->rttvar4=(3U*s->rttvar4+4U*diff)/4U;
        s->srtt8=(7U*s->srtt8+8U*sample)/8U;
    }
    uint64_t rto=s->srtt8/8U+s->rttvar4;
    if(rto<TCP_RTO_MIN)rto=TCP_RTO_MIN;
    if(rto>TCP_RTO_MAX)rto=TCP_RTO_MAX;
    s->rto=rto;
}
static bool acknowledge(struct tcp_socket *s,uint32_t ack) {
    if(seq_before(ack,s->snd_una))return true;
    if(seq_before(s->snd_nxt,ack))return false;
    if(ack==s->snd_una)return true;
    if(s->tx_active) {
        if(!s->tx_sent || ack!=s->snd_nxt)return false;
        uint8_t flags=s->tx_flags;s->snd_una=ack;s->tx_active=false;s->tx_sent=false;
        if(flags&TCP_FIN) {
            if(s->state==NET_TCP_FIN_WAIT_1) {s->state=NET_TCP_FIN_WAIT_2;s->activity=net_ticks;}
            else if(s->state==NET_TCP_CLOSING)time_wait(s);
            else if(s->state==NET_TCP_LAST_ACK) {
                s->state=NET_TCP_CLOSED;if(s->detached)release(s);
            }
        }
        return true;
    }
    if(!s->flight_count)return false;
    unsigned amount=ack-s->snd_una;
    if(amount>s->send_count)return false;
    unsigned newly_acked=amount;
    bool sampled=false,ambiguous=false;
    /* Karn's rule applies to the whole cumulative acknowledgement. */
    unsigned check=amount;
    for(unsigned i=0;i<s->flight_count && check;i++) {
        struct tcp_segment *seg=flight_at(s,i);
        if(seg->retries)ambiguous=true;
        check=check>seg->length?check-seg->length:0;
    }
    while(amount && s->flight_count) {
        struct tcp_segment *seg=flight_at(s,0);
        unsigned n=amount<seg->length?amount:seg->length;
        if(seg->retries)ambiguous=true;
        if(n==seg->length) {
            if(!sampled && !ambiguous) {rtt_sample(s,net_ticks-seg->sent_at);sampled=true;}
            s->flight_head=(s->flight_head+1U)%TCP_FLIGHT;s->flight_count--;
        } else {seg->seq+=n;seg->length=(uint16_t)(seg->length-n);}
        s->snd_una+=n;s->send_head=(s->send_head+n)%TCP_BUFFER;
        s->send_count-=n;amount-=n;
    }
    if(amount)return false;
    unsigned mss=segment_size(s);
    if(s->fast_recovery) {
        if(!seq_before(ack,s->recovery_end)) {s->fast_recovery=false;s->cwnd=s->ssthresh;}
        else {
            s->cwnd=s->ssthresh+3U*mss;
            if(s->cwnd>TCP_BUFFER)s->cwnd=TCP_BUFFER;
            (void)retransmit(s);
        }
    } else if(s->cwnd<s->ssthresh) {
        unsigned inc=newly_acked<mss?newly_acked:mss;
        s->cwnd=s->cwnd+inc>TCP_BUFFER?TCP_BUFFER:s->cwnd+inc;
    } else {
        s->ca_credit+=newly_acked;
        if(s->ca_credit>=s->cwnd) {
            s->ca_credit-=s->cwnd;
            s->cwnd=s->cwnd+mss>TCP_BUFFER?TCP_BUFFER:s->cwnd+mss;
        }
    }
    if(s->flight_count)s->retransmit_at=net_ticks+s->rto;
    s->dup_acks=0;return true;
}
static void reset_reply(struct net_peer local,struct net_peer remote,uint32_t seq,
                        uint32_t ack,uint8_t flags,size_t length) {
    if(flags&TCP_RST)return;
    if(flags&TCP_ACK)(void)emit(local,remote,ack,0,TCP_RST,0,NULL,0,NULL);
    else (void)emit(local,remote,0,seq+(uint32_t)length+((flags&TCP_SYN)?1U:0U)+
                    ((flags&TCP_FIN)?1U:0U),TCP_RST|TCP_ACK,0,NULL,0,NULL);
}
static void tcp_input(struct net_peer local,struct net_peer remote,const uint8_t *p,size_t n) {
    if(n<20)return;
    size_t h=(size_t)(p[12]>>4)*4;
    if(h<20 || h>n)return;
    uint8_t flags=p[13];uint32_t seq=n_get32(p+4),ack=n_get32(p+8);
    local.port=n_get16(p+2);remote.port=n_get16(p);
    if(!local.port || !remote.port)return;
    uint16_t mss=parse_mss(p,h);
    if(!mss)return;
    if(local.ipv6 && mss>1440)mss=1440;
    struct tcp_socket *s=NULL,*listener=NULL;
    for(unsigned i=0;i<TCP_SOCKETS;i++) {
        struct tcp_socket *t=&tcp[i];
        if(!t->used || t->ipv6!=local.ipv6 || t->local.port!=local.port)continue;
        if(t->iface!=net_current_index() && t->state!=NET_TCP_LISTEN)continue;
        bool local_match=local.ipv6?(n6_zero(&t->local.v6) || n6_equal(&t->local.v6,&local.v6)):
                                       (!t->local.address || t->local.address==local.address);
        bool remote_match=local.ipv6?n6_equal(&t->remote.v6,&remote.v6):t->remote.address==remote.address;
        if(t->state==NET_TCP_LISTEN && local_match)listener=t;
        else if(t->state!=NET_TCP_CLOSED && t->state!=NET_TCP_BOUND && t->state!=NET_TCP_ERROR &&
                local_match && remote_match && t->remote.port==remote.port) {
            s=t;break;
        }
    }
    if(!s) {
        if(listener && (flags&(TCP_SYN|TCP_ACK|TCP_RST|TCP_FIN))==TCP_SYN) {
            unsigned children=0;int parent=(int)(listener-tcp);
            for(unsigned i=0;i<TCP_SOCKETS;i++)if(tcp[i].used && tcp[i].parent==parent)children++;
            if(children>=listener->backlog)return;
            int id=allocate();if(id<0)return;
            s=&tcp[id];s->parent=parent;s->local=local;s->remote=remote;s->ipv6=local.ipv6;
            s->state=NET_TCP_SYN_RECEIVED;s->rcv_nxt=seq+1;s->mss=mss;s->cwnd=2U*mss;
            s->peer_window=n_get16(p+14);s->window_seq=seq;s->window_ack=0;
            s->snd_una=s->snd_nxt=new_isn(local,remote);
            schedule(s,TCP_SYN|TCP_ACK,0);transmit_pending(s);return;
        }
        reset_reply(local,remote,seq,ack,flags,n-h);return;
    }
    if(flags&TCP_RST) {
        if((s->state==NET_TCP_SYN_SENT && (flags&TCP_ACK) && ack==s->snd_nxt) ||
           (s->state!=NET_TCP_SYN_SENT && seq==s->rcv_nxt))
            fail(s,s->state==NET_TCP_SYN_SENT?N_ECONNREFUSED:N_ECONNRESET);
        return;
    }
    if(s->state==NET_TCP_SYN_SENT) {
        if((flags&(TCP_SYN|TCP_ACK))!=(TCP_SYN|TCP_ACK) ||
           ack!=s->snd_nxt || !s->tx_sent)return;
        s->rcv_nxt=seq+1;s->mss=mss;s->cwnd=2U*mss;s->peer_window=n_get16(p+14);
        s->window_seq=seq;s->window_ack=ack;
        if(!acknowledge(s,ack))return;
        s->state=NET_TCP_ESTABLISHED;s->activity=net_ticks;ack_send(s);return;
    }
    if(s->state==NET_TCP_SYN_RECEIVED) {
        if((flags&TCP_SYN) && seq+1==s->rcv_nxt) {
            s->tx_sent=false;s->tx_start=net_ticks;transmit_pending(s);return;
        }
        if(!(flags&TCP_ACK) || seq!=s->rcv_nxt || ack!=s->snd_nxt || !s->tx_sent ||
           !acknowledge(s,ack))return;
        s->state=NET_TCP_ESTABLISHED;s->activity=net_ticks;
        s->window_seq=seq;s->window_ack=ack;s->peer_window=n_get16(p+14);
    } else if((flags&TCP_SYN) && seq+1==s->rcv_nxt) {
        ack_send(s);return; /* retransmitted SYN or SYN/ACK */
    }
    if(s->state==NET_TCP_TIME_WAIT) {
        if(flags&TCP_FIN) { ack_send(s);s->activity=net_ticks; }
        return;
    }
    if(!(flags&TCP_ACK)) {ack_send(s);return;}
    size_t length=n-h;
    int32_t delta=(int32_t)(seq-s->rcv_nxt);
    unsigned window=TCP_BUFFER-s->rx_count;
    /* Accept overlapping retransmissions and data inside the advertised
     * window. An ACK with no data is valid at RCV.NXT even at window zero. */
    if(delta>=(int32_t)window && !(delta==0 && !length && !(flags&TCP_FIN))) {
        ack_send(s);return;
    }
    if(delta<0 && (uint32_t)(-((int64_t)delta))>=length+((flags&TCP_FIN)?1U:0U)) {
        ack_send(s);return;
    }
    uint32_t old_una=s->snd_una;
    uint16_t advertised=n_get16(p+14);
    if(!acknowledge(s,ack)) {ack_send(s);return;}
    if(!s->used)return;
    if(!seq_before(ack,old_una) &&
       (seq_before(s->window_seq,seq) || (s->window_seq==seq && !seq_before(ack,s->window_ack)))) {
        bool same_window=s->peer_window==advertised;
        s->peer_window=advertised;s->window_seq=seq;s->window_ack=ack;
        if(ack==old_una && !length && !(flags&TCP_FIN) && same_window && s->flight_count) {
            unsigned mss=segment_size(s);
            if(s->dup_acks<1000)s->dup_acks++;
            if(s->dup_acks==3 && !s->fast_recovery) {
                unsigned flight=s->snd_nxt-s->snd_una;
                s->ssthresh=flight/2U;if(s->ssthresh<2U*mss)s->ssthresh=2U*mss;
                s->cwnd=s->ssthresh+3U*mss;
                if(s->cwnd>TCP_BUFFER)s->cwnd=TCP_BUFFER;
                s->fast_recovery=true;s->recovery_end=s->snd_nxt;
                (void)retransmit(s);s->retransmit_at=net_ticks+s->rto;
            } else if(s->fast_recovery && s->cwnd<TCP_BUFFER) {
                s->cwnd+=mss;if(s->cwnd>TCP_BUFFER)s->cwnd=TCP_BUFFER;
            }
        }

    }
    s->activity=net_ticks;
    if(!s->peer_fin) {
        unsigned base=(s->rx_head+s->rx_count)%TCP_BUFFER;
        for(size_t i=0;i<length;i++) {
            int64_t pos=(int64_t)delta+(int64_t)i;
            if(pos<0 || (uint64_t)pos>=window)continue;
            uint32_t at_seq=s->rcv_nxt+(uint32_t)pos;
            if(s->fin_pending && !seq_before(at_seq,s->fin_seq))continue;
            unsigned slot=(base+(unsigned)pos)%TCP_BUFFER;
            uint8_t mask=(uint8_t)(1U<<(slot%8));
            if(!(s->rx_present[slot/8]&mask)) {
                s->rx[slot]=p[h+i];s->rx_present[slot/8]|=mask;
            }
        }
        int64_t fin_pos=(int64_t)delta+(int64_t)length;
        if((flags&TCP_FIN) && fin_pos>=0 && (uint64_t)fin_pos<window && !s->fin_pending) {
            s->fin_pending=true;s->fin_seq=s->rcv_nxt+(uint32_t)fin_pos;
        }
        while(s->rx_count<TCP_BUFFER) {
            if(s->fin_pending && s->rcv_nxt==s->fin_seq) {
                s->rcv_nxt++;s->fin_pending=false;s->peer_fin=true;
                n_zero(s->rx_present,sizeof s->rx_present);
                if(s->state==NET_TCP_ESTABLISHED)s->state=NET_TCP_CLOSE_WAIT;
                else if(s->state==NET_TCP_FIN_WAIT_1)s->state=NET_TCP_CLOSING;
                else if(s->state==NET_TCP_FIN_WAIT_2)time_wait(s);
                break;
            }
            unsigned slot=(s->rx_head+s->rx_count)%TCP_BUFFER;
            uint8_t mask=(uint8_t)(1U<<(slot%8));
            if(!(s->rx_present[slot/8]&mask))break;
            s->rx_present[slot/8]&=(uint8_t)~mask;
            s->rcv_nxt++;s->rx_count++;
            if(s->detached){s->rx_head=(s->rx_head+1U)%TCP_BUFFER;s->rx_count--;}
        }
    }
    if(length || (flags&TCP_FIN))ack_send(s);
    kick(s);
}
void n_tcp_input(uint32_t src,uint32_t dst,const uint8_t *p,size_t n) {
    if(n<20 || n_transport_sum(src,dst,6,p,n))return;
    tcp_input((struct net_peer){.address=dst},(struct net_peer){.address=src},p,n);
}
void n_tcp6_input(const struct net6_addr *src,const struct net6_addr *dst,const uint8_t *p,size_t n) {
    if(n<20 || n_transport6_sum(src,dst,6,p,n))return;
    tcp_input((struct net_peer){.ipv6=true,.v6=*dst},(struct net_peer){.ipv6=true,.v6=*src},p,n);
}
/* ICMP quotes the original IPv4 header and at least the first 8 TCP bytes.
 * Accept only a quote matching an outstanding connection and sequence. */
void n_tcp_mtu(uint32_t local,uint32_t remote,const uint8_t *quote,unsigned mtu,unsigned quoted_size) {
    if(mtu==0) {
        static const unsigned plateau[]={1492,1006,576};
        for(unsigned i=0;i<sizeof plateau/sizeof *plateau;i++)
            if(plateau[i]<quoted_size){mtu=plateau[i];break;}
    }
    if(mtu<576 || mtu>NET_MTU || mtu>=quoted_size)return;
    for(unsigned i=0;i<TCP_SOCKETS;i++) {
        struct tcp_socket *s=&tcp[i];
        if(!s->used || s->ipv6 || s->local.address!=local || s->remote.address!=remote ||
           s->local.port!=n_get16(quote) || s->remote.port!=n_get16(quote+2))continue;
        uint32_t seq=n_get32(quote+4);
        if(seq_before(seq,s->snd_una) || !seq_before(seq,s->snd_nxt) ||
           mtu>=s->path_mtu || !s->flight_count)continue;
        s->path_mtu=mtu;
        /* Retry immediately with the smaller MSS, without waiting for RTO. */
        for(unsigned j=0;j<s->flight_count;j++) {
            struct tcp_segment *seg=flight_at(s,j);
            if(!seq_before(seq,seg->seq) && seq_before(seq,seg->seq+seg->length)) {
                (void)retransmit_segment(s,seg);break;
            }
        }
        return;
    }
}

/* IPv6 Packet Too Big quotes must identify an outstanding segment. */
void n_tcp6_mtu(const struct net6_addr *local,const struct net6_addr *remote,
                const uint8_t *quote,unsigned mtu,unsigned quoted_size) {
    if(mtu<1280)mtu=1280;
    if(mtu>NET_MTU || mtu>=quoted_size)return;
    for(unsigned i=0;i<TCP_SOCKETS;i++) {
        struct tcp_socket *s=&tcp[i];
        if(!s->used || !s->ipv6 || !n6_equal(&s->local.v6,local) ||
           !n6_equal(&s->remote.v6,remote) || s->local.port!=n_get16(quote) ||
           s->remote.port!=n_get16(quote+2))continue;
        uint32_t seq=n_get32(quote+4);
        if(seq_before(seq,s->snd_una) || !seq_before(seq,s->snd_nxt) ||
           mtu>=s->path_mtu || !s->flight_count)continue;
        s->path_mtu=mtu;
        for(unsigned j=0;j<s->flight_count;j++) {
            struct tcp_segment *seg=flight_at(s,j);
            if(!seq_before(seq,seg->seq) && seq_before(seq,seg->seq+seg->length)) {
                (void)retransmit_segment(s,seg);break;
            }
        }
        return;
    }
}

void n_tcp_tick(void) {
    unsigned saved=net_current_index();
    for(unsigned i=0;i<TCP_SOCKETS;i++) {
        struct tcp_socket *s=&tcp[i];if(!s->used || s->iface!=saved)continue;
        if(s->state==NET_TCP_TIME_WAIT && net_ticks-s->activity>=TCP_WAIT) {
            s->state=NET_TCP_CLOSED;if(s->detached)release(s);continue;
        }
        if(s->state==NET_TCP_FIN_WAIT_2 && net_ticks-s->activity>=TCP_WAIT) {
            fail(s,N_ETIMEDOUT);continue;
        }
        if(s->parent>=0 && s->state!=NET_TCP_SYN_RECEIVED &&
           net_ticks-s->activity>=TCP_WAIT) { release(s);continue; }
        if(s->ack_pending)ack_send(s);
        kick(s);
    }
}

/* Socket operations may emit packets. Scope their routing context to the
 * connection, including when another interface was most recently polled. */
int net_tcp_connect(int h,uint32_t dst,uint16_t port) {
    struct tcp_socket *s=at(h);if(!s)return -N_EBADF;
    unsigned saved=net_current_index(),iface=s->iface;
    if(!s->local.address && s->state!=NET_TCP_SYN_SENT && s->state!=NET_TCP_ESTABLISHED) {
        int route=net_route4(dst);if(route<0)return route;iface=(unsigned)route;
    }
    if(net_context_select(iface)<0)return -N_ENETUNREACH;
    s->iface=iface;int rc=local_net_tcp_connect(h,dst,port);
    (void)net_context_select(saved);return rc;
}
int net_tcp6_connect(int h,const struct net6_addr *dst,uint16_t port) {
    struct tcp_socket *s=at(h);if(!s)return -N_EBADF;
    unsigned saved=net_current_index(),iface=s->iface;
    if(n6_zero(&s->local.v6) && s->state!=NET_TCP_SYN_SENT && s->state!=NET_TCP_ESTABLISHED) {
        int route=net_route6(dst);if(route<0)return route;iface=(unsigned)route;
    }
    if(net_context_select(iface)<0)return -N_ENETUNREACH;
    s->iface=iface;int rc=local_net_tcp6_connect(h,dst,port);
    (void)net_context_select(saved);return rc;
}
int net_tcp_send(int h,const void *p,size_t n) {
    struct tcp_socket *s=at(h);if(!s)return -N_EBADF;
    unsigned saved=net_current_index();(void)net_context_select(s->iface);
    int rc=local_net_tcp_send(h,p,n);(void)net_context_select(saved);return rc;
}
int net_tcp_recv(int h,void *p,size_t n,bool peek) {
    struct tcp_socket *s=at(h);if(!s)return -N_EBADF;
    unsigned saved=net_current_index();(void)net_context_select(s->iface);
    int rc=local_net_tcp_recv(h,p,n,peek);(void)net_context_select(saved);return rc;
}
int net_tcp_shutdown(int h) {
    struct tcp_socket *s=at(h);if(!s)return -N_EBADF;
    unsigned saved=net_current_index();(void)net_context_select(s->iface);
    int rc=local_net_tcp_shutdown(h);(void)net_context_select(saved);return rc;
}
void net_tcp_close(int h) {
    struct tcp_socket *s=at(h);if(!s)return;
    unsigned saved=net_current_index();(void)net_context_select(s->iface);
    local_net_tcp_close(h);(void)net_context_select(saved);
}
