/* Bounded D-Bus wire helpers for native session services. No host ABI needed. */
#include "dbus_wire.h"
#include <sys/socket.h>
#include <sys/un.h>
#include <errno.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#ifdef KILONS_DBUS_HOST_TEST
#include <netinet/in.h>
#include <arpa/inet.h>
#endif
static size_t aligned(size_t n,size_t a){return (n+a-1)&~(a-1);}
static uint32_t get32(const unsigned char *p,int le) {
    uint32_t n=0;for(unsigned i=0;i<4;i++)n|=(uint32_t)p[le?i:3-i]<<(8*i);return n;
}
static void set32(unsigned char *p,uint32_t n) {
    for(unsigned i=0;i<4;i++)p[i]=(unsigned char)(n>>(8*i));
}
static void put(struct kw_buf *b,const void *p,size_t n) {
    if(!b->ok || n>KW_MAX-b->pos){b->ok=0;return;}
    memcpy(b->data+b->pos,p,n);b->pos+=n;
}
void kw_align(struct kw_buf *b,size_t a) {
    if(!b->ok)return;
    size_t n=aligned(b->pos,a);
    if(n>KW_MAX){b->ok=0;return;}
    memset(b->data+b->pos,0,n-b->pos);b->pos=n;
}
void kw_byte(struct kw_buf *b,unsigned v){unsigned char c=(unsigned char)v;put(b,&c,1);}
void kw_u32(struct kw_buf *b,uint32_t n){unsigned char p[4];set32(p,n);kw_align(b,4);put(b,p,4);}
void kw_string(struct kw_buf *b,const char *s,int sig) {
    size_t n=strlen(s);
    if(sig){if(n>255){b->ok=0;return;}kw_byte(b,(unsigned)n);}
    else {if(n>UINT32_MAX){b->ok=0;return;}kw_u32(b,(uint32_t)n);}
    put(b,s,n+1);
}
void kw_start(struct kw_buf *b,unsigned type,uint32_t serial) {
    memset(b,0,16);b->pos=16;b->ok=1;b->data[0]='l';b->data[1]=(unsigned char)type;
    b->data[3]=1;set32(b->data+8,serial);
}
void kw_field(struct kw_buf *b,unsigned code,char type,const char *s) {
    if(!s || !*s)return;
    kw_align(b,8);kw_byte(b,code);kw_byte(b,1);kw_byte(b,(unsigned)type);kw_byte(b,0);
    kw_string(b,s,type=='g');
}
void kw_field_u32(struct kw_buf *b,unsigned code,uint32_t n) {
    kw_align(b,8);kw_byte(b,code);kw_byte(b,1);kw_byte(b,'u');kw_byte(b,0);kw_u32(b,n);
}
size_t kw_header_end(struct kw_buf *b) {
    if(!b->ok)return 0;
    set32(b->data+12,(uint32_t)(b->pos-16));kw_align(b,8);return b->ok?b->pos:0;
}
int kw_finish(struct kw_buf *b,size_t body) {
    if(!b->ok || !body || body>b->pos)return -1;
    set32(b->data+4,(uint32_t)(b->pos-body));return 0;
}
static int take(struct kw_reader *r,size_t a,size_t n,const unsigned char **p) {
    if(!r->ok)return -1;
    size_t pos=aligned(r->pos,a);
    if(pos>r->size || n>r->size-pos){r->ok=0;return -1;}
    if(p)*p=r->data+pos;
    r->pos=pos+n;return 0;
}
int kw_read_u32(struct kw_reader *r,uint32_t *v) {
    const unsigned char *p;if(take(r,4,4,&p)<0)return -1;
    *v=get32(p,r->little);return 0;
}
int kw_read_string(struct kw_reader *r,char *out,size_t cap,int sig) {
    const unsigned char *p;uint32_t n;
    if(sig){if(take(r,1,1,&p)<0)return -1;n=*p;}
    else if(kw_read_u32(r,&n)<0)return -1;
    if(take(r,1,(size_t)n+1,&p)<0 || p[n] || memchr(p,0,n) || n>=cap){r->ok=0;return -1;}
    memcpy(out,p,n+1);return 0;
}
static size_t type_end(const char *s,unsigned depth) {
    if(!*s || depth>16)return 0;
    if(strchr("ybnqiuxtdhsogv",*s))return 1;
    if(*s=='a') {size_t n=type_end(s+1,depth+1);return n?n+1:0;}
    if(*s=='(' || *s=='{') {
        char close=*s=='('?')':'}';size_t n=1;
        while(s[n] && s[n]!=close){size_t v=type_end(s+n,depth+1);if(!v)return 0;n+=v;}
        return s[n]==close?n+1:0;
    }
    return 0;
}
static size_t alignment(char t) {
    if(strchr("yvg",t))return 1;
    if(strchr("nq",t))return 2;
    if(strchr("xtd({",t))return 8;
    return 4;
}
static int skip_one(struct kw_reader *r,const char *s,unsigned depth) {
    const unsigned char *p;uint32_t n;
    if(depth>16 || !type_end(s,depth))return -1;
    char t=*s++;
    if(t=='s'||t=='o'||t=='g') {
        if(t=='g'){if(take(r,1,1,&p)<0)return -1;n=*p;}
        else if(kw_read_u32(r,&n)<0)return -1;
        if(take(r,1,(size_t)n+1,&p)<0 || p[n] || memchr(p,0,n))return -1;
        return 0;
    }
    if(t=='v') {
        char sig[256];if(kw_read_string(r,sig,sizeof sig,1)<0 || type_end(sig,0)!=strlen(sig))return -1;
        return skip_one(r,sig,depth+1);
    }
    if(t=='a') {
        if(kw_read_u32(r,&n)<0 || take(r,alignment(*s),0,NULL)<0 || n>r->size-r->pos)return -1;
        size_t end=r->pos+n;
        while(r->pos<end)if(skip_one(r,s,depth+1)<0 || r->pos>end)return -1;
        return 0;
    }
    if(t=='(' || t=='{') {
        if(take(r,8,0,NULL)<0)return -1;
        char close=t=='('?')':'}';
        while(*s && *s!=close){size_t ntype=type_end(s,depth+1);
            if(!ntype || skip_one(r,s,depth+1)<0)return -1;
            s+=ntype;}
        return *s==close?0:-1;
    }
    size_t size=t=='y'?1:strchr("nq",t)?2:strchr("xtd",t)?8:4;
    return take(r,alignment(t),size,NULL);
}
int kw_skip(struct kw_reader *r,const char *sig){return skip_one(r,sig,0);}
int kw_read_actions(struct kw_reader *r,char actions[][2][64],size_t max) {
    uint32_t n;if(kw_read_u32(r,&n)<0 || n>r->size-r->pos)return -1;
    size_t end=r->pos+n,count=0;
    while(r->pos<end) {
        char key[64],label[64];
        if(kw_read_string(r,key,sizeof key,0)<0 || kw_read_string(r,label,sizeof label,0)<0 || r->pos>end)return -1;
        if(count<max){strcpy(actions[count][0],key);strcpy(actions[count][1],label);count++;}
    }
    return r->pos==end?(int)count:-1;
}
int kw_parse(const unsigned char *p,size_t size,struct kw_message *m) {
    if(size<16 || (p[0]!='l' && p[0]!='B') || p[3]!=1 || p[1]<1 || p[1]>4)return -1;
    memset(m,0,sizeof *m);int le=p[0]=='l';m->type=p[1];m->flags=p[2];m->serial=get32(p+8,le);
    uint32_t n=get32(p+4,le),h=get32(p+12,le);
    if(!m->serial || h>4096 || aligned(16+(size_t)h,8)>size ||
       n!=size-aligned(16+(size_t)h,8))return -1;
    struct kw_reader r={p,16+(size_t)h,16,le,1};
    while(r.pos<r.size) {
        const unsigned char *f;
        if(take(&r,8,4,&f)<0 || f[1]!=1 || f[3])return -1;
        char t=(char)f[2],value[256];unsigned code=f[0];
        if(t=='u') {uint32_t v;if(kw_read_u32(&r,&v)<0)return -1;if(code==5)m->reply=v;}
        else if(t=='s'||t=='o'||t=='g') {
            if(kw_read_string(&r,value,sizeof value,t=='g')<0)return -1;
            char *out=code==1?m->path:code==2?m->interface:code==3?m->member:
                      code==7?m->sender:code==8?m->signature:NULL;
            if(out)strcpy(out,value);
        } else return -1;
    }
    m->body=(struct kw_reader){p+aligned(16+(size_t)h,8),n,0,le,1};return 0;
}
static int transfer(int fd,void *buf,size_t n,int writing) {
    unsigned char *p=buf;
    while(n) {
        ssize_t k=writing?write(fd,p,n):read(fd,p,n);
        if(k<0 && errno==EINTR)continue;
        if(k<=0)return -1;
        p+=k;n-=(size_t)k;
    }
    return 0;
}
int kw_send(int fd,const struct kw_buf *b){return b->ok?transfer(fd,(void *)b->data,b->pos,1):-1;}
int kw_receive(int fd,unsigned char *buf,size_t cap,struct kw_message *m) {
    if(cap<16 || transfer(fd,buf,16,0)<0 || (buf[0]!='l' && buf[0]!='B'))return -1;
    int le=buf[0]=='l';uint32_t n=get32(buf+4,le),h=get32(buf+12,le);
    if(h>4096 || n>cap || aligned(16+(size_t)h,8)>cap-n)return -1;
    size_t total=aligned(16+(size_t)h,8)+n;
    if(transfer(fd,buf+16,total-16,0)<0)return -1;
    return kw_parse(buf,total,m);
}
uint32_t kw_serial(void) {static uint32_t seq;return ++seq?seq:++seq;}
int kw_connect(void) {
    int fd=-1;
    struct sockaddr_un addr={0};addr.sun_family=AF_UNIX;
    const char *env=getenv("DBUS_SESSION_BUS_ADDRESS");
#ifdef KILONS_DBUS_HOST_TEST
    const char *port=getenv("KILONS_DBUS_TEST_PORT");
    if(port) {
        fd=socket(AF_INET,SOCK_STREAM,0);if(fd<0)return -1;
        struct sockaddr_in a={.sin_family=AF_INET,.sin_addr.s_addr=htonl(INADDR_LOOPBACK),
                             .sin_port=htons((unsigned short)strtoul(port,NULL,10))};
        if(connect(fd,(struct sockaddr *)&a,sizeof a)<0)goto fail;
    } else
#endif
    {
        fd=socket(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0);if(fd<0)return -1;
        if(!env || strncmp(env,"unix:path=",10))goto fail;
        const char *path=env+10;size_t n=strcspn(path,",;");
        if(!n || n>=sizeof addr.sun_path)goto fail;
        memcpy(addr.sun_path,path,n);
        if(connect(fd,(struct sockaddr *)&addr,sizeof addr)<0)goto fail;
    }
    char uid[32],auth[128],line[128];snprintf(uid,sizeof uid,"%u",getuid());
    const char hex[]="0123456789abcdef";size_t pos=0;
    auth[pos++]=0;memcpy(auth+pos,"AUTH EXTERNAL ",14);pos+=14;
    for(size_t i=0;uid[i];i++){unsigned char c=(unsigned char)uid[i];auth[pos++]=hex[c>>4];auth[pos++]=hex[c&15];}
    auth[pos++]='\r';auth[pos++]='\n';
    if(transfer(fd,auth,pos,1)<0)goto fail;
    pos=0;while(pos+1<sizeof line) {
        if(transfer(fd,line+pos,1,0)<0)goto fail;
        if(++pos>=2 && line[pos-2]=='\r' && line[pos-1]=='\n')break;
    }
    line[pos]=0;
    if(strncmp(line,"OK ",3) || transfer(fd,(void *)"BEGIN\r\n",7,1)<0)goto fail;
    return fd;
fail:
    if(fd>=0)close(fd);
    return -1;
}
