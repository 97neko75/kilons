#include "internal.h"

/* Echo requests have a private per-request cookie in the data. The cookie
 * distinguishes late replies after an identifier is reused. No raw IP
 * socket or arbitrary ICMP transmission is exposed to user processes. */
#define ECHO_SLOTS 16U
#define ECHO_DATA 16U
struct echo_slot {
    bool used,done;
    uint16_t id,sequence;
    uint32_t destination,cookie,ttl;
    uint64_t started,elapsed;
    int error;
    unsigned timeout;
};
static struct echo_slot probes[ECHO_SLOTS];
static uint32_t serial;
static uint64_t last_error;
static bool sent_error;

void n_echo_reset(void) {
    n_zero(probes,sizeof probes);
    serial=0;last_error=0;sent_error=false;
}
static struct echo_slot *probe_at(int h) {
    return h>=0 && (unsigned)h<ECHO_SLOTS && probes[h].used?&probes[h]:NULL;
}
int net_echo_start(uint32_t address,unsigned timeout) {
    if(!net_ready())return -N_ENETDOWN;
    if(!address || address==NET_BROADCAST || (address>>28)>=14 ||
       (!net_is_loopback(address) && (address>>24)==0) ||
       !timeout || timeout>10U*NET_HZ)return -N_EINVAL;
    if(!net_is_loopback(address) && !net_cfg.address)return -N_ENETUNREACH;
    unsigned i=0;
    while(i<ECHO_SLOTS && probes[i].used)i++;
    if(i==ECHO_SLOTS)return -N_ENOBUFS;
    uint32_t cookie=++serial;
    struct echo_slot *s=&probes[i];
    *s=(struct echo_slot){.used=true,.id=(uint16_t)(0x4b00U+i),
        .sequence=(uint16_t)cookie,.destination=address,.cookie=cookie,
        .started=net_ticks,.timeout=timeout};
    uint8_t packet[8+ECHO_DATA];n_zero(packet,sizeof packet);
    packet[0]=8;n_put16(packet+4,s->id);n_put16(packet+6,s->sequence);
    n_put32(packet+8,UINT32_C(0x4b504e47));n_put32(packet+12,cookie);
    n_put32(packet+16,(uint32_t)(net_ticks>>32));n_put32(packet+20,(uint32_t)net_ticks);
    n_put16(packet+2,n_checksum(packet,sizeof packet));
    int rc=n_ip_send(1,address,packet,sizeof packet);
    if(rc<0) { s->used=false;return rc; }
    return (int)i;
}
int net_echo_result(int h,struct net_echo_reply *reply) {
    struct echo_slot *s=probe_at(h);
    if(!s)return -N_EBADF;
    if(!reply)return -N_EINVAL;
    if(s->done) {
        *reply=(struct net_echo_reply){s->destination,s->ttl,s->elapsed};
        return 0;
    }
    if(s->error)return s->error;
    return net_ticks-s->started>=s->timeout?-N_ETIMEDOUT:-N_EAGAIN;
}
void net_echo_cancel(int h) {
    struct echo_slot *s=probe_at(h);if(s)s->used=false;
}
void n_echo_input(uint32_t src,uint32_t dst,uint8_t ttl,const uint8_t *p,size_t n) {
    if(n<8 || n_checksum(p,n))return;
    if(p[0]==8 && !p[1]) {
        if(!src || src==NET_BROADCAST || (src>>28)>=14) return;
        uint8_t reply[NET_MTU-20];
        if(n>sizeof reply)return;
        n_copy(reply,p,n);reply[0]=0;reply[2]=reply[3]=0;
        n_put16(reply+2,n_checksum(reply,n));
        (void)n_ip_send_from(dst,1,src,reply,n);
        return;
    }
    if((p[0]==3 || p[0]==11) && n>=8+20+8) {
        const uint8_t *ip=p+8;size_t h=(ip[0]&15U)*4U;
        if((ip[0]>>4)!=4 || h<20 || h>60 || n<8+h+8 ||
           n_checksum(ip,h))return;
        const uint8_t *quoted=ip+h;
        if(n_get32(ip+12)!=dst)return;
        if(ip[9]==6 && p[0]==3 && p[1]==4) {
            /* RFC 1191: next-hop MTU is in the low half of the ICMP
             * unused field. Ignore non-DF or fragmented quotes. */
            if((n_get16(ip+6)&0x7fffU)==0x4000U)
                n_tcp_mtu(n_get32(ip+12),n_get32(ip+16),quoted,n_get16(p+6),n_get16(ip+2));
            return;
        }
        if(ip[9]==17) {
            if(p[0]==3) {
                int error=p[1]==3?-N_ECONNREFUSED:p[1]==4?-N_EMSGSIZE:
                          p[1]==0?-N_ENETUNREACH:-N_EHOSTUNREACH;
                n_udp_error(n_get32(ip+12),n_get32(ip+16),quoted,error);
            }
            return;
        }
        if(ip[9]!=1 || quoted[0]!=8 || quoted[1])return;
        for(unsigned i=0;i<ECHO_SLOTS;i++) {
            struct echo_slot *s=&probes[i];
            if(!s->used || s->done || s->error || s->destination!=n_get32(ip+16) ||
               s->id!=n_get16(quoted+4) || s->sequence!=n_get16(quoted+6))continue;
            s->error=p[0]==11?-N_ETIMEDOUT:p[1]==4?-N_EMSGSIZE:
                     p[1]==0?-N_ENETUNREACH:-N_EHOSTUNREACH;
            return;
        }
        return;
    }
    if(p[0]!=0 || p[1] || n!=8+ECHO_DATA || n_get32(p+8)!=UINT32_C(0x4b504e47))return;
    uint16_t id=n_get16(p+4);
    for(unsigned i=0;i<ECHO_SLOTS;i++) {
        struct echo_slot *s=&probes[i];
        if(!s->used || s->done || s->error || s->id!=id || s->sequence!=n_get16(p+6) ||
           s->cookie!=n_get32(p+12) || s->destination!=src ||
           net_ticks-s->started>=s->timeout)continue;
        s->ttl=ttl;
        s->elapsed=net_ticks-s->started;
        s->done=true;return;
    }
}

/* RFC 792: quote the original IP header and the first eight data bytes.
 * Bound error generation to ten packets per second. */
void n_icmp_port_unreachable(uint32_t src,const uint8_t *ip,size_t header,
                             const uint8_t *payload,size_t length) {
    if(header>60 || length<8 || (sent_error && net_ticks-last_error<NET_HZ/10))return;
    uint8_t packet[8+60+8];n_zero(packet,8);
    packet[0]=3;packet[1]=3;
    n_copy(packet+8,ip,header);n_copy(packet+8+header,payload,8);
    size_t total=8+header+8;n_put16(packet+2,n_checksum(packet,total));
    if(n_ip_send(1,src,packet,total)==0) { sent_error=true;last_error=net_ticks; }
}
