/* Exercise the privileged xwayland-shell protocol without a display server.
 * Real Xwayland and X11 clients are tested separately by check-xwayland-host. */
#define _GNU_SOURCE
#define KWL_IMPLEMENTATION
#include "../system/gui/wayland_server.h"
#include <assert.h>
#include <stdio.h>

static int commit(void *d,struct kwl_surface *s,int token,const uint32_t *p,
                  int w,int h,const char *title,int parent,int x,int y,int style,int ox,int oy) {
    (void)d;(void)s;(void)p;(void)w;(void)h;(void)title;(void)parent;
    (void)x;(void)y;(void)style;(void)ox;(void)oy;return token?token:1;
}
static void unmap(void *d,int t) {(void)d;(void)t;}
static int request(struct kwl_peer *p,uint32_t id,uint32_t op,struct kwl_msg *m) {
    return kwl_dispatch_request(p,id,op,m->bytes+8,m->size-8);
}
static int words(struct kwl_peer *p,uint32_t id,uint32_t op,uint32_t a,uint32_t b) {
    struct kwl_msg m=kwl_message();kwl_put(&m,a);kwl_put(&m,b);
    return request(p,id,op,&m);
}
static int single(struct kwl_peer *p,uint32_t id,uint32_t op,uint32_t a) {
    struct kwl_msg m=kwl_message();kwl_put(&m,a);return request(p,id,op,&m);
}
static int empty(struct kwl_peer *p,uint32_t id,uint32_t op) {
    struct kwl_msg m=kwl_message();return request(p,id,op,&m);
}
static int bind_global(struct kwl_peer *p,uint32_t reg,unsigned global,const char *name,uint32_t id) {
    struct kwl_msg m=kwl_message();kwl_put(&m,global);kwl_string(&m,name);
    kwl_put(&m,1);kwl_put(&m,id);return request(p,reg,0,&m);
}
int main(void) {
    int a[2],b[2],c[2];assert(!socketpair(AF_UNIX,SOCK_STREAM,0,a));
    assert(!socketpair(AF_UNIX,SOCK_STREAM,0,b));assert(!socketpair(AF_UNIX,SOCK_STREAM,0,c));
    struct kwl_ops ops={.commit=commit,.unmap=unmap};
    struct kwl_server *s=kwl_server_create(&ops,NULL,800,600);assert(s);
    assert(!kwl_server_add_client(s,a[0]));assert(!kwl_server_add_xwayland_client(s,b[0]));
    assert(kwl_server_add_xwayland_client(s,c[0])<0);
    struct kwl_peer *normal=&s->peers[0],*x=&s->peers[1];
    assert(!single(normal,1,1,2));assert(!single(x,1,1,2));
    unsigned shell=0,compositor=0;
    for(unsigned i=0;i<kwl_global_count();i++) {
        if(!strcmp(kwl_globals[i].name,"xwayland_shell_v1"))shell=i+1;
        if(!strcmp(kwl_globals[i].name,"wl_compositor"))compositor=i+1;
    }
    assert(shell && compositor && !kwl_global_visible(normal,shell-1));
    assert(bind_global(normal,2,shell,"xwayland_shell_v1",3)<0);
    assert(!bind_global(x,2,shell,"xwayland_shell_v1",3));
    assert(!bind_global(x,2,compositor,"wl_compositor",4));
    assert(!single(x,4,0,5)); /* wl_surface */
    assert(!words(x,3,1,6,5)); /* get_xwayland_surface */
    assert(words(x,3,1,7,5)<0); /* duplicate role */
    uint32_t id=0;assert(kwl_xwayland_associate_serial(s,1,"test",&id)==1);
    assert(words(x,6,0,0,0)<0);
    assert(!words(x,6,0,1,0)); /* set_serial */
    assert(kwl_xwayland_associate_serial(s,1,"test",&id)==1);
    assert(!empty(x,5,6)); /* wl_surface.commit */
    assert(!kwl_xwayland_associate_serial(s,1,"test",&id) && id==5);
    assert(kwl_xwayland_surface_id(kwl_find(x,5)->surface)==5);
    kwl_xwayland_disassociate_serial(s,1);
    assert(!kwl_find(x,5)->surface->xwl_mapped);
    assert(words(x,6,0,2,0)<0); /* one serial per surface */
    assert(!empty(x,6,1));assert(!empty(x,5,0));
    assert(kwl_xwayland_associate_serial(s,1,"stale",&id)==1);
    assert(!single(x,4,0,5));assert(!words(x,3,1,6,5));
    assert(words(x,6,0,1,0)<0); /* serial cannot be reused after ID reuse */
    assert(!words(x,6,0,2,0));assert(!empty(x,5,6));
    assert(!kwl_xwayland_associate_serial(s,2,"new",&id) && id==5);
    assert(kwl_xwayland_associate_serial(s,0,"invalid",&id)<0);
    kwl_server_destroy(s);close(a[1]);close(b[1]);close(c[0]);close(c[1]);
    puts("Xwayland privileged roles, commit ordering, serial reuse PASS");return 0;
}
