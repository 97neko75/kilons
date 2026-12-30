#include "graphics.h"
#include "../../kernel/drivers/console_font.h"
#include <limits.h>

static int64_t min64(int64_t a,int64_t b){return a<b?a:b;}
static int64_t max64(int64_t a,int64_t b){return a>b?a:b;}
static int extent(int64_t n){return n<=0?0:n>INT_MAX?INT_MAX:(int)n;}
struct kg_rect kg_clip(struct kg_rect a,struct kg_rect b) {
    int64_t x=max64(a.x,b.x),y=max64(a.y,b.y);
    int64_t r=min64((int64_t)a.x+a.w,(int64_t)b.x+b.w);
    int64_t d=min64((int64_t)a.y+a.h,(int64_t)b.y+b.h);
    return (struct kg_rect){(int)x,(int)y,extent(r-x),extent(d-y)};
}
struct kg_rect kg_union(struct kg_rect a,struct kg_rect b) {
    if(a.w<=0 || a.h<=0)return b;
    if(b.w<=0 || b.h<=0)return a;
    int64_t x=min64(a.x,b.x),y=min64(a.y,b.y);
    return (struct kg_rect){(int)x,(int)y,
        extent(max64((int64_t)a.x+a.w,(int64_t)b.x+b.w)-x),
        extent(max64((int64_t)a.y+a.h,(int64_t)b.y+b.h)-y)};
}
static struct kg_rect bounds(struct kg_surface s){return (struct kg_rect){0,0,s.width,s.height};}
static int valid(struct kg_surface s){return s.pixels && s.width>0 && s.height>0 && s.stride>=s.width;}
void kg_fill(struct kg_surface s,struct kg_rect r,uint32_t color) {
    if(!valid(s))return;
    r=kg_clip(r,bounds(s));
    for(int y=0;y<r.h;y++)for(int x=0;x<r.w;x++)
        s.pixels[(size_t)(r.y+y)*s.stride+r.x+x]=color;
}
static uint32_t over(uint32_t src,uint32_t dst) {
    unsigned a=src>>24;
    if(a==255)return src;
    if(!a)return dst;
    unsigned inv=255-a, r=(((src>>16)&255)*a+((dst>>16)&255)*inv+127)/255;
    unsigned g=(((src>>8)&255)*a+((dst>>8)&255)*inv+127)/255;
    unsigned b=((src&255)*a+(dst&255)*inv+127)/255;
    return 0xff000000U|(r<<16)|(g<<8)|b;
}
void kg_blit(struct kg_surface dst,int x,int y,struct kg_surface src,struct kg_rect r,int alpha) {
    if(!valid(src) || !valid(dst))return;
    struct kg_rect a=kg_clip(r,bounds(src));
    /* Clip in the original source coordinate system, using wide arithmetic
       even if a caller supplies extreme positions. */
    int64_t left=max64(a.x,(int64_t)r.x-x);
    int64_t top=max64(a.y,(int64_t)r.y-y);
    int64_t right=min64((int64_t)a.x+a.w,(int64_t)r.x-x+dst.width);
    int64_t bottom=min64((int64_t)a.y+a.h,(int64_t)r.y-y+dst.height);
    for(int64_t sy=top;sy<bottom;sy++)for(int64_t sx=left;sx<right;sx++) {
        size_t di=(size_t)((int64_t)y+sy-r.y)*dst.stride+(size_t)((int64_t)x+sx-r.x);
        uint32_t pixel=src.pixels[(size_t)sy*src.stride+(size_t)sx];
        dst.pixels[di]=alpha?over(pixel,dst.pixels[di]):pixel;
    }
}
static kg_text_renderer text_renderer;
void kg_set_text_renderer(kg_text_renderer renderer) {text_renderer=renderer;}
void kg_text(struct kg_surface s,int x,int y,const char *text,uint32_t color,struct kg_rect clip) {
    if(text_renderer && text_renderer(s,x,y,text,color,clip))return;
    if(!valid(s) || !text)return;
    clip=kg_clip(clip,bounds(s));
    int64_t pen=x,right=(int64_t)clip.x+clip.w,bottom=(int64_t)clip.y+clip.h;
    for(;*text && pen<right;text++,pen+=8) {
        unsigned ch=(unsigned char)*text;if(ch<32 || ch>126)ch='?';
        for(int j=0;j<16;j++)for(int i=0;i<8;i++) {
            int64_t px=pen+i,py=(int64_t)y+j;
            if(px>=clip.x && px<right && py>=clip.y && py<bottom &&
               (glyphs[ch-32][j]&(128u>>i)))s.pixels[(size_t)py*s.stride+(size_t)px]=color;
        }
    }
}
