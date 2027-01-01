#include "internal.h"
#include <stddef.h>

#define ARP_COUNT 16U
#define LOCAL_QUEUE 8U
#define PENDING_IP 8U
#define IP_PAYLOAD_MAX (NET_UDP_MAX+8U)
#define REASSEMBLIES 4U
#define REASSEMBLY_LIFE (30U*NET_HZ)
#define ARP_LIFETIME (60U*NET_HZ)
struct arp_entry { uint32_t ip; uint8_t mac[6]; uint64_t updated,asked; bool used,resolved; };
struct reassembly {
    bool used,first,last;
    uint8_t proto,header[20],bits[(IP_PAYLOAD_MAX/8U+7U)/8U];
    uint16_t ident;
    uint32_t src,dst;
    size_t received,highest,total;
    uint64_t started;
    uint8_t data[IP_PAYLOAD_MAX];
};
struct core_state {
struct arp_entry arp[ARP_COUNT];
struct { size_t length; uint8_t bytes[NET_FRAME_MAX]; } local_queue[LOCAL_QUEUE];
struct {
    bool used;
    uint8_t proto;
    uint32_t source,destination;
    size_t length,offset;
    uint16_t ident;
    uint64_t queued;
    uint8_t bytes[IP_PAYLOAD_MAX];
} pending[PENDING_IP];
/* Fragments are stored in bounded slots. Any overlap discards the entire
 * datagram. The bitmap tracks eight-byte blocks, including the final tail. */

struct reassembly fragments[REASSEMBLIES];
uint16_t next_ident;
unsigned local_head,local_count;
bool initialized,physical_device,link_up;
struct net_counters counters;
    struct net_config cfg;
    struct net_device dev;
};
static struct core_state states[NET_MAX_INTERFACES];
#define S (states[net_current_index()])
static unsigned current, count;
unsigned net_current_index(void) {return current;}
unsigned net_interface_count(void) {return count;}
int net_context_select(unsigned index) {
    if(index>=count)return -N_EINVAL;
    current=index;return 0;
}
struct net_config *net_config_ref(void) {return &states[current].cfg;}
struct net_device *net_device_ref(void) {return &states[current].dev;}
bool net_is_loopback(uint32_t address) { return (address>>24)==127; }
bool net_has_device(void) { return S.initialized && S.physical_device; }
bool net_link_up(void) { return S.initialized && S.physical_device && S.link_up; }
int net_link_set(bool up) {
    if(!net_has_device())return -N_ENETDOWN;
    if(S.link_up==up)return 0;
    S.link_up=up;
    n_dns_cache_flush();
    n_zero(S.arp,sizeof S.arp);n_zero(S.pending,sizeof S.pending);
    if(!up) {net_dhcp_stop();n_zero(&S.cfg,sizeof S.cfg);}
    n_ip6_reset();
    if(up)net_dhcp_start();
    return 0;
}
struct net_counters net_counters_get(void) { return S.counters; }
uint32_t n_source_address(uint32_t destination) {
    return net_is_loopback(destination)?NET_LOOPBACK:S.cfg.address;
}
uint64_t net_ticks;
static const uint8_t broadcast_mac[6]={255,255,255,255,255,255};

