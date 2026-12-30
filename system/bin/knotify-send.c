/* Send a desktop notification over the session bus. */
#include "../kde/service.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>
static struct kw_buf out;
static unsigned char input[KW_MAX];
int main(int argc,char **argv) {
    int timeout=-1,first=1;
    if(argc>2 && !strcmp(argv[1],"--timeout")) {
        char *end=NULL;long v=strtol(argv[2],&end,10);
        if(!end || *end || v<0 || v>2147483647L){fprintf(stderr,"invalid timeout\n");return 2;}
        timeout=(int)v;first=3;
    }
    if(argc<first+1 || argc>first+2) {
        fprintf(stderr,"usage: knotify-send [--timeout milliseconds] summary [body]\n");return 2;
    }
    signal(SIGPIPE,SIG_IGN);
    int fd=kw_connect();
    if(fd<0 || kw_bus_method(fd,"Hello","",NULL,NULL,NULL)<0) {
        fprintf(stderr,"knotify-send: cannot connect to session bus\n");
        if(fd>=0)close(fd);
        return 1;
    }
    uint32_t serial=kw_serial();
    kw_start(&out,1,serial);
    kw_field(&out,1,'o',"/org/freedesktop/Notifications");
    kw_field(&out,2,'s',"org.freedesktop.Notifications");
    kw_field(&out,3,'s',"Notify");kw_field(&out,6,'s',"org.freedesktop.Notifications");
    kw_field(&out,8,'g',"susssasa{sv}i");
    size_t body=kw_header_end(&out);
    kw_string(&out,"kilons",0);kw_u32(&out,0);kw_string(&out,"",0);
    kw_string(&out,argv[first],0);kw_string(&out,argc>first+1?argv[first+1]:"",0);
    kw_u32(&out,0);kw_u32(&out,0);kw_align(&out,8);kw_u32(&out,(uint32_t)timeout);
    if(kw_finish(&out,body)<0 || kw_send(fd,&out)<0)goto fail;
    for(unsigned i=0;i<128;i++) {
        struct kw_message m;
        if(kw_receive(fd,input,sizeof input,&m)<0)break;
        if(m.reply!=serial)continue;
        uint32_t id;
        if(m.type!=2 || kw_read_u32(&m.body,&id)<0)break;
        printf("%u\n",id);close(fd);return 0;
    }
fail:
    fprintf(stderr,"knotify-send: notification service unavailable\n");close(fd);return 1;
}
