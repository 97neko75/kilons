#include "virgl_pipeline.h"

/* virgl context command and object encodings, as used by virglrenderer. */
enum { CREATE=1,BIND=2,DESTROY=3,VIEWPORT=4,FRAMEBUFFER=5,VERTEX_BUFFERS=6,
       CLEAR=7,DRAW=8,SAMPLER_VIEWS=10,INDEX_BUFFER=11,CONSTANT_BUFFER=12,SCISSOR=15,SAMPLER_STATES=18,BIND_SHADER=31 };

static int fail(struct kv3_encoder *e) {if(e)e->failed=1;return -1;}
static int reserve(struct kv3_encoder *e,unsigned op,unsigned obj,size_t n) {
    if(!e || e->failed || !e->stream || n>65535U ||
       e->stream->count>=KGPU_MAX_WORDS || n>KGPU_MAX_WORDS-e->stream->count-1U)
        return fail(e);
    e->stream->words[e->stream->count++]=op|(obj<<8)|((uint32_t)n<<16);
    return 0;
}
static void word(struct kv3_encoder *e,uint32_t v) {e->stream->words[e->stream->count++]=v;}
static uint32_t bits(float f) {union {float f;uint32_t u;} v={.f=f};return v.u;}
static int stage_ok(enum kv3_stage s) {return s==KV3_VERTEX || s==KV3_FRAGMENT;}
void kv3_begin(struct kv3_encoder *e,struct kgpu_submit *s) {
    if(!e)return;
    e->stream=s;e->failed=!s;
    if(s)s->count=0;
}
int kv3_status(const struct kv3_encoder *e) {return !e || !e->stream || e->failed?-1:0;}
int kv3_surface(struct kv3_encoder *e,uint32_t h,uint32_t r,uint32_t format) {
    if(!h || !r || !format || reserve(e,CREATE,KV3_SURFACE,5))return fail(e);
    word(e,h);word(e,r);word(e,format);word(e,0);word(e,0);return 0;
}
int kv3_framebuffer_depth(struct kv3_encoder *e,uint32_t color,uint32_t depth) {
    if((!color && !depth) || reserve(e,FRAMEBUFFER,0,color?3:2))return fail(e);
    word(e,color?1:0);word(e,depth);if(color)word(e,color);return 0;
}
int kv3_framebuffer(struct kv3_encoder *e,uint32_t surface) {
    return kv3_framebuffer_depth(e,surface,0);
}
int kv3_depth_stencil(struct kv3_encoder *e,uint32_t h,int test,int write,unsigned compare) {
    return kv3_depth_stencil_faces(e,h,test,write,compare,0,0);
}
int kv3_depth_stencil_faces(struct kv3_encoder *e,uint32_t h,int test,int write,
                            unsigned compare,uint32_t front,uint32_t back) {
    if(!h || compare>7 || reserve(e,CREATE,KV3_DEPTH_STENCIL,5))return fail(e);
    word(e,h);word(e,(!!test)|((!!write)<<1)|(compare<<2));word(e,front);word(e,back);word(e,0);
    return kv3_bind(e,KV3_DEPTH_STENCIL,h);
}
int kv3_stencil_ref(struct kv3_encoder *e,unsigned front,unsigned back) {
    if(front>255 || back>255 || reserve(e,13,0,1))return fail(e);
    word(e,front|(back<<8));return 0;
}
int kv3_clear_depth(struct kv3_encoder *e,double depth,unsigned stencil,int cd,int cs) {
    if((!cd && !cs) || reserve(e,CLEAR,0,8))return fail(e);
    union {double d;uint64_t u;} v={.d=depth};
    word(e,(!!cd)|((!!cs)<<1));
    for(unsigned i=0;i<4;i++)word(e,0);
    word(e,(uint32_t)v.u);word(e,(uint32_t)(v.u>>32));word(e,stencil);return 0;
}
int kv3_sampler_view(struct kv3_encoder *e,uint32_t h,uint32_t resource,uint32_t format) {
    if(!h || !resource || !format || format>0xffffffU || reserve(e,CREATE,KV3_SAMPLER_VIEW,6))return fail(e);
    word(e,h);word(e,resource);word(e,format|(2U<<24));word(e,0);word(e,0);
    word(e,0U|(1U<<3)|(2U<<6)|(3U<<9));return 0;
}
int kv3_sampler_state(struct kv3_encoder *e,uint32_t h,int linear,unsigned s,unsigned t) {
    return kv3_sampler_filters(e,h,linear,linear,s,t);
}
int kv3_sampler_filters(struct kv3_encoder *e,uint32_t h,int min_linear,int mag_linear,unsigned s,unsigned t) {
    if(!h || s>7 || t>7 || reserve(e,CREATE,KV3_SAMPLER_STATE,9))return fail(e);
    word(e,h);word(e,s|(t<<3)|(2U<<6)|((!!min_linear)<<9)|(2U<<11)|((!!mag_linear)<<13));
    word(e,0);word(e,0);word(e,0);for(unsigned i=0;i<4;i++)word(e,0);return 0;
}
int kv3_samplers(struct kv3_encoder *e,enum kv3_stage stage,unsigned first,
                 const uint32_t *views,const uint32_t *states,size_t n) {
    if(!stage_ok(stage) || !views || !states || !n || n>16 || first>16-n)return fail(e);
    if(reserve(e,SAMPLER_VIEWS,0,n+2))return -1;
    word(e,stage);word(e,first);for(size_t i=0;i<n;i++)word(e,views[i]);
    if(reserve(e,SAMPLER_STATES,0,n+2))return -1;
    word(e,stage);word(e,first);for(size_t i=0;i<n;i++)word(e,states[i]);return 0;
}
int kv3_shader(struct kv3_encoder *e,uint32_t h,enum kv3_stage stage,const char *s,uint32_t tokens) {
    size_t n=0;
    if(!h || !stage_ok(stage) || !s || !tokens || tokens>65536U)return fail(e);
    while(n<KGPU_MAX_WORDS*4U && s[n])n++;
    if(!n || n==KGPU_MAX_WORDS*4U)return fail(e);
    size_t bytes=n+1,words=(bytes+3)/4;
    if(reserve(e,CREATE,KV3_SHADER,5+words))return -1;
    word(e,h);word(e,(uint32_t)stage);word(e,(uint32_t)bytes);word(e,tokens);word(e,0);
    for(size_t i=0;i<words;i++) {
        uint32_t v=0;
        for(unsigned j=0;j<4 && i*4+j<n;j++)v|=(uint32_t)(unsigned char)s[i*4+j]<<(j*8);
        word(e,v);
    }
    return 0;
}
int kv3_bind_shader(struct kv3_encoder *e,enum kv3_stage stage,uint32_t h) {
    if(!stage_ok(stage) || reserve(e,BIND_SHADER,0,2))return fail(e);
    word(e,h);word(e,(uint32_t)stage);return 0;
}
int kv3_vertex_elements(struct kv3_encoder *e,uint32_t h,const struct kv3_attribute *a,size_t n) {
    if(!h || !a || !n || n>16 || reserve(e,CREATE,KV3_VERTEX_ELEMENTS,1+4*n))return fail(e);
    word(e,h);
    for(size_t i=0;i<n;i++) {
        word(e,a[i].offset);word(e,a[i].divisor);word(e,a[i].buffer_index);word(e,a[i].format);
    }
    return 0;
}
int kv3_vertex_buffers(struct kv3_encoder *e,const struct kv3_vertex_buffer *b,size_t n) {
    if(n>16 || (n && !b) || reserve(e,VERTEX_BUFFERS,0,3*n))return fail(e);
    for(size_t i=0;i<n;i++){word(e,b[i].stride);word(e,b[i].offset);word(e,b[i].resource);}
    return 0;
}
int kv3_index_buffer(struct kv3_encoder *e,uint32_t r,uint32_t size,uint32_t offset) {
    if((r && size!=1 && size!=2 && size!=4) || reserve(e,INDEX_BUFFER,0,r?3:1))return fail(e);
    word(e,r);if(r){word(e,size);word(e,offset);}return 0;
}
static int object_ok(enum kv3_object o) {
    return o==KV3_BLEND || o==KV3_RASTERIZER || o==KV3_DEPTH_STENCIL ||
           o==KV3_SHADER || o==KV3_VERTEX_ELEMENTS || o==KV3_SAMPLER_VIEW || o==KV3_SAMPLER_STATE || o==KV3_SURFACE;
}
int kv3_bind(struct kv3_encoder *e,enum kv3_object obj,uint32_t h) {
    if((obj!=KV3_BLEND && obj!=KV3_RASTERIZER && obj!=KV3_DEPTH_STENCIL &&
        obj!=KV3_VERTEX_ELEMENTS) || reserve(e,BIND,obj,1))return fail(e);
    word(e,h);return 0;
}
int kv3_destroy(struct kv3_encoder *e,enum kv3_object obj,uint32_t h) {
    if(!object_ok(obj) || !h || reserve(e,DESTROY,obj,1))return fail(e);
    word(e,h);return 0;
}
int kv3_viewport(struct kv3_encoder *e,float x,float y,float w,float h,float z0,float z1) {
    if(!(w>0) || !(h>0) || reserve(e,VIEWPORT,0,7))return fail(e);
    word(e,0);word(e,bits(w*.5f));word(e,bits(h*.5f));word(e,bits((z1-z0)*.5f));
    word(e,bits(x+w*.5f));word(e,bits(y+h*.5f));word(e,bits((z1+z0)*.5f));return 0;
}
int kv3_clear(struct kv3_encoder *e,float r,float g,float b,float a) {
    if(reserve(e,CLEAR,0,8))return -1;
    word(e,4);word(e,bits(r));word(e,bits(g));word(e,bits(b));word(e,bits(a));
    word(e,0);word(e,0);word(e,0);return 0;
}
int kv3_scissor(struct kv3_encoder *e,uint16_t x0,uint16_t y0,uint16_t x1,uint16_t y1) {
    if(x1<x0 || y1<y0 || reserve(e,SCISSOR,0,3))return fail(e);
    word(e,0);word(e,x0|((uint32_t)y0<<16));word(e,x1|((uint32_t)y1<<16));return 0;
}
int kv3_constants(struct kv3_encoder *e,enum kv3_stage stage,const uint32_t *v,size_t n) {
    if(!stage_ok(stage) || (n && !v) || n>KGPU_MAX_WORDS || reserve(e,CONSTANT_BUFFER,0,2+n))return fail(e);
    word(e,stage);word(e,0);for(size_t i=0;i<n;i++)word(e,v[i]);return 0;
}
int kv3_blend(struct kv3_encoder *e,uint32_t h,int alpha) {
    if(!h || reserve(e,CREATE,KV3_BLEND,11))return fail(e);
    word(e,h);word(e,0);word(e,0);
    /* Gallium PIPE_BLENDFACTOR_SRC_ALPHA=3, INV_SRC_ALPHA=0x13. */
    for(unsigned i=0;i<8;i++)word(e,(15U<<27)|(alpha?((1U<<0)|(3U<<4)|(0x13U<<9)|(3U<<17)|(0x13U<<22)):0));
    return kv3_bind(e,KV3_BLEND,h);
}
int kv3_rasterizer(struct kv3_encoder *e,uint32_t h,int scissor) {
    if(!h || reserve(e,CREATE,KV3_RASTERIZER,9))return fail(e);
    word(e,h);word(e,(1U<<1)|(1U<<29)|(1U<<30)|(scissor?(1U<<14):0));
    word(e,bits(1));word(e,0);word(e,0);word(e,bits(1));word(e,0);word(e,0);word(e,0);
    return kv3_bind(e,KV3_RASTERIZER,h);
}
int kv3_draw(struct kv3_encoder *e,enum kv3_primitive mode,uint32_t first,uint32_t count,
             uint32_t instances,int indexed,int32_t bias) {
    if((mode!=KV3_POINTS && mode!=KV3_LINES && mode!=KV3_LINE_STRIP &&
        mode!=KV3_TRIANGLES && mode!=KV3_TRIANGLE_STRIP && mode!=KV3_TRIANGLE_FAN) ||
       !count || !instances || reserve(e,DRAW,0,12))return fail(e);
    word(e,first);word(e,count);word(e,mode);word(e,!!indexed);word(e,instances);
    word(e,(uint32_t)bias);for(unsigned i=0;i<6;i++)word(e,0);return 0;
}
