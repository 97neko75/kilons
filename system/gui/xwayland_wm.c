/* Minimal X11 window manager for Xwayland's private -wm connection.
 * The X11 and Wayland streams are independent. Associations are retried until
 * the matching wl_surface exists. Only the registered Xwayland peer may bind.
 */
#include "xwayland_wm.h"
#include "wayland_server.h"
#include <errno.h>
#include <stdio.h>
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>

#define XWM_WINDOWS 128
#define XWM_BUFFER 65536
#define XWM_REQUESTS 32
enum { A_WM_S0, A_SURFACE, A_SURFACE_SERIAL, A_WM_NAME, A_NET_NAME, A_WM_PROTOCOLS,
       A_WM_DELETE, A_UTF8, A_COUNT };
static const char *const names[A_COUNT]={
    "WM_S0","WL_SURFACE_ID","WL_SURFACE_SERIAL","WM_NAME","_NET_WM_NAME","WM_PROTOCOLS",
    "WM_DELETE_WINDOW","UTF8_STRING"
};
struct xwindow {
    uint32_t id,surface;
    uint64_t serial;
    int associated,mapped;
    char title[64];
};
struct pending {uint16_t seq;uint32_t window;int kind;};
struct kxwm {
    struct kwl_server *wayland;
    int fd,ready,configured,failed;
    uint32_t root,owner,atoms[A_COUNT];
    unsigned composite;
    uint16_t seq,init_seq[A_COUNT+1];
    unsigned char in[XWM_BUFFER],out[XWM_BUFFER];
    size_t in_size,out_size,out_sent;
    struct xwindow windows[XWM_WINDOWS];
    struct pending pending[XWM_REQUESTS];
};
static uint16_t u16(const unsigned char *p) {uint16_t v;memcpy(&v,p,2);return v;}
static uint32_t u32(const unsigned char *p) {uint32_t v;memcpy(&v,p,4);return v;}
static void p16(unsigned char *p,uint16_t v) {memcpy(p,&v,2);}
static void p32(unsigned char *p,uint32_t v) {memcpy(p,&v,4);}
static size_t padded(size_t n) {return (n+3U)&~(size_t)3U;}
static unsigned char *request(struct kxwm *w,unsigned op,unsigned detail,size_t bytes) {
    if(bytes<4 || bytes%4 || bytes>65535U*4U || w->out_size+bytes>sizeof w->out) {
        w->failed=1;return NULL;
    }
    unsigned char *p=w->out+w->out_size;
    memset(p,0,bytes);p[0]=(unsigned char)op;p[1]=(unsigned char)detail;
    p16(p+2,(uint16_t)(bytes/4));w->out_size+=bytes;++w->seq;
    return p;
}
static struct xwindow *window(struct kxwm *w,uint32_t id,int create) {
    struct xwindow *empty=NULL;
    for(unsigned i=0;i<XWM_WINDOWS;i++) {
        if(w->windows[i].id==id && id)return &w->windows[i];
        if(!w->windows[i].id && !empty)empty=&w->windows[i];
    }
    if(create && id && empty){empty->id=id;return empty;}
    return NULL;
}
static void drop(struct kxwm *w,struct xwindow *v) {
    if(v->serial)kwl_xwayland_disassociate_serial(w->wayland,v->serial);
    else if(v->surface)kwl_xwayland_disassociate(w->wayland,v->surface);
    *v=(struct xwindow){0};
}
static void intern(struct kxwm *w,unsigned index) {
    size_t n=strlen(names[index]);
    unsigned char *p=request(w,16,0,8+padded(n));
    if(!p)return;
    p16(p+4,(uint16_t)n);memcpy(p+8,names[index],n);
    w->init_seq[index]=w->seq;
}
static void start_requests(struct kxwm *w) {
    for(unsigned i=0;i<A_COUNT;i++)intern(w,i);
    static const char ext[]="Composite";
    unsigned char *p=request(w,98,0,8+padded(sizeof ext-1));
    if(p) {p16(p+4,sizeof ext-1);memcpy(p+8,ext,sizeof ext-1);w->init_seq[A_COUNT]=w->seq;}
}
static void configure(struct kxwm *w) {
    if(w->configured || !w->composite || !w->atoms[A_WM_S0])return;
    /* Select root redirection before claiming WM_S0. Xwayland starts its
     * listening sockets once the selection is claimed. */
    unsigned char *p=request(w,2,0,16);
    if(!p)return;
    p32(p+4,w->root);p32(p+8,1U<<11);
    p32(p+12,(1U<<20)|(1U<<19)|(1U<<22));
    p=request(w,w->composite,0,12); /* Composite QueryVersion 0.4 */
    if(!p)return;
    p32(p+4,0);p32(p+8,4);
    p=request(w,w->composite,2,12); /* RedirectSubwindows, manual */
    if(!p)return;
    p32(p+4,w->root);p[8]=1;
    p=request(w,1,0,32); /* Create a private InputOnly selection owner */
    if(!p)return;
    p32(p+4,w->owner);p32(p+8,w->root);
    p16(p+16,1);p16(p+18,1);p16(p+22,2);
    p=request(w,22,0,16); /* SetSelectionOwner */
    if(!p)return;
    p32(p+4,w->owner);p32(p+8,w->atoms[A_WM_S0]);
    w->configured=1;
}
static void map(struct kxwm *w,uint32_t id) {
    struct xwindow *v=window(w,id,1);
    if(!v){w->failed=1;return;}
    unsigned char *p=request(w,8,0,8);
    if(p){p32(p+4,id);v->mapped=1;}
}
static void title_request(struct kxwm *w,uint32_t id,uint32_t property) {
    struct pending *slot=NULL;
    for(unsigned i=0;i<XWM_REQUESTS;i++)if(!w->pending[i].kind){slot=&w->pending[i];break;}
    if(!slot)return;
    unsigned char *p=request(w,20,0,24);
    if(!p)return;
    p32(p+4,id);p32(p+8,property);p32(p+20,16);
    *slot=(struct pending){w->seq,id,property==w->atoms[A_NET_NAME]?2:1};
}
static void configure_request(struct kxwm *w,const unsigned char *e) {
    uint16_t mask=u16(e+28)&0x7fU;
    uint32_t values[7]={(uint32_t)(int32_t)(int16_t)u16(e+16),
        (uint32_t)(int32_t)(int16_t)u16(e+18),u16(e+20),u16(e+22),
        u16(e+24),u32(e+12),e[1]};
    unsigned n=0;
    for(unsigned i=0;i<7;i++)if(mask&(1U<<i))n++;
    unsigned char *p=request(w,12,0,12+4*n);
    if(!p)return;
    p32(p+4,u32(e+8));p16(p+8,mask);p+=12;
    for(unsigned i=0;i<7;i++)if(mask&(1U<<i)){p32(p,values[i]);p+=4;}
}
static void event(struct kxwm *w,const unsigned char *e) {
    unsigned type=e[0]&127U;
    if(type==20)map(w,u32(e+8)); /* MapRequest */
    else if(type==23)configure_request(w,e);
    else if(type==17 || type==18) { /* DestroyNotify / UnmapNotify */
        struct xwindow *v=window(w,u32(e+8),0);
        if(v)drop(w,v);
    } else if(type==28) { /* PropertyNotify */
        struct xwindow *v=window(w,u32(e+4),0);
        uint32_t atom=u32(e+8);
        if(v && (atom==w->atoms[A_WM_NAME] || atom==w->atoms[A_NET_NAME]))
            title_request(w,v->id,atom);
    } else if(type==33 && e[1]==32 &&
              (u32(e+8)==w->atoms[A_SURFACE] || u32(e+8)==w->atoms[A_SURFACE_SERIAL])) {
        int modern=u32(e+8)==w->atoms[A_SURFACE_SERIAL];
        uint32_t id=u32(e+4),surface=u32(e+12);
        uint64_t serial=modern?((uint64_t)u32(e+16)<<32)|surface:0;
        struct xwindow *v=window(w,id,1);
        if(!v || (!serial && !surface)){w->failed=1;return;}
        if(v->serial)kwl_xwayland_disassociate_serial(w->wayland,v->serial);
        else if(v->surface)kwl_xwayland_disassociate(w->wayland,v->surface);
        v->serial=serial;v->surface=modern?0:surface;v->associated=0;
        title_request(w,id,w->atoms[A_NET_NAME]);title_request(w,id,w->atoms[A_WM_NAME]);
    }
}
static void reply(struct kxwm *w,const unsigned char *e,size_t size) {
    uint16_t seq=u16(e+2);
    for(unsigned i=0;i<A_COUNT;i++)if(seq==w->init_seq[i]) {
        w->atoms[i]=u32(e+8);return;
    }
    if(seq==w->init_seq[A_COUNT]) {
        if(!e[8] || !e[9]){w->failed=1;return;}
        w->composite=e[9];configure(w);return;
    }
    for(unsigned i=0;i<XWM_REQUESTS;i++)if(w->pending[i].kind && w->pending[i].seq==seq) {
        struct pending q=w->pending[i];w->pending[i]=(struct pending){0};
        struct xwindow *v=window(w,q.window,0);
        uint32_t n=u32(e+16);
        if(v && e[1]==8 && n && n<=size-32 && (q.kind==2 || !v->title[0])) {
            if(n>=sizeof v->title)n=sizeof v->title-1;
            memcpy(v->title,e+32,n);v->title[n]=0;
            if(v->associated)kwl_xwayland_associate(w->wayland,v->surface,v->title);
        }
        return;
    }
}
static int parse(struct kxwm *w) {
    size_t pos=0;
    if(!w->ready) {
        if(w->in_size<8)return 0;
        size_t n=8U+(size_t)u16(w->in+6)*4U;
        if(w->in_size<n)return 0;
        if(w->in[0]!=1 || n<40){w->failed=1;return -1;}
        const unsigned char *b=w->in+8;
        size_t root=32U+padded(u16(b+16))+(size_t)b[21]*8U;
        if(root+40U>n-8U){w->failed=1;return -1;}
        w->root=u32(b+root);
        uint32_t base=u32(b+4),mask=u32(b+8);
        if(!w->root || !mask){w->failed=1;return -1;}
        w->owner=base|(mask&(~mask+1U));w->ready=1;pos=n;
        start_requests(w);
    }
    while(w->in_size-pos>=32) {
        const unsigned char *e=w->in+pos;
        size_t n=32;
        if(e[0]==1 || (e[0]&127U)==35)n+=(size_t)u32(e+4)*4U;
        if(n>sizeof w->in){w->failed=1;return -1;}
        if(w->in_size-pos<n)break;
        if(e[0]==0) {
            uint16_t seq=u16(e+2);
            int optional=0;
            for(unsigned i=0;i<XWM_REQUESTS;i++)if(w->pending[i].kind && w->pending[i].seq==seq) {
                w->pending[i]=(struct pending){0};optional=1;
            }
            if(!optional){fprintf(stderr,"xwm: X error code=%u sequence=%u major=%u\n",e[1],seq,e[10]);w->failed=1;return -1;}
        } else if(e[0]==1)reply(w,e,n);
        else event(w,e);
        pos+=n;
    }
    if(pos){memmove(w->in,w->in+pos,w->in_size-pos);w->in_size-=pos;}
    return w->failed?-1:0;
}
struct kxwm *kxwm_create(struct kwl_server *server,int fd,const void *cookie,size_t n) {
    if(!server || fd<0 || n>256 || (n && !cookie)){errno=EINVAL;return NULL;}
    struct kxwm *w=calloc(1,sizeof *w);
    if(!w)return NULL;
    int flags=fcntl(fd,F_GETFL);
    if(flags<0 || fcntl(fd,F_SETFL,flags|O_NONBLOCK)<0) {free(w);return NULL;}
    w->wayland=server;w->fd=fd;
    static const char auth[]="MIT-MAGIC-COOKIE-1";
    size_t a=n?sizeof auth-1:0;
    w->out[0]='l';p16(w->out+2,11);p16(w->out+6,(uint16_t)a);p16(w->out+8,(uint16_t)n);
    if(a)memcpy(w->out+12,auth,a);
    if(n)memcpy(w->out+12+padded(a),cookie,n);
    w->out_size=12+padded(a)+padded(n);
    return w;
}
void kxwm_destroy(struct kxwm *w) {
    if(!w)return;
    for(unsigned i=0;i<XWM_WINDOWS;i++)if(w->windows[i].id)drop(w,&w->windows[i]);
    close(w->fd);free(w);
}
struct pollfd kxwm_pollfd(const struct kxwm *w) {
    return (struct pollfd){w?w->fd:-1,(short)(POLLIN|(w && w->out_sent<w->out_size?POLLOUT:0)),0};
}
int kxwm_dispatch(struct kxwm *w,short ev) {
    if(!w || w->failed || (ev&(POLLERR|POLLNVAL|POLLHUP)))return -1;
    if(ev&POLLOUT) {
        while(w->out_sent<w->out_size) {
            ssize_t n=send(w->fd,w->out+w->out_sent,w->out_size-w->out_sent,MSG_NOSIGNAL);
            if(n<0 && errno==EINTR)continue;
            if(n<0 && (errno==EAGAIN || errno==EWOULDBLOCK))break;
            if(n<=0)return -1;
            w->out_sent+=(size_t)n;
        }
        if(w->out_sent==w->out_size)w->out_sent=w->out_size=0;
    }
    if(ev&POLLIN) {
        for(;;) {
            if(w->in_size==sizeof w->in)return -1;
            ssize_t n=recv(w->fd,w->in+w->in_size,sizeof w->in-w->in_size,0);
            if(n<0 && errno==EINTR)continue;
            if(n<0 && (errno==EAGAIN || errno==EWOULDBLOCK))break;
            if(n<=0)return -1;
            w->in_size+=(size_t)n;
            if(parse(w)<0)return -1;
        }
    }
    for(unsigned i=0;i<XWM_WINDOWS;i++) {
        struct xwindow *v=&w->windows[i];
        if((v->surface || v->serial) && !v->associated) {
            int rc=v->serial?kwl_xwayland_associate_serial(w->wayland,v->serial,v->title,&v->surface):
                             kwl_xwayland_associate(w->wayland,v->surface,v->title);
            if(rc<0)return -1;
            if(!rc)v->associated=1;
        }
    }
    return w->failed?-1:0;
}
int kxwm_close_window(struct kxwm *w,uint32_t surface) {
    if(!w || !w->configured)return -1;
    for(unsigned i=0;i<XWM_WINDOWS;i++) {
        struct xwindow *v=&w->windows[i];
        if(v->surface!=surface || !v->id)continue;
        /* Ask the X11 client to close through WM_DELETE_WINDOW. */
        unsigned char *p=request(w,25,0,44);
        if(!p)return -1;
        p32(p+4,v->id);p32(p+8,0);
        p[12]=33;p[13]=32;p32(p+16,v->id);p32(p+20,w->atoms[A_WM_PROTOCOLS]);
        p32(p+24,w->atoms[A_WM_DELETE]);return 0;
    }
    return -1;
}
int kxwm_resize_window(struct kxwm *w,uint32_t surface,unsigned width,unsigned height) {
    if(!w || !w->configured || !width || !height || width>65535 || height>65535)return -1;
    for(unsigned i=0;i<XWM_WINDOWS;i++) {
        struct xwindow *v=&w->windows[i];
        if(v->surface!=surface || !v->id)continue;
        unsigned char *p=request(w,12,0,20); /* ConfigureWindow */
        if(!p)return -1;
        p32(p+4,v->id);p16(p+8,(1U<<2)|(1U<<3));p32(p+12,width);p32(p+16,height);
        return 0;
    }
    return -1;
}
