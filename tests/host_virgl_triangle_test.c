/* Exercise the same command encoder against the real virglrenderer library.
 * Build with the virglrenderer development headers and library. */
#include <virglrenderer.h>
struct virgl_box { uint32_t x,y,z,w,h,d; };
#include <sys/uio.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../system/gui/virgl_triangle.h"
#include "../system/gui/virgl_pipeline.h"
static void fence(void *cookie,uint32_t id) {(void)cookie;(void)id;}
static int make_resource(unsigned id,unsigned target,unsigned format,unsigned bind,
                         unsigned w,unsigned h,void *data,size_t size,struct iovec *iov) {
    struct virgl_renderer_resource_create_args a={id,target,format,bind,w,h,1,1,0,0,0};
    int rc=virgl_renderer_resource_create(&a,NULL,0);
    if(rc)return rc;
    *iov=(struct iovec){data,size};
    rc=virgl_renderer_resource_attach_iov(id,iov,1);
    if(!rc)virgl_renderer_ctx_attach_resource(1,id);
    return rc;
}
int main(void) {
    static int cookie;
    struct virgl_renderer_callbacks cb={.version=1,.write_fence=fence};
    int rc=virgl_renderer_init(&cookie,VIRGL_RENDERER_USE_EGL|VIRGL_RENDERER_USE_SURFACELESS,&cb);
    if(rc){fprintf(stderr,"virgl init: %d\n",rc);return 1;}
    if(virgl_renderer_context_create(1,6,"kilons"))return 2;
    enum {W=128,H=96};
    uint32_t *pixels=calloc(W*H,4);float vertices[24];
    struct iovec image,vertex;
    kgpu_triangle_vertices(vertices);
    if(!pixels || make_resource(2,2,1,10,W,H,pixels,W*H*4,&image) ||
       make_resource(3,0,64,16,sizeof vertices,1,vertices,sizeof vertices,&vertex))return 3;
    struct virgl_box vb={0,0,0,sizeof vertices,1,1};
    if(virgl_renderer_transfer_write_iov(3,1,0,0,0,&vb,0,NULL,0))return 4;
    struct kgpu_submit s;
    struct kv3_encoder e;
    kv3_begin(&e,&s);
    const struct kv3_attribute attributes[]={{0,0,0,31},{16,0,0,31}};
    const struct kv3_vertex_buffer buffers[]={{32,0,3}};
    const char *vs="VERT\nDCL IN[0]\nDCL IN[1]\nDCL OUT[0], POSITION\nDCL OUT[1], COLOR\n"
                   "0: MOV OUT[0], IN[0]\n1: MOV OUT[1], IN[1]\n2: END\n";
    const char *fs="FRAG\nDCL IN[0], COLOR, LINEAR\nDCL OUT[0], COLOR\n"
                   "0: MOV OUT[0], IN[0]\n1: END\n";
    if(kv3_surface(&e,1,2,1) || kv3_framebuffer(&e,1) ||
       kv3_clear(&e,.05f,.08f,.12f,1) ||
       kv3_vertex_elements(&e,2,attributes,2) || kv3_bind(&e,KV3_VERTEX_ELEMENTS,2) ||
       kv3_vertex_buffers(&e,buffers,1) || kv3_shader(&e,3,KV3_VERTEX,vs,300) ||
       kv3_shader(&e,4,KV3_FRAGMENT,fs,300) || kv3_bind_shader(&e,KV3_VERTEX,3) ||
       kv3_bind_shader(&e,KV3_FRAGMENT,4) || kv3_blend(&e,5,0) ||
       kv3_rasterizer(&e,7,0) || kv3_viewport(&e,0,0,W,H,0,1) ||
       kv3_draw(&e,KV3_TRIANGLES,0,3,1,0,0) || kv3_status(&e))return 5;
    rc=virgl_renderer_submit_cmd(s.words,1,s.count);
    if(rc){fprintf(stderr,"submit: %d\n",rc);return 6;}
    struct virgl_box box={0,0,0,W,H,1};
    rc=virgl_renderer_transfer_read_iov(2,1,0,W*4,W*H*4,&box,0,NULL,0);
    if(rc){fprintf(stderr,"readback: %d\n",rc);return 7;}
    uint32_t corner=pixels[0]&0xffffff,center=pixels[H/2*W+W/2]&0xffffff;
    printf("virgl readback corner=%06x center=%06x\n",corner,center);
    int ok=corner!=center && ((center>>16)&255)>15;
    if(!ok)return 8;

    /* Sample a real texture and test that a later, farther draw is rejected. */
    uint32_t texel=0xff00ff00;
    uint32_t *depth=calloc(W*H,4);
    struct iovec tex_iov,depth_iov;
    if(!depth || make_resource(4,2,KGPU_BGRA8,8,1,1,&texel,4,&tex_iov) ||
       make_resource(5,2,KGPU_Z24S8,1,W,H,depth,W*H*4,&depth_iov))return 9;
    struct virgl_box one={0,0,0,1,1,1};
    if(virgl_renderer_transfer_write_iov(4,1,0,4,4,&one,0,NULL,0))return 10;
    for(unsigned i=0;i<3;i++) {
        vertices[i*8+2]=-.5f;
        vertices[i*8+4]=.5f;vertices[i*8+5]=.5f;vertices[i*8+6]=0;vertices[i*8+7]=1;
    }
    if(virgl_renderer_transfer_write_iov(3,1,0,0,0,&vb,0,NULL,0))return 11;
    const char *tex_vs="VERT\nDCL IN[0]\nDCL IN[1]\nDCL OUT[0], POSITION\nDCL OUT[1], GENERIC[0]\n"
                       "0: MOV OUT[0], IN[0]\n1: MOV OUT[1], IN[1]\n2: END\n";
    const char *tex_fs="FRAG\nDCL IN[0], GENERIC[0], PERSPECTIVE\nDCL OUT[0], COLOR\n"
                       "DCL SAMP[0]\nDCL SVIEW[0], 2D, FLOAT\n0: TEX OUT[0], IN[0], SAMP[0], 2D\n1: END\n";
    uint32_t view=12,state=13;
    kv3_begin(&e,&s);
    if(kv3_surface(&e,8,5,KGPU_Z24S8) || kv3_framebuffer_depth(&e,1,8) ||
       kv3_clear_depth(&e,1,0,1,1) || kv3_clear(&e,0,0,0,1) ||
       kv3_depth_stencil(&e,9,1,1,1) || kv3_sampler_view(&e,view,4,KGPU_BGRA8) ||
       kv3_sampler_state(&e,state,0,2,2) || kv3_samplers(&e,KV3_FRAGMENT,0,&view,&state,1) ||
       kv3_shader(&e,10,KV3_VERTEX,tex_vs,300) || kv3_shader(&e,11,KV3_FRAGMENT,tex_fs,300) ||
       kv3_bind_shader(&e,KV3_VERTEX,10) || kv3_bind_shader(&e,KV3_FRAGMENT,11) ||
       kv3_draw(&e,KV3_TRIANGLES,0,3,1,0,0) || kv3_status(&e))return 12;
    if(virgl_renderer_submit_cmd(s.words,1,s.count))return 13;
    texel=0xffff0000;
    if(virgl_renderer_transfer_write_iov(4,1,0,4,4,&one,0,NULL,0))return 14;
    for(unsigned i=0;i<3;i++)vertices[i*8+2]=.5f;
    if(virgl_renderer_transfer_write_iov(3,1,0,0,0,&vb,0,NULL,0))return 15;
    kv3_begin(&e,&s);
    if(kv3_draw(&e,KV3_TRIANGLES,0,3,1,0,0) ||
       virgl_renderer_submit_cmd(s.words,1,s.count) ||
       virgl_renderer_transfer_read_iov(2,1,0,W*4,W*H*4,&box,0,NULL,0))return 16;
    uint32_t sampled=pixels[H/2*W+W/2]&0xffffff;
    printf("virgl texture and depth center=%06x\n",sampled);
    ok=sampled==0x00ff00;
    virgl_renderer_ctx_detach_resource(1,5);virgl_renderer_ctx_detach_resource(1,4);
    virgl_renderer_resource_unref(5);virgl_renderer_resource_unref(4);free(depth);
    virgl_renderer_ctx_detach_resource(1,3);virgl_renderer_ctx_detach_resource(1,2);
    virgl_renderer_resource_unref(3);virgl_renderer_resource_unref(2);
    virgl_renderer_context_destroy(1);virgl_renderer_cleanup(&cookie);free(pixels);
    if(!ok)return 8;
    puts("virgl shaders / vertex buffer / texture sampling / depth / readback PASS");return 0;
}