static uint32_t sum_bytes(uint32_t sum,const uint8_t *p,size_t n) {
    while(n>=2) { sum+=n_get16(p);p+=2;n-=2; }
    if(n)sum+=(uint32_t)*p<<8;
    return sum;
}
static uint16_t finish_sum(uint32_t sum) {
    while(sum>>16)sum=(sum&0xffffU)+(sum>>16);
    return (uint16_t)~sum;
}
uint16_t n_checksum(const void *data,size_t length) {
    return finish_sum(sum_bytes(0,data,length));
}
uint16_t n_transport_sum(uint32_t src,uint32_t dst,uint8_t proto,const void *data,size_t length) {
    uint32_t sum=(src>>16)+(src&0xffffU)+(dst>>16)+(dst&0xffffU)+proto+(uint32_t)length;
    return finish_sum(sum_bytes(sum,data,length));
}
bool net_ready(void) { return S.initialized; }
static bool valid_device(const struct net_device *device) {
    if(!device || !device->transmit || (device->mac[0]&1U))return false;
    for(unsigned i=0;i<6;i++)if(device->mac[i])return true;
    return false;
}
static void init_interface(const struct net_device *device) {
    n_zero(&states[current],sizeof states[current]);
    S.dev=*device;S.physical_device=true;S.link_up=true;S.initialized=true;
    n_dhcp_reset();n_dns_reset();n_echo_reset();n_ip6_reset();
}
int net_init(const struct net_device *device,uint64_t ticks) {
    if(!valid_device(device))return -N_EINVAL;
    current=0;count=1;net_ticks=ticks;
    n_udp_reset();n_tcp_reset();init_interface(device);return 0;
}
int net_register(const struct net_device *device,uint64_t ticks) {
    if(!valid_device(device))return -N_EINVAL;
    if(!count) {
        int rc=net_init(device,ticks);
        if(!rc)net_dhcp_start();
        return rc;
    }
    if(count==NET_MAX_INTERFACES)return -N_ENOSPC;
    for(unsigned i=0;i<count;i++)
        if(states[i].physical_device && n_equal(states[i].dev.mac,device->mac,6))return -N_EADDRINUSE;
    unsigned saved=current;current=count++;
    init_interface(device);net_dhcp_start();current=saved;
    return 0;
}
int net_interface_find4(uint32_t addr) {
    if(!addr)return -1;
    for(unsigned i=0;i<count;i++)if(states[i].cfg.address==addr)return (int)i;
    return -1;
}
int net_interface_find6(const struct net6_addr *addr) {
    if(!addr)return -1;
    unsigned saved=current;
    for(unsigned i=0;i<count;i++) {
        current=i;
        if(net6_is_local(addr)){current=saved;return (int)i;}
    }
    current=saved;return -1;
}
static unsigned prefix_bits(uint32_t mask) {
    unsigned n=0;while(mask&UINT32_C(0x80000000)){n++;mask<<=1;}return n;
}
int net_route4(uint32_t dst) {
    if(!count)return -N_ENETUNREACH;
    if(net_is_loopback(dst))return 0;
    int best=-1,score=-1;
    for(unsigned i=0;i<count;i++) {
        struct core_state *s=&states[i];
        if(!s->physical_device || !s->link_up || !s->cfg.address)continue;
        int rank=(s->cfg.mask && (dst&s->cfg.mask)==(s->cfg.address&s->cfg.mask))?
            (int)prefix_bits(s->cfg.mask)+1:(s->cfg.gateway?0:-1);
        if(rank>score){best=(int)i;score=rank;}
    }
    return best<0?-N_ENETUNREACH:best;
}
int net_route6(const struct net6_addr *dst) {
    if(!dst || !count)return -N_ENETUNREACH;
    if(n6_loop(dst))return 0;
    unsigned saved=current;int best=-1,score=-1;
    for(unsigned i=0;i<count;i++) {
        current=i;if(!net_link_up())continue;
        struct net6_addr src;if(net6_source(dst,&src)<0)continue;
        struct net6_info info;if(net6_info_get(&info)<0)continue;
        int rank=-1;
        for(unsigned j=0;j<NET6_ADDR_SLOTS;j++) {
            struct net6_address_info *a=&info.addresses[j];
            if(a->state!=NET6_PREFERRED && a->state!=NET6_DEPRECATED)continue;
            unsigned bits=0;
            while(bits<a->prefix && !((dst->bytes[bits/8]^a->address.bytes[bits/8]) & (0x80U>>(bits%8))))bits++;
            if(bits==a->prefix && (int)bits+1>rank)rank=(int)bits+1;
        }
        if(n6_link(dst) || n6_multicast(dst))rank=1;
        if(rank<0 && info.router_until>net_ticks)rank=0;
        if(rank>score){best=(int)i;score=rank;}
    }
    current=saved;return best<0?-N_ENETUNREACH:best;
}
static int loopback_no_transmit(void *context,const uint8_t *frame,size_t length) {
    (void)context;(void)frame;(void)length;return -N_ENETDOWN;
}
void net_init_loopback(uint64_t ticks) {
    const struct net_device dev={.mac={2,0,0,0,0,1},.transmit=loopback_no_transmit};
    (void)net_init(&dev,ticks);
    S.physical_device=false;S.link_up=false;n_ip6_reset();
}
static bool unicast_address(uint32_t ip) {
    return ip && ip!=NET_BROADCAST && !net_is_loopback(ip) && (ip>>28)<14 && (ip>>24)!=0;
}
int net_config_static(const struct net_config *config) {
    if(!config || !config->mask || !unicast_address(config->address))return -N_EINVAL;
    if(!net_has_device())return -N_ENETDOWN;
    uint32_t inverse=~config->mask;
    if(inverse & (inverse+1U))return -N_EINVAL;
    if(inverse>1U && ((config->address&inverse)==0 || (config->address&inverse)==inverse))
        return -N_EINVAL;
    if(config->gateway && (!unicast_address(config->gateway) ||
       config->gateway==config->address ||
       (config->gateway&config->mask)!=(config->address&config->mask) ||
       (inverse>1U && ((config->gateway&inverse)==0 || (config->gateway&inverse)==inverse))))
        return -N_EINVAL;
    if(config->dns && !unicast_address(config->dns) && !net_is_loopback(config->dns))
        return -N_EINVAL;
    net_dhcp_stop();net_config_set(config);return 0;
}
void net_config_set(const struct net_config *config) {
    if(!config)return;
    if(S.cfg.address!=config->address || S.cfg.mask!=config->mask ||
       S.cfg.gateway!=config->gateway || S.cfg.dns!=config->dns)
        n_dns_cache_flush();
    if(S.cfg.address!=config->address || S.cfg.mask!=config->mask || S.cfg.gateway!=config->gateway) {
        n_zero(S.arp,sizeof S.arp);n_zero(S.pending,sizeof S.pending);
    }
    S.cfg=*config;
}
struct net_config net_config_get(void) { return S.cfg; }

