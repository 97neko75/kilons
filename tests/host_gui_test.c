#define _GNU_SOURCE
#include "../system/gui/client.h"
#include "../system/gui/compositor.h"
#include "../system/gui/app.h"
#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static void graphics(void) {
    uint32_t src[18],dst[26];
    for(unsigned i=0;i<18;i++)src[i]=0xff000000u+i;
    for(unsigned i=0;i<26;i++)dst[i]=0xff112233u;
    struct kg_surface s={src,4,3,6},d={dst+1,5,4,6};
    struct kg_rect r=kg_clip((struct kg_rect){INT_MAX-2,0,9,2},
                             (struct kg_rect){INT_MAX-1,1,8,2});
    assert(r.x==INT_MAX-1 && r.y==1 && r.w==8 && r.h==1);
    r=kg_union((struct kg_rect){INT_MIN,0,2,1},(struct kg_rect){INT_MAX-1,0,2,1});
    assert(r.x==INT_MIN && r.w==INT_MAX);
    kg_fill(d,(struct kg_rect){-2,-1,4,3},0xffabcdefu);
    assert(dst[0]==0xff112233u && dst[1]==0xffabcdefu && dst[2]==0xffabcdefu);
    assert(dst[7]==0xffabcdefu && dst[8]==0xffabcdefu && dst[6]==0xff112233u);
    kg_blit(d,1,1,s,(struct kg_rect){-1,0,5,3},0);
    assert(dst[1+1*6+2]==src[0] && dst[1+3*6+4]==src[2*6+2]);
    kg_blit(d,INT_MIN,INT_MAX,s,(struct kg_rect){INT_MAX,INT_MIN,5,6},0);
    uint32_t black=0xff000000u,red=0x80ff0000u;
    kg_blit((struct kg_surface){&black,1,1,1},0,0,(struct kg_surface){&red,1,1,1},
            (struct kg_rect){0,0,1,1},1);
    assert(black==0xff800000u);
    kg_text(d,INT_MIN,INT_MAX,"",1,(struct kg_rect){0,0,5,4});
    uint32_t glyph[8*16]={0};
    kg_text((struct kg_surface){glyph,8,16,8},0,0,"A",0xffffffffu,(struct kg_rect){0,0,8,16});
    unsigned lit=0;for(unsigned i=0;i<128;i++)if(glyph[i])lit++;
    assert(lit>0);
}
static void protocol(void) {
    struct kg_window w={0};
    struct kg_message h={KG_MAGIC,KG_CREATE,70,18,0,0,4};
    assert(kg_window_apply(&w,h,(const unsigned char *)"Test")==0);
    assert(w.visible && !strcmp(w.title,"Test"));
    assert(kg_window_apply(&w,h,(const unsigned char *)"Test")==-1);
    uint32_t tile[4]={1,2,3,4};
    h=(struct kg_message){KG_MAGIC,KG_TILE,3,4,2,2,sizeof tile};
    assert(kg_window_apply(&w,h,(const unsigned char *)tile)==0);
    assert(w.surface.pixels[4*70+3]==1 && w.surface.pixels[5*70+4]==4);
    h.a=69;assert(kg_window_apply(&w,h,(const unsigned char *)tile)==0);
    assert(w.surface.pixels[4*70+69]==1);
    h.a=KG_MAX_W;assert(kg_window_apply(&w,h,(const unsigned char *)tile)==-1);
    h.a=3;h.bytes--;assert(kg_window_apply(&w,h,(const unsigned char *)tile)==-1);
    h=(struct kg_message){KG_MAGIC,KG_RESIZE,80,24,0,0,0};
    assert(kg_window_apply(&w,h,NULL)==0 && w.surface.pixels[4*80+3]==1);
    h.a=0;assert(kg_window_apply(&w,h,NULL)==-1 && w.surface.width==80);
    w.x=INT_MIN;w.y=0;assert(!kg_window_hit(&w,INT_MAX,0));
    h=(struct kg_message){KG_MAGIC,KG_TITLE_SET,0,0,0,0,3};
    assert(kg_window_apply(&w,h,(const unsigned char *)"A\001B")==0 && !strcmp(w.title,"A?B"));
    h=(struct kg_message){KG_MAGIC,KG_CLOSE,0,0,0,0,0};
    assert(kg_window_apply(&w,h,NULL)==1);
    kg_window_destroy(&w);assert(!w.surface.pixels);
}
static void read_all(int fd,void *buf,size_t n) {
    char *p=buf;
    while(n) {ssize_t got=read(fd,p,n);assert(got>0);p+=got;n-=(size_t)got;}
}
static void client(void) {
    int fd[2];assert(socketpair(AF_UNIX,SOCK_STREAM,0,fd)==0);
    struct kg_client c={.fd=fd[0]};struct kg_message h,out;
    uint32_t pixels[65*17];for(unsigned i=0;i<65*17;i++)pixels[i]=0xff000000u+i;
    assert(kg_client_present(&c,(struct kg_surface){pixels,65,17,65},
                             (struct kg_rect){0,0,65,17})==0);
    struct kg_window w={0};
    h=(struct kg_message){KG_MAGIC,KG_CREATE,65,17,0,0,0};
    assert(kg_window_apply(&w,h,NULL)==0);
    for(unsigned i=0;i<4;i++) {
        unsigned char payload[KG_PAYLOAD];
        read_all(fd[1],&h,sizeof h);assert(h.type==KG_TILE && h.bytes<=sizeof payload);
        read_all(fd[1],payload,h.bytes);
        assert(kg_window_apply(&w,h,payload)==0);
    }
    assert(!memcmp(w.surface.pixels,pixels,sizeof pixels));kg_window_destroy(&w);
    h=(struct kg_message){KG_MAGIC,KG_EVENT_KEY,30,1,0,0,0};
    assert(kg_client_event(&c,&out)==0);
    assert(write(fd[1],&h,5)==5 && kg_client_event(&c,&out)==0);
    assert(write(fd[1],(char *)&h+5,sizeof h-5)==(ssize_t)(sizeof h-5));
    assert(kg_client_event(&c,&out)==1 && out.type==KG_EVENT_KEY && out.a==30);
    assert(kg_client_activate(&c)==0);read_all(fd[1],&out,sizeof out);assert(out.type==KG_ACTIVATE);
    assert(kg_client_move(&c,12,34)==0);read_all(fd[1],&out,sizeof out);assert(out.a==12 && out.b==34);
    assert(kg_client_resize(&c,0,10)==-1);
    close(fd[1]);assert(kg_client_event(&c,&out)==-1);kg_client_close(&c);
}
static void keys(void) {
    struct kg_keys k={0};
    assert(kg_key_char(&k,30,1)=='a');
    assert(kg_key_char(&k,42,1)==0 && kg_key_char(&k,30,1)=='A');
    assert(kg_key_char(&k,2,1)=='!');
    kg_key_char(&k,42,0);kg_key_char(&k,58,1);kg_key_char(&k,58,0);
    assert(kg_key_char(&k,30,1)=='A');
    kg_key_char(&k,29,1);assert(kg_key_char(&k,46,1)==3);
    kg_key_char(&k,29,0);assert(kg_key_char(&k,46,0)==0);
}
int main(void) {graphics();protocol();client();keys();puts("GUI clipping, compositing, protocol and stream client PASS");}
