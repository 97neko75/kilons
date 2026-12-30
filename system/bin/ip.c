#include "netcontrol.h"

#define CONFIG_PATH "/etc/network.conf"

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
    return usage("ip [addr|route|link] [show] | ip -s link | ip dhcp | ip set ADDRESS/PREFIX [gateway ADDRESS] [dns ADDRESS] | ip save | ip load");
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
    return net_control(KILONS_NET_STATIC,&c,sizeof c)<0?-2:0;
}
/* Store a small, strictly parsed configuration. Rename publishes the complete
 * file atomically; an error leaves the previous file in place. */
static int save_config(void) {
    struct kilons_net_info info;
    if(net_control(KILONS_NET_INFO,&info,sizeof info)<0)return complain("ip save");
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
    if(fd<0)return complain(CONFIG_PATH);
    int error=0;
    /* Init runs as the session user and must be able to read the file.
     * The containing directory and the file remain owned by root. */
    if(send_bytes(fd,text,(size_t)n)<0 || fchmod(fd,0644)<0 || fsync(fd)<0)error=errno;
    if(close(fd)<0 && !error)error=errno;
    if(!error && rename(tmp,CONFIG_PATH)<0)error=errno;
    if(error) {unlink(tmp);errno=error;return complain(CONFIG_PATH);}
    puts("Network configuration saved to " CONFIG_PATH);return finish_output();
}
static int load_config(void) {
    FILE *file=fopen(CONFIG_PATH,"r");
    if(!file)return errno==ENOENT?0:complain(CONFIG_PATH);
    char line[256];
    if(!fgets(line,sizeof line,file)) {
        int error=ferror(file)?errno:EINVAL;fclose(file);errno=error;return complain(CONFIG_PATH);
    }
    int extra=fgetc(file),bad=ferror(file);
    if(fclose(file)<0 || bad)return complain(CONFIG_PATH);
    if(extra!=EOF){errno=EINVAL;return complain(CONFIG_PATH);}
    char *args[6];int count=0;
    for(char *p=line;*p;) {
        while(*p==' ' || *p=='\t' || *p=='\n' || *p=='\r')p++;
        if(!*p)break;
        if(count==6){errno=EINVAL;return complain(CONFIG_PATH);}
        args[count++]=p;
        while(*p && *p!=' ' && *p!='\t' && *p!='\n' && *p!='\r')p++;
        if(*p)*p++=0;
    }
    int rc=-1;
    if(count==1 && !strcmp(args[0],"dhcp"))rc=net_control(KILONS_NET_DHCP,NULL,0)<0?-2:0;
    else if(count>=2 && !strcmp(args[0],"static"))rc=apply_static(count-1,args+1);
    if(rc<0){if(rc==-1)errno=EINVAL;return complain(CONFIG_PATH);}
    return 0;
}
int main(int argc,char **argv) {
    if(argc>=2 && !strcmp(argv[1],"dhcp")) {
        if(argc!=2)return usage_ip();
        if(net_control(KILONS_NET_DHCP,NULL,0)<0)return complain("ip dhcp");
        puts("DHCP started on eth0");return finish_output();
    }
    if(argc>=2 && !strcmp(argv[1],"save"))return argc==2?save_config():usage_ip();
    if(argc>=2 && !strcmp(argv[1],"load"))return argc==2?load_config():usage_ip();
    if(argc>=2 && !strcmp(argv[1],"set")) {
        int rc=apply_static(argc-2,argv+2);
        if(rc==-1)return usage_ip();
        if(rc==-2)return complain("ip set");
        puts("Static IPv4 configuration applied to eth0");return finish_output();
    }
    int stats=argc>1 && !strcmp(argv[1],"-s");
    int at=stats?2:1;
    const char *what=at<argc?argv[at++]:"addr";
    if(at<argc && !strcmp(argv[at],"show"))at++;
    if(at!=argc || (stats && strcmp(what,"link")))return usage_ip();
    struct kilons_net_info info;
    if(net_control(KILONS_NET_INFO,&info,sizeof info)<0)return complain("ip");
    char a[INET_ADDRSTRLEN],b[INET_ADDRSTRLEN],g[INET_ADDRSTRLEN],d[INET_ADDRSTRLEN];
    if(!strcmp(what,"addr")) {
        puts("1: lo: <LOOPBACK,UP> mtu 65535");
        puts("    inet 127.0.0.1/8 scope host lo");
        if(info.flags&KILONS_NET_DEVICE) {
            printf("2: eth0: <BROADCAST,UP> mtu %u\n",info.mtu);
            if(info.address)printf("    inet %s/%u scope global eth0\n",
                net_address(info.address,a),mask_prefix(info.mask));
            printf("    dhcp %s\n",phase(info.dhcp_phase));
        }
    } else if(!strcmp(what,"route")) {
        puts("127.0.0.0/8 dev lo");
        if(info.address) {
            printf("%s/%u dev eth0 src %s\n",net_address(info.address&info.mask,b),
                   mask_prefix(info.mask),net_address(info.address,a));
            if(info.gateway)printf("default via %s dev eth0\n",net_address(info.gateway,g));
            if(info.dns)printf("dns %s\n",net_address(info.dns,d));
        }
    } else if(!strcmp(what,"link")) {
        puts("1: lo: <LOOPBACK,UP> mtu 65535");
        if(info.flags&KILONS_NET_DEVICE)printf("2: eth0: <BROADCAST,UP> mtu %u\n",info.mtu);
        if(stats) {
            puts("Stack totals (including loopback)");
            printf("    RX %llu frames %llu bytes\n",(unsigned long long)info.rx_frames,
                   (unsigned long long)info.rx_bytes);
            printf("    TX %llu frames %llu bytes\n",(unsigned long long)info.tx_frames,
                   (unsigned long long)info.tx_bytes);
            printf("    invalid-ip %llu  arp-timeouts %llu\n",
                   (unsigned long long)info.invalid_ip,(unsigned long long)info.arp_timeouts);
        }
    } else return usage_ip();
    return finish_output();
}
