#include "netcontrol.h"

static unsigned selected_iface;
static int explicit_iface;
static char iface_name[16];
static int ip_control(unsigned op,void *data,size_t size) {
    return net_control_iface(selected_iface,op,data,size);
}
static unsigned interface_count(void) {
    uint32_t n=0;
    return net_control(KILONS_NET_IFACE_COUNT,&n,sizeof n)<0 || n>4?0:n;
}
static const char *config_path(void) {
    static const char *const paths[]={"/etc/network.conf","/etc/network-eth1.conf",
        "/etc/network-eth2.conf","/etc/network-eth3.conf"};
    return paths[selected_iface];
}


static int prefix(const char *text,uint32_t *address,uint32_t *mask) {
    char buf[INET_ADDRSTRLEN];size_t i=0;
    while(text[i] && text[i]!='/' && i<sizeof buf-1){buf[i]=text[i];i++;}
    if(!i || text[i]!='/')return -1;
    buf[i]=0;
    if(parse_ipv4(buf,address)<0)return -1;
    unsigned n=0;const char *p=text+i+1;
    if(!*p)return -1;
    while(*p) {
        if(*p<'0' || *p>'9' || n>32)return -1;
        n=n*10U+(unsigned)(*p++-'0');
    }
    if(!n || n>32)return -1;
    *mask=UINT32_MAX<<(32-n);return 0;
}
static unsigned mask_prefix(uint32_t mask) {
    unsigned bits=0;
    while(mask&0x80000000U){bits++;mask<<=1;}
    return bits;
}
static const char *phase(unsigned value) {
    static const char *names[]={"off","selecting","requesting","bound","renewing","rebinding"};
    return value<sizeof names/sizeof *names?names[value]:"unknown";
}
static int usage_ip(void) {
    return usage("ip [-n ethN] [-6] [addr|route|link|neigh] [show] | ip link set dev eth0 up|down | ip -6 addr add|del ADDRESS/PREFIX dev eth0 | ip -s link | ip dhcp | ip set ADDRESS/PREFIX [gateway ADDRESS] [dns ADDRESS] | ip save | ip load");
}
static int apply_static(int argc,char **argv) {
    struct kilons_net_static c={0};
    if(argc<1 || prefix(argv[0],&c.address,&c.mask)<0)return -1;
    int seen_gateway=0,seen_dns=0;
    for(int i=1;i<argc;i+=2) {
        if(i+1>=argc)return -1;
        if(!strcmp(argv[i],"gateway") && !seen_gateway) {
            seen_gateway=1;if(parse_ipv4(argv[i+1],&c.gateway)<0)return -1;
        } else if(!strcmp(argv[i],"dns") && !seen_dns) {
            seen_dns=1;if(parse_ipv4(argv[i+1],&c.dns)<0)return -1;
        } else return -1;
    }
    return ip_control(KILONS_NET_STATIC,&c,sizeof c)<0?-2:0;
}
/* Store a small, strictly parsed configuration. Rename publishes the complete
 * file atomically; an error leaves the previous file in place. */
