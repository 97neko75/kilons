#include "internal.h"

#define DNS_SLOTS 4U
#define DNS_NAME 254U
#define DNS_QUERY 272U
#define DNS_ANSWER 2048U
#define DNS_RETRY (NET_HZ)
#define DNS_TCP_TIMEOUT (10U*NET_HZ)
enum dns_state { DNS_UNUSED,DNS_UDP,DNS_TCP_CONNECT,DNS_TCP_SEND,DNS_TCP_RECV,DNS_DONE };
struct dns_query {
    enum dns_state state;
    int udp,tcp,result;
    uint16_t id;
    uint32_t address;
    struct net6_addr address6;
    bool ipv6;
    unsigned attempts,aliases;
    uint64_t sent,started;
    size_t query_len,written,received,expected;
    char name[DNS_NAME];
    uint8_t query[DNS_QUERY],answer[DNS_ANSWER+2];
};
static struct dns_query queries[DNS_SLOTS];
static uint32_t seed;
void n_dns_reset(void) { n_zero(queries,sizeof queries);seed=0x4e455431U; }
static char lower(char c) { return c>='A' && c<='Z'?(char)(c+('a'-'A')):c; }
static bool same_name(const char *a,const char *b) {
    while(*a && lower(*a)==lower(*b)) { a++;b++; }
    return *a==*b;
}
static bool normalize(const char *src,char *dst) {
    if(!src || !*src)return false;
    size_t n=0,label=0;
    while(*src) {
        char c=lower(*src++);
        if(c=='.') {
            if(!label || dst[n-1]=='-')return false;
            if(!*src)break;
            if(n>=DNS_NAME-1)return false;
            dst[n++]=c;label=0;continue;
        }
        if(!((c>='a' && c<='z') || (c>='0' && c<='9') || c=='-') ||
           (!label && c=='-') || ++label>63 || n>=DNS_NAME-1)return false;
        dst[n++]=c;
    }
    if(!n || dst[n-1]=='-' || n>253)return false;
    dst[n]=0;return true;
}
static uint16_t new_id(void) {
    seed^=(uint32_t)net_ticks;
    seed^=seed<<13;seed^=seed>>17;seed^=seed<<5;
    return (uint16_t)seed;
}
static bool build_query(struct dns_query *q) {
    n_zero(q->query,12);q->id=new_id();
    n_put16(q->query,q->id);n_put16(q->query+2,0x0100);n_put16(q->query+4,1);
    size_t pos=12,start=0;
    for(size_t i=0;;i++)if(q->name[i]=='.' || !q->name[i]) {
        size_t len=i-start;
        if(!len || len>63 || pos+len+1+5>sizeof q->query)return false;
        q->query[pos++]=(uint8_t)len;n_copy(q->query+pos,q->name+start,len);pos+=len;
        if(!q->name[i])break;
        start=i+1;
    }
    q->query[pos++]=0;n_put16(q->query+pos,q->ipv6?28:1);n_put16(q->query+pos+2,1);
    q->query_len=pos+4;q->attempts=0;q->sent=0;return true;
}
static void close_io(struct dns_query *q) {
    if(q->udp>=0)net_udp_close(q->udp);
    if(q->tcp>=0)net_tcp_close(q->tcp);
    q->udp=q->tcp=-1;
}
static void finish(struct dns_query *q,int result,uint32_t addr) {
    close_io(q);q->result=result;q->address=addr;q->state=DNS_DONE;
}
static int dns_start(const char *name,bool ipv6) {
    if(!net_ready() || !net_cfg.dns)return -N_ENETUNREACH;
    char normalized[DNS_NAME];if(!normalize(name,normalized))return -N_EINVAL;
    for(unsigned i=0;i<DNS_SLOTS;i++)if(queries[i].state==DNS_UNUSED) {
        struct dns_query *q=&queries[i];n_zero(q,sizeof *q);q->udp=q->tcp=-1;q->ipv6=ipv6;
        size_t len=0;while(normalized[len])len++;
        n_copy(q->name,normalized,len+1);
        q->udp=net_udp_bind(0,0);
        if(q->udp<0)return q->udp;
        int rc=net_udp_connect(q->udp,net_cfg.dns,53);
        if(rc<0 || !build_query(q)) { close_io(q);return rc<0?rc:-N_EINVAL; }
        q->state=DNS_UDP;q->started=net_ticks;return (int)i;
    }
    return -N_ENOBUFS;
}
int net_dns_start(const char *name) {return dns_start(name,false);}
int net_dns6_start(const char *name) {return dns_start(name,true);}
int net_dns6_result(int h,struct net6_addr *address) {
    if(h<0 || (unsigned)h>=DNS_SLOTS || queries[h].state==DNS_UNUSED)return -N_EBADF;
    struct dns_query *q=&queries[h];if(!q->ipv6)return -N_EINVAL;
    if(q->state!=DNS_DONE)return -N_EAGAIN;
    if(!q->result && address)*address=q->address6;
    return q->result;
}
int net_dns_result(int h,uint32_t *address) {
    if(h<0 || (unsigned)h>=DNS_SLOTS || queries[h].state==DNS_UNUSED)return -N_EBADF;
    struct dns_query *q=&queries[h];
    if(q->state!=DNS_DONE)return -N_EAGAIN;
    if(!q->result && address)*address=q->address;
    return q->result;
}
void net_dns_cancel(int h) {
    if(h<0 || (unsigned)h>=DNS_SLOTS || queries[h].state==DNS_UNUSED)return;
    close_io(&queries[h]);queries[h].state=DNS_UNUSED;
}
/* Decode a possibly compressed name. Bound pointer hops and output length,
 * and advance the caller only over the original encoded representation. */
