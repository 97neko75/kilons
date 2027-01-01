#include "net_interfaces.h"
unsigned if_nametoindex(const char *name)
{
    if(!name){errno=EINVAL;return 0;}
    if(!strcmp(name,"lo"))return 1;
    unsigned n;
    if(k_if_count(&n)<0)return 0;
    if(strlen(name)==4 && !memcmp(name,"eth",3) && name[3]>='0' &&
       (unsigned)(name[3]-'0')<n) {
        struct kilons_net_info info;
        unsigned slot=(unsigned)(name[3]-'0');
        if(k_if_info(slot,KILONS_NET_INFO,&info,sizeof info)<0)return 0;
        if(info.flags&KILONS_NET_DEVICE)return slot+2;
    }
    errno=ENXIO;
    return 0;
}