static int save_config(void) {
    struct kilons_net_info info;
    if(ip_control(KILONS_NET_INFO,&info,sizeof info)<0)return complain("ip save");
    if(!(info.flags&KILONS_NET_DEVICE)){errno=ENXIO;return complain("ip save");}
    char text[256],a[INET_ADDRSTRLEN],g[INET_ADDRSTRLEN],d[INET_ADDRSTRLEN];
    int n;
    if(info.dhcp_phase) n=snprintf(text,sizeof text,"dhcp\n");
    else if(info.address) {
        /* Format each address separately since argument evaluation order varies. */
        net_address(info.address,a);net_address(info.gateway,g);net_address(info.dns,d);
        n=snprintf(text,sizeof text,"static %s/%u gateway %s dns %s\n",
                   a,mask_prefix(info.mask),g,d);
    } else {errno=EINVAL;return complain("ip save");}
    if(n<0 || (size_t)n>=sizeof text){errno=EOVERFLOW;return complain("ip save");}
    char tmp[]="/etc/.network-XXXXXX";
    int fd=mkstemp(tmp);
    if(fd<0)return complain(config_path());
    int error=0;
    /* Init runs as the session user and must be able to read the file.
     * The containing directory and the file remain owned by root. */
    if(send_bytes(fd,text,(size_t)n)<0 || fchmod(fd,0644)<0 || fsync(fd)<0)error=errno;
    if(close(fd)<0 && !error)error=errno;
    if(!error && rename(tmp,config_path())<0)error=errno;
    if(error) {unlink(tmp);errno=error;return complain(config_path());}
    printf("Network configuration saved to %s\n",config_path());return finish_output();
}
static int load_config(void) {
    FILE *file=fopen(config_path(),"r");
    if(!file)return errno==ENOENT?0:complain(config_path());
    char line[256];
    if(!fgets(line,sizeof line,file)) {
        int error=ferror(file)?errno:EINVAL;fclose(file);errno=error;return complain(config_path());
    }
    int extra=fgetc(file),bad=ferror(file);
    if(fclose(file)<0 || bad)return complain(config_path());
    if(extra!=EOF){errno=EINVAL;return complain(config_path());}
    char *args[6];int count=0;
    for(char *p=line;*p;) {
        while(*p==' ' || *p=='\t' || *p=='\n' || *p=='\r')p++;
        if(!*p)break;
        if(count==6){errno=EINVAL;return complain(config_path());}
        args[count++]=p;
        while(*p && *p!=' ' && *p!='\t' && *p!='\n' && *p!='\r')p++;
        if(*p)*p++=0;
    }
    int rc=-1;
    if(count==1 && !strcmp(args[0],"dhcp"))rc=ip_control(KILONS_NET_DHCP,NULL,0)<0?-2:0;
    else if(count>=2 && !strcmp(args[0],"static"))rc=apply_static(count-1,args+1);
    if(rc<0){if(rc==-1)errno=EINVAL;return complain(config_path());}
    return 0;
}
static const char *state6(unsigned state) {
    static const char *const names[]={"unused","tentative","preferred","deprecated","duplicate"};
    return state<sizeof names/sizeof *names?names[state]:"unknown";
}
static const char *neighbor6(unsigned state) {
    static const char *const names[]={"none","INCOMPLETE","REACHABLE","STALE","DELAY","PROBE"};
    return state<sizeof names/sizeof *names?names[state]:"UNKNOWN";
}
static int show6_one(const char *what,int first) {
    struct net6_info info;
    if(ip_control(KILONS_NET_INFO6,&info,sizeof info)<0)return complain("ip -6");
    char a[INET6_ADDRSTRLEN];
    if(!strcmp(what,"addr")) {
        if(first) {puts("1: lo: <LOOPBACK,UP> mtu 65535"); puts("    inet6 ::1/128 scope host");}
        if(info.flags&NET_LINK_PRESENT) {
            printf("%u: eth%u: <%s> mtu %u\n",selected_iface+2,selected_iface,info.flags&NET_LINK_UP?"BROADCAST,UP":"BROADCAST,DOWN",info.mtu);
            for(unsigned i=0;i<NET6_ADDR_SLOTS;i++) {
                struct net6_address_info *p=&info.addresses[i];if(!p->state)continue;
                printf("    inet6 %s/%u scope %s %s\n",net_address6(&p->address,a),p->prefix,
                    p->address.bytes[0]==0xfe && (p->address.bytes[1]&0xc0)==0x80?"link":"global",state6(p->state));
            }
        }
    } else if(!strcmp(what,"route")) {
        if(first)puts("::1/128 dev lo");
        struct net6_routes routes;
        if(ip_control(KILONS_NET_ROUTES6,&routes,sizeof routes)<0)return complain("ip -6 route");
        for(unsigned i=0;i<NET6_PREFIX_SLOTS;i++) {
            struct net6_prefix_info *p=&routes.prefixes[i];
            if(p->expires)printf("%s/%u dev eth%u\n",net_address6(&p->address,a),p->length,selected_iface);
        }
        for(unsigned i=0;i<NET6_ROUTER_SLOTS;i++) {
            struct net6_router_info *r=&routes.routers[i];
            if(r->expires)printf("default via %s dev eth%u metric %s\n",
                net_address6(&r->address,a),selected_iface,r->preference>0?"high":r->preference<0?"low":"medium");
        }
    } else if(!strcmp(what,"neigh")) {
        for(unsigned i=0;i<NET6_NEIGH_SLOTS;i++) {
            struct net6_neighbor_info *p=&info.neighbors[i];if(!p->state)continue;
            printf("%s dev eth%u lladdr %02x:%02x:%02x:%02x:%02x:%02x %s\n",
                net_address6(&p->address,a),selected_iface,p->mac[0],p->mac[1],p->mac[2],p->mac[3],p->mac[4],p->mac[5],
                neighbor6(p->state));
        }
    } else return usage_ip();
    return finish_output();
}
static int change6(int argc,char **argv) {
    if(argc!=4 || strcmp(argv[2],"dev") || strcmp(argv[3],iface_name))return usage_ip();
    int add=!strcmp(argv[0],"add"),del=!strcmp(argv[0],"del");
    if(!add && !del)return usage_ip();
    char text[INET6_ADDRSTRLEN];size_t n=0;
    while(argv[1][n] && argv[1][n]!='/' && n<sizeof text-1){text[n]=argv[1][n];n++;}
    if(!n || argv[1][n]!='/')return usage_ip();
    text[n]=0;struct kilons_net_addr6 a={0};
    if(parse_ipv6(text,&a.address)<0)return usage_ip();
    const char *p=argv[1]+n+1;if(!*p)return usage_ip();
    unsigned bits=0;while(*p){if(*p<'0' || *p>'9' || bits>128)return usage_ip();bits=bits*10+(unsigned)(*p++-'0');}
    if(bits>128)return usage_ip();
    a.prefix=bits;
    if(ip_control(add?KILONS_NET_ADDR6_ADD:KILONS_NET_ADDR6_DEL,&a,sizeof a)<0)return complain("ip -6 addr");
    return 0;
}
static int parse_iface(const char *s,unsigned *index) {
    if(strncmp(s,"eth",3) || s[3]<'0' || s[3]>'3' || s[4])return -1;
    *index=(unsigned)(s[3]-'0');return 0;
}
static void select_iface(unsigned i) {
    selected_iface=i;snprintf(iface_name,sizeof iface_name,"eth%u",i);
}
static int show_all6(const char *what) {
    unsigned n=interface_count(),old=selected_iface;
    if(!n)n=1;
    for(unsigned i=explicit_iface?old:0;i<(explicit_iface?old+1:n);i++) {
        select_iface(i);
        int rc=show6_one(what,i==(explicit_iface?old:0));
        if(rc){select_iface(old);return rc;}
    }
    select_iface(old);return 0;
}
int main(int argc,char **argv) {
    select_iface(0);
    if(argc>=3 && !strcmp(argv[1],"-n")) {
        unsigned i;
        if(parse_iface(argv[2],&i)<0 || i>=interface_count()) {
            errno=ENODEV;return complain("ip -n");
        }
        select_iface(i);explicit_iface=1;argv+=2;argc-=2;
    }
    if(argc>=5 && !strcmp(argv[1],"link") && !strcmp(argv[2],"set") && !strcmp(argv[3],"dev")) {
        unsigned i;
        if(parse_iface(argv[4],&i)<0 || i>=interface_count() || (explicit_iface && i!=selected_iface))return usage_ip();
        select_iface(i);explicit_iface=1;
    }

    if(argc==5 && !strcmp(argv[1],"link") && !strcmp(argv[2],"set") &&
       !strcmp(argv[3],"dev") && !strncmp(argv[4],"eth0:",5))return usage_ip();
    if(argc==6 && !strcmp(argv[1],"link") && !strcmp(argv[2],"set") &&
       !strcmp(argv[3],"dev") && !strcmp(argv[4],iface_name)) {
        uint32_t up;
        if(!strcmp(argv[5],"up"))up=1;
        else if(!strcmp(argv[5],"down"))up=0;
        else return usage_ip();
        if(ip_control(KILONS_NET_LINK,&up,sizeof up)<0)return complain("ip link");
        return 0;
    }
    if(argc==7 && !strcmp(argv[1],"-6") && !strcmp(argv[2],"addr") && !strcmp(argv[5],"dev")) {
        unsigned i;
        if(parse_iface(argv[6],&i)<0 || i>=interface_count() || (explicit_iface && i!=selected_iface))return usage_ip();
        select_iface(i);
    }
    if(argc>=2 && !strcmp(argv[1],"-6")) {
        if(argc>=3 && !strcmp(argv[2],"addr") && argc>3 && strcmp(argv[3],"show"))
            return change6(argc-3,argv+3);
        if(argc>4 || (argc==4 && strcmp(argv[3],"show")))return usage_ip();
        return show_all6(argc>=3?argv[2]:"addr");
    }
    if(argc>=2 && !strcmp(argv[1],"dhcp")) {
        if(argc!=2)return usage_ip();
        if(ip_control(KILONS_NET_DHCP,NULL,0)<0)return complain("ip dhcp");
        printf("DHCP started on %s\n",iface_name);return finish_output();
    }
    if(argc>=2 && !strcmp(argv[1],"save"))return argc==2?save_config():usage_ip();
    if(argc>=2 && !strcmp(argv[1],"load"))return argc==2?load_config():usage_ip();
    if(argc>=2 && !strcmp(argv[1],"set")) {
        int rc=apply_static(argc-2,argv+2);
        if(rc==-1)return usage_ip();
        if(rc==-2)return complain("ip set");
        printf("Static IPv4 configuration applied to %s\n",iface_name);return finish_output();
    }
    int stats=argc>1 && !strcmp(argv[1],"-s");
    int at=stats?2:1;
    const char *what=at<argc?argv[at++]:"addr";
    if(at<argc && !strcmp(argv[at],"show"))at++;
    if(at!=argc || (stats && strcmp(what,"link")))return usage_ip();
    unsigned count=interface_count(),old=selected_iface;
    if(!count)count=1;
    unsigned begin=explicit_iface?old:0,end=explicit_iface?old+1:count;
    if(!strcmp(what,"addr")) {
        puts("1: lo: <LOOPBACK,UP> mtu 65535");
        puts("    inet 127.0.0.1/8 scope host lo");
    } else if(!strcmp(what,"route"))puts("127.0.0.0/8 dev lo");
    else if(!strcmp(what,"link"))puts("1: lo: <LOOPBACK,UP> mtu 65535");
    else return usage_ip();
    for(unsigned i=begin;i<end;i++) {
        select_iface(i);
        struct kilons_net_info info;
        if(ip_control(KILONS_NET_INFO,&info,sizeof info)<0)return complain("ip");
        if(!(info.flags&KILONS_NET_DEVICE))continue;
        char a[INET_ADDRSTRLEN],b[INET_ADDRSTRLEN],g[INET_ADDRSTRLEN],d[INET_ADDRSTRLEN];
        if(!strcmp(what,"addr")) {
            printf("%u: %s: <%s> mtu %u\n",i+2,iface_name,info.flags&KILONS_NET_UP?"BROADCAST,UP":"BROADCAST,DOWN",info.mtu);
            if(info.address)printf("    inet %s/%u scope global %s\n",net_address(info.address,a),mask_prefix(info.mask),iface_name);
            printf("    dhcp %s\n",phase(info.dhcp_phase));
        } else if(!strcmp(what,"route")) {
            if(info.address) {
                printf("%s/%u dev %s src %s\n",net_address(info.address&info.mask,b),mask_prefix(info.mask),iface_name,net_address(info.address,a));
                if(info.gateway)printf("default via %s dev %s\n",net_address(info.gateway,g),iface_name);
                if(info.dns)printf("dns %s dev %s\n",net_address(info.dns,d),iface_name);
            }
        } else {
            printf("%u: %s: <%s> mtu %u\n",i+2,iface_name,info.flags&KILONS_NET_UP?"BROADCAST,UP":"BROADCAST,DOWN",info.mtu);
            if(stats)printf("    RX %llu frames %llu bytes\n    TX %llu frames %llu bytes\n    invalid-ip %llu  arp-timeouts %llu\n",
                (unsigned long long)info.rx_frames,(unsigned long long)info.rx_bytes,
                (unsigned long long)info.tx_frames,(unsigned long long)info.tx_bytes,
                (unsigned long long)info.invalid_ip,(unsigned long long)info.arp_timeouts);
        }
    }
    select_iface(old);return finish_output();
}
