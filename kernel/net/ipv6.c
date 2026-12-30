#include "internal.h"

/* Host IPv6 over Ethernet. All state is serialized with the network poller. */
#define N6_PENDING 8U
#define N6_PACKET (NET_MTU-40U)
#define N6_REACH (30U*NET_HZ)
#define N6_RETRY NET_HZ
#define N6_DELAY (5U*NET_HZ)
#define N6_MAX_PROBES 3U
#define N6_ECHO 8U
static const struct net6_addr zero6={{0}}, loop6={{0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,1}};
static const struct net6_addr all_nodes={{0xff,2,0,0,0,0,0,0,0,0,0,0,0,0,0,1}};
static const struct net6_addr all_routers={{0xff,2,0,0,0,0,0,0,0,0,0,0,0,0,0,2}};
struct neighbor {
    struct net6_neighbor_info info;
    uint64_t changed;
    unsigned probes;
    bool router;
};
static struct net6_info info;
static struct neighbor neighbors[NET6_NEIGH_SLOTS];
static struct {
    bool used;
    struct net6_addr src,dst;
    uint8_t proto;
    uint16_t len;
    uint64_t queued;
    uint8_t data[N6_PACKET];
} pending6[N6_PENDING];
static uint64_t dad_due[NET6_ADDR_SLOTS],rs_due;
static unsigned rs_count;
static struct { bool used,done; struct net6_addr dst; uint32_t cookie,hop; int error; uint64_t start,elapsed; unsigned timeout; } echo6[N6_ECHO];
static uint32_t echo_serial;
static uint64_t prefix_until,last_error6;
static bool sent_error6;

