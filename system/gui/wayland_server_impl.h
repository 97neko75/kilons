#ifndef KILONS_WAYLAND_SERVER_IMPL_H
#define KILONS_WAYLAND_SERVER_IMPL_H
#include "wayland_keymap.h"
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>

#if defined(KWL_PATH_FDS)
#define KWL_USE_PATH_FDS 1
#else
#define KWL_USE_PATH_FDS 0
#endif

#define KWL_OBJECT_LIMIT 512
#define KWL_FD_LIMIT 32
#define KWL_QUEUE_LIMIT (256U*1024U)
#define KWL_POOL_LIMIT (128U*1024U*1024U)
#define KWL_REGION_LIMIT 64
#define KWL_MSG_CAP 2048
#define KWL_INPUT_CAP 65536

enum kwl_kind {
    KWL_REGISTRY=1, KWL_COMPOSITOR, KWL_SURFACE, KWL_REGION, KWL_SHM,
    KWL_POOL, KWL_BUFFER, KWL_CALLBACK, KWL_SEAT, KWL_POINTER, KWL_KEYBOARD,
    KWL_OUTPUT, KWL_WM, KWL_POSITIONER, KWL_XSURFACE, KWL_TOPLEVEL,
    KWL_POPUP, KWL_FD_MANAGER, KWL_SUBCOMPOSITOR, KWL_SUBSURFACE,
    KWL_DATA_MANAGER, KWL_DATA_SOURCE, KWL_DATA_DEVICE, KWL_DATA_OFFER,
    KWL_XWAYLAND_SHELL, KWL_XWAYLAND_SURFACE
};
struct kwl_rect {int x,y,w,h;};
struct kwl_region {unsigned count;struct kwl_rect rect[KWL_REGION_LIMIT];};
struct kwl_pool {int fd,refs;uint32_t size;};
struct kwl_buffer {
    struct kwl_pool *pool;
    struct kwl_object *resource;
    int refs,offset,w,h,stride;
    uint32_t format;
};
struct kwl_position {
    int w,h,x,y,rw,rh,ox,oy;
    uint32_t anchor,gravity,adjust;
    int size_set,rect_set;
};
struct kwl_peer;
struct kwl_surface {
    struct kwl_peer *peer;
    struct kwl_object *resource,*xdg,*role,*xwl_role;
    uint64_t xwl_pending_serial,xwl_serial;
    struct kwl_buffer *pending,*current;
    struct kwl_region input,pending_input;
    int input_set,input_default,pending_default;
    int attached,damage,scale,pending_scale,transform,pending_transform;
    int token,role_kind,initial,configured,active,fullscreen,maximized,on_output,xwl_mapped;
    int width,height,geometry_set,gx,gy,gw,gh;
    int minw,minh,maxw,maxh,popup_x,popup_y,popup_w,popup_h;
    uint32_t configure_serial,serials[16];
    unsigned serial_count;
    struct kwl_surface *parent; /* xdg popup parent */
    struct kwl_surface *sub_parent, *sub_next;
    struct kwl_surface **stack, **next_stack;
    unsigned stack_count, next_count;
    int sub_sync, sub_x, sub_y, next_x, next_y;
    uint32_t *pixels, *cached_pixels;
    int cached_w, cached_h, cached_valid, cached_input_set, cached_default, cached_replace;
    struct kwl_region cached_input;
    int origin_x, origin_y;
    char title[64];
};
#define KWL_MIME_LIMIT 8
#define KWL_MIME_LENGTH 128
struct kwl_source {
    unsigned count;
    int used;
    char mime[KWL_MIME_LIMIT][KWL_MIME_LENGTH];
};
struct kwl_object {
    struct kwl_peer *peer;
    uint32_t id,version;
    enum kwl_kind kind;
    struct kwl_object *next;
    struct kwl_surface *surface;
    void *data;
    struct kwl_region region;
    struct kwl_position position;
    char path[64];
    uint32_t mods_sent,locked_sent;
    uint32_t selection_serial;
};
struct kwl_packet {
    struct kwl_packet *next;
    size_t size,sent;
    int fd;
    unsigned char bytes[];
};
struct kwl_peer {
    struct kwl_server *server;
    int fd,closing,xwayland;
    struct kwl_object *objects;
    unsigned object_count;
    unsigned char *input;
    size_t have,capacity;
    int fds[KWL_FD_LIMIT];
    unsigned fd_count;
    struct kwl_packet *head,*tail;
    size_t queued;
    uint32_t last_press,selection_serial,next_server_id;
    uint64_t last_xwl_serial;
    struct kwl_surface *press_surface;
};
struct kwl_server {
    struct kwl_ops ops;
    void *data;
    int width,height,listener;
    char path[sizeof(((struct sockaddr_un *)0)->sun_path)];
    struct kwl_peer peers[KWL_MAX_CLIENTS];
    uint32_t serial,mods,locked;
    unsigned char keys[256];
    struct kwl_surface *keyboard,*pointer,*cursor,*grab;
    struct kwl_object *selection;
    unsigned buttons;
    int hot_x,hot_y;
    int px,py;
};
struct kwl_msg {unsigned char bytes[KWL_MSG_CAP];size_t size;int bad;};
struct kwl_reader {const unsigned char *p;size_t left;int bad;};

