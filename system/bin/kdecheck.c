/* Check the live KDE session services using their public D-Bus interfaces. */
#include "../kde/service.h"
#include <signal.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
static struct kw_buf out;
static unsigned char input[KW_MAX];
static int send_call(int fd,const char *dest,const char *path,const char *iface,
                     const char *member,const char *sig,const char *arg) {
    uint32_t seq=kw_serial();
    kw_start(&out,1,seq);kw_field(&out,1,'o',path);kw_field(&out,2,'s',iface);
    kw_field(&out,3,'s',member);kw_field(&out,6,'s',dest);kw_field(&out,8,'g',sig);
    size_t body=kw_header_end(&out);
    if(arg)kw_string(&out,arg,0);
    if(kw_finish(&out,body)<0 || kw_send(fd,&out)<0)return -1;
    for(unsigned i=0;i<128;i++) {
        struct kw_message m;
        if(kw_receive(fd,input,sizeof input,&m)<0)return -1;
        if(m.reply==seq)return m.type==2?0:-1;
    }
    return -1;
}
static int property_reply(int fd,const struct kw_message *m) {
    if(m->type!=1 || !*m->sender || (m->flags&1))return 0;
    const char *error=NULL,*value=NULL,*signature=NULL;
    if(!strcmp(m->interface,"org.freedesktop.DBus.Properties") && !strcmp(m->member,"Get")) {
        char iface[128],prop[128];struct kw_reader r=m->body;
        if(kw_read_string(&r,iface,sizeof iface,0)<0 ||
           kw_read_string(&r,prop,sizeof prop,0)<0 || strcmp(iface,"org.kde.StatusNotifierItem"))error="org.freedesktop.DBus.Error.InvalidArgs";
        else if(!strcmp(prop,"Title")){signature="s";value="kilons session check";}
        else if(!strcmp(prop,"Status")){signature="s";value="Active";}
        else if(!strcmp(prop,"IconName")){signature="s";value="computer";}
        else if(!strcmp(prop,"Category")){signature="s";value="ApplicationStatus";}
        else if(!strcmp(prop,"Id")){signature="s";value="kilons-kdecheck";}
        else error="org.freedesktop.DBus.Error.UnknownProperty";
    } else if(strcmp(m->interface,"org.kde.StatusNotifierItem") ||
              (strcmp(m->member,"Activate") && strcmp(m->member,"SecondaryActivate") &&
               strcmp(m->member,"ContextMenu") && strcmp(m->member,"Scroll")))
        error="org.freedesktop.DBus.Error.UnknownMethod";
    kw_start(&out,error?3:2,kw_serial());kw_field_u32(&out,5,m->serial);
    kw_field(&out,6,'s',m->sender);
    if(error)kw_field(&out,4,'s',error);
    kw_field(&out,8,'g',error?"s":value?"v":"");
    size_t body=kw_header_end(&out);
    if(error)kw_string(&out,"Unknown property or method",0);
    else if(value){kw_string(&out,signature,1);kw_string(&out,value,0);}
    return kw_finish(&out,body)<0?-1:kw_send(fd,&out);
}
int main(void) {
    signal(SIGPIPE,SIG_IGN);
    int fd=kw_connect();
    if(fd<0 || kw_bus_method(fd,"Hello","",NULL,NULL,NULL)<0)goto fail;
    if(send_call(fd,"org.kde.StatusNotifierWatcher","/StatusNotifierWatcher",
                 "org.kde.StatusNotifierWatcher","RegisterStatusNotifierItem","s","/StatusNotifierItem")<0)goto fail;
    puts("kdecheck: status item registered");
    /* Keep the item alive briefly so its desktop window can be inspected. */
    struct timespec start;
    if(clock_gettime(CLOCK_MONOTONIC,&start)<0)goto fail;
    for(;;) {
        struct timespec now;
        if(clock_gettime(CLOCK_MONOTONIC,&now)<0 || now.tv_sec-start.tv_sec>=3)break;
        struct pollfd p={fd,POLLIN,0};int ready=poll(&p,1,100);
        if(ready>0 && (p.revents&POLLIN)) {
            struct kw_message m;
            if(kw_receive(fd,input,sizeof input,&m)<0 || property_reply(fd,&m)<0)goto fail;
        }
    }
    close(fd);puts("kdecheck: PASS");return 0;
fail:
    if(fd>=0)close(fd);
    fprintf(stderr,"kdecheck: session bus or status watcher unavailable\n");return 1;
}