static bool read_name(const uint8_t *p,size_t n,size_t *offset,char out[DNS_NAME]) {
    size_t pos=*offset,output=0;unsigned hops=0;bool jumped=false;
    while(pos<n && hops++<128) {
        unsigned c=p[pos++];
        if((c&0xc0U)==0xc0U) {
            if(pos>=n)return false;
            size_t target=((size_t)(c&0x3fU)<<8)|p[pos++];
            if(target>=n)return false;
            if(!jumped)*offset=pos;
            jumped=true;pos=target;continue;
        }
        if(c&0xc0U || c>63 || c>n-pos)return false;
        if(!c) {
            if(!jumped)*offset=pos;
            out[output]=0;return true;
        }
        if(output) {
            if(output>=DNS_NAME-1)return false;
            out[output++]='.';
        }
        if(c>DNS_NAME-1-output)return false;
        for(unsigned i=0;i<c;i++) {
            char ch=(char)p[pos++];
            if(!((ch>='a' && ch<='z') || (ch>='A' && ch<='Z') ||
                 (ch>='0' && ch<='9') || ch=='-' || ch=='_'))return false;
            out[output++]=lower(ch);
        }
    }
    return false;
}
/* Return 0 for an A answer, 1 for truncation, 2 for a CNAME follow-up,
 * -ENOENT for a negative answer, or -EINVAL for an invalid packet. */