static uint32_t kwl_word(const void *p) {uint32_t v;memcpy(&v,p,4);return v;}
static void kwl_put(struct kwl_msg *m,uint32_t v) {
    if(m->size+4>sizeof m->bytes){m->bad=1;return;}
    memcpy(m->bytes+m->size,&v,4);m->size+=4;
}
static struct kwl_msg kwl_message(void) {
    struct kwl_msg m={{0},8,0};return m;
}
static void kwl_blob(struct kwl_msg *m,const void *p,size_t n) {
    size_t padded=(n+3)&~(size_t)3;
    if(n>KWL_MSG_CAP || padded>sizeof m->bytes-m->size){m->bad=1;return;}
    if(n)memcpy(m->bytes+m->size,p,n);
    memset(m->bytes+m->size+n,0,padded-n);m->size+=padded;
}
static void kwl_string(struct kwl_msg *m,const char *s) {
    size_t n=strlen(s)+1;kwl_put(m,(uint32_t)n);kwl_blob(m,s,n);
}
static void kwl_array(struct kwl_msg *m,const void *p,size_t n) {
    kwl_put(m,(uint32_t)n);kwl_blob(m,p,n);
}
static int kwl_emit_fd(struct kwl_peer *p,uint32_t id,uint32_t op,struct kwl_msg *m,int fd) {
    if(m->bad || p->closing==2 || p->queued+m->size>KWL_QUEUE_LIMIT) {
        if(fd>=0)close(fd);
        p->closing=2;return -1;
    }
    struct kwl_packet *q=malloc(sizeof *q+m->size);
    if(!q){if(fd>=0)close(fd);p->closing=2;return -1;}
    uint32_t word=KWL_VERSION_WORD(m->size,op);
    memcpy(m->bytes,&id,4);memcpy(m->bytes+4,&word,4);
    *q=(struct kwl_packet){.size=m->size,.fd=fd};
    memcpy(q->bytes,m->bytes,m->size);
    if(p->tail)p->tail->next=q;else p->head=q;
    p->tail=q;p->queued+=q->size;return 0;
}
static void kwl_emit(struct kwl_peer *p,uint32_t id,uint32_t op,struct kwl_msg *m) {
    (void)kwl_emit_fd(p,id,op,m,-1);
}
static void kwl_simple(struct kwl_peer *p,uint32_t id,uint32_t op) {
    struct kwl_msg m=kwl_message();kwl_emit(p,id,op,&m);
}
static uint32_t kwl_serial(struct kwl_server *s) {
    if(++s->serial==0)++s->serial;
    return s->serial;
}
static uint32_t kwl_read(struct kwl_reader *r) {
    if(r->left<4){r->bad=1;return 0;}
    uint32_t n=kwl_word(r->p);r->p+=4;r->left-=4;return n;
}
static const char *kwl_read_string(struct kwl_reader *r) {
    uint32_t n=kwl_read(r);
    size_t padded=((size_t)n+3)&~(size_t)3;
    if(!n || padded>r->left || r->p[n-1]!=0 || memchr(r->p,0,n-1)){
        r->bad=1;return "";
    }
    const char *s=(const char *)r->p;r->p+=padded;r->left-=padded;return s;
}
static int kwl_end(struct kwl_reader *r) {return !r->bad && !r->left;}
static struct kwl_object *kwl_find(struct kwl_peer *p,uint32_t id) {
    for(struct kwl_object *o=p->objects;o;o=o->next)if(o->id==id)return o;
    return NULL;
}
static struct kwl_object *kwl_new(struct kwl_peer *p,uint32_t id,enum kwl_kind kind,uint32_t version) {
    if(id<2 || id>KWL_CLIENT_ID_MAX || kwl_find(p,id) || p->object_count>=KWL_OBJECT_LIMIT)return NULL;
    struct kwl_object *o=calloc(1,sizeof *o);
    if(!o)return NULL;
    o->peer=p;o->id=id;o->kind=kind;o->version=version;o->next=p->objects;p->objects=o;p->object_count++;
    return o;
}
static void kwl_delete_id(struct kwl_peer *p,uint32_t id) {
    if(p->closing==2)return;
    struct kwl_msg m=kwl_message();kwl_put(&m,id);kwl_emit(p,1,1,&m);
}
static void kwl_pool_unref(struct kwl_pool *p) {
    if(p && --p->refs==0){close(p->fd);free(p);}
}
static void kwl_buffer_unref(struct kwl_buffer *b) {
    if(b && --b->refs==0){kwl_pool_unref(b->pool);free(b);}
}
static void kwl_buffer_ref(struct kwl_buffer *b) {if(b)b->refs++;}
static struct kwl_object *kwl_server_object(struct kwl_peer *p,enum kwl_kind kind) {
    if(p->object_count>=KWL_OBJECT_LIMIT)return NULL;
    uint32_t id=p->next_server_id;
    if(id<UINT32_C(0xff000000))id=UINT32_C(0xff000000);
    uint32_t start=id;
    while(kwl_find(p,id)) {
        id=id==UINT32_MAX?UINT32_C(0xff000000):id+1;
        if(id==start)return NULL;
    }
    struct kwl_object *o=calloc(1,sizeof *o);
    if(!o)return NULL;
    o->peer=p;o->id=id;o->kind=kind;o->version=1;o->next=p->objects;
    p->objects=o;p->object_count++;
    p->next_server_id=id==UINT32_MAX?UINT32_C(0xff000000):id+1;
    return o;
}
static void kwl_selection_send(struct kwl_peer *p,struct kwl_object *device) {
    struct kwl_object *src=p->server->selection;
    if(!src) {
        struct kwl_msg m=kwl_message();kwl_put(&m,0);kwl_emit(p,device->id,5,&m);return;
    }
    struct kwl_object *offer=kwl_server_object(p,KWL_DATA_OFFER);
    if(!offer){p->closing=2;return;}
    offer->data=src;
    struct kwl_msg m=kwl_message();kwl_put(&m,offer->id);kwl_emit(p,device->id,0,&m);
    struct kwl_source *data=src->data;
    for(unsigned i=0;i<data->count;i++) {
        m=kwl_message();kwl_string(&m,data->mime[i]);kwl_emit(p,offer->id,0,&m);
    }
    m=kwl_message();kwl_put(&m,offer->id);kwl_emit(p,device->id,5,&m);
}
static void kwl_selection_notify(struct kwl_server *server) {
    struct kwl_peer *p=server->keyboard?server->keyboard->peer:NULL;
    if(!p || p->closing)return;
    for(struct kwl_object *o=p->objects;o;o=o->next)
        if(o->kind==KWL_DATA_DEVICE)kwl_selection_send(p,o);
}
/* A selection offer expires as soon as focus or the source changes. */
static void kwl_offers_invalidate(struct kwl_peer *p,struct kwl_object *src) {
    for(struct kwl_object *o=p->objects;o;o=o->next)
        if(o->kind==KWL_DATA_OFFER && (!src || o->data==src))o->data=NULL;
}
static void kwl_source_clear(struct kwl_object *src,int cancel,int notify) {
    struct kwl_server *server=src->peer->server;
    if(server->selection==src) {
        server->selection=NULL;
        for(unsigned i=0;i<KWL_MAX_CLIENTS;i++)kwl_offers_invalidate(&server->peers[i],src);
        if(cancel && !src->peer->closing)kwl_simple(src->peer,src->id,2);
        if(notify)kwl_selection_notify(server);
    }
}
static void kwl_drop(struct kwl_peer *,struct kwl_object *);
static int kwl_refresh_root(struct kwl_surface *);
static int kwl_apply_desync(struct kwl_surface *);
static void kwl_sub_detach(struct kwl_surface *);
static void kwl_surface_outputs(struct kwl_surface *,int);
static struct kwl_surface *kwl_root(struct kwl_surface *s) {
    while(s && s->sub_parent)s=s->sub_parent;
    return s;
}
static int kwl_synced(struct kwl_surface *s) {
    for(;s && s->sub_parent;s=s->sub_parent)if(s->sub_sync)return 1;
    return 0;
}
static void kwl_unmap(struct kwl_surface *s) {
    struct kwl_server *server=s->peer->server;
    kwl_surface_outputs(s,0);
    if(s->peer->press_surface==s){s->peer->press_surface=NULL;s->peer->last_press=0;}
    if(server->pointer==s)kwl_pointer_leave(server,s);
    if(server->grab==s){server->grab=NULL;server->buttons=0;}
    if(server->cursor==s){server->cursor=NULL;if(server->ops.cursor)server->ops.cursor(server->data,NULL,0,0,0,0);}
    if(server->keyboard==s)kwl_keyboard_focus(server,NULL);
    if(s->token && server->ops.unmap) {
        int token=s->token;s->token=0;server->ops.unmap(server->data,token);
    }
}
static void kwl_drop(struct kwl_peer *p,struct kwl_object *o) {
    if(!o)return;
    struct kwl_object **link=&p->objects;
    while(*link && *link!=o)link=&(*link)->next;
    if(!*link)return;
    *link=o->next;p->object_count--;
    if(o->kind==KWL_SURFACE && o->surface) {
        struct kwl_surface *s=o->surface;
        struct kwl_surface *root=s->sub_parent?kwl_root(s):NULL;
        if(s->sub_parent)kwl_sub_detach(s);
        while(s->next_count>1) {
            struct kwl_surface *child=NULL;
            for(unsigned j=0;j<s->next_count;j++)if(s->next_stack[j]!=s){child=s->next_stack[j];break;}
            if(!child)break;
            kwl_sub_detach(child);
        }
        kwl_unmap(s);
        if(root && !p->closing) (void)kwl_refresh_root(root);
        for(;;) {
            struct kwl_object *callback=NULL;
            for(struct kwl_object *q=p->objects;q;q=q->next)
                if(q->kind==KWL_CALLBACK && q->surface==s){callback=q;break;}
            if(!callback)break;
            kwl_drop(p,callback);
        }
        for(struct kwl_object *q=p->objects;q;q=q->next) {
            if(q->surface==s)q->surface=NULL;
            if(q->kind==KWL_SURFACE && q->surface && q->surface->parent==s)q->surface->parent=NULL;
        }
        kwl_buffer_unref(s->pending);kwl_buffer_unref(s->current);
        free(s->stack);free(s->next_stack);free(s->pixels);free(s->cached_pixels);free(s);
    } else if(o->kind==KWL_SUBSURFACE) {
        if(o->surface && o->surface->sub_parent) {
            struct kwl_surface *root=kwl_root(o->surface);
            kwl_sub_detach(o->surface);
            kwl_refresh_root(root);
        }
    } else if(o->kind==KWL_XWAYLAND_SURFACE) {
        if(o->surface && o->surface->xwl_role==o)o->surface->xwl_role=NULL;
    } else if(o->kind==KWL_XSURFACE) {
        if(o->surface && o->surface->xdg==o)o->surface->xdg=NULL;
    } else if(o->kind==KWL_TOPLEVEL || o->kind==KWL_POPUP) {
        if(o->surface && o->surface->role==o) {
            kwl_unmap(o->surface);o->surface->role=NULL;
        }
    } else if(o->kind==KWL_DATA_SOURCE) {
        kwl_source_clear(o,0,1);free(o->data);
    } else if(o->kind==KWL_POOL)kwl_pool_unref(o->data);
    else if(o->kind==KWL_BUFFER) {
        struct kwl_buffer *b=o->data;
        if(b){b->resource=NULL;kwl_buffer_unref(b);}
    } else if(o->kind==KWL_KEYBOARD && o->path[0])unlink(o->path);
    if(o->id<=KWL_CLIENT_ID_MAX)kwl_delete_id(p,o->id);
    free(o);
}
static void kwl_error(struct kwl_peer *p,uint32_t id,const char *message) {
    if(p->closing)return;
    struct kwl_msg m=kwl_message();kwl_put(&m,id);kwl_put(&m,1);kwl_string(&m,message);
    kwl_emit(p,1,0,&m);
    if(p->closing!=2)p->closing=1;
}
static struct kwl_object *kwl_kind(struct kwl_peer *p,uint32_t id,enum kwl_kind kind) {
    struct kwl_object *o=kwl_find(p,id);return o && o->kind==kind?o:NULL;
}
static int kwl_fd_push(struct kwl_peer *p,int fd) {
    if(p->fd_count==KWL_FD_LIMIT){close(fd);return -1;}
    p->fds[p->fd_count++]=fd;return 0;
}
static int kwl_fd_pop(struct kwl_peer *p) {
    if(!p->fd_count)return -1;
    int fd=p->fds[0];p->fd_count--;
    memmove(p->fds,p->fds+1,p->fd_count*sizeof p->fds[0]);return fd;
}
static int kwl_write_all(int fd,const void *buf,size_t n) {
    const unsigned char *s=buf;
    while(n) {
        ssize_t z=write(fd,s,n);
        if(z<0 && errno==EINTR)continue;
        if(z<=0)return -1;
        s+=z;n-=(size_t)z;
    }
    return 0;
}
static struct kwl_object *kwl_manager(struct kwl_peer *p) {
    for(struct kwl_object *o=p->objects;o;o=o->next)if(o->kind==KWL_FD_MANAGER)return o;
    return NULL;
}
static int kwl_keymap(struct kwl_peer *p,struct kwl_object *keyboard) {
    char path[]="/tmp/kilons-wl-XXXXXX";
    if(KWL_USE_PATH_FDS && !kwl_manager(p))return -1;
    int fd=mkstemp(path);
    if(fd<0)return -1;
    if(kwl_write_all(fd,kwl_keymap_text,sizeof kwl_keymap_text)<0 || lseek(fd,0,SEEK_SET)<0) {
        close(fd);unlink(path);return -1;
    }
    struct kwl_msg m=kwl_message();kwl_put(&m,KWL_KEYMAP_XKB_V1);kwl_put(&m,sizeof kwl_keymap_text);
    if(KWL_USE_PATH_FDS) {
        memcpy(keyboard->path,path,sizeof path);
        struct kwl_msg e=kwl_message();kwl_string(&e,path);
        kwl_emit(p,kwl_manager(p)->id,0,&e);
        close(fd);kwl_emit(p,keyboard->id,0,&m);
    } else {
        unlink(path);kwl_emit_fd(p,keyboard->id,0,&m,fd);
    }
    return 0;
}
static void kwl_pointer_frame_for(struct kwl_peer *p,struct kwl_object *o) {
    if(o->version>=5)kwl_simple(p,o->id,5);
}
static void kwl_modifiers(struct kwl_peer *p,struct kwl_object *o,uint32_t serial) {
    struct kwl_server *s=p->server;
    struct kwl_msg m=kwl_message();
    kwl_put(&m,serial);kwl_put(&m,s->mods);kwl_put(&m,0);kwl_put(&m,s->locked);kwl_put(&m,0);
    kwl_emit(p,o->id,4,&m);o->mods_sent=s->mods;o->locked_sent=s->locked;
}
static void kwl_keyboard_enter(struct kwl_peer *p,struct kwl_object *o,struct kwl_surface *s) {
    uint32_t keys[256];size_t n=0;
    for(unsigned i=0;i<256;i++)if(p->server->keys[i])keys[n++]=i;
    struct kwl_msg m=kwl_message();kwl_put(&m,kwl_serial(p->server));
    kwl_put(&m,s->resource->id);kwl_array(&m,keys,n*4);kwl_emit(p,o->id,1,&m);
    kwl_modifiers(p,o,kwl_serial(p->server));
}
static void kwl_pointer_enter_event(struct kwl_peer *p,struct kwl_object *o,struct kwl_surface *s) {
    struct kwl_msg m=kwl_message();kwl_put(&m,kwl_serial(p->server));kwl_put(&m,s->resource->id);
    kwl_put(&m,(uint32_t)((int64_t)p->server->px*256));kwl_put(&m,(uint32_t)((int64_t)p->server->py*256));
    kwl_emit(p,o->id,0,&m);kwl_pointer_frame_for(p,o);
}
static void kwl_configure(struct kwl_surface *s,int w,int h,int resizing) {
    if(!s || !s->xdg || !s->role)return;
    struct kwl_peer *p=s->peer;
    struct kwl_msg m=kwl_message();
    if(s->role_kind==1) {
        uint32_t states[4];size_t n=0;
        if(s->maximized)states[n++]=1;
        if(s->fullscreen)states[n++]=2;
        if(resizing)states[n++]=3;
        if(s->active)states[n++]=4;
        kwl_put(&m,(uint32_t)w);kwl_put(&m,(uint32_t)h);kwl_array(&m,states,n*4);
    } else {
        kwl_put(&m,(uint32_t)s->popup_x);kwl_put(&m,(uint32_t)s->popup_y);
        kwl_put(&m,(uint32_t)s->popup_w);kwl_put(&m,(uint32_t)s->popup_h);
    }
    kwl_emit(p,s->role->id,0,&m);
    uint32_t serial=kwl_serial(p->server);
    if(s->serial_count==16) {
        memmove(s->serials,s->serials+1,15*sizeof serial);s->serial_count--;
    }
    s->serials[s->serial_count++]=serial;s->configure_serial=serial;
    m=kwl_message();kwl_put(&m,serial);kwl_emit(p,s->xdg->id,0,&m);
}
void kwl_keyboard_focus(struct kwl_server *server,struct kwl_surface *s) {
    if(!server || server->keyboard==s)return;
    struct kwl_surface *old=server->keyboard;
    if(old) {
        struct kwl_peer *p=old->peer;
        kwl_offers_invalidate(p,NULL);
        p->selection_serial=0;
        for(struct kwl_object *o=p->objects;o;o=o->next)if(o->kind==KWL_KEYBOARD) {
            struct kwl_msg m=kwl_message();kwl_put(&m,kwl_serial(server));kwl_put(&m,old->resource->id);
            kwl_emit(p,o->id,2,&m);
        }
        old->active=0;
        if(old->initial && old->role_kind==1)kwl_configure(old,0,0,0);
    }
    server->keyboard=s;
    if(s) {
        kwl_selection_notify(server);
        s->active=1;
        if(s->initial && s->role_kind==1)kwl_configure(s,0,0,0);
        struct kwl_peer *p=s->peer;
        for(struct kwl_object *o=p->objects;o;o=o->next)if(o->kind==KWL_KEYBOARD)
            kwl_keyboard_enter(p,o,s);
    }
}
void kwl_key_state(struct kwl_server *server,uint32_t key,int value) {
    if(!server || key>=256 || (value!=0 && value!=1))return;
    int was=server->keys[key];server->keys[key]=(unsigned char)value;
    if(value && !was && key==58)server->locked^=2;
    if(value && !was && key==69)server->locked^=16;
    uint32_t mods=0;
    if(server->keys[42] || server->keys[54])mods|=1;
    if(server->keys[29] || server->keys[97])mods|=4;
    if(server->keys[56] || server->keys[100])mods|=8;
    if(server->keys[125] || server->keys[126])mods|=64;
    server->mods=mods;
}
void kwl_key_send(struct kwl_server *server,uint32_t key,int value,uint32_t time) {
    if(!server || !server->keyboard || key>=256 || (value!=0 && value!=1))return;
    struct kwl_peer *p=server->keyboard->peer;
    for(struct kwl_object *o=p->objects;o;o=o->next)if(o->kind==KWL_KEYBOARD) {
        uint32_t serial=kwl_serial(server);
        p->selection_serial=serial;
        struct kwl_msg m=kwl_message();kwl_put(&m,serial);kwl_put(&m,time);
        kwl_put(&m,key);kwl_put(&m,(uint32_t)value);kwl_emit(p,o->id,3,&m);
        if(o->mods_sent!=server->mods || o->locked_sent!=server->locked)kwl_modifiers(p,o,serial);
    }
}
void kwl_pointer_leave(struct kwl_server *server,struct kwl_surface *s) {
    if(!server || !s || server->pointer!=s)return;
    struct kwl_peer *p=s->peer;
    for(struct kwl_object *o=p->objects;o;o=o->next)if(o->kind==KWL_POINTER) {
        struct kwl_msg m=kwl_message();kwl_put(&m,kwl_serial(server));kwl_put(&m,s->resource->id);
        kwl_emit(p,o->id,1,&m);kwl_pointer_frame_for(p,o);
    }
    server->pointer=NULL;
    server->cursor=NULL;
    if(server->ops.cursor)server->ops.cursor(server->data,NULL,0,0,0,0);
}
void kwl_pointer_leave_root(struct kwl_server *server,struct kwl_surface *root) {
    if(server && server->pointer && kwl_root(server->pointer)==root)
        kwl_pointer_leave(server,server->pointer);
}
void kwl_pointer_enter(struct kwl_server *server,struct kwl_surface *s,int x,int y) {
    if(!server || !s)return;
    if(server->pointer && server->pointer!=s)kwl_pointer_leave(server,server->pointer);
    server->px=x;server->py=y;
    if(server->pointer==s)return;
    server->pointer=s;
    struct kwl_peer *p=s->peer;
    for(struct kwl_object *o=p->objects;o;o=o->next)if(o->kind==KWL_POINTER)
        kwl_pointer_enter_event(p,o,s);
}
void kwl_pointer_motion(struct kwl_server *server,int x,int y,uint32_t time) {
    if(!server)return;
    server->px=x;server->py=y;
    if(!server->pointer)return;
    struct kwl_peer *p=server->pointer->peer;
    for(struct kwl_object *o=p->objects;o;o=o->next)if(o->kind==KWL_POINTER) {
        struct kwl_msg m=kwl_message();kwl_put(&m,time);kwl_put(&m,(uint32_t)((int64_t)x*256));
        kwl_put(&m,(uint32_t)((int64_t)y*256));kwl_emit(p,o->id,2,&m);kwl_pointer_frame_for(p,o);
    }
}
void kwl_pointer_button(struct kwl_server *server,uint32_t button,int pressed,uint32_t time) {
    if(!server || !server->pointer)return;
    struct kwl_peer *p=server->pointer->peer;
    uint32_t serial=kwl_serial(server);
    unsigned bit=button>=0x110 && button<0x130?1u<<(button-0x110):0;
    if(pressed) {
        p->selection_serial=serial;
        if(!server->buttons)server->grab=server->pointer;
        server->buttons|=bit;p->last_press=serial;p->press_surface=server->pointer;
    } else {
        server->buttons&=~bit;
        if(!server->buttons)server->grab=NULL;
    }
    for(struct kwl_object *o=p->objects;o;o=o->next)if(o->kind==KWL_POINTER) {
        struct kwl_msg m=kwl_message();kwl_put(&m,serial);kwl_put(&m,time);
        kwl_put(&m,button);kwl_put(&m,!!pressed);kwl_emit(p,o->id,3,&m);kwl_pointer_frame_for(p,o);
    }
    if(!pressed){p->last_press=0;p->press_surface=NULL;}
}
void kwl_pointer_axis(struct kwl_server *server,int wheel,uint32_t time) {
    if(!server || !server->pointer || !wheel)return;
    struct kwl_peer *p=server->pointer->peer;
    for(struct kwl_object *o=p->objects;o;o=o->next)if(o->kind==KWL_POINTER) {
        struct kwl_msg m=kwl_message();
        if(o->version>=5){kwl_put(&m,0);kwl_emit(p,o->id,6,&m);m=kwl_message();}
        kwl_put(&m,time);kwl_put(&m,0);kwl_put(&m,(uint32_t)(-wheel*10*256));kwl_emit(p,o->id,4,&m);
        if(o->version>=5){m=kwl_message();kwl_put(&m,0);kwl_put(&m,(uint32_t)-wheel);kwl_emit(p,o->id,8,&m);}
        kwl_pointer_frame_for(p,o);
    }
}
void kwl_surface_close(struct kwl_server *server,struct kwl_surface *s) {
    (void)server;
    if(!s || !s->role)return;
    kwl_simple(s->peer,s->role->id,1);
}
void kwl_surface_configure(struct kwl_server *server,struct kwl_surface *s,int w,int h,int resizing) {
    (void)server;
    if(s && s->initial)kwl_configure(s,w,h,resizing);
}
static int kwl_rect_contains(struct kwl_rect r,int x,int y) {
    return r.w>0 && r.h>0 && x>=r.x && y>=r.y && (int64_t)x-r.x<r.w && (int64_t)y-r.y<r.h;
}
int kwl_surface_accepts(const struct kwl_surface *s,int x,int y) {
    if(!s || x<0 || y<0 || x>=s->width || y>=s->height)return 0;
    if(s->input_default)return 1;
    for(unsigned i=0;i<s->input.count;i++)if(kwl_rect_contains(s->input.rect[i],x,y))return 1;
    return 0;
}
/* A subsurface's coordinates are local to its parent. Stacking and positions
 * become effective when the parent state is applied. */
