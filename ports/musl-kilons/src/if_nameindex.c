#include "net_interfaces.h"
#include <stdlib.h>
struct if_nameindex *if_nameindex(void)
{
    unsigned n;
    if(k_if_count(&n)<0)return NULL;
    /* The sole native loopback slot is not an Ethernet device. */
    struct kilons_net_info info;
    unsigned devices=0;
    for(unsigned i=0;i<n;i++) {
        if(k_if_info(i,KILONS_NET_INFO,&info,sizeof info)<0)return NULL;
        if(info.flags&KILONS_NET_DEVICE)devices++;
    }
    size_t count=1+devices;
    struct if_nameindex *out=calloc(count+1,sizeof *out+IF_NAMESIZE);
    if(!out)return NULL;
    char *names=(char *)(out+count+1);
    out[0].if_index=1;out[0].if_name=names;k_if_name(1,names);
    unsigned j=1;
    for(unsigned i=0;i<n;i++) {
        if(k_if_info(i,KILONS_NET_INFO,&info,sizeof info)<0){free(out);return NULL;}
        if(!(info.flags&KILONS_NET_DEVICE))continue;
        out[j].if_index=i+2;out[j].if_name=names+j*IF_NAMESIZE;
        k_if_name(i+2,out[j].if_name);j++;
    }
    return out;
}
