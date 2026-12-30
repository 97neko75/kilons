#include <kilons/gpu_damage.h>

bool gpu_damage_pending(const struct gpu_damage *d) {
    return d && d->w && d->h;
}
void gpu_damage_full(struct gpu_damage *d,uint32_t width,uint32_t height) {
    if(d)*d=(struct gpu_damage){0,0,width,height};
}
void gpu_damage_add(struct gpu_damage *d,size_t offset,size_t length,
                    uint32_t width,uint32_t height) {
    if(!d || !length || !width || !height)return;
#if SIZE_MAX < UINT64_MAX
    if((uint64_t)width*4>SIZE_MAX)return;
#endif
    size_t pitch=(size_t)width*4;
    if((size_t)height>SIZE_MAX/pitch)return;
    size_t total=pitch*height;
    if(offset>=total)return;
    if(length>total-offset)length=total-offset;
    size_t end=offset+length-1;
    uint32_t y1=(uint32_t)(offset/pitch),y2=(uint32_t)(end/pitch);
    uint32_t x1=y1==y2?(uint32_t)((offset%pitch)/4):0;
    uint32_t x2=y1==y2?(uint32_t)((end%pitch)/4)+1:width;
    y2++;
    if(gpu_damage_pending(d)) {
        uint32_t right=d->x+d->w,bottom=d->y+d->h;
        if(d->x<x1)x1=d->x;
        if(d->y<y1)y1=d->y;
        if(right>x2)x2=right;
        if(bottom>y2)y2=bottom;
    }
    *d=(struct gpu_damage){x1,y1,x2-x1,y2-y1};
}

static struct gpu_damage unite(struct gpu_damage a,struct gpu_damage b) {
    uint32_t x=a.x<b.x?a.x:b.x,y=a.y<b.y?a.y:b.y;
    uint32_t r=a.x+a.w>b.x+b.w?a.x+a.w:b.x+b.w;
    uint32_t t=a.y+a.h>b.y+b.h?a.y+a.h:b.y+b.h;
    return (struct gpu_damage){x,y,r-x,t-y};
}
static bool touches(struct gpu_damage a,struct gpu_damage b) {
    return a.x<=b.x+b.w && b.x<=a.x+a.w &&
           a.y<=b.y+b.h && b.y<=a.y+a.h;
}
static uint64_t area(struct gpu_damage d) {return (uint64_t)d.w*d.h;}
static void erase(struct gpu_damage_regions *r,unsigned i) {
    for(unsigned j=i+1;j<r->count;j++)r->rect[j-1]=r->rect[j];
    r->count--;
}
void gpu_regions_full(struct gpu_damage_regions *r,uint32_t w,uint32_t h) {
    if(!r)return;
    *r=(struct gpu_damage_regions){0};
    if(w && h){r->rect[0]=(struct gpu_damage){0,0,w,h};r->count=1;}
}
void gpu_regions_pop(struct gpu_damage_regions *r) {
    if(r && r->count)erase(r,0);
}
void gpu_regions_add(struct gpu_damage_regions *r,size_t off,size_t len,
                     uint32_t w,uint32_t h) {
    if(!r || r->count>GPU_DAMAGE_REGIONS)return;
    struct gpu_damage d={0};
    gpu_damage_add(&d,off,len,w,h);
    if(!gpu_damage_pending(&d))return;
    /* Merge touching regions, including any reached by the new bounds. */
    for(unsigned i=0;i<r->count;) {
        if(touches(d,r->rect[i])){d=unite(d,r->rect[i]);erase(r,i);i=0;}
        else i++;
    }
    if(r->count<GPU_DAMAGE_REGIONS){r->rect[r->count++]=d;return;}
    /* Pick the least expensive pair among the existing regions and the
     * new rectangle. Reinsert the merged pair to handle newly touching
     * bounds without exceeding the fixed storage. */
    unsigned best=0,other=GPU_DAMAGE_REGIONS;uint64_t cost=UINT64_MAX;
    for(unsigned i=0;i<r->count;i++) {
        uint64_t c=area(unite(r->rect[i],d))-area(r->rect[i])-area(d);
        if(c<cost){cost=c;best=i;other=GPU_DAMAGE_REGIONS;}
        for(unsigned j=i+1;j<r->count;j++) {
            c=area(unite(r->rect[i],r->rect[j]))-area(r->rect[i])-area(r->rect[j]);
            if(c<cost){cost=c;best=i;other=j;}
        }
    }
    if(other<r->count) {
        struct gpu_damage merged=unite(r->rect[best],r->rect[other]);
        erase(r,other);erase(r,best);
        r->rect[r->count++]=d;
        d=merged;
    } else {
        d=unite(r->rect[best],d);erase(r,best);
    }
    for(unsigned i=0;i<r->count;) {
        if(touches(d,r->rect[i])){d=unite(d,r->rect[i]);erase(r,i);i=0;}
        else i++;
    }
    r->rect[r->count++]=d;
}
