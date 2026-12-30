/* Standalone server for testing the standard Wayland Unix FD transport. */
#define KWL_IMPLEMENTATION
#include "../system/gui/wayland_server.h"
#include <stdlib.h>

static int commit(void *data,struct kwl_surface *surface,int token,
                  const uint32_t *pixels,int width,int height,const char *title,
                  int parent,int x,int y,int popup,int ox,int oy) {
    (void)data;(void)surface;(void)pixels;(void)width;(void)height;
    (void)title;(void)parent;(void)x;(void)y;(void)popup;(void)ox;(void)oy;
    return token?token:1;
}
static void unmap(void *data,int token) {(void)data;(void)token;}
int main(int argc,char **argv) {
    if(argc!=2)return 2;
    struct kwl_ops ops={.commit=commit,.unmap=unmap};
    struct kwl_server *s=kwl_server_create(&ops,NULL,800,600);
    if(!s || kwl_server_add_client(s,atoi(argv[1]))<0)return 1;
    for(;;) {
        struct pollfd fds[KWL_POLL_COUNT];
        kwl_server_pollfds(s,fds);
        if(fds[1].fd<0)break;
        if(poll(fds,KWL_POLL_COUNT,5000)<0)break;
        kwl_server_dispatch(s,fds);
    }
    kwl_server_destroy(s);
    return 0;
}
