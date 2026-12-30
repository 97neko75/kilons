/* Exercise the same Xwayland launcher used by kdesktop. The test driver sends
 * single-byte commands to stdin and reads committed frames from stdout. */
#define KWL_IMPLEMENTATION
#include "../system/gui/wayland_server.h"
#include "../system/gui/xwayland_session.h"
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>

static uint32_t surface_id;
static int write_all(const void *data,size_t size) {
    const char *p=data;
    while(size) {
        ssize_t n=write(1,p,size);
        if(n<0 && errno==EINTR)continue;
        if(n<=0)return -1;
        p+=n;size-=(size_t)n;
    }
    return 0;
}
static int commit(void *data,struct kwl_surface *s,int token,const uint32_t *pixels,
                  int w,int h,const char *title,int parent,int x,int y,int style,int ox,int oy) {
    (void)data;(void)title;(void)parent;(void)x;(void)y;(void)style;
    static int next=1;
    if(!token)token=next++;
    surface_id=kwl_xwayland_surface_id(s);
    int32_t header[]={token,w,h,ox,oy};
    if(write_all(header,sizeof header)<0 || write_all(pixels,(size_t)w*h*4)<0)return 0;
    return token;
}
static void unmap(void *data,int token) {(void)data;(void)token;surface_id=0;}
int main(int argc,char **argv) {
    if(argc!=5)return 2;
    struct kwl_ops ops={.commit=commit,.unmap=unmap};
    struct kwl_server *server=kwl_server_create(&ops,NULL,800,600);
    if(!server)return 3;
    struct kxwl_session *session=kxwl_start(server,argv[1],argv[2],argv[3],(unsigned)atoi(argv[4]));
    if(!session){perror("kxwl_start");kwl_server_destroy(server);return 4;}
    int result=0;
    for(;;) {
        struct pollfd fds[2+KWL_POLL_COUNT];
        fds[0]=(struct pollfd){0,POLLIN,0};
        fds[1]=kxwm_pollfd(kxwl_wm(session));
        kwl_server_pollfds(server,fds+2);
        int n=poll(fds,2+KWL_POLL_COUNT,100);
        if(n<0 && errno==EINTR)continue;
        if(n<0){result=5;break;}
        if(fds[0].revents) {
            char cmd=0;
            if(read(0,&cmd,1)!=1 || cmd=='Q')break;
            if(cmd=='R' && kxwm_resize_window(kxwl_wm(session),surface_id,200,110)<0){result=6;break;}
            if(cmd=='C' && kxwm_close_window(kxwl_wm(session),surface_id)<0){result=7;break;}
        }
        kwl_server_dispatch(server,fds+2);
        if(kxwm_dispatch(kxwl_wm(session),fds[1].revents)<0){result=8;break;}
        kwl_server_present(server,123);
    }
    kxwl_stop(session);kwl_server_destroy(server);return result;
}
