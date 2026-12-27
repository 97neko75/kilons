#include "compositor.h"
#include <stdlib.h>
#include <string.h>
static int resize_window(struct kg_window *w,int width,int height) {
    if(width<1 || height<1 || width>KG_MAX_W || height>KG_MAX_H)return -1;
    uint32_t *pixels=calloc((size_t)width*height,sizeof *pixels);
    if(!pixels)return -1;
    if(w->surface.pixels) {
        int rows=height<w->surface.height?height:w->surface.height;
        int cols=width<w->surface.width?width:w->surface.width;
        for(int y=0;y<rows;y++)
            memcpy(pixels+y*width,w->surface.pixels+y*w->surface.stride,(size_t)cols*4);
        free(w->surface.pixels);
    }
    w->surface=(struct kg_surface){pixels,width,height,width};return 0;
}
void kg_window_destroy(struct kg_window *w) {
    if(!w)return;
    free(w->surface.pixels);*w=(struct kg_window){0};
}
static int set_title(struct kg_window *w,struct kg_message h,const unsigned char *data) {
    if(h.bytes>KG_TITLE || (h.bytes && !data))return -1;
    for(unsigned i=0;i<h.bytes;i++)w->title[i]=(data[i]>=32 && data[i]<127)?(char)data[i]:'?';
    w->title[h.bytes]=0;return 0;
}
int kg_window_apply(struct kg_window *w,struct kg_message h,const unsigned char *data) {
    if(!w || h.magic!=KG_MAGIC || h.bytes>KG_PAYLOAD)return -1;
    if(h.type==KG_CREATE) {
        if(w->surface.pixels || h.bytes>KG_TITLE || resize_window(w,h.a,h.b)<0)return -1;
        if(set_title(w,h,data)<0){kg_window_destroy(w);return -1;}
        w->visible=1;return 0;
    }
    if(!w->surface.pixels)return -1;
    if(h.type==KG_TITLE_SET)return set_title(w,h,data);
    if(h.type==KG_RESIZE) {
        if(h.bytes)return -1;
        return resize_window(w,h.a,h.b);
    }
    if(h.type==KG_CLOSE)return h.bytes?-1:1;
    if(h.type!=KG_TILE || h.a<0 || h.b<0 || h.c<1 || h.d<1 ||
       h.c>KG_TILE_W || h.d>KG_TILE_H ||
       h.a>KG_MAX_W-h.c || h.b>KG_MAX_H-h.d ||
       h.bytes!=(unsigned)(h.c*h.d*4) || !data)return -1;
    /* A resize can cross an already queued tile. Clip it to the new surface;
       the client repaints after receiving CONFIGURE. */
    for(int y=0;y<h.d && h.b+y<w->surface.height;y++) {
        int width=w->surface.width-h.a;
        if(width>h.c)width=h.c;
        if(width>0)memcpy(w->surface.pixels+(h.b+y)*w->surface.stride+h.a,
                           data+(size_t)y*h.c*4,(size_t)width*4);
    }
    return 0;
}
int kg_window_hit(const struct kg_window *w,int x,int y) {
    return w && w->visible && w->surface.pixels && x>=w->x && y>=w->y &&
           (int64_t)x-w->x<w->surface.width && (int64_t)y-w->y<w->surface.height;
}
