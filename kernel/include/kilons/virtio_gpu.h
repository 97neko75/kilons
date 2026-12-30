#ifndef KILONS_VIRTIO_GPU_H
#define KILONS_VIRTIO_GPU_H
#include <stdbool.h>
#include <stddef.h>
struct framebuffer_view;
/* Optional modern virtio PCI 2D scanout. The boot framebuffer remains the
 * fallback when no supported device or usable scanout is present. */
bool virtio_gpu_init(void);
bool virtio_gpu_acquire(struct framebuffer_view *);
bool virtio_gpu_healthy(void);
void virtio_gpu_release(void);
void virtio_gpu_damage(size_t,size_t);
void virtio_gpu_poll(void);
#endif
