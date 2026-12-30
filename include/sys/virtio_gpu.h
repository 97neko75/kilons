#ifndef KILONS_SYS_VIRTIO_GPU_H
#define KILONS_SYS_VIRTIO_GPU_H
#include <stdint.h>
/* Userspace control interface to the virtio-gpu virgl protocol.
 * All integers and command dwords are little-endian on amd64. Resource IDs
 * are session-local. A session is exclusive and is released on final close.
 * The command stream itself follows the public virgl protocol.
 */
#define KGPU_GET_CAPS       0x4b4701UL
#define KGPU_CREATE_TEXTURE 0x4b4702UL
#define KGPU_DESTROY        0x4b4703UL
#define KGPU_SUBMIT         0x4b4704UL
#define KGPU_TRANSFER       0x4b4705UL
#define KGPU_READ           0x4b4706UL
#define KGPU_WRITE          0x4b4707UL
#define KGPU_MAX_WORDS 1024U
#define KGPU_CHUNK 4096U
#define KGPU_CAP_BYTES 4000U
#define KGPU_MAX_PIXELS 262144U
#define KGPU_TO_HOST 1U
#define KGPU_FROM_HOST 2U
#define KGPU_BGRA8 1U
#define KGPU_BGRX8 2U
#define KGPU_RGBA8 67U
#define KGPU_Z24S8 20U
/* Buffer uses width as byte count and height 1. */
#define KGPU_BUFFER 0x80000040U
struct kgpu_caps { uint32_t id,version,size; uint8_t data[KGPU_CAP_BYTES]; };
struct kgpu_texture { uint32_t id,width,height,format; };
struct kgpu_destroy { uint32_t id; };
struct kgpu_submit { uint32_t count; uint32_t words[KGPU_MAX_WORDS]; };
struct kgpu_transfer { uint32_t id,direction; };
struct kgpu_chunk { uint32_t id,offset,size; uint8_t data[KGPU_CHUNK]; };
static inline unsigned long kgpu_ioctl_size(unsigned long op) {
    switch(op) {
    case KGPU_GET_CAPS:return sizeof(struct kgpu_caps);
    case KGPU_CREATE_TEXTURE:return sizeof(struct kgpu_texture);
    case KGPU_DESTROY:return sizeof(struct kgpu_destroy);
    case KGPU_SUBMIT:return sizeof(struct kgpu_submit);
    case KGPU_TRANSFER:return sizeof(struct kgpu_transfer);
    case KGPU_READ:case KGPU_WRITE:return sizeof(struct kgpu_chunk);
    default:return 0;
    }
}
#endif