static uint64_t deadline(uint32_t seconds) {
    if(seconds==UINT32_MAX)return UINT64_MAX;
    uint64_t ticks=(uint64_t)seconds*NET_HZ;
    return UINT64_MAX-net_ticks<ticks?UINT64_MAX:net_ticks+ticks;
}
static bool prefix_match(const struct net6_addr *a,const struct net6_addr *b,unsigned bits) {
    if(bits>128)return false;
    unsigned bytes=bits/8,tail=bits%8;
    return n_equal(a->bytes,b->bytes,bytes) && (!tail ||
        !((a->bytes[bytes]^b->bytes[bytes]) & (0xffU<<(8-tail))));
}
static struct net6_addr solicited(const struct net6_addr *a) {
    struct net6_addr r={{0xff,2,0,0,0,0,0,0,0,0,0,1,0xff,0,0,0}};
    n_copy(r.bytes+13,a->bytes+13,3);return r;
}
static struct net6_addr make_address(const struct net6_addr *prefix) {
    struct net6_addr a=*prefix;
    a.bytes[8]=net_dev.mac[0]^2U;a.bytes[9]=net_dev.mac[1];a.bytes[10]=net_dev.mac[2];
    a.bytes[11]=0xff;a.bytes[12]=0xfe;
    a.bytes[13]=net_dev.mac[3];a.bytes[14]=net_dev.mac[4];a.bytes[15]=net_dev.mac[5];
    return a;
}
static int address_index(const struct net6_addr *a) {
    for(unsigned i=0;i<NET6_ADDR_SLOTS;i++)
        if(info.addresses[i].state && n6_equal(a,&info.addresses[i].address))return (int)i;
    return -1;
}
bool net6_is_local(const struct net6_addr *a) {
    if(!a)return false;
    if(n6_loop(a))return net_ready();
    int i=address_index(a);
    return i>=0 && (info.addresses[i].state==NET6_PREFERRED || info.addresses[i].state==NET6_DEPRECATED);
}
static int add_address(const struct net6_addr *a,unsigned prefix,uint64_t valid,uint64_t preferred) {
    int i=address_index(a);
    if(i>=0) {
        info.addresses[i].valid_until=valid;info.addresses[i].preferred_until=preferred;
        return 0;
    }
    for(unsigned j=0;j<NET6_ADDR_SLOTS;j++)if(!info.addresses[j].state) {
        info.addresses[j]=(struct net6_address_info){.address=*a,.prefix=(uint8_t)prefix,
            .state=NET6_TENTATIVE,.valid_until=valid,.preferred_until=preferred};
        dad_due[j]=0;return 0;
    }
    return -N_ENOBUFS;
}
void n_ip6_reset(void) {
    n_zero(&info,sizeof info);n_zero(neighbors,sizeof neighbors);n_zero(pending6,sizeof pending6);
    n_zero(dad_due,sizeof dad_due);n_zero(echo6,sizeof echo6);
    info.flags=net_has_device()?NET_LINK_PRESENT:0;
    if(net_link_up())info.flags|=NET_LINK_UP;
    info.mtu=NET_MTU;n_copy(info.mac,net_dev.mac,6);
    rs_count=0;rs_due=net_ticks;echo_serial=0;prefix_until=last_error6=0;sent_error6=false;
    if(net_link_up()) {
        struct net6_addr ll={{0xfe,0x80}};
        ll=make_address(&ll);
        (void)add_address(&ll,64,UINT64_MAX,UINT64_MAX);
    }
}
int net6_info_get(struct net6_info *out) {
    if(!out)return -N_EINVAL;
    *out=info;
    for(unsigned i=0;i<NET6_NEIGH_SLOTS;i++)out->neighbors[i]=neighbors[i].info;
    return 0;
}
int net6_address_add(const struct net6_addr *a,unsigned prefix) {
    if(!a || prefix>128 || n6_zero(a) || n6_loop(a) || n6_multicast(a))return -N_EINVAL;
    if(!net_link_up())return -N_ENETDOWN;
    return add_address(a,prefix,UINT64_MAX,UINT64_MAX);
}
int net6_address_del(const struct net6_addr *a) {
    if(!a)return -N_EINVAL;
    int i=address_index(a);
    if(i<0)return -N_ENOENT;
    n_zero(&info.addresses[i],sizeof info.addresses[i]);return 0;
}
int net6_source(const struct net6_addr *dst,struct net6_addr *src) {
    if(!dst || !src || n6_zero(dst))return -N_EINVAL;
    if(n6_loop(dst)){*src=loop6;return 0;}
    if(!net_link_up())return -N_ENETUNREACH;
    bool link=n6_link(dst) || (n6_multicast(dst) && (dst->bytes[1]&15U)<=2);
    int best=-1;unsigned score=0;
    for(unsigned i=0;i<NET6_ADDR_SLOTS;i++) {
        struct net6_address_info *a=&info.addresses[i];
        if(a->state!=NET6_PREFERRED && a->state!=NET6_DEPRECATED)continue;
        if(n6_link(&a->address)!=link)continue;
        unsigned common=0;
        while(common<128 && !((a->address.bytes[common/8]^dst->bytes[common/8]) & (0x80U>>(common%8))))common++;
        unsigned rank=1+common+(a->state==NET6_PREFERRED?256:0);
        if(rank>score){score=rank;best=(int)i;}
    }
    if(best<0)return -N_EADDRNOTAVAIL;
    *src=info.addresses[best].address;return 0;
}
bool n_ip6_accept(const struct net6_addr *dst) {
    if(net6_is_local(dst))return true;
    if(net_link_up() && n6_equal(dst,&all_nodes))return true;
    if(!n6_multicast(dst) || !net_link_up())return false;
    for(unsigned i=0;i<NET6_ADDR_SLOTS;i++)if(info.addresses[i].state) {
        struct net6_addr group=solicited(&info.addresses[i].address);
        if(n6_equal(dst,&group))return true;
    }
    return false;
}
bool n_ip6_mac_accept(const uint8_t *mac) {
    if(mac[0]!=0x33 || mac[1]!=0x33 || !net_link_up())return false;
    if(mac[2]==0 && mac[3]==0 && mac[4]==0 && mac[5]==1)return true;
    if(mac[2]!=0xff)return false;
    for(unsigned i=0;i<NET6_ADDR_SLOTS;i++)if(info.addresses[i].state &&
       n_equal(mac+3,info.addresses[i].address.bytes+13,3))return true;
    return false;
}
static uint32_t sum_add(uint32_t sum,const uint8_t *p,size_t n) {
    while(n>=2){sum+=n_get16(p);p+=2;n-=2;}
    if(n)sum+=(uint32_t)*p<<8;
    return sum;
}
uint16_t n_transport6_sum(const struct net6_addr *src,const struct net6_addr *dst,
                         uint8_t proto,const void *data,size_t n) {
    uint32_t sum=sum_add(0,src->bytes,16);
    sum=sum_add(sum,dst->bytes,16)+(uint32_t)(n>>16)+(uint32_t)(n&65535U)+proto;
    sum=sum_add(sum,data,n);
    while(sum>>16)sum=(sum&65535U)+(sum>>16);
    return (uint16_t)~sum;
}
static int emit6(const struct net6_addr *src,uint8_t proto,const struct net6_addr *dst,
                 const uint8_t mac[6],const void *data,size_t len,uint8_t hop) {
    if(len>N6_PACKET)return -N_EMSGSIZE;
    uint8_t packet[NET_MTU];n_zero(packet,40);
    packet[0]=0x60;n_put16(packet+4,(uint16_t)len);packet[6]=proto;packet[7]=hop;
    n_copy(packet+8,src->bytes,16);n_copy(packet+24,dst->bytes,16);
    if(len)n_copy(packet+40,data,len);
    return n_frame_send(mac,0x86dd,packet,40+len);
}
static struct neighbor *neighbor_find(const struct net6_addr *a) {
    for(unsigned i=0;i<NET6_NEIGH_SLOTS;i++)if(neighbors[i].info.state &&
        n6_equal(&neighbors[i].info.address,a))return &neighbors[i];
    return NULL;
}
static struct neighbor *neighbor_slot(const struct net6_addr *a) {
    struct neighbor *n=neighbor_find(a);
    if(n)return n;
    unsigned oldest=0;
    for(unsigned i=0;i<NET6_NEIGH_SLOTS;i++) {
        if(!neighbors[i].info.state){oldest=i;break;}
        if(neighbors[i].changed<neighbors[oldest].changed)oldest=i;
    }
    n=&neighbors[oldest];n_zero(n,sizeof *n);n->info.address=*a;
    n->info.state=NET6_INCOMPLETE;n->changed=net_ticks;return n;
}
static void learn(const struct net6_addr *a,const uint8_t mac[6],unsigned state,bool router) {
    if(n6_zero(a) || n6_multicast(a) || !n_mac_unicast(mac))return;
    struct neighbor *n=neighbor_slot(a);
    n_copy(n->info.mac,mac,6);n->info.state=(uint8_t)state;n->changed=net_ticks;
    n->probes=0;n->router=router;
}
static int icmp_send(const struct net6_addr *src,const struct net6_addr *dst,
                     const uint8_t mac[6],uint8_t *p,size_t len,uint8_t hop) {
    p[2]=p[3]=0;n_put16(p+2,n_transport6_sum(src,dst,58,p,len));
    return emit6(src,58,dst,mac,p,len,hop);
}
static void solicitation(const struct net6_addr *target,bool dad,bool unicast,const uint8_t *known) {
    struct net6_addr src=zero6,dst=unicast?*target:solicited(target);
    uint8_t mac[6]={0x33,0x33,0,0,0,0};
    if(unicast && known)n_copy(mac,known,6);
    else n_copy(mac+2,dst.bytes+12,4);
    if(!dad && net6_source(target,&src)<0)return;
    uint8_t p[32];n_zero(p,sizeof p);p[0]=135;n_copy(p+8,target->bytes,16);
    if(!dad){p[24]=1;p[25]=1;n_copy(p+26,net_dev.mac,6);}
    (void)icmp_send(&src,&dst,mac,p,dad?24:32,255);
}
static int next6(const struct net6_addr *dst,uint8_t mac[6]) {
    if(net6_is_local(dst)){n_copy(mac,net_dev.mac,6);return 0;}
    if(!net_link_up())return -N_ENETUNREACH;
    if(n6_multicast(dst)){mac[0]=mac[1]=0x33;n_copy(mac+2,dst->bytes+12,4);return 0;}
    struct net6_addr hop=*dst;
    bool onlink=n6_link(dst) || (info.prefix_length && prefix_match(dst,&info.prefix,info.prefix_length));
    for(unsigned i=0;i<NET6_ADDR_SLOTS && !onlink;i++)
        if(info.addresses[i].state && prefix_match(dst,&info.addresses[i].address,info.addresses[i].prefix))
            onlink=true;
    if(!onlink) {
        if(n6_zero(&info.router) || net_ticks>=info.router_until)return -N_ENETUNREACH;
        hop=info.router;
    }
    struct neighbor *n=neighbor_slot(&hop);
    if(n->info.state!=NET6_INCOMPLETE) {
        n_copy(mac,n->info.mac,6);
        if(n->info.state==NET6_STALE){n->info.state=NET6_DELAY;n->changed=net_ticks;}
        return 0;
    }
    if(!n->probes) {
        solicitation(&hop,false,false,NULL);n->probes=1;n->changed=net_ticks;
    }
    return -N_EAGAIN;
}
int n_ip6_send(const struct net6_addr *src,uint8_t proto,const struct net6_addr *dst,
               const void *data,size_t len) {
    if(!src || !dst || n6_zero(dst) || !net6_is_local(src))return -N_EADDRNOTAVAIL;
    if(len>N6_PACKET || (len && !data))return -N_EMSGSIZE;
    uint8_t mac[6];int rc=next6(dst,mac);
    if(!rc)rc=emit6(src,proto,dst,mac,data,len,64);
    if(rc!=-N_EAGAIN)return rc;
    /* TCP retransmits must not multiply packets waiting for resolution. */
    for(unsigned i=0;i<N6_PENDING;i++)if(pending6[i].used && pending6[i].proto==proto &&
       pending6[i].len==len && n6_equal(src,&pending6[i].src) && n6_equal(dst,&pending6[i].dst) &&
       n_equal(data,pending6[i].data,len))return 0;
    for(unsigned i=0;i<N6_PENDING;i++)if(!pending6[i].used) {
        pending6[i].used=true;pending6[i].src=*src;pending6[i].dst=*dst;
        pending6[i].proto=proto;pending6[i].len=(uint16_t)len;pending6[i].queued=net_ticks;
        if(len)n_copy(pending6[i].data,data,len);
        return 0;
    }
    return -N_EAGAIN;
}
/* Validate the complete option list before using any option. */
static bool options_ok(const uint8_t *p,size_t len) {
    for(size_t i=0;i<len;) {
        if(len-i<2 || !p[i+1] || (size_t)p[i+1]*8>len-i)return false;
        i+=(size_t)p[i+1]*8;
    }
    return true;
}
static const uint8_t *option(const uint8_t *p,size_t len,uint8_t type) {
    for(size_t i=0;i<len;i+=(size_t)p[i+1]*8)if(p[i]==type)return p+i;
    return NULL;
}
static void advertise(const struct net6_addr *target,const struct net6_addr *dst,
                      const uint8_t mac[6],bool solicited_flag) {
    uint8_t p[32];n_zero(p,sizeof p);p[0]=136;p[4]=solicited_flag?0x60:0x20;
    n_copy(p+8,target->bytes,16);p[24]=2;p[25]=1;n_copy(p+26,net_dev.mac,6);
    (void)icmp_send(target,dst,mac,p,sizeof p,255);
}
static void router_advert(const struct net6_addr *src,const uint8_t *p,size_t n) {
    const uint8_t *opts=p+16;size_t len=n-16;
    uint16_t life=n_get16(p+6);
    if(life){info.router=*src;info.router_until=deadline(life);}
    else if(n6_equal(&info.router,src)){info.router=zero6;info.router_until=0;}
    const uint8_t *ll=option(opts,len,1);
    if(ll && ll[1]==1)learn(src,ll+2,NET6_STALE,true);
    for(size_t i=0;i<len;i+=(size_t)opts[i+1]*8) {
        const uint8_t *o=opts+i;
        if(o[0]==5 && o[1]==1) {
            uint32_t mtu=n_get32(o+4);
            if(mtu>=1280 && mtu<=NET_MTU)info.mtu=mtu;
        }
        if(o[0]!=3 || o[1]!=4 || o[2]>128)continue;
        struct net6_addr prefix;n_copy(prefix.bytes,o+16,16);
        uint32_t valid=n_get32(o+4),pref=n_get32(o+8);
        if(n6_multicast(&prefix) || n6_link(&prefix) || pref>valid)continue;
        if((o[3]&0x80) && o[2] && valid) {
            info.prefix=prefix;info.prefix_length=o[2];prefix_until=deadline(valid);
            /* The address lifetime is tracked separately for SLAAC. */
        } else if((o[3]&0x80) && !valid && info.prefix_length==o[2] &&
                  prefix_match(&prefix,&info.prefix,o[2])){info.prefix_length=0;prefix_until=0;}
        if(!(o[3]&0x40) || o[2]!=64)continue;
        struct net6_addr a=make_address(&prefix);
        int j=address_index(&a);
        if(!valid && j<0)continue;
        if(j>=0) {
            /* RFC 4862 two-hour rule for unauthenticated advertisements. */
            uint64_t remaining=info.addresses[j].valid_until>net_ticks?
                               info.addresses[j].valid_until-net_ticks:0;
            uint64_t v=deadline(valid);
            if(valid<=7200 && v<info.addresses[j].valid_until && remaining>7200U*NET_HZ)
                v=deadline(7200);
            else if(valid<=7200 && remaining<=7200U*NET_HZ)v=info.addresses[j].valid_until;
            info.addresses[j].valid_until=v;info.addresses[j].preferred_until=deadline(pref);
            if(info.addresses[j].state==NET6_DEPRECATED && pref)info.addresses[j].state=NET6_PREFERRED;
        } else (void)add_address(&a,64,deadline(valid),deadline(pref));
    }
}
static void icmp6_input(const struct net6_addr *src,const struct net6_addr *dst,
                        uint8_t hop,const uint8_t *p,size_t n) {
    if(n<8 || n_transport6_sum(src,dst,58,p,n))return;
    if(p[0]==128 && !p[1] && !n6_zero(src) && !n6_multicast(src) && net6_is_local(dst)) {
        uint8_t reply[N6_PACKET];if(n>sizeof reply)return;
        n_copy(reply,p,n);reply[0]=129;reply[2]=reply[3]=0;
        n_put16(reply+2,n_transport6_sum(dst,src,58,reply,n));
        (void)n_ip6_send(dst,58,src,reply,n);return;
    }
    if(p[0]==129 && !p[1] && n==16) {
        uint32_t cookie=n_get32(p+8);
        if(n_get32(p+12)!=0x4b364543U)return;
        for(unsigned i=0;i<N6_ECHO;i++)if(echo6[i].used && !echo6[i].done &&
            echo6[i].cookie==cookie && n6_equal(src,&echo6[i].dst) &&
            n_get16(p+4)==(uint16_t)(0x6b00U+i) && n_get16(p+6)==(uint16_t)cookie &&
            net_ticks-echo6[i].start<echo6[i].timeout) {
            echo6[i].done=true;echo6[i].hop=hop;echo6[i].elapsed=net_ticks-echo6[i].start;return;
        }
        return;
    }
    /* Errors may quote only the first eight transport bytes. Validate the
     * original source and match the connection before updating its state. */
    if((p[0]==1 || p[0]==2 || p[0]==3 || p[0]==4) && n>=56 && net6_is_local(dst)) {
        const uint8_t *ip=p+8;
        if((ip[0]>>4)!=6)return;
        struct net6_addr local,remote;
        n_copy(local.bytes,ip+8,16);n_copy(remote.bytes,ip+24,16);
        if(!n6_equal(&local,dst) || !net6_is_local(&local))return;
        const uint8_t *transport=ip+40;
        if(ip[6]==6 && p[0]==2)
            n_tcp6_mtu(&local,&remote,transport,n_get32(p+4),40U+n_get16(ip+4));
        else if(ip[6]==17 && p[0]==1 && p[1]<=4)
            n_udp6_error(&local,&remote,transport,p[1]==4?-N_ECONNREFUSED:
                         p[1]==0?-N_ENETUNREACH:-N_EHOSTUNREACH);
        else if(ip[6]==58 && transport[0]==128 && !transport[1]) {
            unsigned id=n_get16(transport+4);
            if(id>=0x6b00 && id<0x6b00+N6_ECHO) {
                unsigned i=id-0x6b00;
                if(echo6[i].used && n6_equal(&echo6[i].dst,&remote) &&
                   n_get16(transport+6)==(uint16_t)echo6[i].cookie) {
                    /* Complete with an error via an explicit status field below. */
                    echo6[i].error=p[0]==3?-N_ETIMEDOUT:p[0]==2?-N_EMSGSIZE:-N_EHOSTUNREACH;
                }
            }
        }
        return;
    }
    if(p[0]!=134 && p[0]!=135 && p[0]!=136)return;
    if(hop!=255 || p[1] || !net_link_up())return;
    if(p[0]==134) {
        if(n<16 || !n6_link(src) || !options_ok(p+16,n-16))return;
        router_advert(src,p,n);return;
    }
    if(n<24 || !options_ok(p+24,n-24))return;
    struct net6_addr target;n_copy(target.bytes,p+8,16);
    if(n6_multicast(&target) || n6_zero(&target))return;
    int i=address_index(&target);
    if(p[0]==135) {
        if(n6_zero(src)) {
            struct net6_addr group=solicited(&target);
            if(!n6_equal(dst,&group) || option(p+24,n-24,1))return;
        }
        if(i>=0 && info.addresses[i].state==NET6_TENTATIVE) {
            info.addresses[i].state=NET6_DUPLICATE;return;
        }
        const uint8_t *ll=option(p+24,n-24,1);
        if(ll && ll[1]==1 && !n6_zero(src))learn(src,ll+2,NET6_STALE,false);
        if(i<0 || !net6_is_local(&target))return;
        if(n6_zero(src)) {
            uint8_t mac[6]={0x33,0x33,0,0,0,1};advertise(&target,&all_nodes,mac,false);
        } else {
            struct net6_addr outsrc;
            (void)outsrc;
            /* For Ethernet the sender's link-layer option is required for multicast NS. */
            if(ll && ll[1]==1 && n_mac_unicast(ll+2))advertise(&target,src,ll+2,true);
            else {
                uint8_t mac[6];if(!next6(src,mac))advertise(&target,src,mac,true);
            }
        }
    } else {
        if(n6_zero(src) || ((p[4]&0x40) && n6_multicast(dst)))return;
        if(i>=0 && info.addresses[i].state==NET6_TENTATIVE) {
            info.addresses[i].state=NET6_DUPLICATE;return;
        }
        const uint8_t *ll=option(p+24,n-24,2);
        if(!ll || ll[1]!=1 || !n_mac_unicast(ll+2))return;
        struct neighbor *neighbor=neighbor_find(&target);
        if(!neighbor)return;
        bool same=n_equal(neighbor->info.mac,ll+2,6);
        if(neighbor->info.state!=NET6_INCOMPLETE && !same && !(p[4]&0x20)) {
            if(neighbor->info.state==NET6_REACHABLE)neighbor->info.state=NET6_STALE;
            return;
        }
        learn(&target,ll+2,(p[4]&0x40)?NET6_REACHABLE:NET6_STALE,(p[4]&0x80)!=0);
    }
}
void n_ip6_input(const uint8_t *p,size_t n,bool local) {
    if(n<40 || (p[0]>>4)!=6 || !p[7])return;
    size_t len=n_get16(p+4);if(len>n-40)return;
    struct net6_addr src,dst;n_copy(src.bytes,p+8,16);n_copy(dst.bytes,p+24,16);
    if((!local && (n6_loop(&src) || n6_loop(&dst))) || n6_multicast(&src) || !n_ip6_accept(&dst))return;
    uint8_t next=p[6];const uint8_t *body=p+40;
    /* Process hop-by-hop and destination options; reject fragments and routing
     * headers with remaining segments. Atomic fragments are safe to skip. */
    for(unsigned count=0;next==0 || next==60 || next==43 || next==44;count++) {
        if(count>=8 || len<8)return;
        size_t h=next==44?8:((size_t)body[1]+1)*8;
        if(h>len || (next==44 && (n_get16(body+2)&0xfff9U)) || (next==43 && body[3]))return;
        if(next==0 || next==60) {
            for(size_t i=2;i<h;) {
                uint8_t t=body[i];if(!t){i++;continue;}
                if(i+2>h || (size_t)body[i+1]+2>h-i || (t&0xc0))return;
                i+=2U+body[i+1];
            }
        }
        next=body[0];body+=h;len-=h;
    }
    if(next==58)icmp6_input(&src,&dst,p[7],body,len);
    else if(!n6_multicast(&dst) && !n6_zero(&src)) {
        if(next==6)n_tcp6_input(&src,&dst,body,len);
        else if(next==17 && !n_udp6_input(&src,&dst,body,len) &&
                net6_is_local(&dst) && (!sent_error6 || net_ticks-last_error6>=NET_HZ/10)) {
            /* Keep the ICMPv6 error within the IPv6 minimum link MTU. */
            uint8_t error[1232];size_t quoted=n<sizeof error-8?n:sizeof error-8;
            n_zero(error,8);error[0]=1;error[1]=4;n_copy(error+8,p,quoted);
            n_put16(error+2,n_transport6_sum(&dst,&src,58,error,quoted+8));
            if(!n_ip6_send(&dst,58,&src,error,quoted+8)) {
                sent_error6=true;last_error6=net_ticks;
            }
        }
    }
}
void n_ip6_tick(void) {
    if(!net_link_up())return;
    bool link_ready=false;
    for(unsigned i=0;i<NET6_ADDR_SLOTS;i++) {
        struct net6_address_info *a=&info.addresses[i];
        if(!a->state || a->state==NET6_DUPLICATE)continue;
        if(net_ticks>=a->valid_until) {n_zero(a,sizeof *a);continue;}
        if(a->state==NET6_TENTATIVE) {
            if(!dad_due[i]) {
                solicitation(&a->address,true,false,NULL);dad_due[i]=net_ticks+NET_HZ;
                if(!dad_due[i])dad_due[i]=1;
            } else if(net_ticks>=dad_due[i])a->state=NET6_PREFERRED;
        }
        if(a->state==NET6_PREFERRED && net_ticks>=a->preferred_until)a->state=NET6_DEPRECATED;
        if(n6_link(&a->address) && a->state==NET6_PREFERRED)link_ready=true;
    }
    if(link_ready && rs_count<3 && net_ticks>=rs_due) {
        struct net6_addr src;
        if(!net6_source(&all_routers,&src)) {
            uint8_t p[16],mac[6]={0x33,0x33,0,0,0,2};n_zero(p,sizeof p);
            p[0]=133;p[8]=1;p[9]=1;n_copy(p+10,net_dev.mac,6);
            (void)icmp_send(&src,&all_routers,mac,p,sizeof p,255);
        }
        rs_count++;rs_due=net_ticks+4U*NET_HZ;
    }
    if(prefix_until && net_ticks>=prefix_until){info.prefix_length=0;prefix_until=0;}
    if(info.router_until && net_ticks>=info.router_until){info.router=zero6;info.router_until=0;}
    for(unsigned i=0;i<NET6_NEIGH_SLOTS;i++) {
        struct neighbor *n=&neighbors[i];
        if(!n->info.state)continue;
        if(n->info.state==NET6_REACHABLE && net_ticks-n->changed>=N6_REACH)n->info.state=NET6_STALE;
        else if(n->info.state==NET6_DELAY && net_ticks-n->changed>=N6_DELAY) {
            n->info.state=NET6_PROBE;n->changed=net_ticks;n->probes=0;
        } else if((n->info.state==NET6_INCOMPLETE || n->info.state==NET6_PROBE) &&
                  net_ticks-n->changed>=N6_RETRY) {
            if(n->probes>=N6_MAX_PROBES){n_zero(n,sizeof *n);continue;}
            solicitation(&n->info.address,false,n->info.state==NET6_PROBE,n->info.mac);
            n->probes++;n->changed=net_ticks;
        }
    }
    for(unsigned i=0;i<N6_PENDING;i++)if(pending6[i].used) {
        if(net_ticks-pending6[i].queued>=5U*NET_HZ || !net6_is_local(&pending6[i].src)) {
            pending6[i].used=false;continue;
        }
        uint8_t mac[6];int rc=next6(&pending6[i].dst,mac);
        if(!rc)rc=emit6(&pending6[i].src,pending6[i].proto,&pending6[i].dst,mac,
                       pending6[i].data,pending6[i].len,64);
        if(rc!=-N_EAGAIN)pending6[i].used=false;
    }
}
int net6_echo_start(const struct net6_addr *dst,unsigned timeout) {
    if(!dst || !timeout || timeout>10U*NET_HZ || n6_multicast(dst) || n6_zero(dst))return -N_EINVAL;
    struct net6_addr src;int rc=net6_source(dst,&src);if(rc<0)return rc;
    unsigned i=0;while(i<N6_ECHO && echo6[i].used)i++;
    if(i==N6_ECHO)return -N_ENOBUFS;
    uint32_t cookie=++echo_serial;
    echo6[i].used=true;echo6[i].done=false;echo6[i].error=0;echo6[i].dst=*dst;echo6[i].cookie=cookie;
    echo6[i].start=net_ticks;echo6[i].timeout=timeout;
    uint8_t p[16];n_zero(p,sizeof p);p[0]=128;n_put16(p+4,(uint16_t)(0x6b00U+i));
    n_put16(p+6,(uint16_t)cookie);n_put32(p+8,cookie);n_put32(p+12,0x4b364543U);
    n_put16(p+2,n_transport6_sum(&src,dst,58,p,sizeof p));
    rc=n_ip6_send(&src,58,dst,p,sizeof p);
    if(rc<0){echo6[i].used=false;return rc;}return (int)i;
}
int net6_echo_result(int h,uint32_t *hop,uint64_t *elapsed) {
    if(h<0 || (unsigned)h>=N6_ECHO || !echo6[h].used)return -N_EBADF;
    if(!hop || !elapsed)return -N_EINVAL;
    if(echo6[h].error)return echo6[h].error;
    if(echo6[h].done){*hop=echo6[h].hop;*elapsed=echo6[h].elapsed;return 0;}
    return net_ticks-echo6[h].start>=echo6[h].timeout?-N_ETIMEDOUT:-N_EAGAIN;
}
void net6_echo_cancel(int h) {if(h>=0 && (unsigned)h<N6_ECHO)echo6[h].used=false;}
