#include "client.h"
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <errno.h>
#include <string.h>
static int send_all(int fd,const void *buf,size_t n) {
    const unsigned char *p=buf;
    while(n) {
        ssize_t r=send(fd,p,n,MSG_NOSIGNAL);
        if(r<0 && errno==EINTR)continue;
        if(r<=0)return -1;
        p+=r;n-=(size_t)r;
    }
    return 0;
}
static int message(int fd,unsigned type,int a,int b,int c,int d,const void *payload,size_t n) {
    struct kg_message h={KG_MAGIC,type,a,b,c,d,(uint32_t)n};
    return send_all(fd,&h,sizeof h)<0 || (n && send_all(fd,payload,n)<0)?-1:0;
}
static int socket_address(struct sockaddr_un *addr) {
    const char *path=kg_socket_path();
    size_t length=strlen(path);
    if(!length || length>=sizeof addr->sun_path)return -1;
    memset(addr,0,sizeof *addr);addr->sun_family=AF_UNIX;
    memcpy(addr->sun_path,path,length+1);return 0;
}
static int read_all(int fd,void *buf,size_t n) {
    char *p=buf;
    while(n) {
        ssize_t r=recv(fd,p,n,0);
        if(r<0 && errno==EINTR)continue;
        if(r<=0)return -1;
        p+=r;n-=(size_t)r;
    }
    return 0;
}
/* Clipboard requests use a separate connection, so replies cannot interleave
 * with window events. Only bounded UTF-8 text is exchanged. */
static int clipboard_request(unsigned type,const char *src,size_t length,
                             char *dst,size_t capacity,size_t *actual,uint32_t *generation) {
    if(length>KG_CLIPBOARD_MAX || (length && !src) || !generation)return -1;
    int fd=socket(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0);
    if(fd<0)return -1;
    struct sockaddr_un addr;struct kg_message reply;
    if(socket_address(&addr)<0 || connect(fd,(struct sockaddr *)&addr,sizeof addr)<0 ||
       message(fd,type,0,0,0,0,src,length)<0 || read_all(fd,&reply,sizeof reply)<0 ||
       reply.magic!=KG_MAGIC || reply.type!=KG_CLIPBOARD_REPLY ||
       reply.bytes>KG_CLIPBOARD_MAX || (type==KG_CLIPBOARD_SET && reply.bytes))goto fail;
    if(reply.bytes>capacity || (reply.bytes && !dst))goto fail;
    if(read_all(fd,dst,reply.bytes)<0)goto fail;
    *generation=(uint32_t)reply.a;
    if(actual)*actual=reply.bytes;
    close(fd);return 0;
fail:
    close(fd);return -1;
}
int kg_clipboard_get(char *dst,size_t capacity,size_t *length,uint32_t *generation) {
    if(!length || (!dst && capacity))return -1;
    return clipboard_request(KG_CLIPBOARD_GET,NULL,0,dst,capacity,length,generation);
}
int kg_clipboard_set(const char *src,size_t length,uint32_t *generation) {
    return clipboard_request(KG_CLIPBOARD_SET,src,length,NULL,0,NULL,generation);
}
int kg_client_open(struct kg_client *c,const char *title,int w,int h) {
    if(!c || !title || w<1 || h<1 || w>KG_MAX_W || h>KG_MAX_H)return -1;
    *c=(struct kg_client){.fd=-1};
    size_t len=strlen(title);if(len>KG_TITLE)len=KG_TITLE;
    int fd=socket(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0);
    if(fd<0)return -1;
    struct sockaddr_un addr;
    if(socket_address(&addr)<0 || connect(fd,(struct sockaddr *)&addr,sizeof addr)<0 ||
       message(fd,KG_CREATE,w,h,0,0,title,len)<0){close(fd);return -1;}
    c->fd=fd;return 0;
}
int kg_client_activate(struct kg_client *c) {
    if(!c || c->fd<0)return -1;
    return message(c->fd,KG_ACTIVATE,0,0,0,0,NULL,0);
}
int kg_client_move(struct kg_client *c,int x,int y) {
    if(!c || c->fd<0)return -1;
    return message(c->fd,KG_MOVE,x,y,0,0,NULL,0);
}
int kg_client_resize(struct kg_client *c,int w,int h) {
    if(!c || c->fd<0 || w<1 || h<1 || w>KG_MAX_W || h>KG_MAX_H)return -1;
    return message(c->fd,KG_RESIZE,w,h,0,0,NULL,0);
}
/* Query uses a short-lived connection. The server replies before closing. */
int kg_client_screen(int *w,int *h) {
    if(!w || !h)return -1;
    int fd=socket(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0);
    if(fd<0)return -1;
    struct sockaddr_un addr;
    struct kg_message reply;size_t n=0;
    if(socket_address(&addr)<0 || connect(fd,(struct sockaddr *)&addr,sizeof addr)<0 || message(fd,KG_QUERY,0,0,0,0,NULL,0)<0)goto fail;
    while(n<sizeof reply) {
        ssize_t r=recv(fd,(char *)&reply+n,sizeof reply-n,0);
        if(r<0 && errno==EINTR)continue;
        if(r<=0)goto fail;
        n+=(size_t)r;
    }
    close(fd);
    if(reply.magic!=KG_MAGIC || reply.type!=KG_EVENT_SCREEN || reply.bytes || reply.a<1 || reply.b<1)return -1;
    *w=reply.a;*h=reply.b;return 0;
fail:
    close(fd);return -1;
}
int kg_client_title(struct kg_client *c,const char *title) {
    if(!c || c->fd<0 || !title)return -1;
    size_t len=strlen(title);if(len>KG_TITLE)len=KG_TITLE;
    return message(c->fd,KG_TITLE_SET,0,0,0,0,title,len);
}
int kg_client_present(struct kg_client *c,struct kg_surface s,struct kg_rect r) {
    if(!c || c->fd<0 || !s.pixels || s.width<1 || s.height<1 ||
       s.width>KG_MAX_W || s.height>KG_MAX_H || s.stride<s.width)return -1;
    r=kg_clip(r,(struct kg_rect){0,0,s.width,s.height});
    uint32_t tile[KG_TILE_W*KG_TILE_H];
    for(int y=r.y;y<r.y+r.h;y+=KG_TILE_H)for(int x=r.x;x<r.x+r.w;x+=KG_TILE_W) {
        int w=r.x+r.w-x;if(w>KG_TILE_W)w=KG_TILE_W;
        int h=r.y+r.h-y;if(h>KG_TILE_H)h=KG_TILE_H;
        for(int j=0;j<h;j++)for(int i=0;i<w;i++)tile[j*w+i]=s.pixels[(y+j)*s.stride+x+i];
        if(message(c->fd,KG_TILE,x,y,w,h,tile,(size_t)w*h*4)<0)return -1;
    }
    return 0;
}
int kg_client_event(struct kg_client *c,struct kg_message *out) {
    if(!c || c->fd<0 || !out)return -1;
    while(c->received<sizeof c->pending) {
        ssize_t n=recv(c->fd,(char *)&c->pending+c->received,sizeof c->pending-c->received,MSG_DONTWAIT);
        if(n<0 && errno==EINTR)continue;
        if(n<0 && (errno==EAGAIN || errno==EWOULDBLOCK))return 0;
        if(n<=0)return -1;
        c->received+=(size_t)n;
    }
    if(c->pending.magic!=KG_MAGIC || c->pending.bytes)return -1;
    *out=c->pending;c->received=0;return 1;
}
void kg_client_close(struct kg_client *c) {
    if(c && c->fd>=0){close(c->fd);c->fd=-1;c->received=0;}
}