static struct kwl_surface *kwl_pick(struct kwl_surface *s,int64_t x,int64_t y,int *lx,int *ly) {
    if(!s || !s->pixels)return NULL;
    if(s->stack)for(unsigned i=s->stack_count;i>0;i--) {
        struct kwl_surface *c=s->stack[i-1];
        if(c==s) {
            if(x>=INT_MIN && x<=INT_MAX && y>=INT_MIN && y<=INT_MAX &&
               kwl_surface_accepts(s,(int)x,(int)y)) {
                *lx=(int)x;*ly=(int)y;return s;
            }
        } else {
            struct kwl_surface *hit=kwl_pick(c,x-c->sub_x,y-c->sub_y,lx,ly);
            if(hit)return hit;
        }
    }
    if(!s->stack && x>=0 && y>=0 && x<s->width && y<s->height &&
       kwl_surface_accepts(s,(int)x,(int)y)) {
        *lx=(int)x;*ly=(int)y;return s;
    }
    return NULL;
}
int kwl_surface_tree_accepts(struct kwl_surface *root,int x,int y) {
    if(!root)return 0;
    int lx=0,ly=0;
    return kwl_pick(root,(int64_t)x-root->origin_x,(int64_t)y-root->origin_y,&lx,&ly)!=NULL;
}
void kwl_pointer_route(struct kwl_server *server,struct kwl_surface *root,int x,int y,uint32_t time) {
    if(!server || !root)return;
    x-=root->origin_x;y-=root->origin_y;
    int lx=0,ly=0;
    struct kwl_surface *hit=NULL;
    if(server->grab && kwl_root(server->grab)==root) {
        int64_t gx=x,gy=y;
        for(struct kwl_surface *q=server->grab;q!=root && q;q=q->sub_parent) {
            gx-=q->sub_x;gy-=q->sub_y;
        }
        if(gx>=-32768 && gx<=32767 && gy>=-32768 && gy<=32767) {
            hit=server->grab;lx=(int)gx;ly=(int)gy;
        }
    }
    if(!hit)hit=kwl_pick(root,x,y,&lx,&ly);
    if(!hit) {
        if(server->pointer && kwl_root(server->pointer)==root)
            kwl_pointer_leave(server,server->pointer);
        return;
    }
    if(server->pointer!=hit)kwl_pointer_enter(server,hit,lx,ly);
    else kwl_pointer_motion(server,lx,ly,time);
}
static int kwl_region_add(struct kwl_region *r,struct kwl_rect a) {
    if(a.w<=0 || a.h<=0)return 0;
    if(r->count>=KWL_REGION_LIMIT)return -1;
    r->rect[r->count++]=a;return 0;
}
static int kwl_region_sub(struct kwl_region *r,struct kwl_rect b) {
    if(b.w<=0 || b.h<=0)return 0;
    struct kwl_region out={0};
    for(unsigned i=0;i<r->count;i++) {
        struct kwl_rect a=r->rect[i];
        int64_t l=a.x>b.x?a.x:b.x,t=a.y>b.y?a.y:b.y;
        int64_t ar=(int64_t)a.x+a.w,ab=(int64_t)a.y+a.h;
        int64_t br=(int64_t)b.x+b.w,bb=(int64_t)b.y+b.h;
        int64_t right=ar<br?ar:br,bottom=ab<bb?ab:bb;
        if(l>=right || t>=bottom){if(kwl_region_add(&out,a)<0)return -1;continue;}
        if(l>INT_MAX || t>INT_MAX || right>INT_MAX || bottom>INT_MAX)return -1;
        if(kwl_region_add(&out,(struct kwl_rect){a.x,a.y,a.w,(int)(t-a.y)})<0 ||
           kwl_region_add(&out,(struct kwl_rect){a.x,(int)bottom,a.w,(int)(ab-bottom)})<0 ||
           kwl_region_add(&out,(struct kwl_rect){a.x,(int)t,(int)(l-a.x),(int)(bottom-t)})<0 ||
           kwl_region_add(&out,(struct kwl_rect){(int)right,(int)t,(int)(ar-right),(int)(bottom-t)})<0)return -1;
    }
    *r=out;return 0;
}
static int kwl_read_file(int fd,void *dst,size_t n,off_t offset) {
    unsigned char *p=dst;
    while(n) {
        ssize_t z=pread(fd,p,n,offset);
        if(z<0 && errno==EINTR)continue;
        if(z<=0)return -1;
        p+=z;n-=(size_t)z;offset+=z;
    }
    return 0;
}
static uint32_t kwl_straight(uint32_t v) {
    unsigned a=v>>24;
    if(!a)return 0;
    if(a==255)return v;
    unsigned r=(((v>>16)&255)*255+a/2)/a;
    unsigned g=(((v>>8)&255)*255+a/2)/a;
    unsigned b=((v&255)*255+a/2)/a;
    if(r>255)r=255;
    if(g>255)g=255;
    if(b>255)b=255;
    return (a<<24)|(r<<16)|(g<<8)|b;
}
/* Read the shared file at commit time. pread keeps a client truncating its
 * file from causing a SIGBUS in the desktop. The client may map it MAP_SHARED. */
