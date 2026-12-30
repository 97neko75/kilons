#ifndef KILONS_XWAYLAND_SESSION_H
#define KILONS_XWAYLAND_SESSION_H
#include <sys/types.h>
#include "xwayland_wm.h"

struct kxwl_session;
/* Starts an installed Xwayland using a private Wayland socket and an X11
 * listener. cookie_file must be an owner-only regular file containing
 * exactly 16 random bytes. runtime must be an owner-only directory.
 * display is a number from 0 through 99. No existing socket is removed. */
struct kxwl_session *kxwl_start(struct kwl_server *,const char *executable,
    const char *cookie_file,const char *runtime,unsigned display);
struct kxwm *kxwl_wm(struct kxwl_session *);
pid_t kxwl_pid(const struct kxwl_session *);
/* Stops the child, closes the WM connection and removes session files. */
void kxwl_stop(struct kxwl_session *);
#endif