int n_frame_send(const uint8_t dst[6],uint16_t type,const void *data,size_t length) {
    if(!S.initialized)return -N_ENETDOWN;
    if(length>NET_MTU)return -N_EMSGSIZE;
    uint8_t frame[NET_FRAME_MAX];
    n_copy(frame,dst,6);n_copy(frame+6,S.dev.mac,6);n_put16(frame+12,type);
    if(length)n_copy(frame+14,data,length);
    size_t total=length+14;
    if(total<60) { n_zero(frame+total,60-total);total=60; }
    if(n_equal(dst,S.dev.mac,6)) {
        if(S.local_count==LOCAL_QUEUE)return -N_EAGAIN;
        unsigned i=(S.local_head+S.local_count)%LOCAL_QUEUE;
        n_copy(S.local_queue[i].bytes,frame,total);S.local_queue[i].length=total;S.local_count++;
        S.counters.tx_frames++;S.counters.tx_bytes+=total;
        return 0;
    }
    if(!net_link_up())return -N_ENETDOWN;
    int rc=S.dev.transmit(S.dev.context,frame,total);
    if(rc>=0) { S.counters.tx_frames++;S.counters.tx_bytes+=total; }
    return rc<0?rc:0;
}
static void arp_packet(uint16_t op,const uint8_t dest[6],uint32_t target) {
    uint8_t p[28];n_zero(p,sizeof p);
    n_put16(p,1);n_put16(p+2,0x0800);p[4]=6;p[5]=4;n_put16(p+6,op);
    n_copy(p+8,S.dev.mac,6);n_put32(p+14,S.cfg.address);
    if(op==2)n_copy(p+18,dest,6);
    n_put32(p+24,target);
    (void)n_frame_send(dest,0x0806,p,sizeof p);
}
static struct arp_entry *arp_find(uint32_t ip) {
    for(unsigned i=0;i<ARP_COUNT;i++)if(S.arp[i].used && S.arp[i].ip==ip)return &S.arp[i];
    return NULL;
}
static struct arp_entry *arp_slot(uint32_t ip) {
    struct arp_entry *entry=arp_find(ip);
    if(entry)return entry;
    unsigned oldest=0;
    for(unsigned i=0;i<ARP_COUNT;i++) {
        if(!S.arp[i].used) { oldest=i;break; }
        if(net_ticks-S.arp[i].updated>net_ticks-S.arp[oldest].updated)oldest=i;
    }
    entry=&S.arp[oldest];n_zero(entry,sizeof *entry);
    entry->used=true;entry->ip=ip;entry->updated=net_ticks;return entry;
}
bool n_mac_unicast(const uint8_t *mac) {
    if(mac[0]&1U)return false;
    for(unsigned i=0;i<6;i++)if(mac[i])return true;
    return false;
}
static void arp_input(const uint8_t *p,size_t n,const uint8_t srcmac[6]) {
    if(n<28 || n_get16(p)!=1 || n_get16(p+2)!=0x0800 || p[4]!=6 || p[5]!=4)return;
    unsigned op=n_get16(p+6);
    uint32_t src=n_get32(p+14),target=n_get32(p+24);
    if((op!=1 && op!=2) || !n_mac_unicast(p+8) || !n_equal(srcmac,p+8,6))return;
    if(!S.cfg.address || target!=S.cfg.address)return;
    if(src && src!=NET_BROADCAST && (src>>28)!=0xe) {
        struct arp_entry *entry=arp_slot(src);
        n_copy(entry->mac,p+8,6);entry->resolved=true;entry->updated=net_ticks;
    }
    if(op==1)arp_packet(2,p+8,src);
}
static bool is_broadcast(uint32_t dst) {
    return dst==NET_BROADCAST || (S.cfg.address && S.cfg.mask &&
           ~S.cfg.mask>1U && dst==(S.cfg.address|~S.cfg.mask));
}
static int next_hop(uint32_t dst,uint8_t mac[6]) {
    if(net_is_loopback(dst)) { n_copy(mac,S.dev.mac,6);return 0; }
    if(is_broadcast(dst)) { n_copy(mac,broadcast_mac,6);return 0; }
    if(!S.cfg.address)return -N_ENETUNREACH;
    if(dst==S.cfg.address) { n_copy(mac,S.dev.mac,6);return 0; }
    if(!dst || (dst>>28)>=0xe)return -N_ENETUNREACH;
    uint32_t hop=dst;
    if((dst&S.cfg.mask)!=(S.cfg.address&S.cfg.mask)) {
        hop=S.cfg.gateway;
        if(!hop)return -N_ENETUNREACH;
    }
    struct arp_entry *entry=arp_find(hop);
    if(entry && entry->resolved && net_ticks-entry->updated<ARP_LIFETIME) {
        n_copy(mac,entry->mac,6);return 0;
    }
    if(!entry || entry->resolved) {
        entry=arp_slot(hop);entry->resolved=false;entry->asked=0;entry->updated=net_ticks;
    }
    /* Use updated==asked as a first-request marker even at tick zero. */
    if(entry->asked==0 || net_ticks-entry->asked>=NET_HZ) {
        arp_packet(1,broadcast_mac,hop);
        entry->asked=net_ticks?net_ticks:UINT64_MAX;
    }
    return -N_EAGAIN;
}
static int ip_emit_part(const uint8_t mac[6],uint32_t src,uint8_t proto,uint32_t dst,
                        const void *payload,size_t length,uint16_t ident,size_t offset,bool more,bool split) {
    uint8_t ip[NET_MTU];
    n_zero(ip,20);ip[0]=0x45;n_put16(ip+2,(uint16_t)(20+length));
    n_put16(ip+4,ident);
    n_put16(ip+6,split?(uint16_t)((offset/8U)|(more?0x2000U:0)):0x4000U);
    ip[8]=64;ip[9]=proto;n_put32(ip+12,src);n_put32(ip+16,dst);
    n_put16(ip+10,n_checksum(ip,20));
    if(length)n_copy(ip+20,payload,length);
    return n_frame_send(mac,0x0800,ip,20+length);
}
static int ip_emit(const uint8_t mac[6],uint32_t src,uint8_t proto,uint32_t dst,const void *payload,size_t length) {
    return ip_emit_part(mac,src,proto,dst,payload,length,++S.next_ident,0,false,false);
}
int n_ip_send(uint8_t proto,uint32_t dst,const void *payload,size_t length) {
    return n_ip_send_from(n_source_address(dst),proto,dst,payload,length);
}
int n_ip_send_from(uint32_t src,uint8_t proto,uint32_t dst,const void *payload,size_t length) {
    if(!S.initialized)return -N_ENETDOWN;
    if(net_is_loopback(dst)) {
        if(!net_is_loopback(src))return -N_EADDRNOTAVAIL;
    } else if(src!=S.cfg.address) return -N_EADDRNOTAVAIL;
    if(length>IP_PAYLOAD_MAX || (length>NET_MTU-20 && proto!=17) ||
       (length && !payload))return -N_EMSGSIZE;
    uint8_t mac[6];
    int rc=next_hop(dst,mac);
    if(rc<0 && rc!=-N_EAGAIN)return rc;
    if(rc==0 && length<=NET_MTU-20)rc=ip_emit(mac,src,proto,dst,payload,length);
    else if(rc==0)rc=-N_EAGAIN; /* Queue fragmented datagrams as a unit. */
    if(rc!=-N_EAGAIN)return rc;
    /* Keep a bounded queue while ARP or the device is busy. Retransmitted
     * TCP segments already queued here need no second copy. */
    if(proto==6)for(unsigned i=0;i<PENDING_IP;i++)
        if(S.pending[i].used && S.pending[i].source==src &&
           S.pending[i].destination==dst && S.pending[i].proto==proto &&
           S.pending[i].length==length && n_equal(S.pending[i].bytes,payload,length))return 0;
    for(unsigned i=0;i<PENDING_IP;i++)if(!S.pending[i].used) {
        S.pending[i].used=true;S.pending[i].proto=proto;S.pending[i].source=src;
        S.pending[i].destination=dst;S.pending[i].length=length;S.pending[i].queued=net_ticks;
        S.pending[i].offset=0;S.pending[i].ident=++S.next_ident;
        if(length)n_copy(S.pending[i].bytes,payload,length);
        return 0;
    }
    return -N_EAGAIN;
}
static void flush_pending(void) {
    for(unsigned i=0;i<PENDING_IP;i++) {
        if(!S.pending[i].used)continue;
        if((!net_is_loopback(S.pending[i].source) && S.pending[i].source!=S.cfg.address) ||
           net_ticks-S.pending[i].queued>=5U*NET_HZ) {
            if(net_ticks-S.pending[i].queued>=5U*NET_HZ)S.counters.arp_timeouts++;
            S.pending[i].used=false;continue;
        }
        uint8_t mac[6];int rc=next_hop(S.pending[i].destination,mac);
        if(rc==0 && S.pending[i].length>NET_MTU-20) {
            /* Preserve the offset across device backpressure and polls. */
            for(unsigned budget=0;budget<4 && S.pending[i].offset<S.pending[i].length;budget++) {
                size_t left=S.pending[i].length-S.pending[i].offset;
                size_t n=left>NET_MTU-20?(NET_MTU-20U)&~7U:left;
                bool more=n<left;
                rc=ip_emit_part(mac,S.pending[i].source,S.pending[i].proto,S.pending[i].destination,
                    S.pending[i].bytes+S.pending[i].offset,n,S.pending[i].ident,S.pending[i].offset,more,true);
                if(rc<0)break;
                S.pending[i].offset+=n;
            }
            if(S.pending[i].offset==S.pending[i].length)S.pending[i].used=false;
            else if(rc<0 && rc!=-N_EAGAIN)S.pending[i].used=false;
            continue;
        }
        if(rc==0)rc=ip_emit(mac,S.pending[i].source,S.pending[i].proto,S.pending[i].destination,
                            S.pending[i].bytes,S.pending[i].length);
        if(rc!=-N_EAGAIN)S.pending[i].used=false;
    }
}
static void ip_dispatch(uint32_t src,uint32_t dst,uint8_t proto,uint8_t ttl,
                        const uint8_t *header,size_t h,const uint8_t *body,size_t len,bool local) {
    bool broadcast=is_broadcast(dst);
    if(proto==17) {
        if(!n_udp_input(src,dst,body,len) && !broadcast && src && src!=NET_BROADCAST &&
           (src>>28)<14)n_icmp_port_unreachable(src,header,h,body,len);
    } else if(proto==6 && !broadcast && (S.cfg.address || (local && net_is_loopback(dst))))
        n_tcp_input(src,dst,body,len);
    else if(proto==1 && !broadcast)n_echo_input(src,dst,ttl,body,len);
}
static void reassemble(const uint8_t *ip,size_t h,const uint8_t *body,size_t len,
                       uint16_t flags,uint32_t src,uint32_t dst,bool local) {
    size_t offset=(size_t)(flags&0x1fffU)*8U;
    bool more=(flags&0x2000U)!=0;
    if(h!=20 || ip[9]!=17 || !len || (more && len%8U) ||
       offset>IP_PAYLOAD_MAX || len>IP_PAYLOAD_MAX-offset) {
        S.counters.invalid_ip++;return;
    }
    uint16_t id=n_get16(ip+4);
    struct reassembly *r=NULL,*free_slot=NULL;
    for(unsigned i=0;i<REASSEMBLIES;i++) {
        struct reassembly *f=&S.fragments[i];
        if(f->used && net_ticks-f->started>=REASSEMBLY_LIFE)f->used=false;
        if(!f->used) { if(!free_slot)free_slot=f;continue; }
        if(f->src==src && f->dst==dst && f->proto==ip[9] && f->ident==id) {r=f;break;}
    }
    if(!r) {
        if(!free_slot)return;
        r=free_slot;
        n_zero(r,offsetof(struct reassembly,data));
        r->used=true;r->src=src;r->dst=dst;r->proto=ip[9];r->ident=id;r->started=net_ticks;
    }
    size_t end=offset+len;
    if((r->last && (end>r->total || (!more && end!=r->total))) ||
       (!more && r->highest>end))goto invalid;
    size_t first=offset/8,last=(end-1)/8;
    for(size_t i=first;i<=last;i++)if(r->bits[i/8]&(1U<<(i%8)))goto invalid;
    for(size_t i=first;i<=last;i++)r->bits[i/8]|=(uint8_t)(1U<<(i%8));
    n_copy(r->data+offset,body,len);r->received+=len;
    if(end>r->highest)r->highest=end;
    if(!offset) { r->first=true;n_copy(r->header,ip,20); }
    if(!more) {r->last=true;r->total=end;}
    if(r->first && r->last && r->received==r->total) {
        n_put16(r->header+2,(uint16_t)(20+r->total));n_put16(r->header+6,0);
        r->header[10]=r->header[11]=0;n_put16(r->header+10,n_checksum(r->header,20));
        ip_dispatch(src,dst,r->proto,r->header[8],r->header,20,r->data,r->total,local);
        r->used=false;
    }
    return;
invalid:
    r->used=false;S.counters.invalid_ip++;
}
static void ip_input(const uint8_t *p,size_t n,bool local) {
    if(n<20 || (p[0]>>4)!=4) { S.counters.invalid_ip++;return; }
    size_t h=(p[0]&15U)*4U,total=n_get16(p+2);
    uint16_t flags=n_get16(p+6);
    if(h<20 || h>n || total<h || total>n || !p[8] || n_checksum(p,h) ||
       (flags&0x8000U) || ((flags&0x4000U) && (flags&0x3fffU))) {
        S.counters.invalid_ip++;return;
    }
    uint32_t src=n_get32(p+12),dst=n_get32(p+16);
    if(!local && (net_is_loopback(src) || net_is_loopback(dst))) {
        S.counters.invalid_ip++;return;
    }
    bool broadcast=is_broadcast(dst);
    if(dst!=S.cfg.address && !broadcast && !(local && net_is_loopback(dst))) {
        /* DHCP may unicast an OFFER to the proposed address. */
        if(S.cfg.address || p[9]!=17 || (flags&0x3fffU) || total-h<8 ||
           n_get16(p+h+2)!=68)return;
    }
    if(!dst && !broadcast)return;
    const uint8_t *body=p+h;size_t len=total-h;
    if(flags&0x3fffU)reassemble(p,h,body,len,flags,src,dst,local);
    else ip_dispatch(src,dst,p[9],p[8],p,h,body,len,local);
}
static void receive_frame(const void *frame,size_t length,bool local) {
    if(!S.initialized || !frame || length<14 || length>NET_FRAME_MAX)return;
    const uint8_t *p=frame;
    uint16_t type=n_get16(p+12);
    if(!local && !net_link_up())return;
    if(!n_equal(p,S.dev.mac,6) && !n_equal(p,broadcast_mac,6) &&
       !(type==0x86dd && n_ip6_mac_accept(p)))return;
    S.counters.rx_frames++;S.counters.rx_bytes+=length;
    if(type==0x0806)arp_input(p+14,length-14,p+6);
    else if(type==0x0800)ip_input(p+14,length-14,local);
    else if(type==0x86dd)n_ip6_input(p+14,length-14,local);
}
void net_receive(const void *frame,size_t length) { receive_frame(frame,length,false); }
static void poll_interface(uint64_t ticks) {
    if(!S.initialized)return;
    net_ticks=ticks;
    for(unsigned i=0;i<REASSEMBLIES;i++)
        if(S.fragments[i].used && net_ticks-S.fragments[i].started>=REASSEMBLY_LIFE)S.fragments[i].used=false;
    if(net_link_up() && S.dev.poll)S.dev.poll(S.dev.context);
    n_ip6_tick();
    flush_pending();
    /* Bound work even if a local reply generates another frame. */
    for(unsigned n=0;n<LOCAL_QUEUE && S.local_count;n++) {
        unsigned i=S.local_head;
        /* Copy before releasing the slot, since receive may enqueue. */
        uint8_t frame[NET_FRAME_MAX];size_t length=S.local_queue[i].length;
        n_copy(frame,S.local_queue[i].bytes,length);
        S.local_head=(i+1)%LOCAL_QUEUE;S.local_count--;
        receive_frame(frame,length,true);
    }
    n_dhcp_tick();n_dns_tick();n_tcp_tick();
}

void net_poll(uint64_t ticks) {
    unsigned saved=current;
    for(unsigned i=0;i<count;i++){current=i;poll_interface(ticks);}
    current=saved;
}