static uint32_t *kwl_snapshot(struct kwl_surface *s,int *outw,int *outh) {
    struct kwl_buffer *b=s->current;
    if(!b || s->scale<1)return NULL;
    int rotated=(s->transform&1);
    int tw=rotated?b->h:b->w,th=rotated?b->w:b->h;
    if(tw%s->scale || th%s->scale)return NULL;
    int w=tw/s->scale,h=th/s->scale;
    if(w<1 || h<1 || w>KWL_MAX_WIDTH || h>KWL_MAX_HEIGHT)return NULL;
    uint64_t end=(uint64_t)b->offset+(uint64_t)b->stride*(unsigned)b->h;
    struct stat st;
    if(end>b->pool->size || fstat(b->pool->fd,&st)<0 || st.st_size<0 ||
       (uint64_t)st.st_size<end)return NULL;
    size_t raw_count=(size_t)b->w*b->h;
    uint32_t *raw=malloc(raw_count*4);
    uint32_t *pixels=malloc((size_t)w*h*4);
    if(!raw || !pixels){free(raw);free(pixels);return NULL;}
    for(int y=0;y<b->h;y++) {
        off_t offset=(off_t)b->offset+(off_t)y*b->stride;
        if(kwl_read_file(b->pool->fd,raw+(size_t)y*b->w,(size_t)b->w*4,offset)<0) {
            free(raw);free(pixels);return NULL;
        }
    }
    for(int y=0;y<h;y++)for(int x=0;x<w;x++) {
        int u=x*s->scale,v=y*s->scale,sx=u,sy=v;
        switch(s->transform&3) {
        case 1:sx=b->w-1-v;sy=u;break;
        case 2:sx=b->w-1-u;sy=b->h-1-v;break;
        case 3:sx=v;sy=b->h-1-u;break;
        default:break;
        }
        if(s->transform&4)sx=b->w-1-sx;
        uint32_t pixel=raw[(size_t)sy*b->w+sx];
        pixels[(size_t)y*w+x]=b->format==KWL_SHM_XRGB8888?pixel|UINT32_C(0xff000000):kwl_straight(pixel);
    }
    free(raw);*outw=w;*outh=h;return pixels;
}
static void kwl_output_info(struct kwl_peer *p,struct kwl_object *o) {
    struct kwl_server *s=p->server;
    struct kwl_msg m=kwl_message();
    kwl_put(&m,0);kwl_put(&m,0);kwl_put(&m,(uint32_t)(s->width*254/960));
    kwl_put(&m,(uint32_t)(s->height*254/960));kwl_put(&m,0);
    kwl_string(&m,"kilons");kwl_string(&m,"Desktop");kwl_put(&m,0);kwl_emit(p,o->id,0,&m);
    m=kwl_message();kwl_put(&m,3);kwl_put(&m,(uint32_t)s->width);
    kwl_put(&m,(uint32_t)s->height);kwl_put(&m,60000);kwl_emit(p,o->id,1,&m);
    if(o->version>=2) {
        m=kwl_message();kwl_put(&m,1);kwl_emit(p,o->id,3,&m);kwl_simple(p,o->id,2);
    }
}
static void kwl_surface_output(struct kwl_surface *s,int enter) {
    struct kwl_peer *p=s->peer;
    for(struct kwl_object *o=p->objects;o;o=o->next)if(o->kind==KWL_OUTPUT) {
        struct kwl_msg m=kwl_message();kwl_put(&m,o->id);kwl_emit(p,s->resource->id,enter?0:1,&m);
    }
}
/* wl_surface enter/leave follows the mapped tree, including subsurfaces. */
static void kwl_surface_outputs(struct kwl_surface *s,int visible) {
    if(!s)return;
    int enter=!!(visible && s->pixels);
    if(enter!=s->on_output) {
        s->on_output=enter;
        kwl_surface_output(s,enter);
    }
    for(unsigned i=0;i<s->stack_count;i++)
        if(s->stack[i]!=s)kwl_surface_outputs(s->stack[i],enter);
}
static void kwl_remove_stack(struct kwl_surface **stack,unsigned *count,struct kwl_surface *s) {
    for(unsigned i=0;i<*count;i++)if(stack[i]==s) {
        memmove(stack+i,stack+i+1,(*count-i-1)*sizeof *stack);--*count;return;
    }
}
static void kwl_sub_detach(struct kwl_surface *s) {
    struct kwl_surface *a=s->sub_parent;
    if(!a)return;
    kwl_surface_outputs(s,0);
    if(a->stack)kwl_remove_stack(a->stack,&a->stack_count,s);
    if(a->next_stack)kwl_remove_stack(a->next_stack,&a->next_count,s);
    struct kwl_server *server=s->peer->server;
    for(struct kwl_surface *q=server->pointer;q;q=q->sub_parent)if(q==s) {
        kwl_pointer_leave(server,server->pointer);break;
    }
    for(struct kwl_surface *q=server->grab;q;q=q->sub_parent)if(q==s) {
        server->grab=NULL;server->buttons=0;break;
    }
    s->sub_parent=NULL;
}
/* Apply cached surface state and child positions in a single parent update.
 * Descendants of a synchronized subsurface inherit synchronization. */
