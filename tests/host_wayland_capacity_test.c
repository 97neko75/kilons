/* Exercise connection limits, incremental input and teardown. */
#define KWL_IMPLEMENTATION
#include "../system/gui/wayland_server.h"
#include <assert.h>
#include <stdio.h>
#include <sys/socket.h>

static int commit(void *a,struct kwl_surface *s,int token,const uint32_t *p,
                  int w,int h,const char *t,int parent,int x,int y,int popup,int ox,int oy) {
    (void)a;(void)s;(void)token;(void)p;(void)w;(void)h;(void)t;
    (void)parent;(void)x;(void)y;(void)popup;(void)ox;(void)oy;return 1;
}
static void unmap(void *a,int token){(void)a;(void)token;}
int main(void) {
    struct kwl_ops ops={.commit=commit,.unmap=unmap};
    struct kwl_server *s=kwl_server_create(&ops,NULL,800,600);
    assert(s);
    int peers[KWL_MAX_CLIENTS];
    for(unsigned i=0;i<KWL_MAX_CLIENTS;i++) {
        int pair[2];assert(!socketpair(AF_UNIX,SOCK_STREAM,0,pair));
        assert(!kwl_server_add_client(s,pair[0]));peers[i]=pair[1];
        assert(!s->peers[i].input && !s->peers[i].capacity);
    }
    int extra[2];assert(!socketpair(AF_UNIX,SOCK_STREAM,0,extra));
    assert(kwl_server_add_client(s,extra[0])<0);
    /* A fragmented, large request is buffered only for this peer. */
    unsigned char bytes[12000]={0};
    uint32_t header[2]={1,KWL_VERSION_WORD(sizeof bytes,0)};
    memcpy(bytes,header,sizeof header);
    assert(write(peers[0],bytes,4096)==4096);
    assert(!kwl_receive(&s->peers[0]) && s->peers[0].have==4096);
    assert(write(peers[0],bytes+4096,4096)==4096);
    assert(!kwl_receive(&s->peers[0]) && s->peers[0].have==8192);
    assert(s->peers[0].capacity>=8192 && !s->peers[1].capacity);
    /* The invalid request is rejected once complete. */
    assert(write(peers[0],bytes+8192,sizeof bytes-8192)==(ssize_t)(sizeof bytes-8192));
    assert(!kwl_receive(&s->peers[0]) && s->peers[0].closing);
    kwl_peer_close(&s->peers[0]);
    assert(!s->peers[0].input && s->peers[0].fd==-1);
    assert(!kwl_server_add_client(s,extra[0]));
    close(extra[1]);
    for(unsigned i=0;i<KWL_MAX_CLIENTS;i++)close(peers[i]);
    kwl_server_destroy(s);
    puts("Wayland connection capacity / incremental input / reuse PASS");
}
