/* Desktop Entry DBusActivatable using the org.freedesktop.Application API. */
#define _POSIX_C_SOURCE 200809L
#include "application_activation.h"
#include "service.h"
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static int application_id(const char *id,char name[256],char path[256]) {
    if(!id)return -1;
    size_t n=strlen(id);
    if(n<9 || n>=256 || strcmp(id+n-8,".desktop"))return -1;
    n-=8;
    int dot=0,start=1;
    path[0]='/';
    for(size_t i=0;i<n;i++) {
        char c=id[i];
        if(c=='.') {
            if(start)return -1;
            dot=1;start=1;path[i+1]='/';
        } else {
            if(!((c>='A' && c<='Z') || (c>='a' && c<='z') || c=='_' || c=='-' ||
                 (!start && c>='0' && c<='9')))return -1;
            start=0;path[i+1]=c=='-'?'_':c;
        }
        name[i]=c;
    }
    name[n]=0;path[n+1]=0;
    return dot && !start?0:-1;
}
static int file_uri(const char *file,char *out,size_t cap) {
    char cwd[1024],absolute[2048];
    if(!file || !*file)return -1;
    int n;
    if(*file=='/')n=snprintf(absolute,sizeof absolute,"%s",file);
    else {
        if(!getcwd(cwd,sizeof cwd))return -1;
        n=snprintf(absolute,sizeof absolute,"%s/%s",cwd,file);
    }
    if(n<0 || (size_t)n>=sizeof absolute || cap<8)return -1;
    const char hex[]="0123456789ABCDEF";size_t pos=7;
    memcpy(out,"file://",7);
    for(const unsigned char *p=(const unsigned char *)absolute;*p;p++) {
        unsigned char c=*p;
        int plain=(c>='a' && c<='z') || (c>='A' && c<='Z') ||
                  (c>='0' && c<='9') || strchr("/-._~",c);
        size_t need=plain?1:3;
        if(need>=cap-pos)return -1;
        if(plain)out[pos++]=(char)c;
        else {out[pos++]='%';out[pos++]=hex[c>>4];out[pos++]=hex[c&15];}
    }
    out[pos]=0;return 0;
}
int kd_dbus_activate(const char *id,const char *const *files,const char *const *uris) {
    char name[256],path[256];
    if(application_id(id,name,path)<0)return -1;
    int fd=kw_connect();
    if(fd<0)return -1;
    int result=-1;
    static struct kw_buf out;
    static unsigned char input[KW_MAX];
    if(kw_bus_method(fd,"Hello","",NULL,NULL,NULL)<0)goto done;
    int open=(files && files[0]) || (uris && uris[0]);
    uint32_t seq=kw_serial();
    kw_start(&out,1,seq);
    kw_field(&out,1,'o',path);kw_field(&out,2,'s',"org.freedesktop.Application");
    kw_field(&out,3,'s',open?"Open":"Activate");kw_field(&out,6,'s',name);
    kw_field(&out,8,'g',open?"asa{sv}":"a{sv}");
    size_t body=kw_header_end(&out);
    if(open) {
        kw_u32(&out,0);size_t length=out.pos-4,begin=out.pos;
        for(size_t i=0;files && files[i];i++) {
            char uri[6144];
            if(file_uri(files[i],uri,sizeof uri)<0)goto done;
            kw_string(&out,uri,0);
        }
        for(size_t i=0;uris && uris[i];i++)kw_string(&out,uris[i],0);
        if(!out.ok)goto done;
        uint32_t n=(uint32_t)(out.pos-begin);
        for(unsigned i=0;i<4;i++)out.data[length+i]=(unsigned char)(n>>(8*i));
    }
    /* Empty platform_data dictionary, aligned to the dict entry boundary. */
    kw_u32(&out,0);kw_align(&out,8);
    if(kw_finish(&out,body)<0 || kw_send(fd,&out)<0)goto done;
    for(unsigned i=0;i<128;i++) {
        struct pollfd p={fd,POLLIN,0};
        if(poll(&p,1,2000)<=0 || !(p.revents&POLLIN))break;
        struct kw_message reply;
        if(kw_receive(fd,input,sizeof input,&reply)<0)break;
        if(reply.reply==seq) {result=reply.type==2?0:-1;break;}
    }
done:
    close(fd);return result;
}