static void kwl_apply_tree(struct kwl_surface *s,int inherited) {
    if(s->cached_valid) {
        if(s->cached_replace) {
            free(s->pixels);s->pixels=s->cached_pixels;s->cached_pixels=NULL;
            s->width=s->cached_w;s->height=s->cached_h;
        }
        if(s->cached_input_set) {
            s->input=s->cached_input;s->input_default=s->cached_default;
        }
        s->cached_valid=s->cached_replace=s->cached_input_set=0;
        for(struct kwl_object *o=s->peer->objects;o;o=o->next)
            if(o->kind==KWL_CALLBACK && o->surface==s && o->data==(void *)2)o->data=(void *)1;
    }
    if(!s->stack)return;
    memcpy(s->stack,s->next_stack,s->next_count*sizeof *s->stack);
    s->stack_count=s->next_count;
    for(unsigned i=0;i<s->stack_count;i++) {
        struct kwl_surface *c=s->stack[i];
        if(c==s)continue;
        c->sub_x=c->next_x;c->sub_y=c->next_y;
        if((inherited || c->sub_sync) && c->cached_valid)kwl_apply_tree(c,1);
    }
}
struct kwl_bounds {int64_t l,t,r,b;};
static void kwl_tree_bounds(struct kwl_surface *s,int64_t x,int64_t y,struct kwl_bounds *b) {
    if(!s->pixels)return;
    if(x<b->l)b->l=x;
    if(y<b->t)b->t=y;
    if(x+s->width>b->r)b->r=x+s->width;
    if(y+s->height>b->b)b->b=y+s->height;
    if(s->stack)for(unsigned i=0;i<s->stack_count;i++) {
        struct kwl_surface *c=s->stack[i];
        if(c!=s)kwl_tree_bounds(c,x+c->sub_x,y+c->sub_y,b);
    }
}
static uint32_t kwl_over(uint32_t src,uint32_t dst) {
    unsigned a=src>>24, d=dst>>24;
    if(!a)return dst;
    if(a==255 || !d)return src;
    unsigned inv=255-a, out=a+(d*inv+127)/255;
    unsigned r=(((src>>16)&255)*a+(((dst>>16)&255)*d*inv+127)/255+out/2)/out;
    unsigned g=(((src>>8)&255)*a+(((dst>>8)&255)*d*inv+127)/255+out/2)/out;
    unsigned b=((src&255)*a+((dst&255)*d*inv+127)/255+out/2)/out;
    return (out<<24)|(r<<16)|(g<<8)|b;
}
static void kwl_tree_draw(struct kwl_surface *s,int64_t x,int64_t y,
                          uint32_t *out,int w,int64_t l,int64_t t) {
    if(!s->pixels)return;
    unsigned count=s->stack?s->stack_count:1;
    for(unsigned i=0;i<count;i++) {
        struct kwl_surface *c=s->stack?s->stack[i]:s;
        if(c!=s) {
            kwl_tree_draw(c,x+c->sub_x,y+c->sub_y,out,w,l,t);continue;
        }
        for(int row=0;row<s->height;row++)for(int col=0;col<s->width;col++) {
            size_t at=(size_t)(y+row-t)*(size_t)w+(size_t)(x+col-l);
            out[at]=kwl_over(s->pixels[(size_t)row*s->width+col],out[at]);
        }
    }
}
static int kwl_refresh_root(struct kwl_surface *s) {
    if(!s)return 0;
    struct kwl_surface *root=kwl_root(s);
    if(!root || (root->role_kind!=1 && root->role_kind!=2 &&
                 !(root->role_kind==5 && root->xwl_mapped)))return 0;
    struct kwl_peer *p=root->peer;
    struct kwl_server *server=p->server;
    if(!root->pixels) {
        struct kwl_surface *pointer=server->pointer;
        if(pointer && kwl_root(pointer)==root)kwl_pointer_leave(server,pointer);
        if(server->grab && kwl_root(server->grab)==root){server->grab=NULL;server->buttons=0;}
        if(root->token)kwl_unmap(root);
        root->origin_x=root->origin_y=0;return 0;
    }
    struct kwl_bounds bounds={0,0,root->width,root->height};
    kwl_tree_bounds(root,0,0,&bounds);
    int64_t w=bounds.r-bounds.l,h=bounds.b-bounds.t;
    if(w<1 || h<1 || w>KWL_MAX_WIDTH || h>KWL_MAX_HEIGHT)return -1;
    uint32_t *pixels=calloc((size_t)w*(size_t)h,sizeof *pixels);
    if(!pixels)return -1;
    kwl_tree_draw(root,0,0,pixels,(int)w,bounds.l,bounds.t);
    int ox=(int)-bounds.l,oy=(int)-bounds.t;
    int token=server->ops.commit(server->data,root,root->token,pixels,(int)w,(int)h,
        root->title[0]?root->title:"Wayland",root->parent?root->parent->token:0,
        root->popup_x,root->popup_y,root->role_kind==2?1:root->fullscreen?2:root->maximized?3:0,ox,oy);
    free(pixels);
    if(token<=0)return -1;
    root->origin_x=ox;root->origin_y=oy;
    if(!root->token)root->token=token;
    kwl_surface_outputs(root,1);
    return 0;
}
static int kwl_apply_desync(struct kwl_surface *s) {
    if(s->cached_valid)kwl_apply_tree(s,0);
    return kwl_refresh_root(s);
}
static int kwl_commit_surface(struct kwl_surface *s) {
    struct kwl_peer *p=s->peer;
    struct kwl_server *server=p->server;
    int changed=s->attached || s->damage || s->scale!=s->pending_scale || s->transform!=s->pending_transform;
    int attached=s->attached;
    if(s->xwl_pending_serial) {
        s->xwl_serial=s->xwl_pending_serial;s->xwl_pending_serial=0;
    }
    if(attached) {
        kwl_buffer_unref(s->current);s->current=s->pending;s->pending=NULL;s->attached=0;
    }
    s->scale=s->pending_scale;s->transform=s->pending_transform;s->damage=0;
    if(s->role_kind==3) {
        if(changed && !s->current && server->cursor==s && server->ops.cursor)
            server->ops.cursor(server->data,NULL,-1,0,server->hot_x,server->hot_y);
        if(changed && s->current) {
            int w=0,h=0;uint32_t *pixels=kwl_snapshot(s,&w,&h);
            if(!pixels || w>256 || h>256){free(pixels);return -1;}
            if(server->cursor==s && server->ops.cursor)
                server->ops.cursor(server->data,pixels,w,h,server->hot_x,server->hot_y);
            free(pixels);
            if(attached && s->current->resource)kwl_simple(p,s->current->resource->id,0);
        }
        for(struct kwl_object *o=p->objects;o;o=o->next)
            if(o->kind==KWL_CALLBACK && o->surface==s && !o->data)o->data=(void *)1;
        return 0;
    }
    if(!s->sub_parent && s->role_kind==4)return 0; /* detached subsurface */
    if(!s->sub_parent && s->role_kind!=5 && (!s->role || !s->configured)) {
        /* Rootless Xwayland associates the surface over its separate X11
         * connection. Either connection may deliver its message first. */
        if(s->current && !p->xwayland)return -1;
        if(s->role && !s->initial) {
            s->initial=1;
            int w=0,h=0;
            if(s->fullscreen || s->maximized) {
                w=server->width<KWL_MAX_WIDTH?server->width:KWL_MAX_WIDTH;
                h=server->height<KWL_MAX_HEIGHT?server->height:KWL_MAX_HEIGHT;
            }
            kwl_configure(s,w,h,0);
        }
    }
    if(changed) {
        int w=0,h=0;uint32_t *pixels=s->current?kwl_snapshot(s,&w,&h):NULL;
        if(s->current && !pixels)return -1;
        free(s->cached_pixels);s->cached_pixels=pixels;
        s->cached_w=w;s->cached_h=h;s->cached_valid=s->cached_replace=1;
        if(attached && s->current && s->current->resource)kwl_simple(p,s->current->resource->id,0);
    }
    if(s->input_set) {
        s->cached_input=s->pending_input;s->cached_default=s->pending_default;
        s->cached_valid=s->cached_input_set=1;s->input_set=0;
    }
    /* A commit also applies pending child position and stacking changes. */
    s->cached_valid=1;
    for(struct kwl_object *o=p->objects;o;o=o->next)
        if(o->kind==KWL_CALLBACK && o->surface==s && !o->data)o->data=(void *)2;
    if(kwl_synced(s))return 0;
    kwl_apply_tree(s,0);
    if(!s->sub_parent && !s->current && s->token) {
        s->initial=s->configured=0;s->serial_count=0;
    }
    return kwl_refresh_root(s);
}
static int kwl_anchor_x(uint32_t a) {
    return a==3 || a==5 || a==6?-1:a==4 || a==7 || a==8?1:0;
}
static int kwl_anchor_y(uint32_t a) {
    return a==1 || a==5 || a==7?-1:a==2 || a==6 || a==8?1:0;
}
static int kwl_position_apply(struct kwl_surface *s,struct kwl_position p) {
    if(!p.size_set || !p.rect_set)return -1;
    int ax=kwl_anchor_x(p.anchor),ay=kwl_anchor_y(p.anchor);
    int gx=kwl_anchor_x(p.gravity),gy=kwl_anchor_y(p.gravity);
    int64_t x=(int64_t)p.x+(ax<0?0:ax>0?p.rw:p.rw/2)+p.ox;
    int64_t y=(int64_t)p.y+(ay<0?0:ay>0?p.rh:p.rh/2)+p.oy;
    x-=gx<0?p.w:gx>0?0:p.w/2;y-=gy<0?p.h:gy>0?0:p.h/2;
    if((p.adjust&1) && s->parent && s->parent->width>0) {
        if(x<0)x=0;
        if(x+p.w>s->parent->width)x=s->parent->width-p.w;
    }
    if((p.adjust&2) && s->parent && s->parent->height>0) {
        if(y<0)y=0;
        if(y+p.h>s->parent->height)y=s->parent->height-p.h;
    }
    if(x<INT_MIN || x>INT_MAX || y<INT_MIN || y>INT_MAX)return -1;
    s->popup_x=(int)x;s->popup_y=(int)y;s->popup_w=p.w;s->popup_h=p.h;return 0;
}
static int kwl_native_import(struct kwl_peer *p,const char *path) {
    if(!KWL_USE_PATH_FDS)return -1;
    size_t prefix=strlen(KWL_NATIVE_FD_PREFIX);
    if(strlen(path)!=prefix+6 || strncmp(path,KWL_NATIVE_FD_PREFIX,prefix))return -1;
    for(size_t i=prefix;i<prefix+6;i++)
        if(!((path[i]>='a' && path[i]<='z') || (path[i]>='A' && path[i]<='Z') ||
             (path[i]>='0' && path[i]<='9')))return -1;
    int fd=open(path,O_RDONLY|O_CLOEXEC|O_NOFOLLOW);
    struct stat st;
    if(fd<0)return -1;
    if(fstat(fd,&st)<0 || !S_ISREG(st.st_mode) || st.st_uid!=getuid() ||
       st.st_size<=0 || (uint64_t)st.st_size>KWL_POOL_LIMIT){close(fd);return -1;}
    return kwl_fd_push(p,fd);
}
static const struct {
    const char *name;
    enum kwl_kind kind;
    uint32_t version;
} kwl_globals[]={
    {"wl_compositor",KWL_COMPOSITOR,4},
    {"wl_shm",KWL_SHM,1},
    {"wl_seat",KWL_SEAT,5},
    {"xdg_wm_base",KWL_WM,1},
    {"wl_output",KWL_OUTPUT,2},
    {"wl_subcompositor",KWL_SUBCOMPOSITOR,1},
    {"wl_data_device_manager",KWL_DATA_MANAGER,1},
    {KWL_NATIVE_FD_INTERFACE,KWL_FD_MANAGER,1},
    {"xwayland_shell_v1",KWL_XWAYLAND_SHELL,1}
};
static unsigned kwl_global_count(void) {return sizeof kwl_globals/sizeof kwl_globals[0];}
static int kwl_global_visible(struct kwl_peer *p,unsigned i) {
    if(kwl_globals[i].kind==KWL_FD_MANAGER)return KWL_USE_PATH_FDS;
    if(kwl_globals[i].kind==KWL_XWAYLAND_SHELL)return p->xwayland;
    return 1;
}
static void kwl_registry_globals(struct kwl_peer *p,struct kwl_object *o) {
    for(unsigned i=0;i<kwl_global_count();i++) {
        if(!kwl_global_visible(p,i))continue;
        struct kwl_msg m=kwl_message();kwl_put(&m,i+1);kwl_string(&m,kwl_globals[i].name);
        kwl_put(&m,kwl_globals[i].version);kwl_emit(p,o->id,0,&m);
    }
}
static int kwl_valid_seat(struct kwl_peer *p,uint32_t id) {
    return kwl_kind(p,id,KWL_SEAT)!=NULL;
}
static int kwl_dispatch_request(struct kwl_peer *p,uint32_t id,uint32_t op,
                                const unsigned char *bytes,size_t size) {
    struct kwl_reader r={bytes,size,0};
    struct kwl_server *server=p->server;
    if(id==1) {
        uint32_t new_id=kwl_read(&r);
        if(!kwl_end(&r))return -1;
        if(op==0) {
            struct kwl_object *o=kwl_new(p,new_id,KWL_CALLBACK,1);
            if(!o)return -1;
            struct kwl_msg m=kwl_message();kwl_put(&m,kwl_serial(server));kwl_emit(p,o->id,0,&m);
            kwl_drop(p,o);return 0;
        }
        if(op==1) {
            struct kwl_object *o=kwl_new(p,new_id,KWL_REGISTRY,1);
            if(!o)return -1;
            kwl_registry_globals(p,o);return 0;
        }
        return -1;
    }
    struct kwl_object *o=kwl_find(p,id);
    if(!o)return -1;
    struct kwl_surface *s=o->surface;
    switch(o->kind) {
    case KWL_REGISTRY: {
        if(op!=0)return -1;
        uint32_t name=kwl_read(&r);
        const char *iface=kwl_read_string(&r);
        uint32_t ver=kwl_read(&r),nid=kwl_read(&r);
        if(!kwl_end(&r) || !name || name>kwl_global_count() || !ver ||
           !kwl_global_visible(p,name-1) || ver>kwl_globals[name-1].version || strcmp(iface,kwl_globals[name-1].name))return -1;
        struct kwl_object *n=kwl_new(p,nid,kwl_globals[name-1].kind,ver);
        if(!n)return -1;
        if(n->kind==KWL_SHM) {
            for(uint32_t f=0;f<=1;f++) {
                struct kwl_msg m=kwl_message();kwl_put(&m,f);kwl_emit(p,n->id,0,&m);
            }
        } else if(n->kind==KWL_SEAT) {
            struct kwl_msg m=kwl_message();kwl_put(&m,KWL_SEAT_POINTER|KWL_SEAT_KEYBOARD);kwl_emit(p,n->id,0,&m);
            if(ver>=2){m=kwl_message();kwl_string(&m,"kilons-seat");kwl_emit(p,n->id,1,&m);}
        } else if(n->kind==KWL_OUTPUT) {
            kwl_output_info(p,n);
            for(struct kwl_object *q=p->objects;q;q=q->next)if(q->kind==KWL_SURFACE && q->surface && q->surface->on_output) {
                struct kwl_msg m=kwl_message();kwl_put(&m,n->id);kwl_emit(p,q->id,0,&m);
            }
        }
        return 0;
    }
    case KWL_DATA_MANAGER: {
        if(op>1)return -1;
        uint32_t nid=kwl_read(&r);
        if(op==0) {
            if(!kwl_end(&r))return -1;
            struct kwl_object *n=kwl_new(p,nid,KWL_DATA_SOURCE,1);
            if(!n)return -1;
            n->data=calloc(1,sizeof(struct kwl_source));
            return n->data?0:-1;
        }
        uint32_t seat=kwl_read(&r);
        if(!kwl_end(&r) || !kwl_valid_seat(p,seat))return -1;
        struct kwl_object *n=kwl_new(p,nid,KWL_DATA_DEVICE,1);
        if(!n)return -1;
        if(server->keyboard && server->keyboard->peer==p)kwl_selection_send(p,n);
        return 0;
    }
    case KWL_DATA_SOURCE: {
        if(op==1 && kwl_end(&r)){kwl_drop(p,o);return 0;}
        if(op!=0)return -1;
        const char *mime=kwl_read_string(&r);
        struct kwl_source *src=o->data;
        if(!kwl_end(&r) || !*mime || strlen(mime)>=KWL_MIME_LENGTH || src->used)return -1;
        for(unsigned i=0;i<src->count;i++)if(!strcmp(src->mime[i],mime))return 0;
        if(src->count==KWL_MIME_LIMIT)return -1;
        memcpy(src->mime[src->count++],mime,strlen(mime)+1);return 0;
    }
    case KWL_DATA_DEVICE: {
        if(op==1) {
            uint32_t sid=kwl_read(&r),serial=kwl_read(&r);
            struct kwl_object *src=sid?kwl_kind(p,sid,KWL_DATA_SOURCE):NULL;
            if(!kwl_end(&r) || (sid && !src))return -1;
            if(!server->keyboard || server->keyboard->peer!=p ||
               !serial || serial!=p->selection_serial)return 0;
            if(src && ((struct kwl_source *)src->data)->used)return -1;
            if(server->selection==src)return 0;
            if(server->selection)kwl_source_clear(server->selection,1,0);
            if(src){((struct kwl_source *)src->data)->used=1;server->selection=src;}
            kwl_selection_notify(server);return 0;
        }
        if(op==0) {
            /* A drag without a supported destination is cancelled. */
            uint32_t sid=kwl_read(&r),origin=kwl_read(&r),icon=kwl_read(&r);
            uint32_t serial=kwl_read(&r);
            struct kwl_object *src=sid?kwl_kind(p,sid,KWL_DATA_SOURCE):NULL;
            if(!kwl_end(&r) || (sid && !src) || !kwl_kind(p,origin,KWL_SURFACE) ||
               (icon && !kwl_kind(p,icon,KWL_SURFACE)))return -1;
            if(src && serial==p->last_press && ((struct kwl_source *)src->data)->used==0) {
                ((struct kwl_source *)src->data)->used=1;kwl_simple(p,src->id,2);
            }
            return 0;
        }
        return -1;
    }
    case KWL_DATA_OFFER: {
        if(op==2 && kwl_end(&r)){kwl_drop(p,o);return 0;}
        if(op==0) {
            uint32_t length=kwl_read(&r);
            if(length) {
                size_t padded=((size_t)length+3)&~(size_t)3;
                if(padded>r.left || r.p[length-1] || memchr(r.p,0,length-1))return -1;
                r.p+=padded;r.left-=padded;
            }
            return kwl_end(&r)?0:-1;
        }
        if(op!=1)return -1;
        const char *mime=kwl_read_string(&r);
        if(!kwl_end(&r))return -1;
        int fd=kwl_fd_pop(p);
        if(fd<0)return -1;
        struct kwl_object *src=o->data;
        if(!src || p->server->selection!=src || !p->server->keyboard ||
           p->server->keyboard->peer!=p){close(fd);return 0;}
        struct kwl_source *data=src->data;
        int found=0;
        for(unsigned i=0;i<data->count;i++)if(!strcmp(data->mime[i],mime))found=1;
        if(!found){close(fd);return 0;}
        struct kwl_msg m=kwl_message();kwl_string(&m,mime);
        (void)kwl_emit_fd(src->peer,src->id,1,&m,fd);return 0;
    }
    case KWL_SUBCOMPOSITOR: {
        if(op==0 && kwl_end(&r)){kwl_drop(p,o);return 0;}
        if(op!=1)return -1;
        uint32_t nid=kwl_read(&r),cid=kwl_read(&r),pid=kwl_read(&r);
        struct kwl_object *child=kwl_kind(p,cid,KWL_SURFACE);
        struct kwl_object *parent=kwl_kind(p,pid,KWL_SURFACE);
        if(!kwl_end(&r) || !child || !parent || child==parent) return -1;
        struct kwl_surface *c=child->surface,*a=parent->surface;
        if(c->role_kind || c->xdg || c->sub_parent || c->current || c->pending)return -1;
        for(struct kwl_surface *q=a;q;q=q->sub_parent)if(q==c)return -1;
        if(!a->stack) {
            a->stack=calloc(KWL_OBJECT_LIMIT+1,sizeof *a->stack);
            a->next_stack=calloc(KWL_OBJECT_LIMIT+1,sizeof *a->next_stack);
            if(!a->stack || !a->next_stack) {
                free(a->stack);free(a->next_stack);a->stack=a->next_stack=NULL;return -1;
            }
            a->stack[0]=a->next_stack[0]=a;a->stack_count=a->next_count=1;
        }
        if(a->next_count>=KWL_OBJECT_LIMIT+1)return -1;
        struct kwl_object *n=kwl_new(p,nid,KWL_SUBSURFACE,1);
        if(!n)return -1;
        n->surface=c;c->sub_parent=a;c->sub_sync=1;c->role_kind=4;
        a->next_stack[a->next_count++]=c;
        return 0;
    }
    case KWL_SUBSURFACE: {
        if(op==0 && kwl_end(&r)){kwl_drop(p,o);return 0;}
        if(!s || !s->sub_parent)return -1;
        if(op==1) {
            int32_t x=(int32_t)kwl_read(&r),y=(int32_t)kwl_read(&r);
            if(!kwl_end(&r) || x < -KWL_MAX_WIDTH || x > KWL_MAX_WIDTH ||
               y < -KWL_MAX_HEIGHT || y > KWL_MAX_HEIGHT)return -1;
            s->next_x=x;s->next_y=y;return 0;
        }
        if(op==2 || op==3) {
            uint32_t id=kwl_read(&r);
            struct kwl_object *ref=kwl_kind(p,id,KWL_SURFACE);
            struct kwl_surface *a=s->sub_parent;
            if(!kwl_end(&r) || !ref || ref->surface==s ||
               (ref->surface!=a && ref->surface->sub_parent!=a))return -1;
            unsigned from=0,to=0;
            while(from<a->next_count && a->next_stack[from]!=s)from++;
            while(to<a->next_count && a->next_stack[to]!=ref->surface)to++;
            if(from==a->next_count || to==a->next_count)return -1;
            struct kwl_surface *item=a->next_stack[from];
            memmove(a->next_stack+from,a->next_stack+from+1,(a->next_count-from-1)*sizeof item);
            if(from<to)to--;
            if(op==2)to++;
            memmove(a->next_stack+to+1,a->next_stack+to,(a->next_count-1-to)*sizeof item);
            a->next_stack[to]=item;return 0;
        }
        if((op==4 || op==5) && kwl_end(&r)) {
            s->sub_sync=op==4;
            if(op==5 && !kwl_synced(s)) {
                /* Desynchronizing applies already cached state immediately. */
                if(s->cached_valid && kwl_apply_desync(s)<0)return -1;
            }
            return 0;
        }
        return -1;
    }
    case KWL_COMPOSITOR: {
        if(op>1)return -1;
        uint32_t nid=kwl_read(&r);
        if(!kwl_end(&r))return -1;
        struct kwl_object *n=kwl_new(p,nid,op?KWL_REGION:KWL_SURFACE,o->version);
        if(!n)return -1;
        if(!op) {
            s=calloc(1,sizeof *s);
            if(!s)return -1;
            n->surface=s;s->peer=p;s->resource=n;s->scale=s->pending_scale=1;
            s->input_default=s->pending_default=1;
        }
        return 0;
    }
    case KWL_REGION: {
        if(op==0 && kwl_end(&r)){kwl_drop(p,o);return 0;}
        if(op!=1 && op!=2)return -1;
        struct kwl_rect a={(int32_t)kwl_read(&r),(int32_t)kwl_read(&r),
                            (int32_t)kwl_read(&r),(int32_t)kwl_read(&r)};
        if(!kwl_end(&r))return -1;
        return op==1?kwl_region_add(&o->region,a):kwl_region_sub(&o->region,a);
    }
    case KWL_SURFACE: {
        if(!s)return -1;
        if(op==0) {
            if(!kwl_end(&r) || s->xdg)return -1;
            kwl_drop(p,o);return 0;
        }
        if(op==1) {
            uint32_t bid=kwl_read(&r);(void)kwl_read(&r);(void)kwl_read(&r);
            if(!kwl_end(&r))return -1;
            struct kwl_object *b=bid?kwl_kind(p,bid,KWL_BUFFER):NULL;
            if(bid && !b)return -1;
            kwl_buffer_unref(s->pending);s->pending=b?b->data:NULL;kwl_buffer_ref(s->pending);s->attached=1;return 0;
        }
        if(op==2 || (op==9 && o->version>=4)) {
            for(int i=0;i<4;i++)(void)kwl_read(&r);
            if(!kwl_end(&r))return -1;
            s->damage=1;return 0;
        }
        if(op==3) {
            uint32_t nid=kwl_read(&r);
            if(!kwl_end(&r))return -1;
            struct kwl_object *n=kwl_new(p,nid,KWL_CALLBACK,1);
            if(!n)return -1;
            n->surface=s;return 0;
        }
        if(op==4 || op==5) {
            uint32_t rid=kwl_read(&r);
            struct kwl_object *region=rid?kwl_kind(p,rid,KWL_REGION):NULL;
            if(!kwl_end(&r) || (rid && !region))return -1;
            if(op==5) {
                s->input_set=1;s->pending_default=!region;
                s->pending_input=region?region->region:(struct kwl_region){0};
            }
            return 0;
        }
        if(op==6 && kwl_end(&r))return kwl_commit_surface(s);
        if(op==7 && o->version>=2) {
            uint32_t transform=kwl_read(&r);
            if(!kwl_end(&r) || transform>7)return -1;
            s->pending_transform=(int)transform;return 0;
        }
        if(op==8 && o->version>=3) {
            int32_t scale=(int32_t)kwl_read(&r);
            if(!kwl_end(&r) || scale<1 || scale>8)return -1;
            s->pending_scale=scale;return 0;
        }
        return -1;
    }
    case KWL_SHM: {
        if(op!=0)return -1;
        uint32_t nid=kwl_read(&r);int32_t size32=(int32_t)kwl_read(&r);
        if(!kwl_end(&r) || size32<=0 || (uint32_t)size32>KWL_POOL_LIMIT)return -1;
        int fd=kwl_fd_pop(p);struct stat st;
        if(fd<0)return -1;
        if(fstat(fd,&st)<0 || !S_ISREG(st.st_mode) || st.st_size<size32){close(fd);return -1;}
        struct kwl_object *n=kwl_new(p,nid,KWL_POOL,1);
        struct kwl_pool *pool=calloc(1,sizeof *pool);
        if(!n || !pool){free(pool);close(fd);return -1;}
        *pool=(struct kwl_pool){fd,1,(uint32_t)size32};n->data=pool;return 0;
    }
    case KWL_POOL: {
        struct kwl_pool *pool=o->data;
        if(op==1 && kwl_end(&r)){kwl_drop(p,o);return 0;}
        if(op==2) {
            int32_t n=(int32_t)kwl_read(&r);struct stat st;
            if(!kwl_end(&r) || n<(int32_t)pool->size || (uint32_t)n>KWL_POOL_LIMIT ||
               fstat(pool->fd,&st)<0 || st.st_size<n)return -1;
            pool->size=(uint32_t)n;return 0;
        }
        if(op!=0)return -1;
        uint32_t nid=kwl_read(&r);
        int32_t offset=(int32_t)kwl_read(&r),w=(int32_t)kwl_read(&r),h=(int32_t)kwl_read(&r);
        int32_t stride=(int32_t)kwl_read(&r);uint32_t format=kwl_read(&r);
        if(!kwl_end(&r) || offset<0 || w<1 || h<1 || w>4096 || h>3072 ||
           stride<4*w || (stride&3) || format>1 ||
           (uint64_t)offset+(uint64_t)(unsigned)stride*(unsigned)h>pool->size ||
           (uint64_t)(unsigned)w*(unsigned)h*4>16U*1024U*1024U)return -1;
        struct kwl_object *n=kwl_new(p,nid,KWL_BUFFER,1);
        struct kwl_buffer *b=calloc(1,sizeof *b);
        if(!n || !b){free(b);return -1;}
        *b=(struct kwl_buffer){pool,n,1,offset,w,h,stride,format};pool->refs++;n->data=b;return 0;
    }
    case KWL_BUFFER:
        if(op==0 && kwl_end(&r)){kwl_drop(p,o);return 0;}return -1;
    case KWL_SEAT: {
        if(op==3 && o->version>=5 && kwl_end(&r)){kwl_drop(p,o);return 0;}
        if(op>1)return -1;
        uint32_t nid=kwl_read(&r);
        if(!kwl_end(&r))return -1;
        struct kwl_object *n=kwl_new(p,nid,op?KWL_KEYBOARD:KWL_POINTER,o->version);
        if(!n)return -1;
        if(op==0 && server->pointer && server->pointer->peer==p)
            kwl_pointer_enter_event(p,n,server->pointer);
        if(op==1) {
            n->mods_sent=n->locked_sent=UINT32_MAX;
            if(kwl_keymap(p,n)<0)return -1;
            if(n->version>=4) {
                struct kwl_msg m=kwl_message();kwl_put(&m,25);kwl_put(&m,600);kwl_emit(p,n->id,5,&m);
            }
            if(server->keyboard && server->keyboard->peer==p)kwl_keyboard_enter(p,n,server->keyboard);
        }
        return 0;
    }
    case KWL_POINTER: {
        if(op==1 && o->version>=3 && kwl_end(&r)){kwl_drop(p,o);return 0;}
        if(op!=0)return -1;
        (void)kwl_read(&r);uint32_t sid=kwl_read(&r);
        int32_t hx=(int32_t)kwl_read(&r),hy=(int32_t)kwl_read(&r);
        struct kwl_object *cursor=sid?kwl_kind(p,sid,KWL_SURFACE):NULL;
        if(!kwl_end(&r) || (sid && (!cursor || (cursor->surface->role_kind && cursor->surface->role_kind!=3))))return -1;
        if(!server->pointer || server->pointer->peer!=p)return 0;
        server->cursor=cursor?cursor->surface:NULL;server->hot_x=hx;server->hot_y=hy;
        if(cursor)cursor->surface->role_kind=3;
        if(server->ops.cursor)server->ops.cursor(server->data,NULL,cursor?0:-1,0,hx,hy);
        return 0;
    }
    case KWL_KEYBOARD:
        if(op==0 && o->version>=3 && kwl_end(&r)){kwl_drop(p,o);return 0;}return -1;
    case KWL_OUTPUT:
        return -1; /* wl_output v2 has no requests. */
    case KWL_XWAYLAND_SHELL: {
        if(!p->xwayland)return -1;
        if(op==0 && kwl_end(&r)){kwl_drop(p,o);return 0;}
        if(op!=1)return -1;
        uint32_t nid=kwl_read(&r),sid=kwl_read(&r);
        struct kwl_object *surface=kwl_kind(p,sid,KWL_SURFACE);
        if(!kwl_end(&r) || !surface || !surface->surface)return -1;
        struct kwl_surface *s=surface->surface;
        if(s->role_kind || s->xdg || s->xwl_role || s->current || s->pending)return -1;
        struct kwl_object *n=kwl_new(p,nid,KWL_XWAYLAND_SURFACE,1);
        if(!n)return -1;
        n->surface=s;s->xwl_role=n;s->role_kind=5;
        return 0;
    }
    case KWL_XWAYLAND_SURFACE: {
        if(!s || !p->xwayland)return -1;
        if(op==1 && kwl_end(&r)){kwl_drop(p,o);return 0;}
        if(op!=0)return -1;
        uint32_t lo=kwl_read(&r),hi=kwl_read(&r);
        uint64_t serial=((uint64_t)hi<<32)|lo;
        if(!kwl_end(&r) || !serial || serial<=p->last_xwl_serial ||
           s->xwl_serial || s->xwl_pending_serial)return -1;
        p->last_xwl_serial=serial;s->xwl_pending_serial=serial;
        return 0;
    }
    case KWL_FD_MANAGER:
        if(op==1 && kwl_end(&r)){kwl_drop(p,o);return 0;}
        if(op==0) {
            const char *path=kwl_read_string(&r);
            return kwl_end(&r)?kwl_native_import(p,path):-1;
        }
        return -1;
    case KWL_WM:
        if(op==0 && kwl_end(&r)) {
            for(struct kwl_object *q=p->objects;q;q=q->next)if(q->kind==KWL_XSURFACE)return -1;
            kwl_drop(p,o);return 0;
        }
        if(op==1) {
            uint32_t nid=kwl_read(&r);
            return kwl_end(&r) && kwl_new(p,nid,KWL_POSITIONER,1)?0:-1;
        }
        if(op==2) {
            uint32_t nid=kwl_read(&r),sid=kwl_read(&r);
            struct kwl_object *surface=kwl_kind(p,sid,KWL_SURFACE);
            if(!kwl_end(&r) || !surface || surface->surface->xdg || surface->surface->role_kind ||
               surface->surface->current || surface->surface->pending)return -1;
            struct kwl_object *n=kwl_new(p,nid,KWL_XSURFACE,1);
            if(!n)return -1;
            n->surface=surface->surface;n->surface->xdg=n;return 0;
        }
        if(op==3){(void)kwl_read(&r);return kwl_end(&r)?0:-1;}return -1;
    case KWL_POSITIONER: {
        struct kwl_position *pos=&o->position;
        if(op==0 && kwl_end(&r)){kwl_drop(p,o);return 0;}
        if(op==1) {
            int32_t w=(int32_t)kwl_read(&r),h=(int32_t)kwl_read(&r);
            if(!kwl_end(&r) || w<1 || h<1 || w>KWL_MAX_WIDTH || h>KWL_MAX_HEIGHT)return -1;
            pos->w=w;pos->h=h;pos->size_set=1;return 0;
        }
        if(op==2) {
            int32_t x=(int32_t)kwl_read(&r),y=(int32_t)kwl_read(&r);
            int32_t w=(int32_t)kwl_read(&r),h=(int32_t)kwl_read(&r);
            if(!kwl_end(&r) || w<1 || h<1)return -1;
            pos->x=x;pos->y=y;pos->rw=w;pos->rh=h;pos->rect_set=1;return 0;
        }
        if(op>=3 && op<=5) {
            uint32_t n=kwl_read(&r);
            if(!kwl_end(&r) || (op<5?n>8:n>63))return -1;
            if(op==3)pos->anchor=n;
            else if(op==4)pos->gravity=n;
            else pos->adjust=n;
            return 0;
        }
        if(op==6) {
            int32_t x=(int32_t)kwl_read(&r),y=(int32_t)kwl_read(&r);
            if(!kwl_end(&r))return -1;
            pos->ox=x;pos->oy=y;return 0;
        }
        return -1;
    }
    case KWL_XSURFACE:
        if(!s)return -1;
        if(op==0 && kwl_end(&r)) {
            if(s->role)return -1;
            kwl_drop(p,o);return 0;
        }
        if(op==1) {
            uint32_t nid=kwl_read(&r);
            if(!kwl_end(&r) || s->role || s->role_kind)return -1;
            struct kwl_object *n=kwl_new(p,nid,KWL_TOPLEVEL,1);
            if(!n)return -1;
            n->surface=s;s->role=n;s->role_kind=1;return 0;
        }
        if(op==2) {
            uint32_t nid=kwl_read(&r),parent=kwl_read(&r),position=kwl_read(&r);
            struct kwl_object *a=kwl_kind(p,parent,KWL_XSURFACE);
            struct kwl_object *b=kwl_kind(p,position,KWL_POSITIONER);
            if(!kwl_end(&r) || s->role || s->role_kind || !a || !a->surface ||
               a->surface==s || !b)return -1;
            s->parent=a->surface;
            if(kwl_position_apply(s,b->position)<0)return -1;
            struct kwl_object *n=kwl_new(p,nid,KWL_POPUP,1);
            if(!n)return -1;
            n->surface=s;s->role=n;s->role_kind=2;return 0;
        }
        if(op==3) {
            int32_t x=(int32_t)kwl_read(&r),y=(int32_t)kwl_read(&r);
            int32_t w=(int32_t)kwl_read(&r),h=(int32_t)kwl_read(&r);
            if(!kwl_end(&r) || w<1 || h<1)return -1;
            s->geometry_set=1;s->gx=x;s->gy=y;s->gw=w;s->gh=h;return 0;
        }
        if(op==4) {
            uint32_t serial=kwl_read(&r);unsigned i=0;
            if(!kwl_end(&r))return -1;
            while(i<s->serial_count && s->serials[i]!=serial)i++;
            if(i==s->serial_count)return -1;
            memmove(s->serials,s->serials+i+1,(s->serial_count-i-1)*sizeof serial);
            s->serial_count-=i+1;s->configured=1;return 0;
        }
        return -1;
    case KWL_TOPLEVEL:
        if(!s)return -1;
        if(op==0 && kwl_end(&r)){kwl_drop(p,o);return 0;}
        if(op==1) {
            uint32_t parent=kwl_read(&r);
            struct kwl_object *q=parent?kwl_kind(p,parent,KWL_TOPLEVEL):NULL;
            return kwl_end(&r) && (!parent || (q && q!=o))?0:-1;
        }
        if(op==2 || op==3) {
            const char *text=kwl_read_string(&r);
            if(!kwl_end(&r))return -1;
            if(op==2) {
                size_t n=strlen(text);if(n>=sizeof s->title)n=sizeof s->title-1;
                memcpy(s->title,text,n);s->title[n]=0;
                if(s->token && server->ops.title)server->ops.title(server->data,s->token,s->title);
            }
            return 0;
        }
        if(op>=4 && op<=6) {
            uint32_t seat=kwl_read(&r),serial=kwl_read(&r);
            uint32_t edges=0;
            if(op==4){(void)kwl_read(&r);(void)kwl_read(&r);}
            if(op==6)edges=kwl_read(&r);
            if(!kwl_end(&r) || !kwl_valid_seat(p,seat))return -1;
            if(op==6 && !(edges==1 || edges==2 || edges==4 || edges==5 || edges==6 ||
                           edges==8 || edges==9 || edges==10))return -1;
            if(op!=4 && s->token && p->last_press==serial && p->press_surface==s &&
               server->ops.interactive)server->ops.interactive(server->data,s->token,op==6,edges);
            return 0;
        }
        if(op==7 || op==8) {
            int32_t w=(int32_t)kwl_read(&r),h=(int32_t)kwl_read(&r);
            if(!kwl_end(&r) || w<0 || h<0)return -1;
            if(op==7){s->maxw=w;s->maxh=h;}else{s->minw=w;s->minh=h;}
            return 0;
        }
        if(op>=9 && op<=13) {
            if(op==11) {
                uint32_t output=kwl_read(&r);
                if(output && !kwl_kind(p,output,KWL_OUTPUT))return -1;
            }
            if(!kwl_end(&r))return -1;
            if(op==13)return 0;
            if(op==9)s->maximized=1;
            if(op==10)s->maximized=0;
            if(op==11)s->fullscreen=1;
            if(op==12)s->fullscreen=0;
            if(s->initial) {
                int w=0,h=0;
                if(s->maximized || s->fullscreen) {
                    w=server->width<KWL_MAX_WIDTH?server->width:KWL_MAX_WIDTH;
                    h=server->height<KWL_MAX_HEIGHT?server->height:KWL_MAX_HEIGHT;
                }
                kwl_configure(s,w,h,0);
            }
            return 0;
        }
        return -1;
    case KWL_POPUP:
        if(!s)return -1;
        if(op==0 && kwl_end(&r)){kwl_drop(p,o);return 0;}
        if(op==1) {
            uint32_t seat=kwl_read(&r);(void)kwl_read(&r);
            return kwl_end(&r) && kwl_valid_seat(p,seat)?0:-1;
        }
        return -1;
    case KWL_CALLBACK:
        return -1;
    }
    return -1;
}
static int kwl_receive(struct kwl_peer *p) {
    if(p->have==p->capacity) {
        if(p->capacity>=KWL_INPUT_CAP){kwl_error(p,1,"request too large");return 0;}
        size_t cap=p->capacity?p->capacity*2:4096;
        if(cap>KWL_INPUT_CAP)cap=KWL_INPUT_CAP;
        unsigned char *next=realloc(p->input,cap);
        if(!next)return -1;
        p->input=next;p->capacity=cap;
    }
    ssize_t n;
#if KWL_USE_PATH_FDS
    n=recv(p->fd,p->input+p->have,p->capacity-p->have,MSG_DONTWAIT);
#else
    union {struct cmsghdr align;unsigned char bytes[CMSG_SPACE(KWL_FD_LIMIT*sizeof(int))];} control;
    struct iovec iov={p->input+p->have,p->capacity-p->have};
    struct msghdr msg={0};msg.msg_iov=&iov;msg.msg_iovlen=1;
    msg.msg_control=control.bytes;msg.msg_controllen=sizeof control.bytes;
    int flags=MSG_DONTWAIT;
#ifdef MSG_CMSG_CLOEXEC
    flags|=MSG_CMSG_CLOEXEC;
#endif
    n=recvmsg(p->fd,&msg,flags);
    if(n>=0) {
        int bad=(msg.msg_flags&MSG_CTRUNC)!=0;
        for(struct cmsghdr *c=CMSG_FIRSTHDR(&msg);c;c=CMSG_NXTHDR(&msg,c)) {
            if(c->cmsg_level!=SOL_SOCKET || c->cmsg_type!=SCM_RIGHTS || c->cmsg_len<CMSG_LEN(0))continue;
            size_t count=(c->cmsg_len-CMSG_LEN(0))/sizeof(int);
            for(size_t i=0;i<count;i++) {
                int fd;memcpy(&fd,(unsigned char *)CMSG_DATA(c)+i*sizeof fd,sizeof fd);
                (void)fcntl(fd,F_SETFD,FD_CLOEXEC);
                if(kwl_fd_push(p,fd)<0)bad=1;
            }
        }
        if(bad){kwl_error(p,1,"too many file descriptors");return 0;}
    }
#endif
    if(n<0 && (errno==EAGAIN || errno==EWOULDBLOCK || errno==EINTR))return 0;
    if(n<=0)return -1;
    p->have+=(size_t)n;
    size_t used=0;
    while(p->have-used>=8 && !p->closing) {
        const unsigned char *at=p->input+used;
        uint32_t id=kwl_word(at),word=kwl_word(at+4);
        unsigned size=word>>16,op=word&65535;
        if(size<8 || size>KWL_MAX_MESSAGE || (size&3)) {
            kwl_error(p,id,"invalid message size");break;
        }
        if(p->have-used<size)break;
        if(kwl_dispatch_request(p,id,op,at+8,size-8)<0) {
            if(p->xwayland)fprintf(stderr,"wayland: Xwayland invalid request id=%u op=%u size=%u\n",id,op,size);
            kwl_error(p,id,"invalid request or unsupported state");break;
        }
        used+=size;
    }
    if(used) {
        memmove(p->input,p->input+used,p->have-used);p->have-=used;
    }
    return 0;
}
static int kwl_flush(struct kwl_peer *p) {
    unsigned budget=128;
    while(p->head && budget--) {
        struct kwl_packet *q=p->head;
        ssize_t n;
#if KWL_USE_PATH_FDS
        n=send(p->fd,q->bytes+q->sent,q->size-q->sent,MSG_DONTWAIT|MSG_NOSIGNAL);
#else
        if(q->fd>=0) {
            union {struct cmsghdr align;unsigned char bytes[CMSG_SPACE(sizeof(int))];} control;
            struct iovec iov={q->bytes+q->sent,q->size-q->sent};
            struct msghdr msg={0};msg.msg_iov=&iov;msg.msg_iovlen=1;
            msg.msg_control=control.bytes;msg.msg_controllen=sizeof control.bytes;
            struct cmsghdr *c=CMSG_FIRSTHDR(&msg);
            c->cmsg_level=SOL_SOCKET;c->cmsg_type=SCM_RIGHTS;c->cmsg_len=CMSG_LEN(sizeof(int));
            memcpy(CMSG_DATA(c),&q->fd,sizeof q->fd);
            n=sendmsg(p->fd,&msg,MSG_DONTWAIT|MSG_NOSIGNAL);
        } else n=send(p->fd,q->bytes+q->sent,q->size-q->sent,MSG_DONTWAIT|MSG_NOSIGNAL);
#endif
        if(n<0 && errno==EINTR)continue;
        if(n<0 && (errno==EAGAIN || errno==EWOULDBLOCK))return 0;
        if(n<=0)return -1;
        if(q->fd>=0){close(q->fd);q->fd=-1;}
        q->sent+=(size_t)n;
        if(q->sent==q->size) {
            p->head=q->next;if(!p->head)p->tail=NULL;
            p->queued-=q->size;free(q);
        }
    }
    return p->closing && !p->head?-1:0;
}
static void kwl_peer_close(struct kwl_peer *p) {
    if(p->xwayland)fprintf(stderr,"wayland: Xwayland peer closed\n");
    p->closing=2;
    while(p->objects)kwl_drop(p,p->objects);
    while(p->head) {
        struct kwl_packet *q=p->head;p->head=q->next;
        if(q->fd>=0)close(q->fd);
        free(q);
    }
    while(p->fd_count)close(kwl_fd_pop(p));
    free(p->input);
    if(p->fd>=0)close(p->fd);
    *p=(struct kwl_peer){.server=p->server,.fd=-1};
}
struct kwl_server *kwl_server_create(const struct kwl_ops *ops,void *data,int width,int height) {
    if(!ops || !ops->commit || !ops->unmap || width<1 || height<1)return NULL;
    struct kwl_server *s=calloc(1,sizeof *s);
    if(!s)return NULL;
    s->ops=*ops;s->data=data;s->width=width;s->height=height;s->listener=-1;
    for(unsigned i=0;i<KWL_MAX_CLIENTS;i++){s->peers[i].server=s;s->peers[i].fd=-1;}
    return s;
}
void kwl_server_destroy(struct kwl_server *s) {
    if(!s)return;
    for(unsigned i=0;i<KWL_MAX_CLIENTS;i++)if(s->peers[i].fd>=0)kwl_peer_close(&s->peers[i]);
    if(s->listener>=0)close(s->listener);
    if(s->path[0])unlink(s->path);
    free(s);
}
int kwl_server_add_client(struct kwl_server *s,int fd) {
    if(!s || fd<0)return -1;
    unsigned i=0;while(i<KWL_MAX_CLIENTS && s->peers[i].fd>=0)i++;
    if(i==KWL_MAX_CLIENTS)return -1;
    int flags=fcntl(fd,F_GETFL);
    if(flags<0 || fcntl(fd,F_SETFL,flags|O_NONBLOCK)<0)return -1;
    (void)fcntl(fd,F_SETFD,FD_CLOEXEC);s->peers[i].fd=fd;return 0;
}
int kwl_server_add_xwayland_client(struct kwl_server *s,int fd) {
    if(!s)return -1;
    for(unsigned i=0;i<KWL_MAX_CLIENTS;i++)if(s->peers[i].xwayland)return -1;
    if(kwl_server_add_client(s,fd)<0)return -1;
    for(unsigned i=0;i<KWL_MAX_CLIENTS;i++)if(s->peers[i].fd==fd) {
        s->peers[i].xwayland=1;return 0;
    }
    return -1;
}
void kwl_server_remove_xwayland_client(struct kwl_server *s) {
    if(!s)return;
    for(unsigned i=0;i<KWL_MAX_CLIENTS;i++)
        if(s->peers[i].fd>=0 && s->peers[i].xwayland)kwl_peer_close(&s->peers[i]);
}
int kwl_xwayland_associate(struct kwl_server *server,uint32_t id,const char *title) {
    if(!server || id<2 || id>KWL_CLIENT_ID_MAX)return -1;
    for(unsigned i=0;i<KWL_MAX_CLIENTS;i++) {
        struct kwl_peer *p=&server->peers[i];
        if(p->fd<0 || !p->xwayland)continue;
        struct kwl_object *o=kwl_kind(p,id,KWL_SURFACE);
        if(!o)return 1;
        struct kwl_surface *s=o->surface;
        if(!s || s->xdg || s->sub_parent || (s->role_kind && s->role_kind!=5))return -1;
        s->role_kind=5;s->xwl_mapped=1;
        if(title && *title) {
            size_t n=strlen(title);if(n>=sizeof s->title)n=sizeof s->title-1;
            memcpy(s->title,title,n);s->title[n]=0;
        } else if(!s->title[0])memcpy(s->title,"X11",4);
        if(s->token && server->ops.title)server->ops.title(server->data,s->token,s->title);
        return kwl_refresh_root(s);
    }
    return -1;
}
int kwl_xwayland_associate_serial(struct kwl_server *server,uint64_t serial,
                                  const char *title,uint32_t *surface_id) {
    if(!server || !serial || !surface_id)return -1;
    for(unsigned i=0;i<KWL_MAX_CLIENTS;i++) {
        struct kwl_peer *p=&server->peers[i];
        if(p->fd<0 || !p->xwayland)continue;
        for(struct kwl_object *o=p->objects;o;o=o->next) {
            if(o->kind!=KWL_SURFACE || !o->surface || o->surface->xwl_serial!=serial)continue;
            int rc=kwl_xwayland_associate(server,o->id,title);
            if(!rc)*surface_id=o->id;
            return rc;
        }
        return 1;
    }
    return -1;
}
void kwl_xwayland_disassociate_serial(struct kwl_server *server,uint64_t serial) {
    if(!server || !serial)return;
    for(unsigned i=0;i<KWL_MAX_CLIENTS;i++) {
        struct kwl_peer *p=&server->peers[i];
        if(p->fd<0 || !p->xwayland)continue;
        for(struct kwl_object *o=p->objects;o;o=o->next)
            if(o->kind==KWL_SURFACE && o->surface && o->surface->xwl_serial==serial)
                kwl_xwayland_disassociate(server,o->id);
    }
}
uint32_t kwl_xwayland_surface_id(const struct kwl_surface *s) {
    if(!s || s->role_kind!=5 || !s->resource || !s->peer->xwayland)return 0;
    return s->resource->id;
}
void kwl_xwayland_disassociate(struct kwl_server *server,uint32_t id) {
    if(!server)return;
    for(unsigned i=0;i<KWL_MAX_CLIENTS;i++) {
        struct kwl_peer *p=&server->peers[i];
        if(p->fd<0 || !p->xwayland)continue;
        struct kwl_object *o=kwl_kind(p,id,KWL_SURFACE);
        if(o && o->surface && o->surface->role_kind==5) {
            o->surface->xwl_mapped=0;kwl_unmap(o->surface);
        }
    }
}
int kwl_server_listen(struct kwl_server *s,const char *path) {
    if(!s || !path || !*path || s->listener>=0)return -1;
    struct sockaddr_un addr={0};addr.sun_family=AF_UNIX;
    if(strlen(path)>=sizeof addr.sun_path)return -1;
    memcpy(addr.sun_path,path,strlen(path)+1);
    int fd=socket(AF_UNIX,SOCK_STREAM|SOCK_NONBLOCK|SOCK_CLOEXEC,0);
    if(fd<0)return -1;
    mode_t mask=umask(0077);
    int rc=bind(fd,(struct sockaddr *)&addr,sizeof addr);
    int saved=errno;umask(mask);errno=saved;
    if(rc<0){close(fd);return -1;}
    if(listen(fd,KWL_MAX_CLIENTS)<0){close(fd);unlink(path);return -1;}
    s->listener=fd;memcpy(s->path,path,strlen(path)+1);return 0;
}
void kwl_server_pollfds(struct kwl_server *s,struct pollfd fds[KWL_POLL_COUNT]) {
    fds[0]=(struct pollfd){s?s->listener:-1,POLLIN,0};
    for(unsigned i=0;i<KWL_MAX_CLIENTS;i++) {
        struct kwl_peer *p=s?&s->peers[i]:NULL;
        fds[i+1]=(struct pollfd){p?p->fd:-1,
            (short)((p && !p->closing?POLLIN:0)|(p && p->head?POLLOUT:0)),0};
    }
}
void kwl_server_dispatch(struct kwl_server *s,const struct pollfd fds[KWL_POLL_COUNT]) {
    if(!s)return;
    if(s->listener>=0 && (fds[0].revents&POLLIN)) {
        for(unsigned n=0;n<KWL_MAX_CLIENTS;n++) {
            int fd=accept4(s->listener,NULL,NULL,SOCK_NONBLOCK|SOCK_CLOEXEC);
            if(fd<0)break;
            if(kwl_server_add_client(s,fd)<0)close(fd);
        }
    }
    for(unsigned i=0;i<KWL_MAX_CLIENTS;i++) {
        struct kwl_peer *p=&s->peers[i];
        if(p->fd<0 || p->fd!=fds[i+1].fd)continue;
        short ev=fds[i+1].revents;
        if(p->closing==2 || (ev&(POLLERR|POLLNVAL)) ||
           ((ev&POLLIN) && !p->closing && kwl_receive(p)<0) ||
           ((ev&POLLOUT) && kwl_flush(p)<0) ||
           ((ev&POLLHUP) && !(ev&POLLIN)) ||
           (p->closing && !p->head))kwl_peer_close(p);
    }
}
void kwl_server_present(struct kwl_server *s,uint32_t time) {
    if(!s)return;
    for(unsigned i=0;i<KWL_MAX_CLIENTS;i++) {
        struct kwl_peer *p=&s->peers[i];
        if(p->fd<0 || p->closing)continue;
        for(;;) {
            struct kwl_object *found=NULL;
            for(struct kwl_object *o=p->objects;o;o=o->next)
                if(o->kind==KWL_CALLBACK && o->data && o->surface &&
                   (kwl_root(o->surface)->token || o->surface->role_kind==3) &&
                   o->data==(void *)1)found=o;
            if(!found)break;
            struct kwl_msg m=kwl_message();kwl_put(&m,time);kwl_emit(p,found->id,0,&m);
            kwl_drop(p,found);
        }
    }
}
#endif
