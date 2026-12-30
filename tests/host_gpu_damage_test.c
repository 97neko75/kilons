#include <kilons/gpu_damage.h>
#include <assert.h>
#include <stdio.h>
#include <stdint.h>

static void expect(struct gpu_damage d,unsigned x,unsigned y,unsigned w,unsigned h) {
    assert(d.x==x && d.y==y && d.w==w && d.h==h);
}
static int covers(const struct gpu_damage_regions *r,unsigned x,unsigned y) {
    for(unsigned i=0;i<r->count;i++) {
        struct gpu_damage d=r->rect[i];
        if(x>=d.x && x-d.x<d.w && y>=d.y && y-d.y<d.h)return 1;
    }
    return 0;
}
static void regions(void) {
    struct gpu_damage_regions r={0};
    gpu_regions_add(&r,0,4,100,100);
    gpu_regions_add(&r,(99*100+99)*4,4,100,100);
    assert(r.count==2 && covers(&r,0,0) && covers(&r,99,99));
    gpu_regions_add(&r,4,4,100,100);
    assert(r.count==2 && covers(&r,1,0));
    gpu_regions_pop(&r);
    assert(r.count==1 && covers(&r,1,0));
    gpu_regions_full(&r,100,100);
    assert(r.count==1 && covers(&r,50,50));
    gpu_regions_full(&r,0,100);
    assert(!r.count);
    /* A distant ninth write should merge a nearby pair of old regions,
     * rather than enlarging a rectangle all the way to the new write. */
    for(unsigned x=0;x<16;x+=2)gpu_regions_add(&r,x*4,4,100,100);
    gpu_regions_add(&r,(99*100+99)*4,4,100,100);
    assert(r.count==GPU_DAMAGE_REGIONS && covers(&r,99,99));
    assert(covers(&r,1,0) && !covers(&r,50,50));
    gpu_regions_full(&r,0,0);
    unsigned seed=1234567;
    unsigned char seen[100][100]={0};
    for(unsigned i=0;i<2000;i++) {
        seed=seed*1664525U+1013904223U;
        unsigned x=(seed>>8)%100;
        seed=seed*1664525U+1013904223U;
        unsigned y=(seed>>8)%100;
        gpu_regions_add(&r,(y*100+x)*4+1,2,100,100);
        seen[y][x]=1;
        assert(r.count<=GPU_DAMAGE_REGIONS);
        for(unsigned j=0;j<100;j++)for(unsigned k=0;k<100;k++)
            if(seen[j][k])assert(covers(&r,k,j));
    }
    while(r.count)gpu_regions_pop(&r);
    gpu_regions_pop(&r);
    gpu_regions_add(&r,SIZE_MAX,10,100,100);
    assert(!r.count);
}
int main(void) {
    struct gpu_damage d={0};
    assert(!gpu_damage_pending(&d));
    regions();
    gpu_damage_add(&d,0,0,10,5);
    gpu_damage_add(&d,200,10,10,5);
    expect(d,0,0,0,0);
    gpu_damage_add(&d,4*12+1,2,10,5);
    expect(d,2,1,1,1);
    gpu_damage_add(&d,4*34,4*2,10,5);
    expect(d,2,1,4,3);
    gpu_damage_add(&d,39,2,10,5);
    expect(d,0,0,10,4);
    gpu_damage_add(&d,199,SIZE_MAX,10,5);
    expect(d,0,0,10,5);
    gpu_damage_full(&d,800,600);
    expect(d,0,0,800,600);
    gpu_damage_full(&d,0,0);
    assert(!gpu_damage_pending(&d));
    puts("GPU damage byte ranges, clipping and union PASS");
}
