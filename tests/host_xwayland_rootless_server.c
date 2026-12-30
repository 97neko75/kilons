/* Hosted rootless Xwayland integration harness. The private X11 WM stream and
 * Wayland stream are supplied by the test driver. Frames go to stdout. */
#define KWL_IMPLEMENTATION
#include "../system/gui/wayland_server.h"
#include "../system/gui/xwayland_wm.h"
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static int write_all(int fd,const void *data,size_t size) {
    const char *p=data;
    while(size) {
        ssize_t n=write(fd,p,size);
        if(n<0 && errno==EINTR)continue;
        if(n<=0)return -1;
        p+=n;size-=(size_t)n;
    }
    return 0;
}
static int commit(void *data,struct kwl_surface *surface,int token,const uint32_t *pixels,
                  int w,int h,const char *title,int parent,int x,int y,int style,int ox,int oy) {
    (void)data;(void)surface;(void)title;(void)parent;(void)x;(void)y;(void)style;
    static int next=1;
    if(!token)token=next++;
    int32_t header[]={token,w,h,ox,oy};
    if(write_all(1,header,sizeof header)<0 || write_all(1,pixels,(size_t)w*h*4)<0)return 0;
    return token;
}
static void unmap(void *data,int token) {(void)data;(void)token;}
int main(int argc,char **argv) {
    if(argc!=5)return 2;
    unsigned char cookie[16];
    for(unsigned i=0;i<16;i++) {
        char hex[]={argv[4][i*2],argv[4][i*2+1],0};
        cookie[i]=(unsigned char)strtoul(hex,NULL,16);
    }
    struct kwl_ops ops={.commit=commit,.unmap=unmap};
    struct kwl_server *server=kwl_server_create(&ops,NULL,800,600);
    if(!server || kwl_server_add_xwayland_client(server,atoi(argv[2]))<0)return 3;
    struct kxwm *wm=kxwm_create(server,atoi(argv[3]),cookie,sizeof cookie);
    if(!wm)return 4;
    int ctl=atoi(argv[1]),result=0;
    for(;;) {
        struct pollfd fds[2+KWL_POLL_COUNT];
        fds[0]=(struct pollfd){ctl,POLLIN,0};
        fds[1]=kxwm_pollfd(wm);
        kwl_server_pollfds(server,fds+2);
        int n=poll(fds,2+KWL_POLL_COUNT,100);
        if(n<0 && errno==EINTR)continue;
        if(n<0){result=5;break;}
        if(fds[0].revents)break;
        kwl_server_dispatch(server,fds+2);
        if(kxwm_dispatch(wm,fds[1].revents)<0){result=6;break;}
        kwl_server_present(server,123);
    }
    kxwm_destroy(wm);
    kwl_server_destroy(server);
    return result;
}
