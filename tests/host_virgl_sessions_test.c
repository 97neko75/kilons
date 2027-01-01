#include "../include/virgl_session.h"
#include "../system/gui/virgl_pipeline.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#define H(op,obj,n) ((uint32_t)(op)|((uint32_t)(obj)<<8)|((uint32_t)(n)<<16))
int main(void) {
    /* Surface, sampler view, vertex buffers, index buffer and context-local
     * state handles share one stream. Two sessions may reuse local IDs. */
    struct kgpu_submit original={.count=22,.words={
        H(1,8,5),1,2,1,0,0,
        H(1,6,2),100,3,
        H(6,0,6),16,0,4,0,0,0,
        H(11,0,3),5,2,0,
        H(2,5,1),6
    }};
    struct kgpu_submit a=original,b=original;
    unsigned mask=(1U<<2)|(1U<<3)|(1U<<4)|(1U<<5);
    assert(kgpu_remap_submit(&a,2,mask));
    assert(kgpu_remap_submit(&b,10,mask));
    assert(a.words[2]==2 && b.words[2]==10);
    assert(a.words[8]==3 && b.words[8]==11);
    assert(a.words[12]==4 && b.words[12]==12);
    assert(a.words[15]==0 && b.words[15]==0);
    assert(a.words[17]==5 && b.words[17]==13);
    assert(a.words[21]==6 && b.words[21]==6);
    a=original;a.words[8]=9;
    struct kgpu_submit copy=a;
    assert(!kgpu_remap_submit(&a,10,mask) && !memcmp(&a,&copy,sizeof a));
    a=original;a.words[0]=H(1,8,65535);assert(!kgpu_remap_submit(&a,2,mask));
    a=original;a.words[0]=H(254,0,0);assert(!kgpu_remap_submit(&a,2,mask));
    a=original;assert(!kgpu_remap_submit(&a,UINT32_MAX,mask));
    /* Validate the actual encoder's complete draw stream as well as the
     * hand-built malformed cases above. */
    struct kv3_encoder e;
    struct kv3_vertex_buffer vertices[]={{16,0,4},{0,0,0}};
    struct kv3_attribute attr={0,0,0,1};
    uint32_t view=101,state=102,constants[4]={0};
    kv3_begin(&e,&a);
    assert(!kv3_surface(&e,11,2,1));
    assert(!kv3_sampler_view(&e,101,3,1));
    assert(!kv3_sampler_state(&e,state,0,2,2));
    assert(!kv3_samplers(&e,KV3_FRAGMENT,0,&view,&state,1));
    assert(!kv3_shader(&e,103,KV3_VERTEX,"VERT\nEND\n",32));
    assert(!kv3_bind_shader(&e,KV3_VERTEX,103));
    assert(!kv3_vertex_elements(&e,104,&attr,1));
    assert(!kv3_bind(&e,KV3_VERTEX_ELEMENTS,104));
    assert(!kv3_vertex_buffers(&e,vertices,2));
    assert(!kv3_index_buffer(&e,5,2,0));
    assert(!kv3_framebuffer(&e,11));
    assert(!kv3_viewport(&e,0,0,32,32,0,1));
    assert(!kv3_constants(&e,KV3_VERTEX,constants,4));
    assert(!kv3_draw(&e,KV3_TRIANGLES,0,3,1,1,0));
    assert(!kv3_status(&e) && kgpu_remap_submit(&a,10,mask));
    copy=a;kv3_begin(&e,&b);
    assert(!kv3_surface(&e,11,9,1));
    assert(!kgpu_remap_submit(&b,10,mask));
    puts("virgl session namespace / stream validation PASS");
}
