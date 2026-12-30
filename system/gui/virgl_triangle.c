#include "virgl_triangle.h"
#include "virgl_pipeline.h"
void kgpu_triangle_vertices(float out[24]) {
    static const float vertices[24]={
        -0.8f,-0.8f,0,1, 1,0,0,1,
         0.8f,-0.8f,0,1, 0,1,0,1,
         0.0f, 0.8f,0,1, 0,0,1,1
    };
    if(out)for(unsigned i=0;i<24;i++)out[i]=vertices[i];
}
int kgpu_triangle_commands(struct kgpu_submit *s,unsigned w,unsigned h) {
    if(!s || !w || !h || w>1024 || h>1024)return -1;
    const struct kv3_attribute attrs[]={{0,0,0,31},{16,0,0,31}};
    const struct kv3_vertex_buffer buffers[]={{32,0,3}};
    const char *vs="VERT\nDCL IN[0]\nDCL IN[1]\nDCL OUT[0], POSITION\nDCL OUT[1], COLOR\n"
                   "0: MOV OUT[0], IN[0]\n1: MOV OUT[1], IN[1]\n2: END\n";
    const char *fs="FRAG\nDCL IN[0], COLOR, LINEAR\nDCL OUT[0], COLOR\n"
                   "0: MOV OUT[0], IN[0]\n1: END\n";
    struct kv3_encoder e;
    kv3_begin(&e,s);
    if(kv3_surface(&e,1,2,KGPU_BGRA8) || kv3_framebuffer(&e,1) ||
       kv3_clear(&e,.05f,.08f,.12f,1) || kv3_vertex_elements(&e,2,attrs,2) ||
       kv3_bind(&e,KV3_VERTEX_ELEMENTS,2) || kv3_vertex_buffers(&e,buffers,1) ||
       kv3_shader(&e,3,KV3_VERTEX,vs,300) || kv3_shader(&e,4,KV3_FRAGMENT,fs,300) ||
       kv3_bind_shader(&e,KV3_VERTEX,3) || kv3_bind_shader(&e,KV3_FRAGMENT,4) ||
       kv3_blend(&e,5,0) || kv3_rasterizer(&e,7,0) ||
       kv3_viewport(&e,0,0,(float)w,(float)h,0,1) ||
       kv3_draw(&e,KV3_TRIANGLES,0,3,1,0,0))return -1;
    return kv3_status(&e);
}