static int parse_answer(struct dns_query *q,const uint8_t *p,size_t n,uint32_t *addr,
                        char alias[DNS_NAME]) {
    if(n<12 || n_get16(p)!=q->id || (p[2]&0xf8U)!=0x80U || n_get16(p+4)!=1)return -N_EINVAL;
    size_t pos=12;char name[DNS_NAME];
    if(!read_name(p,n,&pos,name) || !same_name(name,q->name) || n-pos<4 ||
       n_get16(p+pos)!=(q->ipv6?28:1) || n_get16(p+pos+2)!=1)return -N_EINVAL;
    pos+=4;
    if(p[2]&2U)return 1;
    unsigned rcode=p[3]&15U;
    if(rcode)return rcode==3?-N_ENOENT:-N_EIO;
    unsigned answers=n_get16(p+6);
    if(answers>64)return -N_EINVAL;
    size_t first=pos;
    char target[DNS_NAME];n_copy(target,q->name,sizeof target);
    for(unsigned depth=0;depth<8;depth++) {
        bool found_alias=false;char next[DNS_NAME];pos=first;
        for(unsigned i=0;i<answers;i++) {
            if(!read_name(p,n,&pos,name) || n-pos<10)return -N_EINVAL;
            unsigned type=n_get16(p+pos),klass=n_get16(p+pos+2),rdlen=n_get16(p+pos+8);
            pos+=10;
            if(rdlen>n-pos)return -N_EINVAL;
            if(klass==1 && same_name(name,target)) {
                if(q->ipv6 && type==28 && rdlen==16) {
                    struct net6_addr a;n_copy(a.bytes,p+pos,16);
                    if(n6_zero(&a) || n6_multicast(&a))return -N_EINVAL;
                    q->address6=a;return 0;
                }
                if(!q->ipv6 && type==1 && rdlen==4) {
                    uint32_t ip=n_get32(p+pos);
                    if(!ip || ip==NET_BROADCAST)return -N_EINVAL;
                    *addr=ip;return 0;
                }
                if(type==5) {
                    size_t end=pos;
                    if(!read_name(p,n,&end,next) || end!=pos+rdlen || !next[0])return -N_EINVAL;
                    found_alias=true;
                }
            }
            pos+=rdlen;
        }
        if(!found_alias) {
            if(depth) { n_copy(alias,target,sizeof target);return 2; }
            return -N_ENOENT;
        }
        if(same_name(target,next))return -N_EINVAL;
        n_copy(target,next,sizeof target);
    }
    return -N_EINVAL;
}
static void process_answer(struct dns_query *q,const uint8_t *p,size_t n,bool tcp_answer) {
    uint32_t address=0;char alias[DNS_NAME];
    int rc=parse_answer(q,p,n,&address,alias);
    if(rc==-N_EINVAL && !tcp_answer)return; /* ignore unrelated or malformed UDP */
    if(rc==1 && !tcp_answer) {
        q->tcp=net_tcp_open();
        if(q->tcp<0) { finish(q,q->tcp,0);return; }
        int err=net_tcp_connect(q->tcp,net_cfg.dns,53);
        if(err!=-N_EINPROGRESS && err<0) { finish(q,err,0);return; }
        q->state=DNS_TCP_CONNECT;q->started=net_ticks;return;
    }
    if(rc==2) {
        if(++q->aliases>8 || same_name(q->name,alias)) { finish(q,-N_EINVAL,0);return; }
        n_copy(q->name,alias,sizeof q->name);
        if(q->tcp>=0)net_tcp_close(q->tcp);
        q->tcp=-1;
        if(!build_query(q)) { finish(q,-N_EINVAL,0);return; }
        q->state=DNS_UDP;q->started=net_ticks;return;
    }
    if(rc>0)rc=-N_EINVAL;
    finish(q,rc,address);
}
void n_dns_tick(void) {
    for(unsigned i=0;i<DNS_SLOTS;i++) {
        struct dns_query *q=&queries[i];
        if(q->state==DNS_UDP) {
            if(net_ticks-q->started>=DNS_TCP_TIMEOUT) { finish(q,-N_ETIMEDOUT,0);continue; }
            uint8_t p[DNS_ANSWER];int n=net_udp_recvfrom(q->udp,p,sizeof p,NULL,false);
            if(n>=0)process_answer(q,p,(size_t)n,false);
            if(q->state!=DNS_UDP)continue;
            uint64_t delay=(uint64_t)DNS_RETRY<<(q->attempts?q->attempts-1:0);
            if(!q->attempts || net_ticks-q->sent>=delay) {
                if(q->attempts>=3) { finish(q,-N_ETIMEDOUT,0);continue; }
                int rc=net_udp_sendto(q->udp,q->query,q->query_len,0,0);
                if(rc>=0) { q->attempts++;q->sent=net_ticks; }
                else if(rc!=-N_EAGAIN)finish(q,rc,0);
            }
        } else if(q->state>=DNS_TCP_CONNECT && q->state<=DNS_TCP_RECV) {
            if(net_ticks-q->started>=DNS_TCP_TIMEOUT) { finish(q,-N_ETIMEDOUT,0);continue; }
            enum net_tcp_state state;int rc=net_tcp_status(q->tcp,&state);
            if(rc<0) { finish(q,rc,0);continue; }
            if(q->state==DNS_TCP_CONNECT && state==NET_TCP_ESTABLISHED) {
                q->state=DNS_TCP_SEND;q->written=0;
                n_put16(q->answer,(uint16_t)q->query_len);
                n_copy(q->answer+2,q->query,q->query_len);
            }
            if(q->state==DNS_TCP_SEND) {
                rc=net_tcp_send(q->tcp,q->answer+q->written,q->query_len+2-q->written);
                if(rc>0)q->written+=(size_t)rc;
                else if(rc<0 && rc!=-N_EAGAIN) { finish(q,rc,0);continue; }
                if(q->written==q->query_len+2) {
                    q->state=DNS_TCP_RECV;q->received=q->expected=0;
                }
            }
            if(q->state==DNS_TCP_RECV) {
                size_t goal=q->expected?q->expected+2:2;
                rc=net_tcp_recv(q->tcp,q->answer+q->received,goal-q->received,false);
                if(rc>0)q->received+=(size_t)rc;
                else if(rc==0 || rc!=-N_EAGAIN) { finish(q,rc<0?rc:-N_EIO,0);continue; }
                if(q->received==2 && !q->expected) {
                    q->expected=n_get16(q->answer);
                    if(!q->expected || q->expected>DNS_ANSWER) { finish(q,-N_EMSGSIZE,0);continue; }
                }
                if(q->expected && q->received==q->expected+2)
                    process_answer(q,q->answer+2,q->expected,true);
            }
        }
    }
}
