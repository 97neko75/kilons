#include "net_interfaces.h"
char *if_indextoname(unsigned index,char *name)
{
    unsigned n;
    if(!name || !index){errno=ENXIO;return NULL;}
    if(index!=1) {
        struct kilons_net_info info;
        if(k_if_count(&n)<0)return NULL;
        if(index-2>=n){errno=ENXIO;return NULL;}
        if(k_if_info(index-2,KILONS_NET_INFO,&info,sizeof info)<0)return NULL;
        if(!(info.flags&KILONS_NET_DEVICE)){errno=ENXIO;return NULL;}
    }
    k_if_name(index,name);
    return name;
}
