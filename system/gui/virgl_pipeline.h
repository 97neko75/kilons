#ifndef KILONS_VIRGL_PIPELINE_H
#define KILONS_VIRGL_PIPELINE_H
#include <stdint.h>
#include <stddef.h>
#include <sys/virtio_gpu.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Encode virgl context commands. Object handles belong to the context, resource
 * IDs belong to the GPU session. A failed encoder must be reset before reuse.
 * Streams may be submitted in batches without losing context state. */
struct kv3_encoder { struct kgpu_submit *stream; int failed; };
struct kv3_attribute { uint32_t offset, divisor, buffer_index, format; };
struct kv3_vertex_buffer { uint32_t stride, offset, resource; };
enum kv3_stage { KV3_VERTEX=0, KV3_FRAGMENT=1 };
enum kv3_primitive {
    KV3_POINTS=0, KV3_LINES=1, KV3_LINE_STRIP=3,
    KV3_TRIANGLES=4, KV3_TRIANGLE_STRIP=5, KV3_TRIANGLE_FAN=6
};
enum kv3_object { KV3_BLEND=1, KV3_RASTERIZER=2, KV3_DEPTH_STENCIL=3,
                   KV3_SHADER=4, KV3_VERTEX_ELEMENTS=5, KV3_SAMPLER_VIEW=6, KV3_SAMPLER_STATE=7, KV3_SURFACE=8 };
void kv3_begin(struct kv3_encoder *, struct kgpu_submit *);
int kv3_status(const struct kv3_encoder *);
int kv3_surface(struct kv3_encoder *,uint32_t handle,uint32_t resource,uint32_t format);
int kv3_framebuffer(struct kv3_encoder *,uint32_t surface);
int kv3_framebuffer_depth(struct kv3_encoder *,uint32_t color_surface,uint32_t depth_surface);
int kv3_depth_stencil(struct kv3_encoder *,uint32_t handle,int test,int write,unsigned compare);
/* Stencil words use the public virgl DSA encoding. */
int kv3_depth_stencil_faces(struct kv3_encoder *,uint32_t handle,int test,int write,
                            unsigned compare,uint32_t front,uint32_t back);
int kv3_stencil_ref(struct kv3_encoder *,unsigned front,unsigned back);
int kv3_clear_depth(struct kv3_encoder *,double depth,unsigned stencil,int clear_depth,int clear_stencil);
/* A 2D texture view with identity RGBA swizzle. Sampler wrap modes use
 * 0=repeat, 1=clamp, 2=clamp-to-edge, 3=clamp-to-border. */
int kv3_sampler_view(struct kv3_encoder *,uint32_t handle,uint32_t resource,uint32_t format);
int kv3_sampler_state(struct kv3_encoder *,uint32_t handle,int linear,unsigned wrap_s,unsigned wrap_t);
int kv3_sampler_filters(struct kv3_encoder *,uint32_t handle,int min_linear,int mag_linear,unsigned wrap_s,unsigned wrap_t);
int kv3_samplers(struct kv3_encoder *,enum kv3_stage,unsigned first,const uint32_t *views,const uint32_t *states,size_t count);
int kv3_shader(struct kv3_encoder *,uint32_t handle,enum kv3_stage,const char *tgsi,uint32_t token_capacity);
int kv3_bind_shader(struct kv3_encoder *,enum kv3_stage,uint32_t handle);
int kv3_vertex_elements(struct kv3_encoder *,uint32_t handle,const struct kv3_attribute *,size_t count);
int kv3_vertex_buffers(struct kv3_encoder *,const struct kv3_vertex_buffer *,size_t count);
int kv3_index_buffer(struct kv3_encoder *,uint32_t resource,uint32_t index_size,uint32_t offset);
int kv3_bind(struct kv3_encoder *,enum kv3_object,uint32_t handle);
int kv3_destroy(struct kv3_encoder *,enum kv3_object,uint32_t handle);
int kv3_viewport(struct kv3_encoder *,float x,float y,float width,float height,float near_z,float far_z);
int kv3_clear(struct kv3_encoder *,float r,float g,float b,float a);
int kv3_scissor(struct kv3_encoder *,uint16_t x0,uint16_t y0,uint16_t x1,uint16_t y1);
int kv3_constants(struct kv3_encoder *,enum kv3_stage,const uint32_t *words,size_t count);
/* Create and bind fixed-function states. Scissor coordinates apply when enabled.
 * Alpha blend uses source alpha / one minus source alpha. */
int kv3_blend(struct kv3_encoder *,uint32_t handle,int alpha_blend);
int kv3_rasterizer(struct kv3_encoder *,uint32_t handle,int scissor);
int kv3_draw(struct kv3_encoder *,enum kv3_primitive,uint32_t first,uint32_t count,
             uint32_t instances,int indexed,int32_t index_bias);
#ifdef __cplusplus
}
#endif
#endif
