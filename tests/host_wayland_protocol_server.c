/* Wayland protocol integration harness. Control messages come over a socket;
 * committed frames are written to stdout for pixel-level assertions. */
#define KWL_IMPLEMENTATION
#include "../system/gui/wayland_server.h"
#include <unistd.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>

static struct kwl_server *server;
static struct kwl_surface *surfaces[32];
static int next_token=1;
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
    (void)data;(void)title;(void)parent;(void)x;(void)y;(void)style;
    if(!token) {if(next_token>=32)return 0;token=next_token++;surfaces[token]=surface;}
    int32_t header[]={token,w,h,ox,oy};
    if(write_all(STDOUT_FILENO,header,sizeof header)<0 ||
       write_all(STDOUT_FILENO,pixels,(size_t)w*h*4)<0)return 0;
    return token;
}
static void unmap(void *data,int token) {
    (void)data;if(token>0 && token<32)surfaces[token]=NULL;
}
int main(int argc,char **argv) {
    if(argc!=4)return 2;
    int ctl=atoi(argv[1]);
    struct kwl_ops ops={.commit=commit,.unmap=unmap};
    server=kwl_server_create(&ops,NULL,800,600);
    if(!server || kwl_server_add_client(server,atoi(argv[2]))<0 ||
       kwl_server_add_client(server,atoi(argv[3]))<0)return 1;
    for(;;) {
        struct pollfd fds[1+KWL_POLL_COUNT];
        fds[0]=(struct pollfd){ctl,POLLIN,0};
        kwl_server_pollfds(server,fds+1);
        int n=poll(fds,1+KWL_POLL_COUNT,5000);
        if(n<0 && errno==EINTR)continue;
        if(n<=0)break;
        if(fds[0].revents) {
            int32_t cmd[5];size_t got=0;
            while(got<sizeof cmd) {
                ssize_t z=read(ctl,(char *)cmd+got,sizeof cmd-got);
                if(z<=0)return 1;
                got+=(size_t)z;
            }
            if(cmd[0]==4)break;
            struct kwl_surface *s=cmd[1]>0 && cmd[1]<32?surfaces[cmd[1]]:NULL;
            if(cmd[0]==1)kwl_keyboard_focus(server,s);
            if(cmd[0]==2)kwl_pointer_route(server,s,cmd[2],cmd[3],(uint32_t)cmd[4]);
            if(cmd[0]==3)kwl_key_send(server,(uint32_t)cmd[2],cmd[3],(uint32_t)cmd[4]);
            if(cmd[0]==5)kwl_pointer_button(server,(uint32_t)cmd[2],cmd[3],(uint32_t)cmd[4]);
        }
        kwl_server_dispatch(server,fds+1);kwl_server_present(server,123);
    }
    kwl_server_destroy(server);return 0;
}
