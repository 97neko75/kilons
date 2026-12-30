#ifndef KILONS_VIRGL_TRIANGLE_H
#define KILONS_VIRGL_TRIANGLE_H
#include <stdint.h>
#include <sys/virtio_gpu.h>
/* Build a virgl command stream for a vertex-colored triangle. Resource 2 is
 * the BGRA8 render target and resource 3 contains interleaved float vertices. */
int kgpu_triangle_commands(struct kgpu_submit *,unsigned width,unsigned height);
void kgpu_triangle_vertices(float out[24]);
#endif
