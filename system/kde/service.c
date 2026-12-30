/* Synchronous bus daemon operations, used during service initialization.
 * Unrelated signals may be consumed while waiting for the reply. */
#include "service.h"
#include <string.h>
static struct kw_buf buf;
static unsigned char input[KW_MAX];
int kw_bus_method(int fd,const char *member,const char *sig,const char *arg,
                  const char *extra_sig,uint32_t *number) {
    const char *name="org.freedesktop.DBus";
    uint32_t serial=kw_serial();
    kw_start(&buf,1,serial);kw_field(&buf,1,'o',"/org/freedesktop/DBus");
    kw_field(&buf,2,'s',name);kw_field(&buf,3,'s',member);kw_field(&buf,6,'s',name);
    kw_field(&buf,8,'g',sig);size_t body=kw_header_end(&buf);
    if(arg)kw_string(&buf,arg,0);
    if(extra_sig)kw_u32(&buf,4);
    if(kw_finish(&buf,body)<0 || kw_send(fd,&buf)<0)return -1;
    for(unsigned i=0;i<128;i++) {
        struct kw_message reply;
        if(kw_receive(fd,input,sizeof input,&reply)<0)return -1;
        if(reply.reply!=serial)continue;
        if(reply.type!=2)return -1;
        if(number && kw_read_u32(&reply.body,number)<0)return -1;
        return 0;
    }
    return -1;
}
int kw_bus_request_name(int fd,const char *name) {
    uint32_t result=0;
    return kw_bus_method(fd,"RequestName","su",name,"u",&result)<0 || result!=1?-1:0;
}
int kw_bus_match(int fd,const char *rule) {
    return kw_bus_method(fd,"AddMatch","s",rule,NULL,NULL);
}
int kw_bus_owner(int fd,const char *name,char out[256]) {
    uint32_t serial=kw_serial();const char *dest="org.freedesktop.DBus";
    kw_start(&buf,1,serial);kw_field(&buf,1,'o',"/org/freedesktop/DBus");
    kw_field(&buf,2,'s',dest);kw_field(&buf,3,'s',"GetNameOwner");kw_field(&buf,6,'s',dest);
    kw_field(&buf,8,'g',"s");size_t body=kw_header_end(&buf);kw_string(&buf,name,0);
    if(kw_finish(&buf,body)<0 || kw_send(fd,&buf)<0)return -1;
    for(unsigned i=0;i<128;i++) {
        struct kw_message reply;
        if(kw_receive(fd,input,sizeof input,&reply)<0)return -1;
        if(reply.reply!=serial)continue;
        return reply.type==2?kw_read_string(&reply.body,out,256,0):-1;
    }
    return -1;
}
