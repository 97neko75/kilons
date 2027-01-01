#include "internal.h"

#define DHCP_COOKIE UINT32_C(0x63825363)
#define DHCP_MIN 300U
enum dhcp_state { D_OFF,D_SELECT,D_REQUEST,D_BOUND,D_RENEW,D_REBIND };
struct dhcp_context {
struct {
    enum dhcp_state state;
    int socket;
    uint32_t xid,offered,server;
    uint64_t sent,lease_start,renew_at,rebind_at,expire_at;
    unsigned attempts;
    bool transmitted;
} dhcp;
uint32_t dhcp_seed;
};
static struct dhcp_context states[NET_MAX_INTERFACES];
#define S (states[net_current_index()])
enum net_dhcp_phase net_dhcp_phase(void) {
    switch(S.dhcp.state) {
    case D_SELECT:return NET_DHCP_SELECT;
    case D_REQUEST:return NET_DHCP_REQUEST;
    case D_BOUND:return NET_DHCP_BOUND;
    case D_RENEW:return NET_DHCP_RENEW;
    case D_REBIND:return NET_DHCP_REBIND;
    default:return NET_DHCP_OFF;
    }
}
void n_dhcp_reset(void) {
    n_zero(&S.dhcp,sizeof S.dhcp);S.dhcp.socket=-1;S.dhcp_seed=0x4b494c4fU;
}
static bool unicast(uint32_t ip) {
    return ip && ip!=NET_BROADCAST && (ip>>24)!=127 && (ip>>28)<14;
}
static uint32_t new_xid(void) {
    S.dhcp_seed^=(uint32_t)net_ticks;
    for(unsigned i=0;i<6;i++)S.dhcp_seed=(S.dhcp_seed<<5)^(S.dhcp_seed>>2)^net_dev.mac[i];
    S.dhcp_seed^=S.dhcp_seed<<13;S.dhcp_seed^=S.dhcp_seed>>17;S.dhcp_seed^=S.dhcp_seed<<5;
    return S.dhcp_seed;
}
static void select_start(void) {
    S.dhcp.state=D_SELECT;S.dhcp.xid=new_xid();S.dhcp.offered=S.dhcp.server=0;
    S.dhcp.attempts=0;S.dhcp.transmitted=false;
}
void net_dhcp_start(void) {
    if(!net_has_device())return;
    if(S.dhcp.socket<0)S.dhcp.socket=net_udp_bind(0,68);
    if(S.dhcp.socket<0) { S.dhcp.state=D_OFF;return; }
    struct net_config empty={0};net_config_set(&empty);select_start();
}
void net_dhcp_stop(void) {
    if(S.dhcp.socket>=0)net_udp_close(S.dhcp.socket);
    S.dhcp.socket=-1;S.dhcp.state=D_OFF;
    struct net_config empty={0};net_config_set(&empty);
}
static void option32(uint8_t *p,unsigned *pos,uint8_t code,uint32_t value) {
    p[(*pos)++]=code;p[(*pos)++]=4;n_put32(p+*pos,value);*pos+=4;
}
static int send_message(void) {
    uint8_t p[DHCP_MIN];n_zero(p,sizeof p);
    p[0]=1;p[1]=1;p[2]=6;n_put32(p+4,S.dhcp.xid);
    bool renew=S.dhcp.state==D_RENEW || S.dhcp.state==D_REBIND;
    if(!renew || S.dhcp.state==D_REBIND)n_put16(p+10,0x8000);
    if(renew)n_put32(p+12,net_cfg.address);
    n_copy(p+28,net_dev.mac,6);n_put32(p+236,DHCP_COOKIE);
    unsigned i=240;
    p[i++]=53;p[i++]=1;p[i++]=S.dhcp.state==D_SELECT?1:3;
    p[i++]=61;p[i++]=7;p[i++]=1;n_copy(p+i,net_dev.mac,6);i+=6;
    if(S.dhcp.state==D_REQUEST) {
        option32(p,&i,50,S.dhcp.offered);option32(p,&i,54,S.dhcp.server);
    }
    p[i++]=55;p[i++]=6;p[i++]=1;p[i++]=3;p[i++]=6;p[i++]=51;p[i++]=58;p[i++]=59;
    p[i++]=255;
    uint32_t dest=S.dhcp.state==D_RENEW?S.dhcp.server:NET_BROADCAST;
    return net_udp_sendto(S.dhcp.socket,p,sizeof p,dest,67);
}
struct options {
    uint8_t type;
    uint32_t server,mask,router,dns,lease,t1,t2;
    bool has_lease;
};
static bool parse_options(const uint8_t *p,size_t n,struct options *o) {
    n_zero(o,sizeof *o);
    for(size_t i=240;i<n;) {
        unsigned code=p[i++];
        if(code==0)continue;
        if(code==255)return true;
        if(i>=n)return false;
        unsigned len=p[i++];
        if(len>n-i)return false;
        if(code==53) { if(len!=1)return false;o->type=p[i]; }
        else if(code==54 || code==1 || code==51 || code==58 || code==59) {
            if(len!=4)return false;
            uint32_t v=n_get32(p+i);
            if(code==54)o->server=v;
            else if(code==1)o->mask=v;
            else if(code==51) { o->lease=v;o->has_lease=true; }
            else if(code==58)o->t1=v;
            else o->t2=v;
        } else if(code==3 || code==6) {
            if(len<4 || len%4)return false;
            if(code==3)o->router=n_get32(p+i);else o->dns=n_get32(p+i);
        }
        i+=len;
    }
    return false;
}
static bool valid_mask(uint32_t mask) {
    uint32_t inverse=~mask;
    return mask && (inverse&(inverse+1U))==0;
}
static void receive_message(const uint8_t *p,size_t n,struct net_peer source) {
    if(source.port!=67 || n<240 || p[0]!=2 || p[1]!=1 || p[2]!=6 ||
       n_get32(p+4)!=S.dhcp.xid || n_get32(p+236)!=DHCP_COOKIE ||
       !n_equal(p+28,net_dev.mac,6))return;
    struct options o;if(!parse_options(p,n,&o))return;
    uint32_t yiaddr=n_get32(p+16);
    if(S.dhcp.state==D_SELECT && o.type==2 && unicast(yiaddr) && unicast(o.server)) {
        S.dhcp.offered=yiaddr;S.dhcp.server=o.server;S.dhcp.state=D_REQUEST;
        S.dhcp.transmitted=false;S.dhcp.attempts=0;return;
    }
    bool waiting=S.dhcp.state==D_REQUEST || S.dhcp.state==D_RENEW || S.dhcp.state==D_REBIND;
    if(!waiting || !unicast(o.server) ||
       (S.dhcp.state!=D_REBIND && o.server!=S.dhcp.server))return;
    if(o.type==6) {
        struct net_config empty={0};net_config_set(&empty);select_start();return;
    }
    if(o.type!=5 || !o.has_lease || !o.lease)return;
    if(!yiaddr && S.dhcp.state!=D_REQUEST)yiaddr=net_cfg.address;
    if(!unicast(yiaddr) || (S.dhcp.state==D_REQUEST && yiaddr!=S.dhcp.offered))return;
    if(!o.mask && S.dhcp.state!=D_REQUEST)o.mask=net_cfg.mask;
    if(!valid_mask(o.mask))return;
    if(!o.router && S.dhcp.state!=D_REQUEST)o.router=net_cfg.gateway;
    if(!o.dns && S.dhcp.state!=D_REQUEST)o.dns=net_cfg.dns;
    struct net_config config={yiaddr,o.mask,o.router,o.dns};net_config_set(&config);
    S.dhcp.server=o.server;S.dhcp.lease_start=net_ticks;
    if(o.lease==UINT32_MAX) {
        S.dhcp.renew_at=S.dhcp.rebind_at=S.dhcp.expire_at=UINT64_MAX;
    } else {
        uint32_t t1=o.t1,t2=o.t2;
        if(!t1 || !t2 || t1>=t2 || t2>=o.lease) {
            t1=o.lease/2;t2=(uint32_t)(((uint64_t)o.lease*7)/8);
        }
        S.dhcp.renew_at=net_ticks+(uint64_t)t1*NET_HZ;
        S.dhcp.rebind_at=net_ticks+(uint64_t)t2*NET_HZ;
        S.dhcp.expire_at=net_ticks+(uint64_t)o.lease*NET_HZ;
    }
    S.dhcp.state=D_BOUND;S.dhcp.transmitted=false;S.dhcp.attempts=0;
}
void n_dhcp_tick(void) {
    if(S.dhcp.state==D_OFF || S.dhcp.socket<0)return;
    uint8_t p[600];struct net_peer source;
    for(unsigned i=0;i<4;i++) {
        int n=net_udp_recvfrom(S.dhcp.socket,p,sizeof p,&source,false);
        if(n<0)break;
        receive_message(p,(size_t)n,source);
    }
    if(S.dhcp.state==D_BOUND && S.dhcp.renew_at!=UINT64_MAX && net_ticks>=S.dhcp.renew_at) {
        S.dhcp.state=D_RENEW;S.dhcp.xid=new_xid();S.dhcp.transmitted=false;S.dhcp.attempts=0;
    }
    if(S.dhcp.state==D_RENEW && net_ticks>=S.dhcp.rebind_at) {
        S.dhcp.state=D_REBIND;S.dhcp.transmitted=false;S.dhcp.attempts=0;
    }
    if((S.dhcp.state==D_RENEW || S.dhcp.state==D_REBIND) && net_ticks>=S.dhcp.expire_at) {
        struct net_config empty={0};net_config_set(&empty);select_start();
    }
    if(S.dhcp.state==D_BOUND)return;
    if(S.dhcp.state==D_REQUEST && S.dhcp.attempts>=5 && S.dhcp.transmitted &&
       net_ticks-S.dhcp.sent>=16U*NET_HZ)select_start();
    unsigned shift=S.dhcp.attempts>4?4:S.dhcp.attempts;
    uint64_t delay=(uint64_t)NET_HZ<<shift;
    if(!S.dhcp.transmitted || net_ticks-S.dhcp.sent>=delay) {
        int rc=send_message();
        if(rc>=0) {
            S.dhcp.transmitted=true;S.dhcp.sent=net_ticks;
            if(S.dhcp.attempts<5)S.dhcp.attempts++;
        }
    }
}
