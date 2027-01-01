#ifndef KILONS_VIRGL_H
#define KILONS_VIRGL_H
#include <stdbool.h>
bool virtio_gpu_3d_available(void);
int virtio_gpu_session_open(void);
void virtio_gpu_session_close(unsigned session);
int virtio_gpu_control(unsigned session,unsigned long,void *);
#endif
