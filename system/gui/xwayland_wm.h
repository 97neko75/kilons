#ifndef KILONS_XWAYLAND_WM_H
#define KILONS_XWAYLAND_WM_H
#include <stdint.h>
#include <stddef.h>
#include <poll.h>
#ifdef __cplusplus
extern "C" {
#endif
struct kwl_server;
struct kxwm;
/* Takes ownership of the private X11 WM connection on success. The optional
 * cookie is a MIT-MAGIC-COOKIE-1 value for the X11 connection setup. */
struct kxwm *kxwm_create(struct kwl_server *,int fd,const void *cookie,size_t length);
void kxwm_destroy(struct kxwm *);
struct pollfd kxwm_pollfd(const struct kxwm *);
/* Returns -1 on a closed connection or protocol error. Call periodically
 * even without fd readiness to resolve associations on the Wayland stream. */
int kxwm_dispatch(struct kxwm *,short revents);
int kxwm_close_window(struct kxwm *,uint32_t surface_id);
int kxwm_resize_window(struct kxwm *,uint32_t surface_id,unsigned width,unsigned height);
#ifdef __cplusplus
}
#endif
#endif
