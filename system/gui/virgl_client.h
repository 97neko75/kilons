#ifndef KILONS_VIRGL_CLIENT_H
#define KILONS_VIRGL_CLIENT_H

#include <stddef.h>
#include <stdint.h>
#include <sys/virtio_gpu.h>

#ifdef __cplusplus
extern "C" {
#endif

/* One exclusive /dev/gpu0 session. Serialize access to each client.
 * Clients belong to the process that opened them. After fork, the child may
 * close its inherited client but must not issue GPU operations through it.
 * Functions return -1 and set errno on failure unless otherwise specified. */
typedef struct virgl_client virgl_client;

#define VIRGL_CLIENT_RESOURCE_ID_MIN 2U
#define VIRGL_CLIENT_RESOURCE_ID_MAX 9U
#define VIRGL_CLIENT_MAX_TEXTURE_DIMENSION 1024U
#define VIRGL_CLIENT_MAX_BUFFER_BYTES 65536U

/* NULL selects /dev/gpu0. Returns NULL on failure, with errno set.
 * The descriptor is close-on-exec. Close frees the client even on failure. */
virgl_client *virgl_client_open(const char *path);
int virgl_client_close(virgl_client *client);

/* Copies the capabilities obtained when the session was opened. */
int virgl_client_get_caps(virgl_client *client, struct kgpu_caps *caps);

/* IDs are chosen by the caller and are local to this session. Formats are
 * KGPU_BGRA8, KGPU_BGRX8, KGPU_RGBA8, KGPU_Z24S8, or KGPU_BUFFER. For a buffer, width is
 * the byte count and height must be 1. Textures contain four bytes per pixel.
 * Closing the client releases any resources still owned by the session. */
int virgl_client_resource_create(virgl_client *client, uint32_t id,
                                 uint32_t width, uint32_t height, uint32_t format);
int virgl_client_resource_destroy(virgl_client *client, uint32_t id);

/* Move the entire resource between guest backing and the renderer.
 * direction is KGPU_TO_HOST or KGPU_FROM_HOST. */
int virgl_client_resource_transfer(virgl_client *client, uint32_t id, uint32_t direction);

/* Read or write guest backing at a byte offset. These functions issue multiple
 * ioctls when needed. A failure can leave earlier chunks read or written.
 * Use resource_transfer separately to synchronize with the renderer. */
int virgl_client_resource_read(virgl_client *client, uint32_t id, size_t offset,
                               void *data, size_t size);
int virgl_client_resource_write(virgl_client *client, uint32_t id, size_t offset,
                                const void *data, size_t size);

/* Submit a virgl stream of dwords. Each command starts with a header whose
 * high 16 bits give its payload length in dwords. Larger streams are sent in
 * batches at command boundaries. A single command exceeding KGPU_MAX_WORDS
 * is rejected with E2BIG. Malformed framing is rejected before any ioctl.
 *
 * submitted may be NULL. Otherwise it receives the number of dwords in
 * successfully submitted batches. A failed ioctl may have executed part of
 * its batch, so callers must not blindly retry it. */
int virgl_client_submit(virgl_client *client, const uint32_t *words, size_t count,
                        size_t *submitted);

#ifdef __cplusplus
}
#endif
#endif
